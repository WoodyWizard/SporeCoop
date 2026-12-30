// Native (Linux) tests for the portable coop netcode: make test
#include "../updater/pack.h"
#include <algorithm>
#include <cassert>
#include <deque>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include "net/dbpf.h"
#include "net/partprops.h"
#include <cmath>
#include <cstring>
#include <cstdio>
#include <random>
#include <chrono>
#include <thread>
#include <tuple>
#include <type_traits>
#include <arpa/inet.h>
#include <unistd.h>

#include "net/connection.h"
#include "net/diagmsg.h"
#include "net/discovery.h"
#include "net/fixes.h"
#include "net/ids.h"
#include "net/interp.h"
#include "net/lobby.h"
#include "net/shared_ledger.h"
#include "net/compat.h"
#include "net/manifest.h"
#include "net/session.h"
#include "net/ipmask.h"
#include "net/kick.h"
#include "net/sreport.h"
#include "net/utf8.h"
#include "wire/adventure.h"
#include "wire/rivals.h"
#include "wire/space_diplomacy.h"
#include "wire/space_map.h"
#include "squadron_logic.h"
#include "wire/space_ufo.h"
#include "wire/shared_res.h"
#include "world_rx.h"
#include "recent_servers.h"
#include "slotfs.h"
#include "world_resume.h"
#define WSYNC_PORTABLE_ONLY
#include "wsync.h"
#undef WSYNC_PORTABLE_ONLY
#define VOTE_WIRE_ONLY
#include "vote.cpp"
#undef VOTE_WIRE_ONLY

using namespace net;

static int g_fail = 0;
static bool g_nofix = false; // --nofix: the code before the wave 2 netcode fixes
#define CHECK(c)                                                         \
    do {                                                                 \
        if (!(c)) {                                                      \
            printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);        \
            g_fail++;                                                    \
        }                                                                \
    } while (0)

static void test_buffer()
{
    printf("buffer roundtrip\n");
    PlayerState s;
    s.id = 3; s.time_ms = 123456; s.pos = {1, 2, 3}; s.rot = {0, 0, 0.7071f, 0.7071f};
    s.vel = {4, 5, 6}; s.flags = PF_IN_WORLD | PF_RUNNING; s.anim = 7; s.health = 50; s.max_health = 100;
    s.species = 0xDEADBEEF;
    Writer w;
    s.write(w);
    Reader r(w.data.data(), w.size());
    PlayerState t;
    CHECK(t.read(r));
    CHECK(t.id == 3 && t.time_ms == 123456 && t.pos.z == 3 && t.rot.w > 0.7f && t.flags == s.flags);
    CHECK(t.species == 0xDEADBEEF && t.max_health == 100);
    Reader bad(w.data.data(), 5);
    PlayerState u;
    CHECK(!u.read(bad));
    // v2: mode + world identify where the player is
    s.mode = 0x1654C05; s.world = 0x80B16021;
    Writer w2;
    s.write(w2);
    Reader r2(w2.data.data(), w2.size());
    PlayerState t2;
    CHECK(t2.read(r2) && t2.mode == 0x1654C05 && t2.world == 0x80B16021);
    // BUG-0519: the Cell world scale is appended; an older sender's state (without it) reads as 0
    s.scale = 1.5f;
    Writer w4;
    s.write(w4);
    Reader r4(w4.data.data(), w4.size());
    PlayerState t4;
    CHECK(t4.read(r4) && t4.scale == 1.5f && r4.left() == 0);
    Reader r5(w4.data.data(), w4.size() - 12); // (BUG-0733: the body after the agl)
    PlayerState t5;
    CHECK(t5.read(r5) && t5.scale == 0.f && t5.world == 0x80B16021 && !agl_known(t5.agl));
    // BUG-0425: the sender's agl after the scale; a 0.7.7 sender's state (scale, no agl) reads as kNoAgl
    s.agl = 2.5f;
    Writer w6;
    s.write(w6);
    Reader r6(w6.data.data(), w6.size());
    PlayerState t6;
    CHECK(t6.read(r6) && t6.agl == 2.5f && t6.scale == 1.5f && r6.left() == 0);
    Reader r7(w6.data.data(), w6.size() - 8);
    PlayerState t7;
    CHECK(t7.read(r7) && t7.scale == 1.5f && !agl_known(t7.agl));
    // CORE-07: Reader::raw and Reader::skip must reject wrapping sizes (pos_ + n overflow)
    {
        uint8_t buf[8] = {1, 2, 3, 4, 5, 6, 7, 8};
        uint8_t out[8] = {};
        Reader ro(buf, sizeof buf);
        CHECK(ro.u32() != 0 && ro.ok() && ro.left() == 4);
        CHECK(!ro.raw(out, (size_t)-2) && !ro.ok() && ro.left() == 0 && ro.cur() == buf + 4);
        Reader rs(buf, sizeof buf);
        CHECK(rs.u32() != 0 && rs.ok() && rs.left() == 4);
        CHECK(!rs.skip((size_t)-2) && !rs.ok() && rs.left() == 0 && rs.cur() == buf + 4);
        Reader rm(buf, sizeof buf);
        CHECK(rm.u8() == 1 && rm.ok() && rm.left() == 7);
        CHECK(!rm.skip((size_t)-1) && !rm.ok() && rm.left() == 0 && rm.cur() == buf + 1);
    }
    // BUG-0733: the sender's creature size after the agl; an older sender's state reads as 0
    s.body = 1.21f;
    Writer w8;
    s.write(w8);
    Reader r8(w8.data.data(), w8.size());
    PlayerState t8;
    CHECK(t8.read(r8) && t8.body == 1.21f && t8.agl == 2.5f && r8.left() == 0);
    Reader r9(w8.data.data(), w8.size() - 4);
    PlayerState t9;
    CHECK(t9.read(r9) && t9.body == 0.f && t9.agl == 2.5f);
    // shared resource message payload (u8 id, f64)
    Writer w3;
    w3.u8(3);
    w3.f64(123456.75);
    Reader r3(w3.data.data(), w3.size());
    CHECK(r3.u8() == 3 && r3.f64() == 123456.75 && r3.ok() && r3.left() == 0);
}

// a snapshot in several big unreliable chunks: every chunk goes out (one per packet), none is lost
static void test_unreliable_chunks()
{
    printf("unreliable chunks larger than one packet\n");
    Connection a, b;
    for (int k = 0; k < 5; k++) {
        Writer w;
        w.u8((uint8_t)k);
        for (int i = 0; i < 1000; i++)
            w.u8(0x55);
        a.send_unreliable(9, w);
    }
    std::vector<uint8_t> pkt;
    std::vector<int> got;
    int packets = 0;
    while (a.build_packet(2000, pkt)) {
        packets++;
        b.on_packet(pkt.data(), pkt.size(), 2000, [&](uint8_t type, Reader& r) {
            if (type == 9) got.push_back(r.u8());
        });
    }
    CHECK(packets == 5);
    CHECK(got.size() == 5 && got[0] == 0 && got[4] == 4);
    CHECK(a.unreliable_queued() == 0);
}

static void test_be_keys()
{
    printf("dbpf: species keys inside a save's records\n");
    auto key = [](uint32_t inst) {
        std::vector<uint8_t> v = {0x40, 0x62, 0x62, 0x00, 0x2B, 0x97, 0x8C, 0x46};
        for (int b = 0; b < 4; b++)
            v.push_back((uint8_t)(inst >> (24 - 8 * b)));
        return v;
    };
    std::vector<uint8_t> herd = {7, 7};
    for (uint32_t k : {0x29020CC4u, 0x065CBE70u, 0x29020CC4u}) {
        auto v = key(k);
        herd.insert(herd.end(), v.begin(), v.end());
        herd.push_back(1);
    }
    // the pack list: little-endian (type, instance, group)
    std::vector<uint8_t> pack = {0x10, 0x01, 0, 0, 0x46, 0x8C, 0x97, 0x2B, 0xB9, 0x29, 0x02, 0x29, 0x00, 0x62, 0x62, 0x40, 0};
    std::vector<dbpf::Record> recs = {{{0, 0x01BE418E, 0}, herd}, {{0, 0x02C21781, 0}, key(0x065CBE70)},
                                      {{0, 0x01897C18, 0}, pack}};
    std::vector<uint8_t> f = dbpf::write(recs);
    std::vector<uint32_t> found;
    dbpf::find_keys(f, 0x2B978C46, 0x40626200, found);
    CHECK(found.size() == 3 && found[0] == 0x29020CC4 && found[1] == 0x065CBE70 && found[2] == 0x290229B9);
}

static void test_dbpf()
{
    printf("dbpf write/read, EditorSaves of the test profile\n");
    // BUG-1911: a newly evolved creature has an 876-byte BEM. Check the header and declared length.
    auto bem_header = [](const dbpf::Entry& en, const std::vector<uint8_t>& data) {
        return data.size() >= 8 && (!en.usize || data.size() == en.usize) &&
               memcmp(data.data(), "\xD3\x7E\x65\x48", 4) == 0;
    };
    std::vector<dbpf::Record> recs = {{{0x7C000001, 0x1A99B06B, 0x40626200}, {0xD3, 0x7E, 0x65, 0x48, 5, 0, 0, 0}},
                                      {{0x7C000001, 0x030BDEE3, 0x40626200}, std::vector<uint8_t>(300, 9)}};
    recs[0].data.resize(876);
    dbpf::Package pk;
    CHECK(pk.load(dbpf::write(recs)));
    CHECK(pk.entries().size() == 2);
    std::vector<uint8_t> out;
    const dbpf::Entry* e = pk.find(recs[1].key);
    CHECK(e && pk.read(*e, out) && out == recs[1].data);
    const dbpf::Entry* model = pk.find(recs[0].key);
    CHECK(model && pk.read(*model, out) && out == recs[0].data && bem_header(*model, out));
    if (model && out.size() >= 8) {
        out[3] ^= 1;
        CHECK(!bem_header(*model, out));
        out[3] ^= 1;
        out.pop_back();
        CHECK(!bem_header(*model, out));
    }
    // the real thing (RefPack records, pollen metadata names), when the test profile exists
    const char* home = getenv("HOME");
    const char* user = getenv("USER");
    if (!home || !user)
        return;
    std::string path = std::string(home) + "/.var/app/com.usebottles.bottles/data/bottles/bottles/Games/drive_c/users/" +
                       user + "/AppData/Roaming/SporeKit-test/Spore/EditorSaves.package";
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        printf("  (no test profile EditorSaves.package)\n");
        return;
    }
    std::vector<uint8_t> file((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    dbpf::Package es;
    CHECK(es.load(file));
    int bems = 0, names = 0;
    for (auto& en : es.entries()) {
        std::vector<uint8_t> d;
        if (en.key.type == 0x1A99B06B && en.key.group == 0x40626200) {
            CHECK(es.read(en, d) && bem_header(en, d));
            bems++;
        }
        std::string a, n;
        if (en.key.type == 0x030BDEE3 && es.read(en, d) && dbpf::metadata_names(d, a, n) && !n.empty())
            names++;
    }
    printf("  %d creatures, %d names\n", bems, names);
    CHECK(bems > 0 && names >= bems);
    // Pollination.package is a DBBF (64-bit offsets): read piece by piece, as creations.cpp does
    std::ifstream pf(path.substr(0, path.size() - strlen("EditorSaves.package")) + "Pollination.package", std::ios::binary);
    if (!pf) {
        printf("  (no test profile Pollination.package)\n");
        return;
    }
    std::vector<uint8_t> pol((std::istreambuf_iterator<char>(pf)), std::istreambuf_iterator<char>());
    dbpf::IndexInfo info;
    CHECK(dbpf::index_info(pol.data(), pol.size(), info) && info.big && info.offset + info.size <= pol.size());
    std::vector<dbpf::Entry> all;
    CHECK(dbpf::parse_index(pol.data() + info.offset, info.size, info, all) && all.size() == info.count);
    int crts = 0;
    for (auto& en : all) {
        std::vector<uint8_t> d;
        if (en.key.type == 0x2B978C46 && en.offset + en.size <= pol.size() && dbpf::decode(en, pol.data() + en.offset, d) &&
            std::string(d.begin(), d.end()).find("sporemodel") != std::string::npos)
            crts++;
    }
    printf("  Pollination: %zu entries, %d creature models\n", all.size(), crts);
    CHECK(crts > 0);
    dbpf::Package pp;
    CHECK(pp.load(pol) && pp.entries().size() == all.size());
}

static void test_dbbf()
{
    printf("dbpf: a DBBF package (64-bit offsets)\n");
    // the layout of DBBF: magic, the index offset as u64 at 0x38, entries with a u64 offset
    std::vector<uint8_t> f(96, 0);
    memcpy(f.data(), "DBBF", 4);
    std::vector<uint8_t> data = {5, 6, 7};
    size_t doff = f.size();
    f.insert(f.end(), data.begin(), data.end());
    size_t ioff = f.size();
    auto put = [&](uint64_t v, int n) {
        for (int i = 0; i < n; i++)
            f.push_back((uint8_t)(v >> (8 * i)));
    };
    put(0, 4); // flags
    put(0x2B978C46, 4); put(0x40626200, 4); put(0x12345678, 4);
    put(doff, 8); put(3 | 0x80000000u, 4); put(3, 4); put(0, 2); put(1, 2);
    uint32_t isize = (uint32_t)(f.size() - ioff);
    f[0x24] = 1;
    memcpy(&f[0x28], &isize, 4); // u64 index size at 0x28 (a DBPF has it at 0x2C)
    uint64_t io = ioff;
    memcpy(&f[0x38], &io, 8);
    dbpf::Package pk;
    CHECK(pk.load(f) && pk.entries().size() == 1);
    std::vector<uint8_t> out;
    const dbpf::Entry* e = pk.find({0x12345678, 0x2B978C46, 0x40626200});
    CHECK(e && e->offset == doff && pk.read(*e, out) && out == data);
}

static void test_reliability()
{
    printf("reliable channel under 30%% loss + reordering\n");
    Connection a, b;
    std::mt19937 rng(42);
    std::uniform_real_distribution<float> U(0, 1);
    std::vector<std::vector<uint8_t>> a2b, b2a;
    std::vector<uint32_t> got;
    const int N = 400;
    uint32_t now = 1000;
    int sent = 0;
    for (int step = 0; step < 4000 && ((int)got.size() < N || a.pending_reliable()); step++) {
        now += 10;
        if (sent < N && step % 2 == 0) {
            Writer w;
            w.u32(sent++);
            a.send_reliable(42, w);
        }
        if (step % 3 == 0) {
            Writer w;
            w.u32(0xAAAA);
            a.send_unreliable(7, w);
        }
        std::vector<uint8_t> pkt;
        while (a.build_packet(now, pkt))
            if (U(rng) > 0.3f) a2b.push_back(pkt);
        while (b.build_packet(now, pkt))
            if (U(rng) > 0.3f) b2a.push_back(pkt);
        // deliver with random reordering
        std::shuffle(a2b.begin(), a2b.end(), rng);
        for (auto& p : a2b)
            b.on_packet(p.data(), p.size(), now, [&](uint8_t type, Reader& r) {
                if (type == 42) got.push_back(r.u32());
            });
        a2b.clear();
        for (auto& p : b2a)
            a.on_packet(p.data(), p.size(), now, [](uint8_t, Reader&) {});
        b2a.clear();
    }
    CHECK((int)got.size() == N);
    bool ordered = true;
    for (size_t i = 0; i < got.size(); i++)
        if (got[i] != i) ordered = false;
    CHECK(ordered);
    CHECK(a.pending_reliable() == 0);
    printf("  delivered %zu/%d, resends=%u rtt=%.0f\n", got.size(), N, a.stats.resends, a.rtt_ms);
}

static void pump(Session& h, Session& c, int ms)
{
    for (int i = 0; i < ms / 5; i++) {
        h.update();
        c.update();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

static void test_session()
{
    printf("session host/join/state/chat/leave over localhost\n");
    Session host, cli;
    int joins = 0, states = 0, chats = 0, leaves = 0;
    bool connected = false;
    host.build = cli.build = 0x922af7c7;
    host.cb.player_join = [&](const PlayerInfo& p) { joins++; CHECK(p.name == "guest-bob"); };
    host.cb.player_state = [&](const PlayerState& s) { states++; CHECK(s.id == 1 && s.pos.x == 10); };
    host.cb.chat = [&](uint8_t id, const std::string& t) { if (id == 1) { chats++; CHECK(t == "hi"); } };
    host.cb.player_leave = [&](uint8_t, uint8_t) { leaves++; };
    cli.cb.connected = [&] { connected = true; };
    std::string err;
    CHECK(host.host(0, "host-alice", err));
    uint16_t port = host.port();
    CHECK(cli.join("127.0.0.1:" + std::to_string(port), "guest-bob", err));
    pump(host, cli, 300);
    CHECK(connected);
    CHECK(joins == 1);
    CHECK(cli.my_id() == 1);
    CHECK(cli.name_of(0) == "host-alice");
    PlayerState s;
    s.pos = {10, 0, 0};
    for (int i = 0; i < 5; i++) {
        cli.send_state(s);
        pump(host, cli, 50);
    }
    CHECK(states >= 3);
    int cstates = 0;
    cli.cb.player_state = [&](const PlayerState& st) { if (st.id == 0) cstates++; };
    host.send_state(s);
    pump(host, cli, 100);
    CHECK(cstates == 1);
    cli.send_chat("hi");
    pump(host, cli, 100);
    CHECK(chats == 1);
    cli.leave("test");
    pump(host, cli, 200);
    CHECK(leaves == 1);
    printf("  %s", host.status().c_str());

    // build mismatch must be rejected
    Session bad;
    bad.build = 0x1234;
    std::string why;
    bad.cb.disconnected = [&](const std::string& w) { why = w; };
    CHECK(bad.join("127.0.0.1:" + std::to_string(port), "x", err));
    pump(host, bad, 300);
    CHECK(why.find("build") != std::string::npos);
    CHECK(bad.role() == Role::None);
}

// F3 (BUG-0768): the host's player limit (all.max_players) and the late-join rule (all.late_join off once the host
// plays its world): a player over the limit or new after the start is refused with the reason; a player who was in
// the session comes back
static void test_join_rules()
{
    printf("join rules: the player limit and joining after the start (BUG-0768)\n");
    Session host, a, b, c;
    std::string err;
    host.build = a.build = b.build = c.build = 0x922af7c7;
    CHECK(host.host(0, "alice", err));
    std::string port = "127.0.0.1:" + std::to_string(host.port());
    host.max_players = 2;
    CHECK(a.join(port, "bob", err));
    pump(host, a, 300);
    CHECK(a.connected() && host.players().size() == 2);
    std::string why_b;
    b.cb.disconnected = [&](const std::string& w) { why_b = w; };
    CHECK(b.join(port, "carol", err));
    pump(host, b, 300);
    CHECK(!b.connected() && why_b.find("session is full") != std::string::npos && host.players().size() == 2);
    printf("  limit 2: %s\n", why_b.c_str());
    host.max_players = 3;
    CHECK(b.join(port, "carol", err));
    pump(host, b, 300);
    CHECK(b.connected() && host.players().size() == 3);
    printf("  %s", host.status().c_str());
    CHECK(host.status().find("players=3/3") != std::string::npos);
    // the host plays its world, new players not taken
    host.max_players = 4;
    bool closed = true;
    host.join_closed = [&] { return closed; };
    std::string why_c;
    c.cb.disconnected = [&](const std::string& w) { why_c = w; };
    CHECK(c.join(port, "dave", err));
    pump(host, c, 300);
    CHECK(!c.connected() && why_c.find("new players") != std::string::npos && host.players().size() == 3);
    printf("  after the start: %s\n", why_c.c_str());
    a.leave("test"); // bob leaves and comes back: he was in this session
    pump(host, a, 200);
    CHECK(host.players().size() == 2);
    CHECK(a.join(port, "bob", err));
    pump(host, a, 300);
    CHECK(a.connected() && host.players().size() == 3);
    closed = false; // joining after the start allowed again
    CHECK(c.join(port, "dave", err));
    pump(host, c, 300);
    CHECK(c.connected() && host.players().size() == 4);
}

// BUG-0029: a guest that gets REJECT or BYE must not free its connection while that connection is
// still parsing the packet (heap use-after-free, visible under -fsanitize=address: `make test-asan`)
static void test_session_end_in_delivery()
{
    printf("guest leaves after REJECT / BYE without touching the freed connection\n");
    std::string err;
    Session host, cli;
    host.build = cli.build = 0x922af7c7;
    int disc = 0;
    std::string why;
    cli.cb.disconnected = [&](const std::string& w) { disc++; why = w; };
    CHECK(host.host(0, "h", err));
    CHECK(cli.join("127.0.0.1:" + std::to_string(host.port()), "g", err));
    pump(host, cli, 300);
    CHECK(cli.connected());
    // a reliable message still unacknowledged when the host leaves: it rides in the packet after BYE
    Writer w;
    w.u32(1);
    host.broadcast_reliable(MSG_NOTICE, w);
    host.leave("test");
    pump(host, cli, 100);
    CHECK(disc == 1);
    CHECK(why == "host closed the session");
    CHECK(cli.role() == Role::None);

    // REJECT (build mismatch): disconnected exactly once, with the reason
    Session h2, bad;
    h2.build = 0x922af7c7;
    bad.build = 0x1234;
    int bdisc = 0;
    std::string bwhy;
    bad.cb.disconnected = [&](const std::string& w2) { bdisc++; bwhy = w2; };
    CHECK(h2.host(0, "h", err));
    CHECK(bad.join("127.0.0.1:" + std::to_string(h2.port()), "x", err));
    pump(h2, bad, 300);
    CHECK(bdisc == 1);
    CHECK(bwhy.find("rejected: ") == 0 && bwhy.find("build") != std::string::npos);
    CHECK(bad.role() == Role::None);
}

// a UDP relay between guests and the host (like tools/tests/netem.py or a NAT that keeps its mapping):
// everything from the guests reaches the host from ONE address and port
struct Relay {
    UdpSocket a, b; // a faces the guests, b faces the host
    Endpoint host, guest;
    bool drop = false;
    std::vector<std::vector<uint8_t>> up; // what went to the host (for replays)
    Relay(uint16_t host_port)
    {
        a.open(0);
        b.open(0);
        Endpoint::parse("127.0.0.1", host_port, host);
    }
    void pump()
    {
        uint8_t buf[2048];
        Endpoint from;
        for (int n; (n = a.recv_from(from, buf, sizeof buf)) > 0;) {
            guest = from;
            up.emplace_back(buf, buf + n);
            if (!drop)
                b.send_to(host, buf, n);
        }
        for (int n; (n = b.recv_from(from, buf, sizeof buf)) > 0;)
            if (!drop && guest.port)
                a.send_to(guest, buf, n);
    }
};

// a guest whose goodbye got lost joins again through the same relay: the host sees the same address
// and port; the new HELLO used to land in the old (accepted) peer and was dropped as a duplicate,
// the old peer never timed out (the new connection kept it alive): the guest never got back in
static void test_rejoin_same_endpoint()
{
    printf("rejoin through a relay (same address for the host), goodbye lost\n");
    Session host;
    int joins = 0, leaves = 0, chats = 0;
    host.cb.player_join = [&](const PlayerInfo&) { joins++; };
    host.cb.player_leave = [&](uint8_t, uint8_t) { leaves++; };
    host.cb.chat = [&](uint8_t id, const std::string& t) { chats += id == 1 && t == "back"; };
    std::string err;
    CHECK(host.host(0, "host", err));
    Relay relay(host.port());
    std::string addr = "127.0.0.1:" + std::to_string(relay.a.local_port());
    auto run = [&](Session& c, int ms) {
        for (int i = 0; i < ms / 5; i++) {
            host.update();
            c.update();
            relay.pump();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    };
    Session g1;
    CHECK(g1.join(addr, "bob", err));
    run(g1, 300);
    CHECK(g1.connected() && joins == 1);
    for (int i = 0; i < 5; i++) { // some traffic of the first connection (late copies replayed below)
        g1.send_chat("old");
        run(g1, 20);
    }
    size_t old_pkts = relay.up.size();
    relay.drop = true; // the goodbye is lost
    g1.leave("test");
    run(g1, 50);
    relay.drop = false;
    CHECK(leaves == 0);
    Session g2; // joins again (a new socket, but the relay keeps the host-facing address)
    bool back = false;
    g2.cb.connected = [&] { back = true; };
    CHECK(g2.join(addr, "bob", err));
    run(g2, 2600); // BUG-1003: the old entry (no token) goes once it has been silent for 2 s
    CHECK(back);
    CHECK(leaves == 1 && joins == 2);
    CHECK(host.players().size() == 2);
    // late packets of the first connection (delayed / duplicated by the network) are ignored
    for (size_t i = 0; i < old_pkts; i++)
        relay.b.send_to(relay.host, relay.up[i].data(), relay.up[i].size());
    run(g2, 100);
    g2.send_chat("back");
    run(g2, 200);
    CHECK(chats == 1);
    CHECK(leaves == 1 && host.players().size() == 2);
    CHECK(g2.name_of(g2.my_id()) == "bob"); // a rejoin keeps its name (BUG-0141: not "bob 2")
    printf("  %s", host.status().c_str());
}

// BUG-0141: two guests with the default name were one player to the Space tables keyed by name.
// The host makes names unique; each guest takes its name from the roster. Run with the fix off as
// well: the same checks must see the shared names (the test catches the bug).
static int unique_names_case(bool fix)
{
    Session host, a, b;
    host.unique_names = a.unique_names = b.unique_names = fix;
    std::string err;
    int bad = 0;
    if (!host.host(0, "Player", err) || !a.join("127.0.0.1:" + std::to_string(host.port()), "Player", err))
        return -1;
    auto run = [&](int ms) {
        for (int i = 0; i < ms / 5; i++) {
            host.update();
            a.update();
            b.update();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    };
    run(300);
    if (!b.join("127.0.0.1:" + std::to_string(host.port()), "Player", err))
        return -1;
    run(400);
    if (!a.connected() || !b.connected())
        return -1;
    auto names = [](const Session& s) {
        std::vector<std::string> v;
        for (auto& p : s.players())
            v.push_back(s.name_of(p.id));
        std::sort(v.begin(), v.end());
        return v;
    };
    std::vector<std::string> want = {"Player", "Player 2", "Player 3"};
    bad += names(host) != want;
    bad += names(a) != want;
    bad += names(b) != want;
    bad += a.name_of(a.my_id()) != host.name_of(a.my_id()); // the guest knows the name the others see
    bad += b.name_of(b.my_id()) != host.name_of(b.my_id());
    return bad;
}

static void test_unique_names()
{
    printf("equal player names are made unique by the host (BUG-0141)\n");
    int with = unique_names_case(true), without = unique_names_case(false);
    printf("  with the fix: %d problem(s); without: %d\n", with, without);
    CHECK(with == 0);
    CHECK(without > 0);
}

// the host's player state and every chunk of a big snapshot (a cell pool of 600 cells = 43
// chunks of ~900 bytes, more than the 32 packets of one flush) reach the guest in the same frame
static void test_big_snapshot()
{
    printf("player state and a 43-chunk snapshot in one frame\n");
    Session host, cli;
    host.build = cli.build = 0x922af7c7;
    std::string err;
    CHECK(host.host(0, "host-alice", err));
    CHECK(cli.join("127.0.0.1:" + std::to_string(host.port()), "guest-bob", err));
    pump(host, cli, 300);
    CHECK(cli.my_id() == 1);
    int chunks = 0, states = 0;
    cli.cb.player_state = [&](const PlayerState& st) { if (st.id == 0) states++; };
    cli.cb.custom = [&](uint8_t type, uint8_t, Reader&) { if (type == 33) chunks++; };
    for (int round = 0; round < 3; round++) {
        for (int k = 0; k < 43; k++) {
            Writer w;
            for (int i = 0; i < 887; i++)
                w.u8((uint8_t)k);
            host.send_unreliable_to(1, 33, w);
        }
        PlayerState s;
        host.send_state(s);
        host.update(); // one frame: one flush
        pump(host, cli, 40);
    }
    CHECK(states == 3);
    CHECK(chunks == 3 * 43);
}

static bool k4_on(const char* name);
static void test_interp()
{
    printf("snapshot interpolation\n");
    SnapshotBuffer b;
    b.delay = 0.1;
    for (int i = 0; i <= 10; i++) {
        PlayerState s;
        s.time_ms = 1000 + i * 50;
        s.pos = {(float)i, 0, 0};
        s.vel = {20, 0, 0};
        b.push(s, 5.0 + i * 0.05); // local clock offset 4s
    }
    PlayerState o;
    CHECK(b.sample(5.0 + 0.5, o)); // newest local recv time -> render 0.1 s behind -> x=8
    CHECK(std::fabs(o.pos.x - 8.0f) < 0.01f);
    {   // BUG-0519: a Cell level change: the same point at x=10 (scale 1) and x=5 (scale 2) blends
        // in the newer state's scale (5), not half-way between two scales (7.5)
        SnapshotBuffer c;
        c.delay = 0.1;
        for (int i = 0; i <= 10; i++) {
            PlayerState s;
            s.time_ms = 1000 + i * 50;
            s.scale = i < 5 ? 1.f : 2.f;
            s.pos = {i < 5 ? 10.f : 5.f, 0, 0};
            c.push(s, 5.0 + i * 0.05);
        }
        PlayerState q;
        CHECK(c.sample(5.0 + 0.325, q)); // between the states 4 (scale 1) and 5 (scale 2)
        CHECK(std::fabs(q.pos.x - 5.0f) < 0.01f && q.scale == 2.f);
        SnapshotBuffer::scale_lerp = false;
        CHECK(c.sample(5.0 + 0.325, q) && q.pos.x > 6.f); // the old blend (cell.puppet_scale off)
        SnapshotBuffer::scale_lerp = true;
    }
    {   // BUG-1092 (drive.agl_lerp): a hop's start, state 4 on the ground (no agl), state 5 1.5 m up (agl 1.5): half-way
        // between them the target is 0.75 m up and so is its agl (drive::at_sender_agl places the puppet by the agl;
        // the newer state's full 1.5 m put the puppet 1.5 m up in the first frame of the rise)
        SnapshotBuffer c;
        c.delay = 0.1;
        for (int i = 0; i <= 10; i++) {
            PlayerState s;
            s.time_ms = 1000 + i * 50;
            s.pos = {100.f + (i < 5 ? 0.f : 1.5f), 0, 0};
            if (i >= 5) {
                s.flags = PF_JUMPING;
                s.agl = 1.5f;
            }
            c.push(s, 5.0 + i * 0.05);
        }
        g_agl_lerp_fix = k4_on("drive.agl_lerp"); // (SPORE_FIX_OFF=drive.agl_lerp: the newer state's 1.5 m, FAIL)
        PlayerState q;
        CHECK(c.sample(5.0 + 0.325, q)); // half-way between the states 4 and 5
        CHECK(std::fabs(q.pos.x - 100.75f) < 0.01f && (q.flags & PF_JUMPING));
        CHECK(std::fabs(q.agl - 0.75f) < 0.01f);
        CHECK(c.sample(5.0 + 0.45, q) && std::fabs(q.agl - 1.5f) < 0.01f); // both states up: as sent
        // the hop's first state already up but not marked airborne (no agl): its height over the next state's ground
        SnapshotBuffer e;
        e.delay = 0.1;
        for (int i = 0; i <= 10; i++) {
            PlayerState s;
            s.time_ms = 1000 + i * 50;
            s.pos = {100.f + (i < 4 ? 0.f : 1.5f), 0, 0};
            if (i >= 5) {
                s.flags = PF_JUMPING;
                s.agl = 1.5f;
            }
            e.push(s, 5.0 + i * 0.05);
        }
        CHECK(e.sample(5.0 + 0.325, q) && std::fabs(q.pos.x - 101.5f) < 0.01f && std::fabs(q.agl - 1.5f) < 0.01f);
        g_agl_lerp_fix = true;
    }
    CHECK(b.sample(5.0 + 0.6, o)); // extrapolate 0 s past newest: x=10
    CHECK(std::fabs(o.pos.x - 10.0f) < 0.01f);
    CHECK(b.sample(5.0 + 2.0, o)); // capped at 0.25 s -> x = 10 + 5
    CHECK(std::fabs(o.pos.x - 15.0f) < 0.01f);
}

// a player coming back into the world (from the editor, a load): the snapshots before it have no
// position (0,0,0, PF_IN_WORLD clear) or another mode. Blending from them put the puppet (and the
// home of the herd made for it) inside the planet (crash 0xB88BEA, docs/re/creature.md 10)
static void test_interp_gap()
{
    printf("snapshot interpolation across a gap\n");
    for (int kind = 0; kind < 3; kind++) {
        SnapshotBuffer b;
        b.delay = 0.1;
        for (int i = 0; i <= 10; i++) {
            PlayerState s;
            s.time_ms = 1000 + i * 50;
            s.mode = 0x1654C01;
            s.world = 7;
            bool in = i >= 5;
            if (in) {
                s.flags = PF_IN_WORLD;
                s.pos = {300.f, 300.f, 300.f};
            } else if (kind == 1) { // another mode (the editor) with some position of its own
                s.mode = 0xDBDBA1;
                s.flags = PF_IN_WORLD;
                s.pos = {1.f, 2.f, 3.f};
            } else if (kind == 2) { // another world
                s.world = 8;
                s.flags = PF_IN_WORLD;
                s.pos = {-300.f, 0.f, 0.f};
            }
            b.push(s, 5.0 + i * 0.05);
        }
        PlayerState o;
        // render time between snapshot 4 (out of the world) and 5 (in it)
        CHECK(b.sample(5.0 + 0.5 - 0.27 + 0.1, o));
        CHECK(o.flags & PF_IN_WORLD);
        CHECK(std::fabs(o.pos.x - 300.f) < 0.01f && std::fabs(o.pos.z - 300.f) < 0.01f);
    }
}

// K4 (BUG-0674, BUG-0675, BUG-0651, BUG-0680): SPORE_FIX_OFF=<switch>[,...] keeps that fix off on the fix's side of
// test_lead_fall too, so the run FAILs (the twin-switch check of AGENTS.md 3 for the unit test)
static bool k4_on(const char* name)
{
    const char* e = std::getenv("SPORE_FIX_OFF");
    if (!e)
        return true;
    std::string s = std::string(",") + e + ",";
    return s.find(std::string(",") + name + ",") == std::string::npos;
}

// BUG-0650 (drive.lead_late): a Tribe member's walk that starts in a latency spike (its first walking state 0.35 s
// late instead of 0.05 s) moved M1's lead target 3 m in one frame; with the fix the target steps no more than a walk
// and is at the lead again within 1.5 s
static float lead_late_max_step(bool fix, double spike_end, float* end_err, bool proxy = false)
{
    const bool was = g_lead_late_fix, was_fall = g_lead_fall_fix;
    const double was_ow = g_one_way;
    g_lead_late_fix = fix;
    SnapshotBuffer b;
    b.delay = 0.2;
    b.lead = true;
    b.smooth_max = 6.f;
    if (proxy) { // BUG-0674: an NPC proxy (no smoothing, late_lead under drive.lead_fall)
        b.delay = 0.15;
        b.smooth_max = 8.f;
        b.late_lead = true;
        g_lead_late_fix = true;
        g_lead_fall_fix = fix && k4_on("drive.lead_fall");
    }
    g_one_way = 0.05;
    // the sender sends every 1/30 s; the body stands until sender time 3.0, then walks at 9 m/s along x
    auto state = [](double st) {
        PlayerState s;
        s.time_ms = (uint32_t)(1000 + st * 1000.0 + 0.5);
        s.mode = 0x1654C01;
        s.world = 7;
        s.flags = PF_IN_WORLD;
        float x = st > 3.0 ? (float)(st - 3.0) * 9.f : 0.f;
        s.pos = {x, 0.f, 0.f};
        s.vel = {st > 3.0 ? 9.f : 0.f, 0.f, 0.f};
        if (st > 3.0)
            s.flags |= PF_MOVING;
        return s;
    };
    // arrival: 0.05 s late, 0.35 s for the states sent in [2.95, spike_end) (the spike; the states sent after it come
    // before the last of the spike's, which are dropped as old)
    std::vector<std::pair<double, PlayerState>> arr;
    for (int i = 0; i < 180; i++) {
        double st = i / 30.0;
        double lat = st >= 2.95 && st < spike_end ? 0.35 : 0.05;
        arr.push_back({10.0 + st + lat, state(st)});
    }
    std::stable_sort(arr.begin(), arr.end(), [](auto& a, auto& c) { return a.first < c.first; });
    size_t k = 0;
    float max_step = 0;
    Vec3 last{};
    bool have = false;
    PlayerState o;
    for (double now = 10.0; now < 15.9; now += 1.0 / 30) {
        while (k < arr.size() && arr[k].first <= now)
            b.push(arr[k].second, arr[k].first), k++;
        if (!b.sample(now, o))
            continue;
        if (have && now > 12.5 && now < 14.0)
            max_step = std::max(max_step, dist(last, o.pos));
        last = o.pos;
        have = true;
    }
    // where the sender's body is now (+ one-way): sender time now - 10 + 0.05
    *end_err = std::fabs(o.pos.x - (float)((15.9 - 1.0 / 30 - 10.0 + 0.05 - 3.0) * 9.0));
    g_lead_late_fix = was;
    g_lead_fall_fix = was_fall;
    g_one_way = was_ow;
    return max_step;
}

static void test_lead_late()
{
    printf("lead target of a walk known late (BUG-0650)\n");
    for (double spike_end : {3.3, 3.65}) { // the walk's first states: after the spike / late, in order
        float err_on = 0, err_off = 0;
        float on = lead_late_max_step(true, spike_end, &err_on), off = lead_late_max_step(false, spike_end, &err_off);
        printf("  spike to %.2f s: max target step per 1/30 s frame: fix %.2f m (end error %.2f), M1 %.2f m (%.2f)\n",
               spike_end, on, err_on, off, err_off);
        CHECK(off > 2.f);     // M1: the start known 0.35 s late jumps 2.7-3.3 m
        // under 2 x the walk (9 m/s x 1/30 s; drive.lead_keep catches up at 2 x: + one frame's step back); the test
        // draws a jump at 3 x
        CHECK(on < (g_lead_keep_fix ? 0.7f : 0.6f));
        CHECK(err_on < 0.5f); // and it is at the lead again
    }
}

// BUG-0651, BUG-0410 (drive.lead_keep): a Tribe member walking at 9 m/s, its states every 1/30 s, `lat` s late (one
// way); a walk that starts at sender time 3.0 is known `start_late` s late (a spike). Returns the mean distance of the
// shown target from the sender's body now (sender time = local - 10 - lat + one-way, where the lead shows it) over
// local 12.5-15.5 s, and in *catch_s how long after the late start's arrival the target is within 0.3 m of it
static float lead_keep_err(bool keep, double lat, double start_late, double* catch_s)
{
    const bool was = g_lead_keep_fix;
    const double was_ow = g_one_way;
    g_lead_keep_fix = keep;
    SnapshotBuffer b;
    b.delay = 0.2;
    b.lead = true;
    b.smooth_max = 6.f;
    g_one_way = lat;
    auto x_at = [](double st) { return st > 3.0 ? (float)(st - 3.0) * 9.f : 0.f; };
    std::vector<std::pair<double, PlayerState>> arr;
    for (int i = 0; i < 210; i++) {
        double st = i / 30.0;
        PlayerState s;
        s.time_ms = (uint32_t)(1000 + st * 1000.0 + 0.5);
        s.mode = 0x1654C01;
        s.world = 7;
        s.flags = PF_IN_WORLD | (st > 3.0 ? PF_MOVING : 0);
        s.pos = {x_at(st), 0.f, 0.f};
        s.vel = {st > 3.0 ? 9.f : 0.f, 0.f, 0.f};
        arr.push_back({10.0 + st + lat + (st >= 2.95 && st < 3.3 ? start_late : 0.0), s});
    }
    std::stable_sort(arr.begin(), arr.end(), [](auto& a, auto& c) { return a.first < c.first; });
    size_t k = 0;
    PlayerState o;
    double sum = 0, known = -1;
    int n = 0;
    *catch_s = 99;
    for (double now = 10.0; now < 16.9; now += 1.0 / 30) {
        while (k < arr.size() && arr[k].first <= now) {
            if (known < 0 && arr[k].second.flags & PF_MOVING)
                known = now;
            b.push(arr[k].second, arr[k].first), k++;
        }
        if (!b.sample(now, o))
            continue;
        float err = std::fabs(o.pos.x - x_at(now - 10.0));
        if (now > 13.5 && now < 16.5) {
            sum += err;
            n++;
        }
        if (known >= 0 && *catch_s > 90 && err < 0.3f)
            *catch_s = now - known;
    }
    g_lead_keep_fix = was;
    g_one_way = was_ow;
    return n ? (float)(sum / n) : 99.f;
}

// BUG-0410 (drive.lead_keep): a member walking at a speed that changes (5-11 m/s, a 2 s period) along x, its states every
// 0.1 s with 0-30 ms of send and arrival jitter on a 45 ms link, a guest at 30 fps: the mean distance of the shown
// target from the sender's body now and how far the shown time is behind the lead's (p90)
static float lead_ratchet_err(bool keep, double* behind_p90)
{
    const bool was = g_lead_keep_fix;
    const double was_ow = g_one_way;
    g_lead_keep_fix = keep;
    SnapshotBuffer b;
    b.delay = 0.2;
    b.lead = true;
    b.smooth_max = 6.f;
    g_one_way = 0.06;
    auto spd = [](double st) { return 8.0 + 3.0 * std::sin(st * 3.14159); };
    std::vector<double> xs(1); // x at sender time i / 1000
    for (int i = 1; i < 20000; i++)
        xs.push_back(xs.back() + spd(i / 1000.0) / 1000.0);
    auto x_at = [&](double st) { return (float)xs[std::min<size_t>(xs.size() - 1, (size_t)std::max(0.0, st * 1000.0))]; };
    std::mt19937 rng(11);
    std::uniform_real_distribution<double> U(0, 1);
    std::vector<std::pair<double, PlayerState>> arr;
    for (double st = 0; st < 19.0; st += 0.1 + 0.01 * U(rng)) {
        PlayerState s;
        s.time_ms = (uint32_t)(1000 + st * 1000.0 + 0.5);
        s.mode = 0x1654C01;
        s.world = 7;
        s.flags = PF_IN_WORLD | PF_MOVING;
        s.pos = {x_at(st), 0.f, 0.f};
        s.vel = {(float)spd(st), 0.f, 0.f};
        arr.push_back({10.0 + st + 0.045 + 0.03 * U(rng), s});
    }
    std::stable_sort(arr.begin(), arr.end(), [](auto& a, auto& c) { return a.first < c.first; });
    size_t k = 0;
    PlayerState o;
    double sum = 0;
    int n = 0;
    std::vector<double> lb;
    for (double now = 10.0; now < 28.0; now += 1.0 / 30) {
        while (k < arr.size() && arr[k].first <= now)
            b.push(arr[k].second, now), k++;
        if (!b.sample(now, o) || now < 13.0)
            continue;
        sum += std::fabs(o.pos.x - x_at(now - 10.0 - 0.045 + 0.06));
        n++;
        lb.push_back(b.late_behind(now));
    }
    std::sort(lb.begin(), lb.end());
    *behind_p90 = lb.empty() ? 99 : lb[lb.size() * 9 / 10];
    g_lead_keep_fix = was;
    g_one_way = was_ow;
    return n ? (float)(sum / n) : 99.f;
}

// BUG-0674 (drive.lead_keep): a member walking +x at 9 m/s turns round at sender time 3.0; the states of [2.95, 3.3) come
// 0.35 s late (a spike), so the lead goes on the old way meanwhile. Returns how long (s) the shown target is over 2 m from
// the sender's body after the first late state arrived
static double lead_turn_over2(bool keep)
{
    const bool was = g_lead_keep_fix;
    const double was_ow = g_one_way;
    g_lead_keep_fix = keep;
    SnapshotBuffer b;
    b.delay = 0.2;
    b.lead = true;
    b.smooth_max = 6.f;
    g_one_way = 0.05;
    auto x_at = [](double st) { return st < 3.0 ? (float)st * 9.f : (float)(6.0 - st) * 9.f; };
    std::vector<std::pair<double, PlayerState>> arr;
    for (int i = 0; i < 180; i++) {
        double st = i / 30.0;
        PlayerState s;
        s.time_ms = (uint32_t)(1000 + st * 1000.0 + 0.5);
        s.mode = 0x1654C01;
        s.world = 7;
        s.flags = PF_IN_WORLD | PF_MOVING;
        s.pos = {x_at(st), 0.f, 0.f};
        s.vel = {st < 3.0 ? 9.f : -9.f, 0.f, 0.f};
        arr.push_back({10.0 + st + 0.05 + (st >= 2.95 && st < 3.3 ? 0.35 : 0.0), s});
    }
    std::stable_sort(arr.begin(), arr.end(), [](auto& a, auto& c) { return a.first < c.first; });
    size_t k = 0;
    PlayerState o;
    double over = 0, known = -1;
    for (double now = 10.0; now < 15.9; now += 1.0 / 30) {
        while (k < arr.size() && arr[k].first <= now) {
            if (known < 0 && arr[k].second.vel.x < 0)
                known = now;
            b.push(arr[k].second, arr[k].first), k++;
        }
        if (!b.sample(now, o))
            continue;
        if (known >= 0 && std::fabs(o.pos.x - x_at(now - 10.0)) > 2.f)
            over += 1.0 / 30;
    }
    g_lead_keep_fix = was;
    g_one_way = was_ow;
    return over;
}


// BUG-0674 (drive.lead_fall): a member walking +x at 9 m/s turns round (turn = true) or stops (false) at sender time 3.0;
// the states of [2.95, 3.3) come 0.35 s late (a spike), the rest 0.05 s. Returns the worst distance of the shown target
// from the sender's body (its now, where the lead shows it) over the whole run; *straight: the same for a walk that
// goes straight on through the spike (the cost)
static float lead_fall_err(bool fall, int kind)
{
    const bool was = g_lead_fall_fix;
    const double was_ow = g_one_way;
    g_lead_fall_fix = fall && k4_on("drive.lead_fall");
    SnapshotBuffer b;
    b.delay = 0.2;
    b.lead = true;
    b.smooth_max = 6.f;
    g_one_way = 0.05;
    auto x_at = [kind](double st) {
        if (st < 3.0 || kind == 2)
            return (float)st * 9.f;
        return kind == 0 ? (float)(6.0 - st) * 9.f : 27.f;
    };
    auto v_at = [kind](double st) { return st < 3.0 || kind == 2 ? 9.f : kind == 0 ? -9.f : 0.f; };
    std::vector<std::pair<double, PlayerState>> arr;
    for (int i = 0; i < 180; i++) {
        double st = i / 30.0;
        PlayerState s;
        s.time_ms = (uint32_t)(1000 + st * 1000.0 + 0.5);
        s.mode = 0x1654C01;
        s.world = 7;
        s.flags = PF_IN_WORLD | (v_at(st) != 0 ? PF_MOVING : 0);
        s.pos = {x_at(st), 0.f, 0.f};
        s.vel = {v_at(st), 0.f, 0.f};
        arr.push_back({10.0 + st + 0.05 + (st >= 2.95 && st < 3.3 ? 0.35 : 0.0), s});
    }
    std::stable_sort(arr.begin(), arr.end(), [](auto& a, auto& c) { return a.first < c.first; });
    size_t k = 0;
    PlayerState o;
    float worst = 0;
    for (double now = 10.0; now < 15.9; now += 1.0 / 30) {
        while (k < arr.size() && arr[k].first <= now)
            b.push(arr[k].second, arr[k].first), k++;
        if (!b.sample(now, o) || now < 12.0)
            continue;
        worst = std::max(worst, std::fabs(o.pos.x - x_at(now - 10.0)));
    }
    g_lead_fall_fix = was;
    g_one_way = was_ow;
    return worst;
}

// BUG-0674 (drive.lead_fall) on VelocityEstimate (a Space ship's copy, a Civ vehicle): a ship at 28 m/s, its states every
// 0.1 s, 0.03 s late; it stops at sender time 5.0 while the states of [4.9, 5.4) come 0.4 s late. The worst distance of
// at() from the ship (its sender time now) after the stop
static double ship_fall_err(bool fall)
{
    const bool was = g_lead_fall_fix;
    g_lead_fall_fix = fall && k4_on("drive.lead_fall");
    VelocityEstimate e;
    e.max_ahead = 0.4;
    auto x_at = [](double st) { return st < 5.0 ? st * 28.0 : 140.0; };
    std::vector<std::pair<double, double>> arr; // arrival, sender time
    for (int i = 0; i < 90; i++) {
        double st = i * 0.1;
        arr.push_back({100.0 + st + 0.03 + (st >= 4.9 && st < 5.4 ? 0.4 : 0.0), st});
    }
    std::stable_sort(arr.begin(), arr.end());
    size_t k = 0;
    double worst = 0;
    for (double now = 100.0; now < 108.5; now += 1 / 60.0) {
        while (k < arr.size() && arr[k].first <= now) {
            e.update({(float)x_at(arr[k].second), 0, 0}, arr[k].first, 2000 + arr[k].second);
            k++;
        }
        if (now > 104.0)
            worst = std::max(worst, std::fabs((double)e.at(now, 0.03).x - x_at(now - 100.0)));
    }
    g_lead_fall_fix = was;
    return worst;
}

// BUG-0675 (drive.lead_throw): an NPC thrown at 20 m/s (its states every 1/30 s report that speed), the states over the
// player network (45 ms, a loss burst: one state in three comes): the longest time (s) the shown target stands still while the NPC flies
static double throw_stand(bool fix)
{
    const bool was = g_lead_throw_fix;
    const double was_ow = g_one_way;
    g_lead_throw_fix = fix && k4_on("drive.lead_throw");
    g_one_way = 0.045;
    SnapshotBuffer b;
    b.delay = 0.15;
    b.lead = true;
    auto x_at = [](double st) { return st < 3.0 ? st * 4.0 : 12.0 + (st - 3.0) * 20.0; };
    std::vector<std::pair<double, PlayerState>> arr;
    for (int i = 0; i < 120; i++) {
        double st = i / 30.0;
        if (st > 3.0 && i % 3 != 0)
            continue; // lost (a loss burst: one state in three comes)
        PlayerState s;
        s.time_ms = (uint32_t)(1000 + st * 1000.0 + 0.5);
        s.pos = {(float)x_at(st), 0.f, 0.f};
        s.vel = {st < 3.0 ? 4.f : 20.f, 0.f, 0.f};
        arr.push_back({10.0 + st + 0.045, s});
    }
    size_t k = 0;
    PlayerState o;
    double stand = 0, longest = 0;
    float last = -1e9f;
    for (double now = 10.0; now < 14.0; now += 1.0 / 30) {
        while (k < arr.size() && arr[k].first <= now)
            b.push(arr[k].second, arr[k].first), k++;
        if (!b.sample(now, o))
            continue;
        if (now > 13.1 && now < 13.9) {
            stand = std::fabs(o.pos.x - last) < 0.05f ? stand + 1.0 / 30 : 0;
            longest = std::max(longest, stand);
        }
        last = o.pos.x;
    }
    g_lead_throw_fix = was;
    g_one_way = was_ow;
    return longest;
}

// BUG-0651 (drive.lead_low): a member buffer whose mean one-way latency reads 140 ms (spikes, a loaded PC) while the
// link's own latency (the round trip's lower quartile) is 45 ms keeps the lead; the mobile network (100 ms) does not
static bool lead_off_with(bool low_fix, double mean_ow, double low_ow)
{
    const bool was = g_lead_low_fix;
    const double was_ow = g_one_way, was_low = g_one_way_low;
    g_lead_low_fix = low_fix && k4_on("drive.lead_low");
    g_one_way = mean_ow;
    g_one_way_low = low_ow;
    SnapshotBuffer b;
    b.lead = true;
    b.smooth_max = 6.f;
    for (int i = 0; i < 100; i++) {
        PlayerState s;
        s.time_ms = (uint32_t)(1000 + i * 33);
        s.flags = PF_IN_WORLD;
        b.push(s, 10.0 + i * 0.033 + mean_ow);
    }
    bool off = b.lead_off();
    g_lead_low_fix = was;
    g_one_way = was_ow;
    g_one_way_low = was_low;
    return off;
}


// BUG-0680 (drive.puppet_fall): a partner walking +x at 4.75 m/s stops at sender time 3.0; its states of [2.9, 3.3) come
// 0.25 s late (a spike). The puppet's buffer (interpolated, delay 0.1): how far the shown target goes past the stop and
// whether its velocity falls under 0.3 m/s meanwhile (creature.puppet_stop's hold)
static float puppet_stop_past(bool fix, bool* slowed)
{
    const bool was = g_puppet_fall_fix;
    const double was_ow = g_one_way;
    g_puppet_fall_fix = fix && k4_on("drive.puppet_fall");
    g_one_way = 0.05;
    SnapshotBuffer b;
    b.delay = 0.1;
    b.interp_fall = true;
    auto x_at = [](double st) { return st < 3.0 ? (float)st * 4.75f : 14.25f; };
    std::vector<std::pair<double, PlayerState>> arr;
    for (int i = 0; i < 150; i++) {
        double st = i / 30.0;
        PlayerState s;
        s.time_ms = (uint32_t)(1000 + st * 1000.0 + 0.5);
        s.flags = PF_IN_WORLD;
        s.pos = {x_at(st), 0.f, 0.f};
        s.vel = {st < 3.0 ? 4.75f : 0.f, 0.f, 0.f};
        arr.push_back({10.0 + st + 0.05 + (st >= 2.9 && st < 3.3 ? 0.25 : 0.0), s});
    }
    std::stable_sort(arr.begin(), arr.end(), [](auto& a, auto& c) { return a.first < c.first; });
    size_t k = 0;
    PlayerState o;
    float past = 0;
    *slowed = false;
    for (double now = 10.0; now < 14.5; now += 1.0 / 30) {
        while (k < arr.size() && arr[k].first <= now)
            b.push(arr[k].second, arr[k].first), k++;
        if (!b.sample(now, o) || now < 12.0)
            continue;
        past = std::max(past, o.pos.x - 14.25f);
        if (o.pos.x > 13.f && o.pos.x < 14.25f + 1.f && std::fabs(o.vel.x) < 0.3f && std::fabs(o.vel.x) > 0.f)
            *slowed = true;
    }
    g_puppet_fall_fix = was;
    g_one_way = was_ow;
    return past;
}


// BUG-1093 (net.send_phase): the walker at 21 fps (48 ms frames) sends its state by state_due, walks +x at 4.75 m/s and
// stops at once (a halt) at one of 48 phases of its frames; each state reaches the observer (also ~21 fps) 30-280 ms
// later (a loaded lab pair of games: the states' age p90 0.2 s, deterministic). The puppet's buffer (interpolated, delay
// 0.1, interp_fall): the largest distance of the shown target past the stop, its p90 over the 48 stops, the worst one,
// and the walker's states per second
static void puppet_lowfps_past(bool fix, double* rate, float* p90, float* worst)
{
    const bool was = g_send_phase_fix, was_fall = g_puppet_fall_fix;
    const double was_ow = g_one_way;
    g_send_phase_fix = fix && k4_on("net.send_phase");
    g_puppet_fall_fix = true;
    g_one_way = 0.04;
    const double frame = 0.048;
    std::vector<float> past;
    int sent = 0;
    for (int ph = 0; ph < 48; ph++) {
        SnapshotBuffer b;
        b.delay = 0.1;
        b.interp_fall = true;
        const double t_stop = 3.0 + ph * frame / 48;
        const float x_stop = (float)t_stop * 4.75f;
        std::vector<std::pair<double, PlayerState>> arr;
        double last = -1;
        float sent_sp = 0;
        uint32_t seed = 7u + ph;
        for (double ts = 0; ts < 4.5; ts += frame) {
            const bool moving = ts < t_stop;
            if (!state_due(ts, last, sent_sp, moving ? 4.75f : 0.f))
                continue;
            PlayerState st;
            st.time_ms = (uint32_t)(1000 + ts * 1000.0 + 0.5);
            st.flags = PF_IN_WORLD;
            st.pos = {moving ? (float)ts * 4.75f : x_stop, 0.f, 0.f};
            st.vel = {moving ? 4.75f : 0.f, 0.f, 0.f};
            sent_sp = st.vel.x;
            seed = seed * 1103515245u + 12345u;
            arr.push_back({ts + 0.03 + 0.25 * ((seed >> 16) & 1023) / 1023.0, st});
            if (ph == 0 && ts < 2.5)
                sent++;
        }
        std::stable_sort(arr.begin(), arr.end(), [](auto& a, auto& c) { return a.first < c.first; });
        size_t k = 0;
        PlayerState o;
        float w = 0;
        for (double now = 0.02; now < 4.5; now += 0.0477) {
            while (k < arr.size() && arr[k].first <= now)
                b.push(arr[k].second, now), k++;
            if (!b.sample(now, o) || now < 2.5)
                continue;
            w = std::max(w, o.pos.x - x_stop);
        }
        past.push_back(w);
    }
    std::sort(past.begin(), past.end());
    *rate = sent / 2.5;
    *p90 = past[past.size() * 9 / 10];
    *worst = past.back();
    g_send_phase_fix = was;
    g_puppet_fall_fix = was_fall;
    g_one_way = was_ow;
}

// BUG-1095 (drive.air_keep): a partner in the air (PF_JUMPING) flying +x at 9.5 m/s, its states of [2.9, 3.3) 0.25 s
// late. The puppet's buffer (interpolated, delay 0.1, interp_fall), sampled at 60 fps: the largest step of the shown
// target in one frame (a flight at 9.5 m/s moves 0.16 m per frame)
static float puppet_air_step(bool fix)
{
    const bool was = g_puppet_air_keep_fix, was_fall = g_puppet_fall_fix;
    const double was_ow = g_one_way;
    g_puppet_air_keep_fix = fix && k4_on("drive.air_keep");
    g_puppet_fall_fix = true;
    g_one_way = 0.05;
    SnapshotBuffer b;
    b.delay = 0.1;
    b.interp_fall = true;
    std::vector<std::pair<double, PlayerState>> arr;
    for (int i = 0; i < 150; i++) {
        double st = i / 30.0;
        PlayerState s;
        s.time_ms = (uint32_t)(1000 + st * 1000.0 + 0.5);
        s.flags = PF_IN_WORLD | PF_MOVING | PF_JUMPING;
        s.pos = {(float)st * 9.5f, 0.f, 0.f};
        s.vel = {9.5f, 0.f, 0.f};
        arr.push_back({10.0 + st + 0.05 + (st >= 2.9 && st < 3.3 ? 0.25 : 0.0), s});
    }
    std::stable_sort(arr.begin(), arr.end(), [](auto& a, auto& c) { return a.first < c.first; });
    size_t k = 0;
    PlayerState o;
    float step = 0, prev = 0;
    bool have = false;
    for (double now = 10.0; now < 14.5; now += 1.0 / 60) {
        while (k < arr.size() && arr[k].first <= now)
            b.push(arr[k].second, now), k++;
        if (!b.sample(now, o))
            continue;
        if (have && now > 12.0)
            step = std::max(step, std::fabs(o.pos.x - prev));
        prev = o.pos.x;
        have = true;
    }
    g_puppet_air_keep_fix = was;
    g_puppet_fall_fix = was_fall;
    g_one_way = was_ow;
    return step;
}

// BUG-0675 / BUG-0651 (drive.lead_throw): a member walking at 9.5 m/s whose loaded sender stamps its states off its frames
// (positions every 1/30 s, the times alternately 6 ms early and late: every other pair of states 21 ms apart in its time,
// a 15 m/s path): the mean distance of the shown target from the member (its sender time now)
static double jitter_err(bool fix)
{
    const bool was = g_lead_throw_fix;
    const double was_ow = g_one_way;
    g_lead_throw_fix = fix && k4_on("drive.lead_throw");
    g_one_way = 0.045;
    SnapshotBuffer b;
    b.delay = 0.2;
    b.lead = true;
    std::vector<std::pair<double, PlayerState>> arr;
    for (int i = 0; i < 150; i++) {
        double st = i / 30.0, ts = st + (i % 2 ? 0.006 : -0.006);
        PlayerState s;
        s.time_ms = (uint32_t)(1000 + ts * 1000.0 + 0.5);
        s.flags = PF_IN_WORLD | PF_MOVING;
        s.pos = {(float)(st * 9.5), 0.f, 0.f};
        s.vel = {9.5f, 0.f, 0.f};
        arr.push_back({10.0 + st + 0.045, s});
    }
    size_t k = 0;
    PlayerState o;
    int n = 0;
    double sum = 0;
    for (double now = 10.0; now < 14.8; now += 1.0 / 30) {
        while (k < arr.size() && arr[k].first <= now)
            b.push(arr[k].second, arr[k].first), k++;
        if (!b.sample(now, o) || now < 11.0)
            continue;
        n++;
        sum += std::fabs(o.pos.x - (now - 10.0) * 9.5);
    }
    g_lead_throw_fix = was;
    g_one_way = was_ow;
    return n ? sum / n : 99.0;
}


// BUG-0674 (drive.lead_fall): an NPC proxy walking +x at 6 m/s turns 90 degrees at sender time 3.0 while the states of
// [2.95, 3.3) come 0.35 s late: the largest step of the shown target in one 1/30 s frame (its driving teleports onto a
// target that jumps over snap / 2)
static float proxy_turn_step(bool fix)
{
    const bool was = g_lead_fall_fix;
    const double was_ow = g_one_way;
    g_lead_fall_fix = fix && k4_on("drive.lead_fall");
    g_one_way = 0.05;
    SnapshotBuffer b;
    b.delay = 0.15;
    b.lead = true;
    b.late_lead = true;
    b.smooth_max = 8.f;
    auto p_at = [](double st) { return st < 3.0 ? Vec3{(float)st * 6.f, 0, 0} : Vec3{18.f, (float)(st - 3.0) * 6.f, 0}; };
    std::vector<std::pair<double, PlayerState>> arr;
    for (int i = 0; i < 180; i++) {
        double st = i / 30.0;
        PlayerState s;
        s.time_ms = (uint32_t)(1000 + st * 1000.0 + 0.5);
        s.flags = PF_IN_WORLD | PF_MOVING;
        s.pos = p_at(st);
        s.vel = st < 3.0 ? Vec3{6.f, 0, 0} : Vec3{0, 6.f, 0};
        arr.push_back({10.0 + st + 0.05 + (st >= 2.95 && st < 3.3 ? 0.35 : 0.0), s});
    }
    std::stable_sort(arr.begin(), arr.end(), [](auto& a, auto& c) { return a.first < c.first; });
    size_t k = 0;
    PlayerState o;
    float mx = 0;
    Vec3 last{};
    bool have = false;
    for (double now = 10.0; now < 15.9; now += 1.0 / 30) {
        while (k < arr.size() && arr[k].first <= now)
            b.push(arr[k].second, arr[k].first), k++;
        if (!b.sample(now, o))
            continue;
        if (have && now > 12.0)
            mx = std::max(mx, dist(last, o.pos));
        last = o.pos;
        have = true;
    }
    g_lead_fall_fix = was;
    g_one_way = was_ow;
    return mx;
}

// BUG-1376 (drive.lead_gap): an NPC proxy (the buffer as npc.cpp sets it) of a host animal standing at x = 0; the host's
// game stands for 70 s (its evolution caption: no state sent), its game puts the animal 12 m away and it stands there,
// the states come again. Returns the shown target's distance from the new place 5 s after the first new state.
static float lead_gap_err(bool on, double gap_s = 70.0, float put = 12.f, double read_at = 5.0)
{
    const bool was = g_lead_gap_fix;
    g_lead_gap_fix = on;
    SnapshotBuffer b;
    b.delay = 0.15;
    b.lead = true;
    b.late_lead = true;
    b.smooth_max = 8.f;
    const double lat = 0.03, gap_from = 5.0, gap_to = gap_from + gap_s;
    auto st_at = [&](double st) {
        PlayerState s;
        s.time_ms = (uint32_t)(1000 + st * 1000.0 + 0.5);
        s.mode = 0x1654C01;
        s.world = 7;
        s.flags = PF_IN_WORLD;
        s.pos = {st >= gap_to ? put : 0.f, 0.f, 0.f};
        return s;
    };
    double next = 0;
    PlayerState o;
    float err = 99.f;
    for (double now = 10.0 + lat; now < 10.0 + lat + gap_to + read_at; now += 1.0 / 30) {
        double st = now - 10.0 - lat;
        while (next <= st) {
            if (next < gap_from || next >= gap_to)
                b.push(st_at(next), next + 10.0 + lat);
            next += 0.1;
        }
        if (b.sample(now, o)) // the proxy is driven every frame, also while the host's game stands
            err = std::fabs(o.pos.x - put);
    }
    g_lead_gap_fix = was;
    return err;
}

static void test_lead_gap()
{
    printf("an NPC proxy after the host's game stood for 70 s and put the animal 12 m away (BUG-1376)\n");
    float on = lead_gap_err(true), off = lead_gap_err(false);
    printf("  5 s after the states came again: target %.2f m from the new place (0.7.16 rc %.2f m)\n", on, off);
    CHECK(off > 5.f); // the gap's line crossed at a fraction of the real pace: still near the old place
    CHECK(on < 0.5f);
}

// BUG-1234 (npc_frozen_thaw: a host NPC's proxy 16-18 m off for ~3 s after a 10 s caption): the same cause as BUG-1376,
// a shorter stand. Off (drive.lead_gap) the target crosses the gap's line at 2x real time; on it is at the new place
static float quiet_walk_step(bool on, double gap);
static void test_lead_gap_thaw()
{
    printf("an NPC proxy after a 10 s caption put the animal 18 m away (BUG-1234, drive.lead_gap)\n");
    // (off: 16.7 m at 0.5 s, 14.9 m at 1 s, 7.8 m at 3 s, 0.65 m at 5 s: the lab's "16-18 m off for 3 reads")
    float on = lead_gap_err(true, 10.0, 18.f, 1.0), off = lead_gap_err(false, 10.0, 18.f, 1.0);
    printf("  1 s after the states came again: target %.2f m from the new place (without drive.lead_gap %.2f m)\n", on, off);
    CHECK(on < 0.5f);
    CHECK(off > 10.f);
    // the review of fix/agy-open-bugs (finding 3): a Civ standing creature's states go once a second (BUG-0973); one lost,
    // the gap is 2.1 s, over kLateGap. The walk start after it is no late news either way: the same target steps
    for (double gap : {1.05, 2.1}) {
        float a = quiet_walk_step(true, gap), b = quiet_walk_step(false, gap);
        printf("  a Civ walk start %.2f s after the last standing state: max target step %.3f m (rule off %.3f m)\n", gap, a, b);
        CHECK(std::fabs(a - b) < 0.01f && a < 0.3f);
    }
}
// the target's largest step in a frame (1/30 s) in the first 1.5 s of a 4 m/s walk that starts `gap` s after the last
// standing state (states every 1/30 s before, then none: the Civ quiet period), one-way 0.15 s
static float quiet_walk_step(bool on, double gap)
{
    const bool was = g_lead_gap_fix;
    const double was_ow = g_one_way;
    g_lead_gap_fix = on;
    g_one_way = 0.15;
    SnapshotBuffer b;
    b.delay = 0.15;
    b.lead = true;
    b.late_lead = true;
    b.smooth_max = 8.f;
    const double walk_at = 8.0, lat = 0.15;
    auto st_at = [&](double st) {
        PlayerState s;
        s.time_ms = (uint32_t)(1000 + st * 1000.0 + 0.5);
        s.mode = 0x1654C01;
        s.world = 7;
        s.flags = PF_IN_WORLD;
        const bool w = st > walk_at;
        s.pos = {w ? (float)(st - walk_at) * 4.f : 0.f, 0.f, 0.f};
        s.vel = {w ? 4.f : 0.f, 0.f, 0.f};
        if (w)
            s.flags |= PF_MOVING;
        return s;
    };
    std::vector<double> sends;
    for (double t = 0; t < walk_at - 1.5; t += 1.0 / 30)
        sends.push_back(t);
    sends.push_back(walk_at - gap);
    for (double t = walk_at + 0.001; t < walk_at + 4; t += 1.0 / 30)
        sends.push_back(t);
    size_t k = 0;
    PlayerState o;
    Vec3 last{};
    bool have = false;
    float mx = 0;
    for (double now = 10.0; now < 10.0 + walk_at + 4; now += 1.0 / 30) {
        while (k < sends.size() && 10.0 + sends[k] + lat <= now) {
            b.push(st_at(sends[k]), 10.0 + sends[k] + lat);
            k++;
        }
        if (!b.sample(now, o))
            continue;
        if (have && now > 10.0 + walk_at && now < 10.0 + walk_at + 1.5)
            mx = std::max(mx, (float)std::fabs(o.pos.x - last.x));
        last = o.pos;
        have = true;
    }
    g_lead_gap_fix = was;
    g_one_way = was_ow;
    return mx;
}

static void test_lead_fall()
{
    printf("remote bodies moved on through a latency spike (BUG-0674, BUG-0675, BUG-0651)\n");
    const char* what[] = {"turn round", "stop", "straight on"};
    for (int kind = 0; kind < 3; kind++) {
        float on = lead_fall_err(true, kind), off = lead_fall_err(false, kind);
        printf("  member %s in a 0.35 s spike: worst target error fall %.2f m, 0.7.10 %.2f m\n", what[kind], on, off);
        if (kind == 0) {
            CHECK(off > 5.5f); // ~2 x 9 m/s x the gap
            CHECK(on < 4.5f);
        } else if (kind == 1) {
            CHECK(off > 2.5f); // 9 m/s x the gap
            CHECK(on < 2.0f);
        } else
            CHECK(on < 2.0f); // the cost: behind for the rest of the gap, caught up
    }
    for (double spike_end : {3.3, 3.65}) {
        float e_on = 0, e_off = 0;
        float on = lead_late_max_step(true, spike_end, &e_on, true), off = lead_late_max_step(false, spike_end, &e_off, true);
        printf("  an NPC proxy's walk known late (spike to %.2f s): max target step %.2f m (end error %.2f), 0.7.10 %.2f m\n",
               spike_end, on, e_on, off);
        CHECK(off > 2.f);
        CHECK(on < 0.7f);
        CHECK(e_on < 0.5f);
    }
    float pt_on = proxy_turn_step(true), pt_off = proxy_turn_step(false);
    printf("  an NPC proxy turning inside a 0.35 s spike: max target step %.2f m per frame (0.7.10 %.2f m)\n", pt_on, pt_off);
    CHECK(pt_off > 1.25f); // over snap / 2 of the proxies' driving (2.5 m)
    CHECK(pt_on < 0.8f);
    double s_on = ship_fall_err(true), s_off = ship_fall_err(false);
    printf("  a 28 m/s ship that stops in a 0.4 s spike: worst copy error fall %.1f m, 0.7.10 %.1f m\n", s_on, s_off);
    CHECK(s_off > 7.5);
    CHECK(s_on < 6.0);
    double t_on = throw_stand(true), t_off = throw_stand(false);
    printf("  a thrown NPC (20 m/s, two of three states lost): the target stands up to %.2f s (0.7.10 %.2f s)\n", t_on, t_off);
    CHECK(t_off >= 0.06);
    CHECK(t_on < 0.04);
    double j_on = jitter_err(true), j_off = jitter_err(false);
    printf("  a 9.5 m/s member stamped 6 ms off its frames: mean target error %.2f m (0.7.10 %.2f m)\n", j_on, j_off);
    CHECK(j_off > 0.18);
    CHECK(j_on < 0.1);
    CHECK(lead_off_with(false, 0.14, 0.045));  // 0.7.10: the mean reads the spikes and frame waits: no lead
    CHECK(!lead_off_with(true, 0.14, 0.045));  // the player network under load keeps it
    CHECK(lead_off_with(true, 0.14, 0.10));    // the mobile network does not
    CHECK(!lead_off_with(true, 0.06, -1));     // no samples yet: the mean as before
    bool sl_on = false, sl_off = false;
    float p_on = puppet_stop_past(true, &sl_on), p_off = puppet_stop_past(false, &sl_off);
    printf("  a puppet whose partner stops in a 0.25 s spike: target past the stop %.2f m (0.7.10 %.2f m), slowed %d\n", p_on,
           p_off, (int)sl_on);
    CHECK(p_off > 0.5f);
    CHECK(p_on < 0.3f);
    CHECK(sl_on && !sl_off);
    double r_on = 0, r_off = 0;
    float q_on = 0, q_off = 0, w_on = 0, w_off = 0;
    puppet_lowfps_past(true, &r_on, &q_on, &w_on);
    puppet_lowfps_past(false, &r_off, &q_off, &w_off);
    printf("  a walker at 21 fps halts: target past the stop p90 %.2f max %.2f m at %.1f states/s (0.7.13 p90 %.2f max %.2f m "
           "at %.1f/s)\n", q_on, w_on, r_on, q_off, w_off, r_off);
    CHECK(r_off < 12 && r_on > 19);
    CHECK(w_off > 0.45f && w_on < w_off - 0.1f);
    CHECK(q_on < q_off);
    float a_on = puppet_air_step(true), a_off = puppet_air_step(false);
    printf("  a partner in the air at 9.5 m/s, its states 0.25 s late: the target's largest step in a 60 fps frame %.2f m "
           "(0.7.13 %.2f m)\n", a_on, a_off);
    CHECK(a_off > 0.8f);
    CHECK(a_on < 0.4f);
}

static void test_lead_keep()
{
    {
        double on = lead_turn_over2(true), off = lead_turn_over2(false);
        printf("  a turn round inside a spike: the target over 2 m off for %.2f s after the news (0.7.9 %.2f s)\n", on, off);
        CHECK(off > 0.4);
        CHECK(on < 0.1);
    }
    {
        double b_on, b_off;
        float on = lead_ratchet_err(true, &b_on), off = lead_ratchet_err(false, &b_off);
        printf("  speed changes on a jittery 45 ms link: mean target error keep %.2f m (behind the lead p90 %.3f s), "
               "0.7.9 %.2f m (%.3f s)\n", on, b_on, off, b_off);
    }
    printf("member lead over a 110 ms link and after a start known late (BUG-0651, BUG-0410)\n");
    double c_on, c_off;
    // a 110 ms one-way link (the player network under load reads 100-115 ms): 0.7.9 showed the members interpolated
    float on = lead_keep_err(true, 0.11, 0.0, &c_on), off = lead_keep_err(false, 0.11, 0.0, &c_off);
    printf("  one-way 110 ms: mean target error keep %.2f m, 0.7.9 %.2f m\n", on, off);
    CHECK(off > 1.5f); // 0.2 s + 0.11 s late at 9 m/s
    CHECK(on < 0.3f);
    // over 130 ms (the mobile network) no lead with the fix either
    on = lead_keep_err(true, 0.14, 0.0, &c_on);
    CHECK(on > 1.5f);
    // a 45 ms link, the walk's start known 0.3 s late (a spike of the player network): caught up at up to 2x, not 1.33x
    on = lead_keep_err(true, 0.045, 0.3, &c_on);
    off = lead_keep_err(false, 0.045, 0.3, &c_off);
    printf("  start 0.3 s late: within 0.3 m of the body %.2f s after it is known (0.7.9 %.2f s); mean error %.2f / %.2f m\n",
           c_on, c_off, on, off);
    CHECK(c_off > 0.8);
    CHECK(c_on < 0.7);
    CHECK(on < 0.15f);
}

// BUG-1094 (drive.agl_extrap): the host's NPC thrown straight up at 9.8 m/s, a state every 0.1 s, its proxy's buffer as
// npc.cpp makes it (the lead, late_lead, smoothing). drive::at_sender_agl places it at this game's ground + the sample's
// agl: with the newest state's agl the height stood for a state period and then stepped ~1 m (the proxy stood in
// 128 of 166 frames, lab 20261113-221929 #2); with the fix it rises with the target in every frame
static void test_agl_extrap()
{
    printf("a thrown body's agl moved on with its position\n");
    const bool was_late = g_lead_late_fix, was_fall = g_lead_fall_fix;
    const double was_ow = g_one_way;
    g_agl_extrap_fix = k4_on("drive.agl_extrap"); // (SPORE_FIX_OFF=drive.agl_extrap: stands, FAIL)
    g_lead_late_fix = g_lead_fall_fix = true;
    g_one_way = 0.05;
    SnapshotBuffer b;
    b.delay = 0.15;
    b.lead = true;
    b.late_lead = true;
    b.smooth_max = 8.f;
    const float ground = 500.f, up = 9.8f; // (the terrain flat at radius 500 on both games)
    auto state = [&](double st) {
        PlayerState s;
        s.time_ms = (uint32_t)(1000 + st * 1000.0 + 0.5);
        s.mode = 0x1654C01;
        s.world = 7;
        s.flags = PF_IN_WORLD | PF_MOVING;
        const float h = st > 2.0 ? (float)(st - 2.0) * up : 0.f;
        s.pos = {ground + h, 0.f, 0.f};
        s.vel = {st > 2.0 ? up : 0.f, 0.f, 0.f};
        s.agl = st > 2.0 ? h : kNoAgl;
        return s;
    };
    int frames = 0, stood = 0;
    float max_step = 0, max_off = 0;
    float last = -1;
    size_t k = 0;
    for (double now = 10.0; now < 12.9; now += 1.0 / 60) {
        while (10.0 + k * 0.1 + 0.05 <= now)
            b.push(state(k * 0.1), 10.0 + k * 0.1 + 0.05), k++;
        PlayerState o;
        if (!b.sample(now, o) || !agl_known(o.agl))
            continue;
        const float shown = ground + o.agl; // (drive::at_sender_agl's radius)
        if (now > 12.3 && last > 0) {
            frames++;
            if (shown - last < 0.02f)
                stood++;
            max_step = std::max(max_step, std::fabs(shown - last));
            max_off = std::max(max_off, std::fabs(shown - o.pos.x));
        }
        last = shown;
    }
    printf("  %d frames in the air: stood %d, the largest step %.2f m, off the target %.2f m\n", frames, stood, max_step, max_off);
    CHECK(frames > 20);
    CHECK(stood == 0);
    CHECK(max_step < 0.3f);
    CHECK(max_off < 0.05f);
    // a fall moved on past its newest state (the next states late): its agl stops at the sender's ground, not under it
    {
        SnapshotBuffer f;
        f.delay = 0.15;
        f.lead = true;
        for (int i = 0; i <= 20; i++) {
            PlayerState s;
            s.time_ms = 1000 + i * 100;
            s.mode = 0x1654C01;
            s.world = 7;
            s.flags = PF_IN_WORLD | PF_MOVING;
            const float h = 18.2f - 0.9f * (float)i; // (down at 9 m/s, 0.2 m up at the last state)
            s.pos = {ground + h, 0.f, 0.f};
            s.vel = {-9.f, 0.f, 0.f};
            s.agl = h;
            f.push(s, 20.0 + i * 0.1 + 0.05);
        }
        PlayerState o;
        CHECK(f.sample(20.0 + 2.0 + 0.05 + 0.2, o) && agl_known(o.agl)); // 0.2 s past the newest state: 1.6 m under
        printf("  a fall 0.2 s past its newest state (0.2 m up at 9 m/s): agl %.2f m, %.2f m under the newest\n", o.agl,
               dist(Vec3{}, f.latest().pos) - dist(Vec3{}, o.pos));
        if (g_agl_extrap_fix)
            CHECK(o.agl >= 0.f && o.agl < 0.01f);
    }
    g_agl_extrap_fix = true;
    g_lead_late_fix = was_late;
    g_lead_fall_fix = was_fall;
    g_one_way = was_ow;
}

static void test_discovery()
{
    // BUG-0969: an ephemeral port, asked alone: a fixed port of the discovery range collided with another lane's unit
    // run (bind fails) and the range on 127.0.0.1 holds the hosts of games on other test lanes (they answered)
    // another lane's game hosting in the discovery range of 127.0.0.1 at the same time (its bind may fail when a real
    // one holds the port: then that one answers instead)
    Session other;
    std::string err;
    other.host(kDefaultPort + kDiscoverPorts - 1, "OtherLane", err);
    Session host;
    const std::string name = "LanHost";
    CHECK(host.host(0, name, err));
    const unsigned port = host.port();
    host.lobby_info = "Creature - Testworld";
    Discovery d;
    CHECK(d.start());
    d.targets = {0x0100007F}; // 127.0.0.1
    d.ports = {host.port()};
    d.interval_ms = 100;
    std::vector<Discovery::Game> found;
    auto ours = [&] {
        std::vector<Discovery::Game> v;
        for (auto& g : d.games(now_ms()))
            if (g.info.name == name)
                v.push_back(g);
        return v;
    };
    for (int i = 0; i < 200 && found.empty(); i++) {
        d.update(now_ms());
        host.update();
        other.update();
        d.update(now_ms());
        found = ours();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    CHECK(found.size() == 1);
    if (!found.empty()) {
        CHECK(found[0].info.name == name);
        CHECK(found[0].info.info == "Creature - Testworld");
        CHECK(found[0].info.players == 1);
        CHECK(found[0].host.port == host.port());
    }
    printf("discovery ok (port %u)\n", port);
}

static void test_ackbits()
{
    printf("128-packet ack window\n");
    AckBits b;
    b.set(0);
    b.set(63);
    b.set(64);
    b.set(127);
    CHECK(b.test(0) && b.test(63) && b.test(64) && b.test(127) && !b.test(1) && !b.test(128));
    b.shift(1);
    CHECK(b.test(1) && b.test(64) && b.test(65) && !b.test(0) && !b.test(127));
    b.shift(64);
    CHECK(b.test(65) && !b.test(1));
    b.shift(200);
    CHECK(!b.lo && !b.hi);
}

// a big reliable transfer (the world sent to a guest) in bursts of a whole ack window, with loss
static void test_bulk()
{
    printf("bulk transfer: 4 MB in bursts of %u packets, 5%% loss\n", kAckWindow);
    Connection a, b;
    std::mt19937 rng(7);
    std::uniform_real_distribution<float> U(0, 1);
    const int N = 4000; // 1 KB messages
    uint32_t now = 1000;
    int queued = 0, got = 0, frames = 0;
    bool ordered = true;
    std::vector<uint8_t> pkt;
    a.rtt_ms = b.rtt_ms = 5;
    while (got < N && frames < 3000) {
        frames++;
        now += 33; // one game frame
        while (queued < N && a.pending_reliable() < 600) {
            Writer w;
            w.u32(queued++);
            std::vector<uint8_t> pad(1020, 0x55);
            w.raw(pad.data(), pad.size());
            a.send_reliable(42, w);
        }
        std::vector<std::vector<uint8_t>> a2b, b2a;
        for (unsigned i = 0; i < kAckWindow && a.build_packet(now, pkt); i++)
            if (U(rng) > 0.05f) a2b.push_back(pkt);
        for (auto& p : a2b)
            b.on_packet(p.data(), p.size(), now, [&](uint8_t type, Reader& r) {
                if (type == 42 && r.u32() != (uint32_t)got++) ordered = false;
            });
        while (b.build_packet(now + 1, pkt))
            if (U(rng) > 0.05f) b2a.push_back(pkt);
        for (auto& p : b2a)
            a.on_packet(p.data(), p.size(), now + 2, [](uint8_t, Reader&) {});
    }
    double mbps = got * 1024.0 / (frames * 0.033) / 1e6;
    printf("  %d/%d in %d frames (%.1f s at 30 fps: %.1f MB/s), resends=%u\n", got, N, frames, frames * 0.033, mbps,
           a.stats.resends);
    CHECK(got == N && ordered);
    CHECK(mbps > 2.5); // the old 32-packet window gave ~1.1 MB/s
}

// the world over a very bad link (netem "awful": 250 +- 120 ms each way, 10 % loss, 2 % duplicates)
// a message lost several times in a row let the receiver buffer 1024 later ones; it then dropped new
// messages while still acknowledging their packets, so they were never sent again and the transfer
// stalled for good (a guest rejoin over SPORE_NET=awful never completed)
static void test_bulk_bad_link()
{
    printf("bulk transfer over 250 +- 120 ms, 10%% loss, 2%% duplicates\n");
    struct Pk {
        uint32_t t;
        std::vector<uint8_t> d;
        bool operator<(const Pk& o) const { return t > o.t; }
    };
    for (int run = 0; run < 4; run++) {
        size_t window = run < 2 ? 160 : 600; // world.cpp: 160 on the internet, 600 on a LAN
        Connection a, b;
        std::mt19937 rng(run + 1);
        std::uniform_real_distribution<float> U(0, 1);
        std::vector<Pk> ab, ba; // heaps by arrival time
        // and one message (#100) lost every time for 4 s: the receiver buffers everything after it
        const uint8_t hole[8] = {100, 0, 0, 0, 0x55, 0x55, 0x55, 0x55};
        uint32_t hole_until = 0;
        auto send = [&](std::vector<Pk>& q, const std::vector<uint8_t>& p, uint32_t now) {
            if (&q == &ab && std::search(p.begin(), p.end(), hole, hole + 8) != p.end()) {
                if (!hole_until)
                    hole_until = now + 4000;
                if (now < hole_until)
                    return;
            }
            if (U(rng) < 0.10f)
                return;
            for (int k = U(rng) < 0.02f ? 2 : 1; k > 0; k--) {
                q.push_back({now + (uint32_t)(250 + (U(rng) * 2 - 1) * 120), p});
                std::push_heap(q.begin(), q.end());
            }
        };
        const int N = 3300; // a tribe save: ~3.3 MB in 1 KB chunks
        int queued = 0, got = 0;
        bool ordered = true;
        uint32_t now = 1000;
        std::vector<uint8_t> pkt;
        for (; got < N && now < 1000 + 120000; now += 33) {
            while (queued < N && a.pending_reliable() < window) {
                Writer w;
                w.u32(queued++);
                std::vector<uint8_t> pad(1010, 0x55);
                w.raw(pad.data(), pad.size());
                a.send_reliable(42, w);
            }
            for (unsigned i = 0; i < kAckWindow / 3 && a.build_packet(now, pkt); i++)
                send(ab, pkt, now);
            for (; !ab.empty() && ab.front().t <= now; ab.pop_back()) {
                std::pop_heap(ab.begin(), ab.end());
                auto& p = ab.back();
                b.on_packet(p.d.data(), p.d.size(), now, [&](uint8_t type, Reader& r) {
                    if (type == 42 && r.u32() != (uint32_t)got++)
                        ordered = false;
                });
            }
            while (b.build_packet(now, pkt))
                send(ba, pkt, now);
            for (; !ba.empty() && ba.front().t <= now; ba.pop_back()) {
                std::pop_heap(ba.begin(), ba.end());
                auto& p = ba.back();
                a.on_packet(p.d.data(), p.d.size(), now, [](uint8_t, Reader&) {});
            }
        }
        printf("  window %zu, seed %d: %d/%d in %.1f s, resends=%u rtt=%.0f\n", window, run + 1, got, N, (now - 1000) / 1000.0,
               a.stats.resends, a.rtt_ms);
        CHECK(got == N && ordered);
        CHECK(now - 1000 < 45000);
    }
}

// BUG-0405: the world sent to a guest that loads. The guest reads its socket once per frame (frames of
// 200-950 ms while it loads), up to 256 packets per update, and acknowledges at the end of the frame:
// the ack bits covered the last 128 packets only and the sender's rto (from a 5-80 ms rtt) fired long
// before the guest read the rest, so 50-90 % of the packets went out twice on a clean loopback.
struct BusyResult {
    int got = 0;
    double secs = 0;
    uint32_t sent = 0, resends = 0;
};
static BusyResult bulk_busy_case(bool fix, bool busy, uint32_t delay, float loss, int seed)
{
    bool was = g_fix.bulk_acks;
    g_fix.bulk_acks = fix;
    struct Pk {
        uint32_t t;
        std::vector<uint8_t> d;
    };
    Connection a, b;
    std::mt19937 rng(seed);
    std::uniform_real_distribution<float> U(0, 1);
    std::deque<Pk> ab, ba; // in flight (constant delay: in order)
    auto send = [&](std::deque<Pk>& q, const std::vector<uint8_t>& p, uint32_t now) {
        if (U(rng) >= loss && q.size() < 3600) // udp.cpp: a 4 MB receive buffer, the rest is dropped
            q.push_back({now + delay, p});
    };
    const int N = 3400; // a tribe world: ~3.4 MB in 1 KB chunks
    int queued = 0, got = 0;
    bool ordered = true;
    uint32_t now = 1000, guest_next = 1000;
    std::vector<uint8_t> pkt;
    for (; got < N && now < 1000 + 120000; now += 1) {
        if (now % 33 == 0) { // the host's frame: world.cpp's window, Session::flush's burst
            size_t window = a.rtt_ms < 40 ? 600 : 160;
            while (queued < N && a.pending_reliable() < window) {
                Writer w;
                w.u32(queued++);
                std::vector<uint8_t> pad(1010, 0x55);
                w.raw(pad.data(), pad.size());
                a.send_reliable(42, w);
            }
            int burst = a.rtt_ms < 40.f ? (int)kAckWindow : (int)kAckWindow / 3;
            for (int i = 0; i < burst && a.build_packet(now, pkt); i++)
                send(ab, pkt, now);
        }
        while (!ba.empty() && ba.front().t <= now) { // the host reads in its frame too, but often
            a.on_packet(ba.front().d.data(), ba.front().d.size(), now, [](uint8_t, Reader&) {});
            ba.pop_front();
        }
        if (now >= guest_next) { // the guest's frame: Session::update, then Session::flush
            for (int i = 0; i < 256 && !ab.empty() && ab.front().t <= now; i++) {
                b.on_packet(ab.front().d.data(), ab.front().d.size(), now, [&](uint8_t type, Reader& r) {
                    if (type == 42 && r.u32() != (uint32_t)got++)
                        ordered = false;
                });
                ab.pop_front();
                if (b.ack_urgent() && b.build_packet(now, pkt))
                    send(ba, pkt, now);
            }
            while (b.build_packet(now, pkt))
                send(ba, pkt, now);
            guest_next = now + (busy ? 200 + (uint32_t)(U(rng) * 750) : 33);
        }
    }
    g_fix.bulk_acks = was;
    CHECK(ordered);
    return {got, (now - 1000) / 1000.0, a.stats.packets_sent, a.stats.resends};
}

static void test_bulk_busy_receiver()
{
    printf("bulk transfer to a guest that loads (BUG-0405)\n");
    struct Case {
        const char* name;
        bool busy;
        uint32_t delay;
        float loss;
    } cases[] = {{"clean, guest loads", true, 1, 0}, {"clean, guest plays", false, 1, 0},
                 {"40 ms, 3% loss, guest loads", true, 40, 0.03f}, {"40 ms, 3% loss, guest plays", false, 40, 0.03f},
                 {"150 ms, 10% loss, guest loads", true, 150, 0.10f}};
    for (auto& c : cases) {
        BusyResult r[2];
        for (int fix = 0; fix < 2; fix++) {
            r[fix] = bulk_busy_case(fix, c.busy, c.delay, c.loss, 3);
            printf("  %-30s fix %s: %d/3400 in %.1f s, sent %u, resends %u (%.0f %%)\n", c.name, fix ? "on " : "off",
                   r[fix].got, r[fix].secs, r[fix].sent, r[fix].resends, 100.0 * r[fix].resends / std::max(1u, r[fix].sent));
        }
        CHECK(r[1].got == 3400);
        CHECK(r[1].secs <= r[0].secs * 1.1 + 0.5); // not slower
        if (c.loss == 0)
            CHECK(r[1].resends * 10 <= r[1].sent); // a clean link resends little (was 50-90 %)
        else
            CHECK(r[1].resends <= r[0].resends);
    }
}

// creations arrive from other players: the RefPack decoder must survive any input
static void test_refpack_untrusted()
{
    printf("RefPack decoder on hostile input\n");
    std::mt19937 rng(11);
    std::vector<uint8_t> out;
    int ok = 0;
    for (int k = 0; k < 2000; k++) {
        std::vector<uint8_t> in(5 + rng() % 600);
        for (auto& b : in)
            b = (uint8_t)rng();
        in[0] = 0x10;
        in[1] = 0xFB;
        in[2] = 0;
        in[3] = (uint8_t)(rng() % 8);
        in[4] = (uint8_t)rng(); // declared size < 2 KB
        uint32_t size = (uint32_t)in[3] << 8 | in[4];
        if (dbpf::refpack_decode(in.data(), in.size(), out))
            ok++;
        CHECK(out.size() <= size);
    }
    // a "bomb": a tiny literal then long back-references, far more than the declared 16 bytes
    std::vector<uint8_t> bomb = {0x10, 0xFB, 0, 0, 16, 0xE0 /* 4 literal bytes */, 'a', 'b', 'c', 'd'};
    for (int i = 0; i < 4000; i++) { bomb.push_back(0xDC); bomb.push_back(0); bomb.push_back(0); bomb.push_back(0xFF); }
    CHECK(!dbpf::refpack_decode(bomb.data(), bomb.size(), out));
    CHECK(out.size() <= 16);
    printf("  2000 random inputs (%d decoded), bomb rejected\n", ok);
}

// the updater: packs, paths, versions, the GitHub answer (updater/pack.h)
// BUG-0089: a pack that lists a file twice (also differing only in case: the same file on
// Windows) is rejected; apply_pack's second entry used to delete the first one's backup of the
// original and the rollback lost it. `net_tests --old` runs with the fix off (must fail here).
static void test_updater_dup()
{
    printf("updater: a file listed twice\n");
    upd::Pack dup, q;
    std::string err;
    dup.version = "1";
    dup.files.push_back({"SporebinEP1/mods/coop.dll", 0, {1}});
    dup.files.push_back({"SporebinEP1/mods/coop.dll", 0, {2}});
    CHECK(!upd::parse_pack(upd::write_pack(dup), q, err));
    dup.files[1].path = "SporebinEP1/mods/COOP.dll";
    CHECK(!upd::parse_pack(upd::write_pack(dup), q, err));
    dup.files[1].path = "SporebinEP1/mods/sporekit.dll";
    CHECK(upd::parse_pack(upd::write_pack(dup), q, err) && q.files.size() == 2);
}

// BUG-0242: names Windows treats as one file ("coop.dll" and "coop.dll.") passed the duplicate
// check; device names and the updater's own working names were allowed as pack paths
static void test_updater_paths()
{
    printf("updater: paths that are the same file on Windows, device and working names (BUG-0242)\n");
    upd::Pack p, q;
    std::string err;
    p.version = "9";
    p.files.push_back({"SporebinEP1/mods/coop.dll", 0, {'A'}});
    p.files.push_back({"SporebinEP1/mods/coop.dll.", 0, {'B'}});
    p.files.push_back({"SporebinEP1/mods/sporekit/symbols/x.sym", 0, {'C'}});
    p.files.push_back({"SporebinEP1/mods/sporekit./symbols/x.sym", 0, {'D'}});
    bool parsed = upd::parse_pack(upd::write_pack(p), q, err);
    printf("  trailing-dot pack: parse_pack=%d (%s)\n", parsed, err.c_str());
    CHECK(!parsed);
    for (const char* bad : {"SporebinEP1/mods/coop.dll.", "SporebinEP1/mods/sporekit./symbols/x.sym",
                            "SporebinEP1/mods/nul", "SporebinEP1/mods/con.dll", "SporebinEP1/mods/COM1.ini",
                            "SporebinEP1/mods/coop.dll.new", "SporebinEP1/mods/coop.dll.sporecoop-old",
                            "SporebinEP1/mods/coop.dll.old", "SporebinEP1/mods/coop.ini.sporecoop-tmp",
                            "SporebinEP1/mods/sporecoop.pending"}) {
        bool a = upd::allowed_path(bad);
        if (a)
            printf("  allowed: %s\n", bad);
        CHECK(!a);
    }
    // every path of the real release packs (tools/mkpack.py) still passes
    std::vector<std::string> real = {"SporebinEP1/steam_api.dll", "SporebinEP1/sporekit.dll", "SporebinEP1/mods/coop.dll",
                                     "Data/SporeCoop.package", "SporebinEP1/mods/sporecoop.version",
                                     "SporebinEP1/mods/sporekit.ini", "SporebinEP1/mods/coop.ini"};
    for (const char* sym : {"march2017_dc04aee5.sym", "overrides_dc04aee5.sym"})
        real.push_back(std::string("SporebinEP1/mods/sporekit/symbols/") + sym);
    upd::Pack rp;
    rp.version = "9";
    for (auto& r : real) {
        CHECK(upd::allowed_path(r));
        rp.files.push_back({r, 0, {'x'}});
    }
    CHECK(upd::parse_pack(upd::write_pack(rp), q, err) && q.files.size() == real.size());
    CHECK(upd::canonical_path("SporebinEP1/mods/COOP.dll") == "sporebinep1/mods/coop.dll");
}

static void test_updater()
{
    printf("updater: packs, paths, versions, release answer\n");
    upd::Pack p;
    p.version = "0.5.1";
    p.files.push_back({"SporebinEP1/mods/coop.dll", 0, {1, 2, 3}});
    p.files.push_back({"SporebinEP1/mods/coop.ini", upd::kOnlyIfMissing, {'a'}});
    auto bytes = upd::write_pack(p);
    upd::Pack q;
    std::string err;
    CHECK(upd::parse_pack(bytes, q, err) && q.version == "0.5.1" && q.files.size() == 2 && q.files[0].data.size() == 3);
    auto bad = bytes;
    bad.back() ^= 1; // a damaged file
    CHECK(!upd::parse_pack(bad, q, err));
    bad = bytes;
    bad.resize(bad.size() - 1); // truncated
    CHECK(!upd::parse_pack(bad, q, err));
    for (const char* evil : {"../steam_api.dll", "SporebinEP1/../../x.dll", "C:/Windows/x.dll", "/etc/x",
                             "SporebinEP1\\mods\\x.dll", "SporebinEP1/SporeApp.exe", "SporebinEP1/mods/../x.dll",
                             "SporebinEP1/mods/a:b.dll", "SporebinEP1/mods//x.dll"})
        CHECK(!upd::allowed_path(evil));
    for (const char* ok : {"SporebinEP1/steam_api.dll", "SporebinEP1/sporekit.dll", "SporebinEP1/mods/coop.dll",
                           "SporebinEP1/mods/sporekit/symbols/gog2016_922af7c7.sym", "Data/SporeCoop.package"})
        CHECK(upd::allowed_path(ok));
    upd::Pack evil;
    evil.version = "9";
    evil.files.push_back({"SporebinEP1/SporeApp.exe", 0, {0}});
    CHECK(!upd::parse_pack(upd::write_pack(evil), q, err));
    CHECK(upd::compare_versions("0.5.1", "0.5.0") == 1 && upd::compare_versions("v0.5.0", "0.5.0") == 0 &&
          upd::compare_versions("0.10.0", "0.9.9") == 1 && upd::compare_versions("1.0", "1.0.1") == -1);
    CHECK(upd::compare_versions("0.7.2.1", "0.7.2") == 1 && upd::compare_versions("0.7.3", "0.7.2.1") == 1 &&
          upd::compare_versions("v0.7.2.1", "0.7.2.1") == 0);
    const char* json = R"({"html_url":"https://github.com/WoodyWizard/SporeCoop/releases/tag/v0.5.1","tag_name":"v0.5.1",
      "assets":[{"name":"SporeCoop-0.5.1.zip","browser_download_url":"https://github.com/WoodyWizard/SporeCoop/releases/download/v0.5.1/SporeCoop-0.5.1.zip"},
      {"name":"SporeCoop-0.5.1.pack","browser_download_url":"https://github.com/WoodyWizard/SporeCoop/releases/download/v0.5.1/SporeCoop-0.5.1.pack"},
      {"name":"evil.pack","browser_download_url":"https://evil.example/x.pack"},
      {"name":"SHA256SUMS.txt","browser_download_url":"https://github.com/WoodyWizard/SporeCoop/releases/download/v0.5.1/SHA256SUMS.txt"}]})";
    upd::Release r;
    CHECK(upd::parse_release(json, r) && r.version == "0.5.1" && r.tag == "v0.5.1");
    CHECK(r.pack_url.find("github.com/WoodyWizard") != std::string::npos && r.sums_url.size() > 0);
    std::string h(64, 'a');
    CHECK(upd::sums_lookup(h + "  SporeCoop-0.5.1.pack\r\n" + std::string(64, 'b') + " *x.zip\n", "SporeCoop-0.5.1.pack") == h);
    CHECK(upd::sums_lookup(h + "  other.pack\n", "SporeCoop-0.5.1.pack").empty());
    // BUG-0392: the release page when the API refuses; asset addresses only on github.com (or the test server)
    const std::string api = "https://api.github.com/repos/WoodyWizard/SporeCoop/releases/latest",
                      web = "https://github.com/WoodyWizard/SporeCoop/releases/latest";
    CHECK(upd::web_latest_url(api) == web);
    CHECK(upd::web_latest_url("http://127.0.0.1:47999/repos/o/r/releases/latest") == "http://127.0.0.1:47999/o/r/releases/latest");
    CHECK(upd::web_latest_url("https://evil.example/repos/o/r/releases/latest").empty());
    CHECK(upd::web_latest_url("http://127.0.0.1:9/").empty() && upd::web_latest_url("http://127.0.0.1:47999/latest").empty());
    CHECK(upd::web_latest_url("https://api.github.com/repos/o/r/x/releases/latest").empty());
    CHECK(upd::release_from_redirect(web, "https://github.com/WoodyWizard/SporeCoop/releases/tag/v0.7.3.3", r) &&
          r.version == "0.7.3.3" && r.from_web &&
          r.pack_url == "https://github.com/WoodyWizard/SporeCoop/releases/download/v0.7.3.3/SporeCoop-0.7.3.3.pack" &&
          r.sums_url == "https://github.com/WoodyWizard/SporeCoop/releases/download/v0.7.3.3/SHA256SUMS.txt");
    // a relative target; the assets stay on github.com whatever host the redirect names
    CHECK(upd::release_from_redirect(web, "/WoodyWizard/SporeCoop/releases/tag/v0.8.0?x=1", r) && r.version == "0.8.0");
    CHECK(upd::release_from_redirect(web, "https://evil.example/WoodyWizard/SporeCoop/releases/tag/v0.8.0", r) &&
          r.pack_url.rfind("https://github.com/WoodyWizard/SporeCoop/releases/download/v0.8.0/", 0) == 0);
    for (const char* bad : {"https://github.com/WoodyWizard/SporeCoop/releases", "/releases/tag/", "/releases/tag/v1/../x",
                            "/releases/tag/v1%2F..", "/releases/tag/vX", "/releases/tag/v..1"})
        CHECK(!upd::release_from_redirect(web, bad, r));
    // BUG-1545: multiple releases for the setup's version picker (API array, Atom fallback, version lookup)
    CHECK(upd::releases_api_url(api) == "https://api.github.com/repos/WoodyWizard/SporeCoop/releases?per_page=30");
    CHECK(upd::releases_api_url("http://127.0.0.1:47999/repos/o/r/releases/latest") ==
          "http://127.0.0.1:47999/repos/o/r/releases?per_page=30");
    CHECK(upd::releases_api_url("https://api.github.com/repos/o/r/releases").empty());
    CHECK(upd::web_releases_atom_url(api) == "https://github.com/WoodyWizard/SporeCoop/releases.atom");
    CHECK(upd::web_releases_atom_url("http://127.0.0.1:47999/repos/o/r/releases/latest") ==
          "http://127.0.0.1:47999/o/r/releases.atom");
    const char* list_json = R"([
      {"tag_name":"v0.8.0-beta","draft":true,"prerelease":true,"html_url":"https://github.com/WoodyWizard/SporeCoop/releases/tag/v0.8.0-beta",
       "assets":[{"browser_download_url":"https://github.com/WoodyWizard/SporeCoop/releases/download/v0.8.0-beta/SporeCoop-0.8.0-beta.pack"},
                 {"browser_download_url":"https://github.com/WoodyWizard/SporeCoop/releases/download/v0.8.0-beta/SHA256SUMS.txt"}]},
      {"tag_name":"v0.8.0","draft":false,"prerelease":true,"body":"not a \"draft\": true","html_url":"https://github.com/WoodyWizard/SporeCoop/releases/tag/v0.8.0",
       "assets":[{"browser_download_url":"https://github.com/WoodyWizard/SporeCoop/releases/download/v0.8.0/SporeCoop-0.8.0.pack"},
                 {"browser_download_url":"https://github.com/WoodyWizard/SporeCoop/releases/download/v0.8.0/SHA256SUMS.txt"}]},
      {"tag_name":"v0.7.99.1","draft":false,"prerelease":false,"html_url":"https://github.com/WoodyWizard/SporeCoop/releases/tag/v0.7.99.1",
       "assets":[{"browser_download_url":"https://github.com/WoodyWizard/SporeCoop/releases/download/v0.7.99.1/SporeCoop-0.7.99.1.pack"},
                 {"browser_download_url":"https://github.com/WoodyWizard/SporeCoop/releases/download/v0.7.99.1/SHA256SUMS.txt"}]},
      {"tag_name":"v0.4.0","draft":false,"prerelease":false,"html_url":"https://github.com/WoodyWizard/SporeCoop/releases/tag/v0.4.0",
       "assets":[{"browser_download_url":"https://github.com/WoodyWizard/SporeCoop/releases/download/v0.4.0/SporeCoop-0.4.0.zip"}]}
    ])";
    std::vector<upd::Release> rels;
    CHECK(upd::parse_releases(list_json, rels) && rels.size() == 2);
    CHECK(rels[0].version == "0.8.0" && rels[0].prerelease && !rels[0].from_web);
    CHECK(rels[1].version == "0.7.99.1" && !rels[1].prerelease);
    CHECK(upd::find_release(rels, "v0.7.99.1", r) && r.version == "0.7.99.1");
    CHECK(upd::find_release(rels, "0.8.0", r) && r.prerelease);
    CHECK(!upd::find_release(rels, "0.4.0", r));
    const char* atom = R"(<?xml version="1.0"?><feed>
      <entry><link rel="alternate" href="https://github.com/WoodyWizard/SporeCoop/releases/tag/v0.8.0"/></entry>
      <entry><link rel="alternate" href="https://github.com/WoodyWizard/SporeCoop/releases/tag/v0.7.99.1"/></entry>
      <entry><link rel="alternate" href="https://github.com/WoodyWizard/SporeCoop/releases/tag/v0.7.99.1"/></entry>
      <entry><link rel="alternate" href="https://github.com/WoodyWizard/SporeCoop/releases/tag/v0.7.17.1"/></entry>
    </feed>)";
    std::vector<upd::Release> atom_rels;
    CHECK(upd::parse_releases_atom(web, atom, atom_rels) && atom_rels.size() == 3);
    CHECK(atom_rels[0].version == "0.8.0" && atom_rels[0].from_web);
    CHECK(atom_rels[1].version == "0.7.99.1" && atom_rels[2].version == "0.7.17.1");
}

// A Session host for the fakepeer interoperability test (no game required).
static int fakepeer_host()
{
    if (!net_init()) return 1;
    Session host;
    host.build = 0xdc04aee5;
    host.world = 0x12345678;
    std::string err;
    if (!host.host(0, "Host", err)) {
        fprintf(stderr, "host: %s\n", err.c_str());
        return 1;
    }
    bool joined = false, state = false, chat = false, left = false;
    host.cb.player_join = [&](const PlayerInfo& p) { joined = p.id == 1 && p.name == "Bot"; };
    host.cb.player_state = [&](const PlayerState& s) {
        if (s.id == 1 && (s.flags & PF_IN_WORLD) && s.mode == 0x1654c01 && s.world == host.world &&
            s.health == 10 && s.max_health == 10)
            state = true;
    };
    host.cb.chat = [&](uint8_t id, const std::string& text) { chat = id == 1 && text == "fakepeer test"; };
    host.cb.player_leave = [&](uint8_t id, uint8_t reason) { left = id == 1 && reason == 0; };
    printf("%u\n", host.port());
    fflush(stdout);

    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    while (std::chrono::steady_clock::now() < deadline && !left) {
        host.update();
        PlayerState s;
        s.pos = {100, 0, 0};
        s.flags = PF_IN_WORLD;
        s.mode = 0x1654c01;
        s.world = host.world;
        host.send_state(s);
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    if (!joined || !state || !chat || !left) {
        fprintf(stderr, "fakepeer: joined=%d state=%d chat=%d left=%d\n", joined, state, chat, left);
        return 1;
    }
    return 0;
}

// `net_tests --nofix` (or a build with -DSPORECOOP_TEST_NOFIX=1) runs the logic before the fixes
#ifndef SPORECOOP_TEST_NOFIX
#define SPORECOOP_TEST_NOFIX 0
#endif

static void test_lobby_roles()
{
    printf("lobby roles keep their ids after an id was reused (BUG-0079)\n");
    const bool kFix = !SPORECOOP_TEST_NOFIX && !g_nofix;
    // guests 1 and 2 joined, 1 left, a newcomer got id 1: the host's list is in join order 0, 2, 1
    std::vector<LobbyEntry> pl(3);
    pl[0].id = 0; pl[0].role = 3;
    pl[1].id = 2; pl[1].role = 1; pl[1].ready = true; pl[1].rtt = 40;
    pl[2].id = 1; pl[2].role = 0; pl[2].rtt = 70;
    auto role_of = [](const std::vector<LobbyEntry>& t, uint8_t id) {
        for (auto& e : t)
            if (e.id == id)
                return (int)e.role;
        return -1;
    };
    for (int wfix = 0; wfix < 2; wfix++)
        for (int rfix = 0; rfix < 2; rfix++) {
            if (!kFix && (wfix || rfix))
                continue;
            if (kFix && !wfix && !rfix)
                continue; // old host and old guest: the bug itself
            Writer w;
            write_lobby(w, pl, wfix);
            Reader r(w.data.data(), w.size());
            std::vector<LobbyEntry> t;
            bool has_roles = false;
            CHECK(read_lobby(r, t, has_roles, rfix));
            CHECK(has_roles && t.size() == 3);
            CHECK(role_of(t, 2) == 1);
            CHECK(role_of(t, 1) == 0);
            CHECK(role_of(t, 0) == 3);
            for (auto& e : t)
                if (e.id == 2)
                    CHECK(e.ready && e.rtt == 40);
        }
    // an older host without roles
    Writer w;
    w.u8(1); w.u8(0); w.u8(1); w.u16(0);
    Reader r(w.data.data(), w.size());
    std::vector<LobbyEntry> t;
    bool has_roles = true;
    bool has_acks = true;
    CHECK(read_lobby(r, t, has_roles, true, &has_acks) && !has_roles && !has_acks && t.size() == 1 && t[0].ready);

    // BUG-1989: optional trailing role_ack round-trip and backward compatibility with legacy readers
    pl[0].role_ack = 0;
    pl[1].role_ack = 42;
    pl[2].role_ack = 7;
    Writer wa;
    write_lobby(wa, pl, true, true);
    Reader ra(wa.data.data(), wa.size());
    t.clear();
    has_roles = false;
    has_acks = false;
    CHECK(read_lobby(ra, t, has_roles, true, &has_acks) && has_roles && has_acks && t.size() == 3);
    for (auto& e : t) {
        if (e.id == 1)
            CHECK(e.role == 0 && e.role_ack == 7);
        if (e.id == 2)
            CHECK(e.role == 1 && e.role_ack == 42);
    }
}

static void test_shared_ledger()
{
    printf("shared resources: a crossing host total does not undo a spend (BUG-0106)\n");
    const bool kFix = !SPORECOOP_TEST_NOFIX && !g_nofix;
    SharedLedger g;
    g.pending = -100; // the guest buys for 100 out of 150
    uint32_t s1 = g.send();
    // a host total that left before the host counted the spend (it echoes no count of ours yet)
    double v = g.shown(150, kFix, s1 - 1);
    CHECK(std::fabs(v - 50) < 1e-9); // before the fix: 150, the money jumped back up
    // the host counted it
    v = g.shown(50, kFix, s1);
    CHECK(std::fabs(v - 50) < 1e-9);
    CHECK(g.in_flight.empty());
    // two spends in flight, the host counted the first one only
    g.pending = -10;
    uint32_t a = g.send();
    g.pending = -20;
    g.send();
    g.pending = -5; // not sent yet
    v = g.shown(40, kFix, a);
    CHECK(std::fabs(v - 15) < 1e-9);
    // an older host that echoes nothing: everything sent counts as counted (the old behaviour)
    v = g.shown(20, false, 0);
    CHECK(std::fabs(v - 15) < 1e-9 && g.in_flight.empty());
    // both players spend 100 out of 150 at once: the host floors the total at 0
    CHECK(shared_add(50, -100, kFix) == 0);
    CHECK(shared_add(150, -100, kFix) == 50);
}

// BUG-0220: a guest's spend in the window between another player's join and the next host total
// was undone on its screen and never reached the host
static void test_shared_join_keep()
{
    printf("shared resources: a guest's spend at another player's join counts once (BUG-0220)\n");
    const bool kFix = !SPORECOOP_TEST_NOFIX && !g_nofix;
    CHECK(reset_on_join(true, kFix));                // the host resends its totals to the newcomer
    CHECK(reset_on_join(false, kFix) == !kFix);      // a guest keeps its state
    // a guest that shows the host total 1000 (have, synced 1000); a third player joins
    SharedLedger g;
    bool have = !reset_on_join(false, kFix);
    double synced = 1000, game = 1000;
    game -= 500; // the guest buys for 500 in the window
    // its tick: samples the change only while it has a host total
    if (have)
        g.fold(game, synced);
    // the host's next total (it counted nothing of ours yet) arrives
    double shown = g.shown(1000, true, g.next_seq - 1);
    CHECK(std::fabs(shown - 500) < 1e-9); // before the fix: 1000, the purchase came back
    CHECK(std::fabs(g.pending + 500) < 1e-9); // reported to the host once
    // the fold right at the total does not count a sampled change twice
    SharedLedger h;
    double s2 = 1000;
    h.fold(800, s2);  // tick: -200
    h.fold(800, s2);  // the total in the same frame: nothing new
    CHECK(std::fabs(h.pending + 200) < 1e-9 && s2 == 800);
    // a change made after the tick, folded when the total arrives
    h.fold(750, s2);
    CHECK(std::fabs(h.pending + 250) < 1e-9);
}

// ---- wave 2 netcode fixes (each FAILS with `net_tests --nofix`, the code before the fix) ----

// BUG-0034: a reliable message bigger than one packet (a long `coop say`, the species table of a
// rich planet) was never sent, blocked every reliable message after it and made every flush send a
// full burst of empty packets
static void test_big_reliable()
{
    printf("reliable message bigger than a packet (BUG-0034)\n");
    for (float loss : {0.f, 0.2f}) {
        Connection a, b;
        a.peer_split = b.peer_split = true; // both announced CAP_SPLIT (BUG-0219)
        std::mt19937 rng(7);
        std::uniform_real_distribution<float> U(0, 1);
        uint32_t now = 1000;
        Writer big, huge, small;
        for (int i = 0; i < 1180; i++)
            big.u8((uint8_t)i);
        for (int i = 0; i < 30000; i++) // 26 pieces
            huge.u8((uint8_t)(i * 7));
        small.u32(5);
        a.send_reliable(MSG_CHAT, big);
        a.send_reliable(MSG_SPECIES, huge);
        a.send_reliable(MSG_NOTICE, small);
        int got_small = 0, got_big = 0, got_huge = 0, other = 0, pkts = 0;
        std::vector<uint8_t> pkt;
        for (int step = 0; step < 300; step++) { // 3 s of 10 ms frames
            now += 10;
            for (int i = 0; i < 128 && a.build_packet(now, pkt); i++) {
                pkts++;
                if (U(rng) < loss)
                    continue;
                b.on_packet(pkt.data(), pkt.size(), now, [&](uint8_t t, Reader& r) {
                    if (t == MSG_NOTICE && r.left() == 4 && r.u32() == 5)
                        got_small++;
                    else if (t == MSG_CHAT && r.left() == 1180) {
                        bool same = true;
                        for (int i = 0; i < 1180; i++)
                            same &= r.u8() == (uint8_t)i;
                        got_big += same;
                    } else if (t == MSG_SPECIES && r.left() == 30000) {
                        bool same = true;
                        for (int i = 0; i < 30000; i++)
                            same &= r.u8() == (uint8_t)(i * 7);
                        got_huge += same;
                    } else
                        other++;
                });
            }
            for (int i = 0; i < 128 && b.build_packet(now, pkt); i++)
                if (U(rng) >= loss)
                    a.on_packet(pkt.data(), pkt.size(), now, [](uint8_t, Reader&) {});
        }
        printf("  loss %.0f%%: small=%d big=%d huge=%d other=%d packets=%d pending=%zu\n", loss * 100, got_small,
               got_big, got_huge, other, pkts, a.pending_reliable());
        CHECK(got_small == 1 && got_big == 1 && got_huge == 1 && other == 0);
        CHECK(a.pending_reliable() == 0);
        CHECK(pkts < 1000); // 300 frames: about one keepalive / ack each, not 128 empty packets
    }
}

// ---- wave 5 (each FAILS with its switch off: `net_tests --off <name>`) ----

// what a 0.7.2 receiver makes of a packet: it tests only flag bit 1 and delivers every reliable
// message as it is, pieces (flag bit 2) included
struct OldReceiver {
    std::vector<std::pair<uint8_t, size_t>> got; // type, length of each delivered message
    int pieces = 0;
    void on_packet(const std::vector<uint8_t>& pkt)
    {
        Reader r(pkt.data(), pkt.size());
        r.skip(4 + 2 + 4 + 2 + 2 + 16);
        uint8_t count = r.u8();
        for (int i = 0; i < count && r.ok(); i++) {
            uint8_t type = r.u8(), flags = r.u8();
            uint16_t len = r.u16();
            if (flags & 1)
                r.u16();
            r.skip(len);
            if (!r.ok())
                break;
            if (flags & 2)
                pieces++;
            if (flags & 1)
                got.push_back({type, len});
        }
    }
};

// BUG-0219: 0.7.3.0 split a reliable message above one packet for any peer; a 0.7.2 peer read every
// piece as a whole message (a long chat line lost, a species table of 42-83 records read as empty)
static void test_old_peer_split()
{
    printf("no split reliable messages to a peer without CAP_SPLIT (BUG-0219)\n");
    Connection a; // peer_split stays false: the peer announced nothing
    uint32_t now = 1000;
    Writer chat, species, small;
    for (int i = 0; i < 3000; i++)
        chat.u8('x');
    species.u16(50);
    for (int i = 0; i < 50 * 28; i++)
        species.u8(i % 28 == 12 ? 1 : 0); // relation 1: the bytes 0.7.2 read as the count n = 0
    small.u32(5);
    a.send_reliable(MSG_CHAT, chat);
    a.send_reliable(MSG_SPECIES, species);
    a.send_reliable(MSG_NOTICE, small);
    OldReceiver old;
    std::vector<uint8_t> pkt;
    for (int step = 0; step < 20; step++) {
        now += 10;
        for (int i = 0; i < 128 && a.build_packet(now, pkt); i++)
            old.on_packet(pkt);
    }
    int species_n = 0, chat_n = 0;
    for (auto& g : old.got) {
        species_n += g.first == MSG_SPECIES;
        chat_n += g.first == MSG_CHAT;
    }
    printf("  old receiver: %zu messages, %d pieces (chat %d, species %d), too_big_old=%u\n", old.got.size(),
           old.pieces, chat_n, species_n, a.stats.too_big_old);
    CHECK(old.pieces == 0);
    CHECK(chat_n == 0 && species_n == 0); // not sent at all (Session cuts chat lines itself)
    CHECK(!old.got.empty() && old.got.back().first == MSG_NOTICE);
    CHECK(a.stats.too_big_old == 2);

    // the receiving side: pieces from a peer that never announced splitting are dropped, not joined
    Connection s, r; // s splits (peer_split set by mistake), r was told nothing
    s.peer_split = true;
    s.send_reliable(MSG_CHAT, chat);
    s.send_reliable(MSG_NOTICE, small);
    int whole = 0, notice = 0;
    for (int step = 0; step < 20; step++) {
        now += 10;
        for (int i = 0; i < 128 && s.build_packet(now, pkt); i++)
            r.on_packet(pkt.data(), pkt.size(), now, [&](uint8_t t, Reader& m) {
                whole += t == MSG_CHAT;
                notice += t == MSG_NOTICE && m.left() == 4;
            });
        for (int i = 0; i < 128 && r.build_packet(now, pkt); i++)
            s.on_packet(pkt.data(), pkt.size(), now, [](uint8_t, Reader&) {});
    }
    CHECK(whole == 0 && notice == 1 && r.stats.frag_lost == 1);
}

// BUG-0612: an unreliable message that can never fit a packet is counted (with its type and size), and the
// messages queued after it still go out
static void test_unreliable_too_big()
{
    printf("an unreliable message too big for any packet is counted, the rest sent (BUG-0612)\n");
    Connection a, b;
    Writer big, small;
    for (int i = 0; i < 1300; i++)
        big.u8((uint8_t)i);
    small.u32(7);
    a.send_unreliable(MSG_PLAYER_STATE, big);
    a.send_unreliable(MSG_CHAT, small);
    std::vector<uint8_t> pkt;
    int got_small = 0, got_big = 0;
    uint32_t now = 1000;
    for (int i = 0; i < 4 && a.build_packet(now, pkt); i++)
        b.on_packet(pkt.data(), pkt.size(), now, [&](uint8_t t, Reader& m) {
            got_small += t == MSG_CHAT && m.left() == 4;
            got_big += t == MSG_PLAYER_STATE;
        });
    CHECK(got_small == 1 && got_big == 0);
    CHECK(a.stats.unrel_too_big == 1 && a.stats.unrel_too_big_type == MSG_PLAYER_STATE && a.stats.unrel_too_big_size == 1300);
    // the largest message that fits is sent
    Writer edge;
    for (int i = 0; i < (int)kMaxPacket - 31 - 4; i++)
        edge.u8(1);
    a.send_unreliable(MSG_CHAT, edge);
    int got_edge = 0;
    for (int i = 0; i < 4 && a.build_packet(now + 10, pkt); i++)
        b.on_packet(pkt.data(), pkt.size(), now + 10, [&](uint8_t t, Reader& m) { got_edge += t == MSG_CHAT && m.left() == edge.size(); });
    CHECK(got_edge == 1 && a.stats.unrel_too_big == 1);
}

// BUG-0219 in a session: a guest whose HELLO has no extension (0.7.2) gets long chat lines cut
// between two characters (from the host and relayed), no species table, and is announced once
static void test_old_peer_session()
{
    printf("a 0.7.2-shaped guest: long chat cut, big messages not sent, one notice (BUG-0219)\n");
    Session host, oldg, newg;
    host.build = oldg.build = newg.build = 0x922af7c7;
    oldg.send_caps = false;
    std::string err;
    CHECK(host.host(0, "Host", err));
    std::string addr = "127.0.0.1:" + std::to_string(host.port());
    int notices = 0;
    host.cb.old_peer = [&](uint8_t id, const std::string&) { notices += id == 1; };
    std::vector<size_t> old_chat, new_chat;
    bool old_valid = true;
    int old_species = 0, new_species = 0;
    oldg.cb.chat = [&](uint8_t id, const std::string& t) {
        if (id != oldg.my_id()) {
            old_chat.push_back(t.size());
            old_valid &= utf8::valid(t);
        }
    };
    newg.cb.chat = [&](uint8_t id, const std::string& t) { if (id != newg.my_id()) new_chat.push_back(t.size()); };
    oldg.cb.custom = [&](uint8_t t, uint8_t, Reader&) { old_species += t == MSG_SPECIES; };
    newg.cb.custom = [&](uint8_t t, uint8_t, Reader&) { new_species += t == MSG_SPECIES; };
    auto run = [&](int ms) {
        for (int i = 0; i < ms / 5; i++) {
            host.update();
            oldg.update();
            newg.update();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    };
    CHECK(oldg.join(addr, "Old", err));
    run(300);
    CHECK(newg.join(addr, "New", err));
    run(300);
    CHECK(oldg.connected() && newg.connected());
    std::string longline;
    while (longline.size() < 3000)
        longline += "\xd0\x96"; // Cyrillic, two bytes: an odd cut would land inside a character
    host.send_chat(longline);
    Writer sp;
    sp.u16(50);
    for (int i = 0; i < 50 * 28; i++)
        sp.u8(0);
    host.broadcast_reliable(MSG_SPECIES, sp);
    newg.send_chat(longline); // relayed by the host
    run(400);
    host.send_chat("marker");
    run(300);
    printf("  old guest: chats");
    for (auto n : old_chat)
        printf(" %zu", n);
    printf(", species %d; new guest: chats", old_species);
    for (auto n : new_chat)
        printf(" %zu", n);
    printf(", species %d; notices %d\n", new_species, notices);
    CHECK(old_chat.size() == 3 && old_valid);
    if (old_chat.size() == 3) {
        CHECK(old_chat[0] <= Connection::kMaxSingle - 3 && old_chat[0] >= Connection::kMaxSingle - 5);
        CHECK(old_chat[1] <= Connection::kMaxSingle - 3 && old_chat[1] >= Connection::kMaxSingle - 5);
        CHECK(old_chat[2] == 6);
    }
    CHECK(old_species == 0);
    CHECK(new_chat.size() == 2 && !new_chat.empty() && new_chat[0] == longline.size());
    CHECK(new_species == 1);
    CHECK(notices == 1);
    CHECK(host.status().find("older peer 1: too_big_old=1") != std::string::npos);
}

// BUG-0235: the BUG-0209 rule (same name, silent 2 s) dropped a busy player (loading, saving) when
// another player of the same name joined, and a crash rejoin into a full session was refused
static void tick(std::vector<Session*> v, int ms)
{
    for (int i = 0; i < ms / 5; i++) {
        for (auto* x : v)
            if (x->role() != Role::None)
                x->update();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

// CAP_VERSION (0.7.4): every peer learns the mod / SporeKit / game versions of the others; an
// older peer (no extension) reads as "" and still joins; the old message shapes still read
static void test_peer_versions()
{
    printf("peer versions in HELLO / WELCOME / PLAYER_JOIN, an old-shape peer reads as unknown\n");
    // message level: a 0.7.3-shaped HELLO (caps without CAP_VERSION) and PLAYER_JOIN (id + name)
    {
        Hello h;
        h.caps = CAP_SPLIT;
        h.version = "coop 9.9";
        Writer w;
        h.write(w);
        Reader r(w.data.data(), w.size());
        Hello g;
        CHECK(g.read(r) && g.version.empty() && g.caps == CAP_SPLIT);
        Hello h2;
        h2.has_token = true;
        h2.token = 77;
        h2.version = "coop 1.2.3, SporeKit 0.3.4, GOG 2024 dc04aee5";
        Writer w2;
        h2.write(w2);
        Reader r2(w2.data.data(), w2.size());
        Hello g2;
        CHECK(g2.read(r2) && g2.token == 77 && g2.version == h2.version);
        Writer wj;
        wj.u8(3);
        wj.str8("Old");
        Reader rj(wj.data.data(), wj.size());
        PlayerJoin pj;
        CHECK(pj.read(rj) && pj.p.id == 3 && pj.p.name == "Old" && pj.p.version.empty());
        Welcome wl;
        wl.your_id = 2;
        wl.players = {{0, "H", "vh"}, {1, "A", "va"}, {2, "B", ""}};
        wl.host_version = "vh";
        Writer ww;
        wl.write(ww);
        Reader rw(ww.data.data(), ww.size());
        Welcome got;
        CHECK(got.read(rw) && got.host_version == "vh" && got.players.size() == 3 && got.players[0].version == "vh" &&
              got.players[1].version == "va" && got.players[2].version.empty());
    }
    Session host, oldg, newg;
    host.build = oldg.build = newg.build = 0x922af7c7;
    host.version = "coop H";
    oldg.version = "coop O";
    newg.version = "coop N";
    oldg.send_caps = false;
    std::string err;
    CHECK(host.host(0, "Host", err));
    std::string addr = "127.0.0.1:" + std::to_string(host.port());
    auto run = [&](int ms) {
        for (int i = 0; i < ms / 5; i++) {
            host.update();
            oldg.update();
            newg.update();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    };
    CHECK(oldg.join(addr, "Old", err));
    run(300);
    CHECK(newg.join(addr, "New", err));
    run(300);
    CHECK(oldg.connected() && newg.connected());
    auto ver = [](const Session& s, uint8_t id) {
        for (auto& p : s.players())
            if (p.id == id)
                return p.version;
        return std::string("?");
    };
    printf("  host sees old='%s' new='%s'; new sees host='%s' old='%s'; old sees host='%s'\n", ver(host, 1).c_str(),
           ver(host, 2).c_str(), ver(newg, 0).c_str(), ver(newg, 1).c_str(), ver(oldg, 0).c_str());
    CHECK(ver(host, 1).empty() && ver(host, 2) == "coop N");
    CHECK(ver(newg, 0) == "coop H" && ver(newg, 1).empty() && ver(newg, 2) == "coop N");
    CHECK(ver(oldg, 0) == "coop H"); // an old guest ignores the trailing bytes (here: reads them, it is this build)
    host.leave();
    oldg.leave();
    newg.leave();
}

// logs and reports never carry a full public address (net/ipmask.h)
static void test_ip_mask()
{
    printf("addresses in logs: loopback / LAN class kept, public hashed\n");
    auto ip = [](const char* s) { return (uint32_t)inet_addr(s); };
    CHECK(mask_ip(ip("127.0.0.1"), 47810) == "127.0.0.1:47810");
    CHECK(mask_ip(ip("192.168.1.20"), 47810) == "192.168.x.x:47810");
    CHECK(mask_ip(ip("10.1.2.3"), 0) == "10.x.x.x");
    std::string pub = mask_ip(ip("93.184.216.34"), 47810);
    CHECK(pub.rfind("public #", 0) == 0 && pub.find("93") == std::string::npos);
    CHECK(mask_ip(ip("93.184.216.34"), 1) != mask_ip(ip("93.184.216.35"), 1));
}

static void test_rejoin_token()
{
    printf("a rejoin is the same game by its token, not by name and silence (BUG-0235)\n");
    std::string err;
    { // a busy player keeps its entry; a different player of the same name is "Bob 2"
        Session h, b, x;
        b.rejoin_token = 0x1111;
        x.rejoin_token = 0x2222;
        int leaves = 0;
        h.cb.player_leave = [&](uint8_t, uint8_t) { leaves++; };
        int hchat = 0;
        h.cb.chat = [&](uint8_t, const std::string& t) { hchat += t == "back"; };
        CHECK(h.host(0, "Alice", err));
        std::string a = "127.0.0.1:" + std::to_string(h.port());
        CHECK(b.join(a, "Bob", err));
        tick({&h, &b}, 400);
        tick({&h}, 2500); // b's game is blocked: no updates, no packets
        CHECK(x.join(a, "Bob", err));
        tick({&h, &x}, 400);
        tick({&h, &b, &x}, 600); // b runs again
        b.send_chat("back");
        tick({&h, &b, &x}, 400);
        printf("  busy: leaves=%d host players=%zu x='%s' b connected=%d chat=%d\n", leaves, h.players().size(),
               x.name_of(x.my_id()).c_str(), b.connected(), hchat);
        CHECK(leaves == 0 && h.players().size() == 3);
        CHECK(x.name_of(x.my_id()) == "Bob 2" && b.name_of(b.my_id()) == "Bob");
        CHECK(b.connected() && hchat == 1);
    }
}

// the rest of BUG-0235 in its own tests: each runs seconds of real time, the shards of make test run them at once
static void test_rejoin_token_full()
{
    std::string err;
    { // a crash rejoin into 4/4 with the same token: accepted at once, same name, LEAVE before JOIN
        Session h, g1, g2, g3, g3b;
        g1.rejoin_token = 1;
        g2.rejoin_token = 2;
        g3.rejoin_token = g3b.rejoin_token = 3;
        CHECK(h.host(0, "Alice", err));
        std::string a = "127.0.0.1:" + std::to_string(h.port());
        CHECK(g1.join(a, "Bob", err));
        CHECK(g2.join(a, "Dave", err));
        CHECK(g3.join(a, "Carol", err));
        tick({&h, &g1, &g2, &g3}, 500);
        uint8_t old_id = g3.my_id();
        std::vector<std::string> ev;
        g1.cb.player_leave = [&](uint8_t id, uint8_t) { ev.push_back("L" + std::to_string(id)); };
        g1.cb.player_join = [&](const PlayerInfo& p) { ev.push_back("J" + std::to_string(p.id)); };
        std::vector<uint8_t> self_join;
        g3b.cb.player_join = [&](const PlayerInfo& p) { if (p.name == "Carol") self_join.push_back(p.id); };
        std::string why;
        g3b.cb.disconnected = [&](const std::string& w) { why = w; };
        tick({&h, &g1, &g2}, 2500); // g3's game died (no BYE)
        CHECK(g3b.join(a, "Carol", err));
        tick({&h, &g1, &g2, &g3b}, 600);
        std::string order;
        for (auto& e : ev)
            order += e + " ";
        printf("  full: rejoin connected=%d why='%s' name='%s' players=%zu g1 events: %s\n", g3b.connected(),
               why.c_str(), g3b.name_of(g3b.my_id()).c_str(), h.players().size(), order.c_str());
        CHECK(g3b.connected() && g3b.name_of(g3b.my_id()) == "Carol");
        CHECK(h.players().size() == 4 && g3b.players().size() == 4);
        CHECK(self_join.empty()); // its own old entry is not in its roster
        CHECK(ev.size() == 2 && ev[0] == "L" + std::to_string(old_id) && ev[1][0] == 'J');
    }
}

static void rejoin_token_edge(int kind)
{
    std::string err;
    { // edge cases: no extension (0.7.2), a live peer with the same token, core.rejoin_name off
        { // kind 0, 1, 2: one test each (seconds of real time each, the shards run them at once)
            Session h, b, x;
            b.rejoin_token = x.rejoin_token = 7;
            if (kind == 0)
                b.send_caps = x.send_caps = false;
            if (kind == 2)
                h.rejoin_by_name = false;
            CHECK(h.host(0, "Alice", err));
            std::string a = "127.0.0.1:" + std::to_string(h.port());
            CHECK(b.join(a, "Bob", err));
            tick({&h, &b}, 400);
            if (kind != 1)
                tick({&h}, 2500); // silent (kind 1: b stays live)
            CHECK(x.join(a, "Bob", err));
            tick(kind == 1 ? std::vector<Session*>{&h, &b, &x} : std::vector<Session*>{&h, &x}, 400);
            printf("  edge %d: x='%s' host players=%zu\n", kind, x.name_of(x.my_id()).c_str(), h.players().size());
            CHECK(x.name_of(x.my_id()) == "Bob 2" && h.players().size() == 3);
        }
    }
}
static void test_rejoin_token_edge0() { rejoin_token_edge(0); }
static void test_rejoin_token_edge1() { rejoin_token_edge(1); }
static void test_rejoin_token_edge2() { rejoin_token_edge(2); }

// BUG-0236: the co-op window's own hint line, pasted whole, starts with a label
static void test_address_label()
{
    printf("a pasted \"Friends connect to: ...\" line joins its first address (BUG-0236)\n");
    struct Case {
        const char* in;
        uint16_t port;
    } cases[] = {{"Friends connect to: 192.168.1.5:47810,  10.0.0.2:47810", 47810},
                 {"\xd0\x94\xd1\x80\xd1\x83\xd0\xb7\xd1\x8c\xd1\x8f \xd0\xbf\xd0\xbe\xd0\xb4\xd0\xba\xd0\xbb\xd1\x8e"
                  "\xd1\x87\xd0\xb0\xd1\x8e\xd1\x82\xd1\x81\xd1\x8f \xd0\xba: 192.168.1.5:47810,  10.0.0.2:47810",
                  47810},
                 {"Bob: Friends connect to: 192.168.1.5:47811", 47811},
                 {"Friends connect to: 192.168.1.5:47810, ask me: ok", 47810}};
    for (auto& c : cases) {
        Endpoint e;
        std::string err, name;
        bool ok = Endpoint::parse_numeric(c.in, kDefaultPort, e, err, &name);
        bool good = ok && e.port == c.port && e.str().rfind("192.168.1.5:", 0) == 0;
        if (!good)
            printf("  '%s': ok=%d port=%u name='%s' err='%s'\n", c.in, ok, e.port, name.c_str(), err.c_str());
        CHECK(good);
    }
    // no host:port token: the first word goes to the name lookup as before
    Endpoint e;
    std::string err, name;
    CHECK(!Endpoint::parse_numeric("myhost.lan", kDefaultPort, e, err, &name) && name == "myhost.lan");
    CHECK(Endpoint::clean("  myhost.lan  ") == "myhost.lan");
}

// BUG-0109: with 3 players the host relays a leaving guest's last state unreliably, behind the
// frame's snapshot chunks: it reached the third player after the reliable PLAYER_LEAVE and made a
// ghost partner there for the rest of the session
static void test_state_after_leave()
{
    printf("a departed player's last state after PLAYER_LEAVE (BUG-0109)\n");
    Session host, b, c;
    host.build = b.build = c.build = 0x922af7c7;
    std::string err;
    CHECK(host.host(0, "host", err));
    std::string addr = "127.0.0.1:" + std::to_string(host.port());
    auto run = [&](int ms) {
        for (int i = 0; i < ms / 5; i++) {
            host.update();
            if (b.role() != Role::None)
                b.update();
            c.update();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    };
    CHECK(b.join(addr, "bob", err));
    run(300);
    CHECK(c.join(addr, "carol", err));
    run(300);
    CHECK(b.my_id() == 1 && c.my_id() == 2);
    bool left = false;
    int ghost = 0;
    c.cb.player_leave = [&](uint8_t id, uint8_t) { left |= id == 1; };
    c.cb.player_state = [&](const PlayerState& st) { ghost += left && st.id == 1; };
    // the modules queued their snapshot chunks for c in the frame before (two ~990-byte chunks)
    Writer chunk;
    for (int i = 0; i < 990; i++)
        chunk.u8(0);
    host.send_unreliable_to(2, MSG_CELL_STATE, chunk);
    host.send_unreliable_to(2, MSG_CELL_STATE, chunk);
    PlayerState st;
    st.pos = {1, 2, 3};
    b.send_state(st); // b's last frame, then Leave: state and BYE reach the host in one update()
    b.leave("test");
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    run(300);
    printf("  c: left=%d, states of the departed player after the leave=%d\n", (int)left, ghost);
    CHECK(left);
    CHECK(ghost == 0);
}

// BUG-0122: velocity of ship / vehicle mirrors over the sender's time, not the arrival time
static double velocity_error(int scenario, bool sender_time)
{
    const float S = 100.f; // u/s along x; truth at local time t is S*(t-1000)
    VelocityEstimate e;
    double maxerr = 0, recv[40];
    for (int k = 0; k < 40; k++)
        recv[k] = 1000 + k * 0.1 + 0.03;
    if (scenario == 0)
        recv[20] += 0.075; // one packet 75 ms late
    else {
        // two packets in one guest frame (20 is 100 ms late), the next one 60 ms late. (The
        // ticket's case put 22 25 ms after 21, i.e. 45 ms before it was sent on the truth clock:
        // no network does that, every packet here takes at least the 30 ms path.)
        recv[20] = recv[21];
        recv[22] += 0.06;
    }
    for (int k = 0; k < 40; k++) {
        double sent = k * 0.1;
        e.update({(float)(S * sent), 0, 0}, recv[k], sender_time ? 5000 + sent : -1); // own clock
        double nxt = k < 39 ? recv[k + 1] : recv[k] + 0.1;
        for (double t = recv[k]; t < nxt; t += 1 / 60.0) {
            double err = std::fabs(e.at(t).x - S * (t - 1000));
            if (k >= 5 && err > maxerr)
                maxerr = err;
        }
    }
    return maxerr;
}

static void test_velocity_jitter()
{
    printf("ship / vehicle velocity under jitter (BUG-0122)\n");
    double late_old = velocity_error(0, false), bunch_old = velocity_error(1, false);
    double late = velocity_error(0, true), bunch = velocity_error(1, true);
    printf("  max error: late packet %.1f (arrival time %.1f), bunched %.1f (arrival time %.1f)\n", late, late_old,
           bunch, bunch_old);
    CHECK(late < 5.0);
    CHECK(bunch < 5.0);
}

// BUG-0186: a Civ vehicle standing still that the sender's game moves 20 units at once (one step):
// without a cap the step became a 120 u/s speed and the mirror was put up to ~30 units past it
static double jump_overshoot(float max_speed)
{
    VelocityEstimate e;
    e.max_speed = max_speed;
    double worst = 0;
    for (int k = 0; k < 30; k++) {
        double sent = k * 0.1, recv = 1000 + sent + 0.03;
        float x = k >= 10 ? 20.f : 0.f; // put 20 units further between snapshots 9 and 10, then still
        e.update({x, 0, 0}, recv, 5000 + sent);
        for (double t = recv; t < recv + 0.1; t += 1 / 60.0)
            worst = std::max(worst, (double)std::fabs(e.at(t).x - x));
    }
    return worst;
}

static void test_velocity_jump_cap()
{
    printf("vehicle velocity after a jump of the sender's game (BUG-0186)\n");
    double old = jump_overshoot(0), capped = jump_overshoot(2 * 8.f + 10.f);
    printf("  max overshoot: %.1f units without a cap, %.1f with it\n", old, capped);
    CHECK(old > 10.0);  // the bug: the step became a speed
    CHECK(capped < 1.0);
    // a vehicle at its top speed is not capped
    VelocityEstimate e;
    e.max_speed = 2 * 8.f + 10.f;
    for (int k = 0; k < 20; k++)
        e.update({8.f * k * 0.1f, 0, 0}, 1000 + k * 0.1 + 0.03, 5000 + k * 0.1);
    CHECK(e.capped == 0 && std::fabs(e.vel.x - 8.f) < 0.5f);
}

// BUG-0186 (b): a fast vehicle (25 u/s) whose sender hitches for 0.5 s (no frames: the vehicle stands
// still on the host meanwhile), then goes on; and the same vehicle with one packet 150 ms late
static double hitch_error(double ahead, bool hitch)
{
    const float S = 25.f;
    VelocityEstimate e;
    e.max_ahead = ahead;
    double worst = 0, sent = 0, x = 0;
    for (int k = 0; k < 40; k++) {
        double gap = hitch && k == 20 ? 0.5 : 0.1; // the sender's time between snapshots
        double move_dt = hitch && k == 20 ? 0.1 : gap;  // in a hitch the vehicle moved one frame's worth
        sent += gap;
        x += S * move_dt;
        double recv = 1000 + sent + 0.03 + (!hitch && k == 20 ? 0.15 : 0);
        e.update({(float)x, 0, 0}, recv, 5000 + sent);
        double next_recv = 1000 + sent + 0.03 + (hitch && k == 19 ? 0.5 : 0.1);
        for (double t = recv; t < next_recv && k >= 5; t += 1 / 60.0) {
            // the truth at local time t: standing during the hitch, else moving on
            double truth = x + (hitch && k == 19 ? 0 : S * std::max(0.0, t - recv));
            worst = std::max(worst, std::fabs((double)e.at(t).x - truth));
        }
    }
    return worst;
}

static void test_velocity_hitch()
{
    printf("vehicle position after a hitch of the sender (BUG-0186)\n");
    const bool was_fall = g_lead_fall_fix;
    g_lead_fall_fix = false; // (the bug as it was: BUG-0674's fall bounds it too)
    double old_h = hitch_error(0.4, true);
    g_lead_fall_fix = was_fall;
    double new_h = hitch_error(0.15, true);
    double old_l = hitch_error(0.4, false), new_l = hitch_error(0.15, false);
    printf("  sender hitch 0.5 s: max error %.1f units with 0.4 s ahead, %.1f with 0.15 s; one packet 150 ms late: %.1f / %.1f\n",
           old_h, new_h, old_l, new_l);
    CHECK(old_h > 8.0);  // the bug: thrown 10 units past the standing vehicle
    CHECK(new_h < 5.0);
    CHECK(new_l < 3.0);  // a late packet costs little
}

// BUG-0133: after the one-way latency rose by 300 ms the buffer rendered past its newest snapshot
// (puppets and NPCs in 20 Hz steps) for about 50 s
static void test_interp_latency_rise()
{
    printf("interpolation after the latency rises (BUG-0133)\n");
    SnapshotBuffer b; // delay 0.10 s
    double lat = 0.03, first_bad = -1, recovered = -1, worst_jump = 0;
    PlayerState prev_out;
    bool have_prev = false;
    for (int k = 0; k < 20 * 80; k++) { // 80 s of 20 Hz states
        double sent = 1000 + k * 0.05;
        if (sent > 1010)
            lat = 0.33;
        PlayerState s;
        s.time_ms = (uint32_t)(sent * 1000);
        s.pos = {(float)(k * 0.25), 0, 0};
        s.vel = {5, 0, 0};
        s.flags = PF_IN_WORLD;
        double now = sent + lat;
        b.push(s, now);
        bool extrap = b.age(now) > b.delay + 1e-9;
        if (sent > 1010 && extrap && first_bad < 0)
            first_bad = sent;
        if (first_bad > 0 && !extrap && recovered < 0)
            recovered = sent;
        // the drawn path never goes backwards (the render clock slows down, it does not jump back)
        for (int f = 0; f < 3; f++) {
            PlayerState o;
            b.sample(now + f / 60.0, o);
            if (have_prev && prev_out.pos.x - o.pos.x > worst_jump)
                worst_jump = prev_out.pos.x - o.pos.x;
            prev_out = o;
            have_prev = true;
        }
    }
    double took = recovered > 0 ? recovered - first_bad : 1e9;
    printf("  extrapolating from %.1f s, interpolating again %.1f s later, largest step back %.2f\n",
           first_bad - 1000, took, worst_jump);
    CHECK(took <= 5.0);
    CHECK(worst_jump < 0.5);
    // steady jitter keeps it interpolating (no drift past the newest snapshot)
    SnapshotBuffer j;
    std::mt19937 rng(3);
    std::uniform_real_distribution<double> J(0, 0.04);
    int extr = 0, n = 0;
    for (int k = 0; k < 20 * 60; k++) {
        double sent = 2000 + k * 0.05, now = sent + 0.05 + J(rng);
        PlayerState s;
        s.time_ms = (uint32_t)(sent * 1000);
        j.push(s, now);
        if (k > 100) {
            n++;
            extr += j.age(now) > j.delay + 1e-9;
        }
    }
    printf("  jitter 0-40 ms: %d of %d samples past the newest snapshot\n", extr, n);
    CHECK(extr == 0);
}

// BUG-0154: net ids of host objects never repeat while in use and are never 0
static void test_alloc_id()
{
    printf("net id allocator (BUG-0154)\n");
    // --nofix: the inline `id = next++; if (!next) next = 1;` of squadron / civ / tribe before
    auto alloc = [](uint16_t& next, const std::map<uint16_t, int>& in_use) -> uint16_t {
        if (!g_nofix)
            return alloc_id(next, in_use);
        uint16_t id = next++;
        if (!next)
            next = 1;
        return id;
    };
    std::map<uint16_t, int> live{{1, 0}, {2, 0}};
    uint16_t next = 0xFFFF;
    uint16_t a = alloc(next, live);
    live[a] = 0;
    uint16_t b = alloc(next, live);
    printf("  after 0xFFFF with 1 and 2 alive: %u, then %u\n", a, b);
    CHECK(a == 0xFFFF);
    CHECK(b == 3);
    std::map<uint16_t, int> full;
    for (uint32_t i = 1; i <= 0xFFFF; i++)
        full[(uint16_t)i] = 0;
    CHECK(alloc(next, full) == 0);
}

// ---- wave 3 netcode fixes (each FAILS with `net_tests --nofix`) ----

// BUG-0030: a peer that has received nothing writes ack 0; the host's first packet (seq 0, the
// WELCOME) counted as acknowledged when it was lost, and the join timed out after 10 s
static void test_lost_first_packet()
{
    printf("the host's first packet is lost (BUG-0030)\n");
    Connection host, guest;
    host.conn_id = guest.conn_id = 77;
    uint32_t now = 1000;
    std::vector<uint8_t> pkt;
    Writer hello;
    hello.u32(1);
    guest.send_reliable(MSG_HELLO, hello);
    int got_welcome = 0;
    guest.build_packet(now, pkt);
    host.on_packet(pkt.data(), pkt.size(), now, [&](uint8_t t, Reader&) {
        if (t == MSG_HELLO) {
            Writer w;
            w.u8(1);
            host.send_reliable(MSG_WELCOME, w);
        }
    });
    CHECK(host.build_packet(now, pkt)); // the WELCOME packet: lost
    for (int step = 0; step < 300; step++) { // 3 s without any loss
        now += 10;
        while (guest.build_packet(now, pkt))
            host.on_packet(pkt.data(), pkt.size(), now, [](uint8_t, Reader&) {});
        while (host.build_packet(now, pkt))
            guest.on_packet(pkt.data(), pkt.size(), now, [&](uint8_t t, Reader&) { got_welcome += t == MSG_WELCOME; });
    }
    printf("  welcome delivered=%d host pending=%zu\n", got_welcome, host.pending_reliable());
    CHECK(got_welcome == 1);
    CHECK(host.pending_reliable() == 0);
}

// BUG-0053: the sender's 32-bit millisecond clock wraps after 49.7 days: every later snapshot was
// "older" than the last one and the puppet froze
static void test_interp_wrap()
{
    printf("snapshot interpolation across the sender's clock wrap (BUG-0053)\n");
    SnapshotBuffer b;
    PlayerState s;
    s.time_ms = 0xFFFFFF00u;
    s.pos = {1, 0, 0};
    b.push(s, 100.0);
    s.time_ms = 0x00000100u; // 512 ms later, after the wrap
    s.pos = {5, 0, 0};
    b.push(s, 100.5);
    PlayerState out;
    CHECK(b.sample(101.0, out));
    printf("  x=%g (5 expected)\n", out.pos.x);
    CHECK(out.pos.x > 4);
    CHECK(b.age(101.0) < 1.0);
    // an older snapshot after the wrap is still dropped, the NPC spawn's time 0 is older than any
    s.time_ms = 0xFFFFFF80u;
    s.pos = {-50, 0, 0};
    b.push(s, 100.6);
    CHECK(b.sample(101.0, out) && out.pos.x > 4);
    SnapshotBuffer n;
    s.time_ms = 0;
    s.pos = {0, 0, 0};
    n.push(s, 10.0);
    s.time_ms = 0x90000000u; // a host up for 28 days
    s.pos = {7, 0, 0};
    n.push(s, 10.05);
    CHECK(n.sample(11.0, out) && out.pos.x > 6);
}

// BUG-0047: a 5-byte record with the 4-byte-size flag read one byte past the buffer (ASan in
// test-asan); it is rejected now
static void test_refpack_short()
{
    printf("RefPack: a 5-byte record with a 4-byte size (BUG-0047)\n");
    uint8_t* p = new uint8_t[5]{0x90, 0xFB, 0, 0, 0};
    std::vector<uint8_t> out;
    CHECK(!dbpf::refpack_decode(p, 5, out));
    delete[] p;
}

// BUG-0039: answers with a new port each time grew the LAN game list for ever
static void test_dbbf_wrap()
{
    printf("DBPF: a DBBF index offset near 2^64 is rejected, not read before the file (BUG-0208)\n");
    std::vector<uint8_t> f(96, 0);
    memcpy(f.data(), "DBBF", 4);
    f[0x24] = 1;                         // one entry
    f[0x28] = 4;                         // index size 4
    memset(f.data() + 0x38, 0xFF, 8);    // index offset 2^64 - 1: offset + size wraps to 3
    dbpf::Package p;
    CHECK(!p.load(f));
    // an entry whose offset wraps the same way rejects the package (NET-07)
    std::vector<uint8_t> g(96, 0);
    memcpy(g.data(), "DBBF", 4);
    g[0x24] = 1;
    g[0x28] = 4 + 4 + 4 + 4 + 8 + 12;    // flags, type, group, instance, u64 offset, size/usize/flags
    g[0x38] = 96;
    std::vector<uint8_t> idx(g[0x28], 0);
    memset(idx.data() + 16, 0xFF, 8);    // the entry's offset: 2^64 - 1
    idx[24] = 8;                         // size 8
    g.insert(g.end(), idx.begin(), idx.end());
    CHECK(!p.load(g) && p.entries().empty());
}

static void test_discovery_prune()
{
    printf("LAN game list: pruned and capped (BUG-0039)\n");
    Discovery d;
    CHECK(d.start());
    // no query targets: a real game of a lab lane on this machine would answer a loopback query
    // and stay in the list past the prune (seen in make test while lanes were running)
    d.targets = {};
    // what update() does with each answer datagram (64 per frame at most)
    uint32_t now = 100000;
    for (int i = 0; i < 500; i++) {
        DiscoverReply rep;
        rep.port = (uint16_t)(1000 + i);
        rep.name = std::string(255, 'x');
        rep.info = "fake";
        d.on_reply(Endpoint{0x0100000A, 0}, rep, now + i / 64);
    }
    d.update(now + 10);
    printf("  after 500 fake answers: kept %zu, listed %zu\n", d.stored(), d.games(now + 10).size());
    CHECK(d.stored() <= Discovery::kMaxGames);
    d.update(now + 6000);
    CHECK(d.stored() == 0);
    CHECK(d.games(now + 6000).empty());
}

// BUG-0210: a host on the network twice (cable and Wi-Fi) answers a broadcast query from both
// addresses: one game in the list, not two; two hosts that look alike stay two
static void test_discovery_dedup()
{
    printf("LAN game list: one host with two addresses is one game (BUG-0210)\n");
    Discovery d;
    CHECK(d.start());
    d.targets = {};
    auto rep = [](uint32_t id, bool has_id = true) {
        DiscoverReply r;
        r.port = kDefaultPort;
        r.name = "Alice";
        r.players = 2;
        r.max_players = 4;
        r.info = "Space - Madas";
        r.has_id = has_id;
        r.host_id = id;
        return r;
    };
    // what goes over the wire: the id survives a write and a read
    {
        Writer w;
        rep(0xA11CE).write(w);
        Reader r(w.data.data(), w.size());
        DiscoverReply x;
        CHECK(x.read(r) && x.has_id && x.host_id == 0xA11CE && r.left() == 0);
        Writer w0; // an older host's answer (no id)
        DiscoverReply o = rep(0, false);
        o.write(w0);
        Reader r0(w0.data.data(), w0.size());
        CHECK(x.read(r0) && !x.has_id && x.name == "Alice");
    }
    const Endpoint wired{0x7101A8C0, 0}, wifi{0x8A01A8C0, 0}; // 192.168.1.113 / .138
    uint32_t now = 50000;
    for (int i = 0; i < 6; i++) { // a few query rounds, both addresses answer each
        d.on_reply(wired, rep(0xA11CE), now + i * 1500);
        d.on_reply(wifi, rep(0xA11CE), now + i * 1500 + 1);
    }
    now += 6 * 1500;
    auto g = d.games(now);
    printf("  one host, two addresses: listed %zu\n", g.size());
    CHECK(g.size() == 1);
    CHECK(!g.empty() && g[0].host.ip == wired.ip && g[0].host.port == kDefaultPort); // stays on the first
    // the wired cable is pulled: after a few seconds the entry shows the address that answers
    for (int i = 0; i < 4; i++)
        d.on_reply(wifi, rep(0xA11CE), now + i * 1500);
    now += 4 * 1500;
    g = d.games(now);
    CHECK(g.size() == 1 && g[0].host.ip == wifi.ip);
    // another host of the same name, port and stage (another game id): its own row
    d.on_reply(Endpoint{0x0A01A8C0, 0}, rep(0xB0B), now);
    CHECK(d.games(now).size() == 2);
    // older hosts (no id) on two addresses: as before, two rows (nothing tells them apart)
    Discovery o;
    CHECK(o.start());
    o.targets = {};
    o.on_reply(wired, rep(0, false), now);
    o.on_reply(wifi, rep(0, false), now);
    CHECK(o.games(now).size() == 2);
    // the loopback rule stays: loopback then LAN of one host is one row with the LAN address
    Discovery l;
    CHECK(l.start());
    l.targets = {};
    l.on_reply(Endpoint{0x0100007F, 0}, rep(7), now);
    l.on_reply(wired, rep(7), now);
    l.on_reply(wifi, rep(7), now);
    g = l.games(now);
    CHECK(g.size() == 1 && g[0].host.ip == wired.ip);
}

// BUG-0138: a pasted address with spaces around it, the whole hint line, a wrong port
static void test_address_parse()
{
    printf("host address parsing (BUG-0138)\n");
    struct Case {
        const char* in;
        bool ok;
        uint16_t port;
    } cases[] = {{" 192.168.1.5:47810", true, 47810},
                 {"\t192.168.1.5:47811\r\n", true, 47811},
                 {"192.168.1.5:47810,  10.0.0.2:47810", true, 47810},
                 {"192.168.1.5", true, kDefaultPort},
                 {"192.168.1.5:", false, 0},
                 {"192.168.1.5:abc", false, 0},
                 {"192.168.1.5:99999", false, 0},
                 {"192.168.1.5:0", false, 0},
                 {"192.168.1.5:-1", false, 0},
                 {":47810", false, 0}};
    for (auto& c : cases) {
        Endpoint e;
        std::string err;
        bool ok = Endpoint::parse(c.in, kDefaultPort, e, err);
        bool good = ok == c.ok && (!ok || (e.port == c.port && e.str().rfind("192.168.1.5:", 0) == 0));
        if (!good)
            printf("  '%s': ok=%d port=%u err='%s'\n", c.in, ok, e.port, err.c_str());
        CHECK(good);
        if (!ok && strchr(c.in, ':') && c.in[0] != ':')
            CHECK(err.find("port") != std::string::npos);
    }
}

// BUG-0204: joining by host name looked the name up inside the click (the game's main thread): a
// slow name server stopped the frames. The fake lookup takes 1.5 s like a name server that hangs.
static bool slow_lookup(const std::string& host, uint32_t& ip)
{
    std::this_thread::sleep_for(std::chrono::milliseconds(1500));
    if (host != "slowhost")
        return false;
    ip = htonl(0x7F000001);
    return true;
}

static void test_join_by_name()
{
    printf("join by host name does not wait for the name server (BUG-0204)\n");
    LookupFn saved = g_lookup;
    g_lookup = slow_lookup;
    Session host, cli;
    host.build = cli.build = 0x922af7c7;
    bool connected = false;
    std::string disc;
    cli.cb.connected = [&] { connected = true; };
    cli.cb.disconnected = [&](const std::string& w) { disc = w; };
    std::string err;
    CHECK(host.host(0, "host-alice", err));
    auto t0 = std::chrono::steady_clock::now();
    CHECK(cli.join("slowhost:" + std::to_string(host.port()), "guest-bob", err));
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    printf("  join() returned after %lld ms\n", (long long)ms);
    CHECK(ms < 300); // the frame is not held
    for (int i = 0; i < 80 && !connected; i++)
        pump(host, cli, 50);
    CHECK(connected);
    CHECK(cli.host_address() == "127.0.0.1:" + std::to_string(host.port()));
    // a name that does not resolve: the error arrives through disconnected, the frame never waits
    Session bad;
    t0 = std::chrono::steady_clock::now();
    bool started = bad.join("nohost:47810", "x", err);
    ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    CHECK(ms < 300);
    if (started) {
        bad.cb.disconnected = [&](const std::string& w) { disc = w; };
        for (int i = 0; i < 80 && bad.role() != Role::None; i++) {
            bad.update();
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
        }
    } else
        disc = err;
    CHECK(bad.role() == Role::None);
    CHECK(disc.find("cannot resolve nohost") != std::string::npos);
    // leaving while the lookup still runs: the worker finishes alone
    Session gone;
    CHECK(gone.join("slowhost:47810", "y", err));
    gone.leave("user");
    CHECK(!gone.resolving());
    std::this_thread::sleep_for(std::chrono::milliseconds(1700));
    g_lookup = saved;
}

// BUG-0094: the setup used the first SporeCoop-*.pack the file system listed (NTFS: by name, so
// 0.10.0 before 0.11.0 and 0.9.0)
static void test_pick_pack()
{
    printf("setup: the newest local pack (BUG-0094)\n");
    CHECK(upd::pack_version_of("SporeCoop-0.11.0.pack") == "0.11.0");
    CHECK(upd::pack_version_of("C:\\x\\sporecoop-0.7.2.4.PACK") == "0.7.2.4");
    CHECK(upd::pack_version_of("SporeCoop-.pack").empty());
    CHECK(upd::pack_version_of("SporeCoop-beta.pack").empty());
    CHECK(upd::pick_pack({"SporeCoop-0.10.0.pack", "SporeCoop-0.11.0.pack", "SporeCoop-0.9.0.pack"}) ==
          "SporeCoop-0.11.0.pack");
    CHECK(upd::pick_pack({"SporeCoop-x.pack", "SporeCoop-0.8.1.pack", "SporeCoop-0.8.0.10.pack"}) ==
          "SporeCoop-0.8.1.pack");
    CHECK(upd::pick_pack({}).empty());
}

// ---- support diagnostics (net/diagmsg.h, docs/REPORTING.md#reporting-support) ----
static void test_diag_messages()
{
    printf("diag: clock, mark and digest messages round trip; a bad digest is refused\n");
    namespace dg = net::diag;
    Writer w;
    dg::ClockReq q{7, 123.25};
    q.write(w);
    Reader r(w.data.data(), w.size());
    CHECK(r.u8() == dg::kClockReq);
    dg::ClockReq q2;
    CHECK(q2.read(r) && q2.seq == 7 && q2.t_local == 123.25);
    Writer wa;
    dg::ClockAns a{7, 123.25, 4567.5};
    a.write(wa);
    Reader ra(wa.data.data(), wa.size());
    dg::ClockAns a2;
    CHECK(ra.u8() == dg::kClockAns && a2.read(ra) && a2.t_echo == 123.25 && a2.t_session == 4567.5);
    // a mark: the text is cut at 200 bytes between two characters
    dg::Mark m;
    m.origin = 2;
    m.t_session = 99.125;
    m.name = "Bob";
    while (m.text.size() < 400)
        m.text += "\xd0\x96";
    Writer wm;
    m.write(wm);
    Reader rm(wm.data.data(), wm.size());
    dg::Mark m2;
    CHECK(rm.u8() == dg::kMark && m2.read(rm) && m2.origin == 2 && m2.t_session == 99.125 && m2.name == "Bob");
    CHECK(m2.text.size() <= dg::kMarkTextMax && m2.text.size() >= dg::kMarkTextMax - 1 && utf8::valid(m2.text));
    // a digest
    dg::Digest d;
    d.seq = 5;
    d.self = 1;
    d.mode = 0x1654C00;
    d.world = 0xABCD;
    d.vote = 1;
    d.vote_editor = 0x1234;
    d.totals = {{dg::kTotalCellFood, 42}};
    d.entries = {{dg::make_key('p', 1), 1, 2, 3}, {dg::make_key('c', 77), 4, 5, 6}};
    d.out = {2, 3};
    Writer wd;
    d.write(wd);
    Reader rd(wd.data.data(), wd.size());
    dg::Digest d2;
    CHECK(rd.u8() == dg::kDigest && d2.read(rd) && d2.seq == 5 && d2.self == 1 && d2.world == 0xABCD && d2.vote == 1);
    CHECK(d2.totals.size() == 1 && d2.totals[0].second == 42 && d2.entries.size() == 2 && d2.entries[1].z == 6 && d2.out.size() == 2 && d2.out[1] == 3);
    CHECK(d2.scale == 0); // BUG-0606: not in Cell
    d.scale = 1.5f;
    Writer ws;
    d.write(ws);
    Reader rs(ws.data.data(), ws.size());
    dg::Digest d4;
    CHECK(rs.u8() == dg::kDigest && d4.read(rs) && d4.scale == 1.5f && d4.out.size() == 2);
    CHECK(d4.stands == 0);
    d.stands = 1; // BUG-1339: the sender's game stands
    Writer wp;
    d.write(wp);
    Reader rp(wp.data.data(), wp.size());
    dg::Digest d6;
    CHECK(rp.u8() == dg::kDigest && d6.read(rp) && d6.stands == 1 && d6.scale == 1.5f && d6.out.size() == 2);
    Writer wq; // a 0.7.16 sender before BUG-1339 (no stands byte) reads 0
    d.write(wq);
    wq.data.resize(wq.data.size() - 1);
    Reader rq(wq.data.data(), wq.size());
    dg::Digest d7;
    CHECK(rq.u8() == dg::kDigest && d7.read(rq) && d7.stands == 0 && d7.scale == 1.5f);
    d.stands = 0;
    Writer wo; // an older sender's digest (no scale, no agl trailer, no stands byte at the end) reads scale 0
    d.write(wo);
    wo.data.resize(wo.data.size() - 4 - 2 - 1);
    Reader ro(wo.data.data(), wo.size());
    dg::Digest d5;
    CHECK(ro.u8() == dg::kDigest && d5.read(ro) && d5.scale == 0 && d5.out.size() == 2);
    d.scale = 0;
    CHECK(dg::parse_key("c77") == dg::make_key('c', 77) && dg::parse_key("p") == 0 && dg::parse_key("x1y") == 0);
    CHECK(dg::key_text(dg::make_key('n', 12)) == "n12");
    // a digest that claims more entries than it has
    Writer wb;
    d.write(wb);
    wb.data.resize(wb.data.size() - 11);
    Reader rb(wb.data.data(), wb.size());
    rb.u8();
    dg::Digest d3;
    CHECK(!d3.read(rb));
}

static void test_diag_clock()
{
    printf("diag: the session clock takes the sample with the shortest round trip\n");
    namespace dg = net::diag;
    dg::ClockSync c;
    CHECK(!c.valid());
    // the host's session clock is local + 1000; one way delays differ per sample
    double true_off = 1000;
    struct S {
        double up, down;
    } s[] = {{0.050, 0.010}, {0.004, 0.004}, {0.030, 0.090}, {0.002, 0.003}, {0.200, 0.010}};
    double t = 10;
    for (auto& x : s) {
        double host = t + x.up + true_off;
        c.add(t, t + x.up + x.down, host);
        t += 1;
    }
    CHECK(c.valid() && c.samples() == 5);
    CHECK(std::fabs(c.offset() - true_off) < 0.001); // the 5 ms sample: error <= 0.5 ms
    CHECK(std::fabs(c.rtt() - 0.005) < 1e-9);
    c.add(20, 19, 5); // an answer before the request: refused
    c.add(20, 30, 5); // 10 s round trip: stale
    CHECK(c.samples() == 5);
    for (int i = 0; i < 20; i++)
        c.add(100 + i, 100.5 + i, 100.25 + i + 7);
    CHECK(c.samples() == dg::ClockSync::kKeep && std::fabs(c.offset() - 7) < 1e-9); // old samples aged out
}

// BUG-1216 (sync.npc_agl): NPCs compared by their heights over each game's own terrain
static void test_diag_npc_agl()
{
    printf("diag: NPCs are compared at their heights over each game's own ground (BUG-1216)\n");
    namespace dg = net::diag;
    const bool kFix = !SPORECOOP_TEST_NOFIX && !g_nofix;
    // the agl trailer: NPC entries only, an older sender's digest has none
    dg::Digest d;
    d.mode = 0x1654C02;
    d.world = 7;
    d.entries = {{dg::make_key('p', 0), 1, 2, 3, 0.5f}, {dg::make_key('n', 4), 500, 0, 0, -10.47f}, {dg::make_key('n', 5), 0, 500, 0}};
    Writer w;
    d.write(w);
    Reader r(w.data.data(), w.size());
    dg::Digest d2;
    CHECK(r.u8() == dg::kDigest && d2.read(r) && d2.entries.size() == 3);
    CHECK(!dg::entry_agl_known(d2.entries[0].agl) && std::fabs(d2.entries[1].agl + 10.47f) < 0.006f && !dg::entry_agl_known(d2.entries[2].agl));
    Writer wo;
    d.write(wo);
    wo.data.resize(wo.data.size() - 2 - 4); // (one trailer entry: index + cm)
    Reader ro(wo.data.data(), wo.size());
    dg::Digest d3;
    CHECK(ro.u8() == dg::kDigest && d3.read(ro) && !dg::entry_agl_known(d3.entries[1].agl) && d3.scale == 0);
    // the host's NPC on its ground at radius 500, the guest's terrain 10.47 m higher there: its proxy on its own ground
    dg::Digest h, g;
    h.mode = g.mode = 0x1654C02;
    h.world = g.world = 7;
    g.self = 1;
    h.entries = {{dg::make_key('n', 1), 500, 0, 0, 0.f}, {dg::make_key('n', 2), 0, 500, 0, 0.f}, {dg::make_key('n', 3), 0, 0, 500, 0.f},
                 {dg::make_key('n', 6), -500, 0, 0, 0.f}};
    g.entries = {{dg::make_key('n', 1), 510.47f, 0, 0, 0.f},  // on the guest's higher ground: the same place to a player
                 {dg::make_key('n', 2), 0, 509.f, 0, 9.f},    // 9 m in the air on the guest (BUG-1216 kind B)
                 {dg::make_key('n', 3), 10.f, 0, 500, 0.f},   // 10 m to the side
                 {dg::make_key('n', 6), -500, 0, 0}};         // an older guest: no height, absolute
    dg::Limits lim;
    lim.npc_missing = false;
    lim.npc_agl = kFix;
    std::set<std::string> ids;
    for (auto& i : dg::compare(h, g, lim).issues)
        ids.insert(i.id);
    CHECK(!ids.count("pos:n1")); // fails with --nofix: the terrain difference was "n apart"
    CHECK(ids.count("pos:n2") && ids.count("pos:n3") && !ids.count("pos:n6") && ids.size() == 2 + (kFix ? 0 : 1));
    // the final check's n406 (lab 20261116-025154 campaign_tc2, s 1363): the host's at agl 0.00, Carol's copy on its
    // own ground (agl 0.00, want_agl -10.47) 8.9 m apart absolutely, 1.7 m along the ground
    {
        dg::Entry hn{dg::make_key('n', 406), 503.7f, -63.3f, 73.3f, 0.f}, gn{dg::make_key('n', 406), 512.5f, -62.9f, 74.0f, 0.f};
        CHECK(dg::dist(hn, gn) > 8.5f && dg::agl_dist(hn, gn) < 2.f);
    }
    // an NPC on the guest under its ground by as much as it is over it on the host: apart by the difference
    g.entries[0].agl = -5.f;
    h.entries[0].agl = 4.f;
    CHECK(std::fabs(dg::agl_dist(h.entries[0], g.entries[0]) - 9.f) < 0.01f);
}

static void test_diag_terrain_diff()
{
    printf("diag: absolute ground height check under matched NPCs (BUG-1537)\n");
    namespace dg = net::diag;
    dg::Digest h, g;
    h.mode = g.mode = 0x1654C01;
    h.world = g.world = 99;
    g.self = 1;
    // Matched NPC on guest terrain 2.35 m lower (agl identical -> BUG-1216 compare says OK, terrain_diff flags it)
    h.entries = {{dg::make_key('n', 1), 506.80f, 0, 0, 0.f}, {dg::make_key('n', 2), 0, 502.30f, 0, 0.f},
                 {dg::make_key('n', 3), 0, 0, 505.00f, 0.f}};
    g.entries = {{dg::make_key('n', 1), 504.45f, 0, 0, 0.f},   // -2.35 m drop
                 {dg::make_key('n', 2), 0, 502.40f, 0, 0.f},   // +0.10 m match
                 {dg::make_key('n', 3), 25.f, 0, 500.0f, 0.f}}; // far apart horizontally -> ignored
    dg::Limits lim;
    lim.npc_agl = true;
    CHECK(dg::compare(h, g, lim).issues.size() == 1); // only n3 (25 m sideways), n1 is hidden by agl
    dg::TerrainDiff td = dg::terrain_diff(h, g, lim);
    CHECK(td.count == 2);
    CHECK(td.key == dg::make_key('n', 1));
    CHECK(std::fabs(td.signed_max + 2.35f) < 0.01f && std::fabs(td.max_abs - 2.35f) < 0.01f);
    CHECK(std::fabs(td.host_ground - 506.80f) < 0.01f && std::fabs(td.guest_ground - 504.45f) < 0.01f);
}

static void test_diag_compare()
{
    printf("diag: the sync-check compares stage, players, totals and objects; lasting differences only\n");
    namespace dg = net::diag;
    dg::Digest h, g;
    h.mode = g.mode = 0x1654C01;
    h.world = g.world = 0x42;
    h.self = 0;
    g.self = 1;
    h.totals = {{dg::kTotalDna, 100}};
    g.totals = {{dg::kTotalDna, 100.2f}};
    h.entries = {{dg::make_key('p', 0), 0, 0, 0}, {dg::make_key('p', 1), 50, 0, 0}, {dg::make_key('n', 1), 10, 0, 0},
                 {dg::make_key('n', 2), 500, 0, 0}, {dg::make_key('c', 3), 1, 1, 1}};
    g.entries = {{dg::make_key('p', 0), 2, 0, 0}, {dg::make_key('p', 1), 51, 0, 0}, {dg::make_key('n', 1), 11, 0, 0},
                 {dg::make_key('c', 3), 1, 1, 2}};
    dg::Compared c = dg::compare(h, g);
    // n2 is 450 m from the guest: never sent to it, not missing
    CHECK(!c.other_place && c.issues.empty() && c.objects == 4);
    // differences
    g.entries.push_back({dg::make_key('n', 9), 0, 0, 0});  // a ghost on the guest
    h.entries.push_back({dg::make_key('n', 4), 60, 0, 0}); // near the guest, missing there
    h.entries.push_back({dg::make_key('c', 5), 0, 0, 0});  // a cell the guest lacks
    h.entries.push_back({dg::make_key('c', 6), 300, 0, 0}); // around another player, 250 m away (BUG-0298)
    g.entries[2].x = 40;                                   // n1 30 m off
    g.totals[0].second = 80;
    g.vote = 1;
    c = dg::compare(h, g);
    std::set<std::string> ids;
    for (auto& i : c.issues)
        ids.insert(i.id);
    CHECK(ids.count("extra:n9") && ids.count("missing:n4") && ids.count("missing:c5") && ids.count("pos:n1"));
    CHECK(ids.count("total:1") && ids.count("vote") && !ids.count("missing:n2") && ids.size() == 6);
    {   // a guest is sent only its nearest lim.cell_sent cells (BUG-0295): the others are not missing
        dg::Limits few;
        few.cell_sent = 0;
        bool c5 = false;
        for (auto& i : dg::compare(h, g, few).issues)
            c5 |= i.id == "missing:c5";
        CHECK(!c5);
    }
    {   // BUG-0379: in a crowded pool the cells near rank 900 depend on the centre the host used
        dg::Digest hc, gc;
        hc.mode = gc.mode = 0x1654C00;
        hc.world = gc.world = 7;
        gc.self = 1;
        hc.entries.push_back({dg::make_key('p', 1), 0, 0, 0});
        gc.entries.push_back({dg::make_key('p', 1), 0, 0, 0});
        for (uint32_t i = 0; i < 1000; i++)
            hc.entries.push_back({dg::make_key('c', 100 + i), 0.05f * (float)i, 0, 0});
        for (uint32_t i = 0; i < 906; i++) // the host's 900 picked a little off: 897-899 not sent, 900-905 sent
            if (i < 897 || i >= 900)
                gc.entries.push_back({dg::make_key('c', 100 + i), 0.05f * (float)i, 0, 0});
        auto missing = [&](const dg::Limits& l) {
            int n = 0;
            for (auto& i : dg::compare(hc, gc, l).issues)
                n += i.cat == "missing";
            return n;
        };
        dg::Limits old;
        old.cell_sure = 1.f;
        CHECK(missing(dg::Limits{}) == 0 && missing(old) == 3);
        gc.entries.erase(gc.entries.begin() + 10); // a near cell the guest lacks: missing either way
        CHECK(missing(dg::Limits{}) == 1 && missing(old) == 4);
    }
    {   // BUG-0379: a guest total the host had a moment before it asked is no difference (sent late)
        std::vector<std::pair<uint8_t, float>> recent = {{dg::kTotalDna, 90}, {dg::kTotalDna, 80}};
        bool dna = false;
        for (auto& i : dg::compare(h, g, {}, &recent).issues)
            dna |= i.id == "total:1";
        CHECK(!dna);
        recent = {{dg::kTotalDna, 90}, {dg::kTotalCellFood, 80}}; // another total's value does not count
        dna = false;
        for (auto& i : dg::compare(h, g, {}, &recent).issues)
            dna |= i.id == "total:1";
        CHECK(dna);
    }
    {   // BUG-0430: what the windows let through is late only when the host left that value a while ago, or the
        // missing cells stood in the band at the check before; the normal lag of a changing value is not
        dg::Digest gl = g;
        gl.entries.erase(std::remove_if(gl.entries.begin(), gl.entries.end(),
                                        [](const dg::Entry& e) { return e.key == dg::make_key('n', 9); }),
                         gl.entries.end());
        // a steadily rising total (host 100, guest 80 = one update back, still among the last moment's values)
        std::vector<std::pair<uint8_t, float>> recent = {{dg::kTotalDna, 70}, {dg::kTotalDna, 80}, {dg::kTotalDna, 90}};
        std::vector<std::pair<uint8_t, float>> fresh = {{dg::kTotalDna, 80}, {dg::kTotalDna, 90}};
        auto no_total = [](const dg::Compared& x) {
            return std::none_of(x.issues.begin(), x.issues.end(), [](const dg::Issue& i) { return i.cat == "total"; });
        };
        dg::Compared rising = dg::compare(h, gl, {}, &recent, {&fresh, nullptr});
        CHECK(no_total(rising) && rising.late_totals == 0 && !rising.late());
        // the host went 80 -> 100 2 s ago and stood still; the guest still shows 80: late
        std::vector<std::pair<uint8_t, float>> stood = {{dg::kTotalDna, 100}};
        dg::Compared lc = dg::compare(h, gl, {}, &recent, {&stood, nullptr});
        CHECK(no_total(lc) && lc.late_totals == 1 && lc.late());
        CHECK(dg::compare(h, gl, {}, &recent).late_totals == 0); // no Late: never late (the switch off)
        dg::Compared on_time = dg::compare(h, h);
        CHECK(on_time.late_totals == 0 && !on_time.late());
        int run = 0;
        CHECK(!dg::late_streak(run, lc) && !dg::late_streak(run, lc) && dg::late_streak(run, lc) && run == 3);
        CHECK(!dg::late_streak(run, on_time) && run == 0); // one check in time ends the streak
        CHECK(!dg::late_streak(run, lc) && run == 1);
        // cells: the band between the sure 80 % and the sent part
        dg::Digest hc, gc;
        hc.mode = gc.mode = 0x1654C00;
        hc.world = gc.world = 7;
        gc.self = 1;
        hc.entries.push_back({dg::make_key('p', 1), 0, 0, 0});
        gc.entries.push_back({dg::make_key('p', 1), 0, 0, 0});
        for (uint32_t i = 0; i < 1000; i++)
            hc.entries.push_back({dg::make_key('c', 100 + i), 0.05f * (float)i, 0, 0});
        auto band = [&](uint32_t lacking, const std::set<uint32_t>* steady) {
            dg::Digest gx = gc;
            for (uint32_t i = 0; i < 900 - lacking; i++)
                gx.entries.push_back({dg::make_key('c', 100 + i), 0.05f * (float)i, 0, 0});
            return dg::compare(hc, gx, {}, nullptr, {nullptr, steady});
        };
        dg::Compared first = band(40, nullptr); // the first check: nothing to compare the band with
        CHECK(first.late_band == 180 && first.band.size() == 180 && first.late_cells == 0 && !first.late() && first.issues.empty());
        std::set<uint32_t> changed; // the host's set changed: none of the missing ones stood in the band
        dg::Compared moving = band(40, &changed);
        CHECK(moving.late_cells == 0 && !moving.late());
        dg::Compared few = band(3, &first.band), many = band(40, &first.band);
        CHECK(few.late_cells == 3 && !few.late() && few.issues.empty());
        CHECK(many.late_cells == 40 && many.late() && many.issues.empty());
    }
    std::string t = dg::describe(c.issues);
    printf("  %s\n", t.c_str());
    CHECK(t.find("n: 1 missing on the guest (n4)") != std::string::npos && t.find("n: 1 apart (n1 30.0)") != std::string::npos);
    CHECK(t.find("dna: host 100.0, guest 80.0") != std::string::npos);
    // a recheck: only what is still there counts
    dg::Digest g2 = g;
    g2.totals[0].second = 100;
    g2.vote = 0;
    g2.entries.pop_back(); // the ghost is gone
    auto lasting = dg::persistent(c.issues, dg::compare(h, g2).issues);
    CHECK(lasting.size() == 3); // missing n4, missing c5, pos n1
    // a player out of the world on one side (dead, respawning): its creature is not compared
    dg::Digest h3 = h, g3 = g2;
    h3.entries.erase(h3.entries.begin()); // the host has no own creature now (dead)...
    g3.entries.erase(g3.entries.begin()); // ...and the guest no puppet of it
    g3.entries.erase(g3.entries.begin()); // the guest's own creature is gone too, the host still shows it
    h3.out = {0};
    g3.out = {1};
    for (auto& i : dg::compare(h3, g3).issues)
        CHECK(i.key.empty() || i.key[0] != 'p');
    // RTS stages: NPCs are not sent per guest
    dg::Limits rts;
    rts.npc_missing = false;
    for (auto& i : dg::compare(h, g2, rts).issues)
        CHECK(i.id != "missing:n4");
    // no place on both (world 0, Space's galaxy view, BUG-0378): each game has only its own ship and
    // the host's ships are not mirrored there: players and ships are not compared, the rest is
    {
        dg::Digest h4, g4;
        h4.mode = g4.mode = 0x1654C05;
        h4.self = 0;
        g4.self = 1;
        h4.entries = {{dg::make_key('p', 0), 0, 0, 0}, {dg::make_key('s', 1), 9, 0, 0}};
        g4.entries = {{dg::make_key('p', 1), 300, 0, 0}};
        dg::Limits none;
        none.no_place = true;
        CHECK(dg::compare(h4, g4).issues.size() == 3); // the old check: p0 missing, s1 missing, p1 extra
        CHECK(dg::compare(h4, g4, none).issues.empty());
        h4.totals = {{dg::kTotalDna, 100}};
        g4.totals = {{dg::kTotalDna, 50}};
        CHECK(dg::compare(h4, g4, none).issues.size() == 1); // totals still are
    }
    {   // a fast ship's lag allowance (BUG-0378): 22 m apart, flying 90 m/s with ~0.25 s between the reads
        dg::Digest h5, g5;
        h5.mode = g5.mode = 0x1654C05;
        h5.world = g5.world = 0x40AE3044;
        g5.self = 1;
        h5.entries = {{dg::make_key('p', 0), 0, 0, 700}, {dg::make_key('p', 1), 100, 0, 700}};
        g5.entries = {{dg::make_key('p', 0), 22, 0, 700}, {dg::make_key('p', 1), 100, 0, 700}};
        CHECK(dg::compare(h5, g5).issues.size() == 1); // the fixed 10 m
        dg::Limits fast;
        fast.slack[dg::make_key('p', 0)] = 90 * 0.25f;
        CHECK(dg::compare(h5, g5, fast).issues.empty());
        g5.entries[0].x = 60; // far beyond its lag: still a difference
        CHECK(dg::compare(h5, g5, fast).issues.size() == 1);
    }
    {   // BUG-0547: the host's own path: a ship that flew 200 m/s and stopped 0.2 s ago
        std::deque<dg::PathPoint> path;
        for (int i = 0; i <= 60; i++) // 1 s at 60 fps: 0.8 s at 200 m/s along x, then standing at x = 160
            path.push_back({i / 60.0, (float)std::min(i / 60.0 * 200.0, 160.0), 0, 700});
        dg::PathHit h = dg::path_distance(path, 110, 3, 700, 0.0); // the copy 50 m behind, 3 m to the side
        CHECK(std::fabs(h.d - 3) < 0.01f && std::fabs(h.lag - (1.0f - 0.55f)) < 0.02f);
        h = dg::path_distance(path, 110, 3, 700, 0.9); // only the last 0.1 s (standing): 50 m off
        CHECK(h.d > 49 && h.d < 51);
        h = dg::path_distance(path, 160, 40, 700, 0.0); // beside the path: still far
        CHECK(h.d > 39);
        CHECK(dg::path_distance({}, 0, 0, 0, 0).d > 1e20f);
    }
    // another stage: nothing compared
    g2.mode = 0x1654C00;
    c = dg::compare(h, g2);
    CHECK(c.other_place && c.issues.size() == 1 && c.objects == 0);
}

// MSG_DIAG between new and old games: an older SporeCoop gets an unknown message type (its handler
// ignores it) and the session goes on; a mark of a guest is relayed by the host to the other guest
// BUG-1310: own DNA per player (WP-D): the host compares a guest with its own wallet against the host's record of it and
// the bars with each other; a guest without one against the host's DNA, bars not compared (the shared pool as before)
static void test_diag_own_dna()
{
    printf("diag: own DNA: a guest's DNA against the host's record of its wallet, the bar the party's (BUG-1310)\n");
    namespace dg = net::diag;
    auto make = [](float hd, float hb, float gd, float gb, dg::Digest& h, dg::Digest& g) {
        h = {};
        g = {};
        h.mode = g.mode = 0x1654C01;
        h.world = g.world = 0x42;
        g.self = 1;
        h.totals = {{dg::kTotalDna, hd}, {dg::kTotalBar, hb}};
        g.totals = {{dg::kTotalDna, gd}, {dg::kTotalBar, gb}};
    };
    auto ids = [](const dg::Compared& c) {
        std::string o;
        for (auto& i : c.issues)
            o += i.id + " ";
        return o;
    };
    dg::Digest h, g;
    make(150, 150, 120, 150, h, g); // own: the guest spent 30, its wallet 120
    dg::own_dna_view(h, g, true, 120);
    CHECK(ids(dg::compare(h, g)).empty());
    make(150, 150, 120, 150, h, g); // the same guest compared with the host's DNA (the switch off): a dna MISMATCH
    dg::own_dna_view(h, g, false, 0);
    CHECK(ids(dg::compare(h, g)) == "total:1 ");
    make(150, 150, 150, 150, h, g); // own wallet 120, the guest shows the host's 150: an own dna MISMATCH
    dg::own_dna_view(h, g, true, 120);
    CHECK(ids(dg::compare(h, g)) == "total:4 " && dg::total_name(dg::kTotalDnaOwn) == std::string("own dna"));
    make(150, 150, 120, 180, h, g); // own, the guest's bar ahead of the party's: a bar MISMATCH
    dg::own_dna_view(h, g, true, 120);
    CHECK(ids(dg::compare(h, g)) == "total:3 ");
    make(150, 150, 150, 180, h, g); // shared pool: the bar is not compared (an older guest's bar)
    dg::own_dna_view(h, g, false, 0);
    CHECK(ids(dg::compare(h, g)).empty());
    {   // the wallet's recent values are the late window of an own total (a guest a moment behind)
        make(150, 150, 140, 150, h, g);
        dg::own_dna_view(h, g, true, 120);
        std::vector<std::pair<uint8_t, float>> recent = {{dg::kTotalDnaOwn, 140}};
        CHECK(ids(dg::compare(h, g, {}, &recent)).empty());
        recent = {{dg::kTotalDna, 140}}; // the host's own DNA of a moment ago is not that wallet
        CHECK(ids(dg::compare(h, g, {}, &recent)) == "total:4 ");
    }
    {   // an older guest (no bar in its digest) with its own wallet: the DNA only
        make(150, 150, 120, 0, h, g);
        g.totals.pop_back();
        dg::own_dna_view(h, g, true, 120);
        CHECK(ids(dg::compare(h, g)).empty());
    }
}

static void test_diag_session()
{
    printf("diag: MSG_DIAG relayed by the host, ignored by an older guest\n");
    namespace dg = net::diag;
    Session host, oldg, newg;
    host.build = oldg.build = newg.build = 0x922af7c7;
    oldg.send_caps = false;
    std::string err;
    CHECK(host.host(0, "Host", err));
    std::string addr = "127.0.0.1:" + std::to_string(host.port());
    int host_marks = 0, new_marks = 0, old_unknown = 0, old_chats = 0;
    // the host relays a mark like coop.cpp does (support::on_message)
    host.cb.custom = [&](uint8_t type, uint8_t from, Reader& r) {
        if (type != MSG_DIAG || r.u8() != dg::kMark)
            return;
        dg::Mark m;
        if (!m.read(r))
            return;
        host_marks++;
        m.origin = from;
        Writer w;
        m.write(w);
        host.broadcast_reliable(MSG_DIAG, w, from);
    };
    newg.cb.custom = [&](uint8_t type, uint8_t from, Reader& r) {
        dg::Mark m;
        if (type == MSG_DIAG && from == 0 && r.u8() == dg::kMark && m.read(r) && m.text == "only one can eat")
            new_marks++;
    };
    // an older SporeCoop: every type it does not know falls through (world::on_message ignores it)
    oldg.cb.custom = [&](uint8_t type, uint8_t, Reader&) { old_unknown += type == MSG_DIAG; };
    oldg.cb.chat = [&](uint8_t, const std::string& t) { old_chats += t == "still here"; };
    auto run = [&](int ms) {
        for (int i = 0; i < ms / 5; i++) {
            host.update();
            oldg.update();
            newg.update();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    };
    CHECK(oldg.join(addr, "Old", err));
    run(300);
    CHECK(newg.join(addr, "New", err));
    run(300);
    CHECK(oldg.connected() && newg.connected());
    // a guest's mark reaches the other guest through the host; one of the host reaches both
    dg::Mark m;
    m.name = "Old";
    m.text = "only one can eat";
    Writer w;
    m.write(w);
    oldg.send_reliable_to(0, MSG_DIAG, w); // a guest's mark: the host relays it to the other guest
    run(300);
    CHECK(host_marks == 1 && new_marks == 1);
    Writer wh;
    m.write(wh);
    host.broadcast_reliable(MSG_DIAG, wh);
    Writer wq;
    dg::ClockReq{1, 2.0}.write(wq);
    host.send_unreliable_to(oldg.my_id(), MSG_DIAG, wq);
    run(300);
    CHECK(old_unknown >= 1 && new_marks == 2);
    host.send_chat("still here"); // the old guest's session goes on
    run(300);
    CHECK(old_chats == 1 && oldg.connected() && newg.connected());
}

// the support statistics of a connection: bytes both ways, round trip samples, lost packets
static void test_diag_conn_stats()
{
    printf("diag: connection statistics (bytes, round trips, lost packets)\n");
    Connection a, b;
    std::vector<uint8_t> pkt;
    uint32_t now = 1000;
    auto deliver = [](uint8_t, Reader&) {};
    int dropped = 0;
    for (int i = 0; i < 200; i++) {
        Writer w;
        w.u32(i);
        a.send_unreliable(MSG_PLAYER_STATE, w);
        if (a.build_packet(now, pkt)) {
            if (i % 10 == 3) // 10 % of a's packets are lost on the way
                dropped++;
            else
                b.on_packet(pkt.data(), pkt.size(), now + 5, deliver);
        }
        if (b.build_packet(now + 5, pkt))
            a.on_packet(pkt.data(), pkt.size(), now + 10, deliver);
        now += 20;
    }
    printf("  sent %u bytes %llu, b got %llu, lost %u (dropped %d), rtt n=%u min %.0f max %.0f\n", a.stats.packets_sent,
           (unsigned long long)a.stats.bytes_sent, (unsigned long long)b.stats.bytes_recv, a.stats.lost, dropped,
           a.stats.rtt_n, a.stats.rtt_min, a.stats.rtt_max);
    CHECK(a.stats.bytes_sent > 200 * 30 && b.stats.bytes_recv < a.stats.bytes_sent && b.stats.bytes_recv > 0);
    CHECK(a.stats.lost + 4 >= (uint32_t)dropped && a.stats.lost <= (uint32_t)dropped); // the last kLostAfter packets are still open
    CHECK(a.stats.rtt_n > 100 && a.stats.rtt_min >= 10 && a.stats.rtt_max <= 30);
    a.stats.take_window();
    CHECK(a.stats.rtt_n == 0);
    // a bulk transfer outruns the acks (one ack per 200 packets, all received): nothing counts as lost
    Connection c, d;
    for (int i = 0; i < 2000; i++) {
        Writer w;
        w.u32(i);
        c.send_unreliable(MSG_PLAYER_STATE, w);
        if (c.build_packet(now, pkt))
            d.on_packet(pkt.data(), pkt.size(), now, deliver);
        if (i % 200 == 199 && d.build_packet(now + 300, pkt))
            c.on_packet(pkt.data(), pkt.size(), now + 1, deliver);
        now += 1;
    }
    printf("  bulk: sent %u, lost %u\n", c.stats.packets_sent, c.stats.lost);
    CHECK(c.stats.packets_sent > 1500 && c.stats.lost == 0);
}


// BUG-0559: a part's description and the most similar part (net/partprops)
static std::vector<uint8_t> part_prop(const std::vector<std::tuple<uint32_t, uint16_t, std::vector<uint8_t>>>& props)
{
    std::vector<uint8_t> d;
    auto be = [&](uint32_t v, int n) {
        for (int i = n - 1; i >= 0; i--)
            d.push_back((uint8_t)(v >> (8 * i)));
    };
    be((uint32_t)props.size(), 4);
    for (auto& [id, t, val] : props) {
        be(id, 4);
        be(t, 2);
        be(t == 0x39 ? 0x1C : t == 0x13 ? 0x0D : 0, 2);
        if (t == 0x39) { // an array of one bounding box
            be(1, 4);
            be(24, 4);
        } else if (t == 0x13) {
            be((uint32_t)val.size() / 2, 4);
        }
        d.insert(d.end(), val.begin(), val.end());
    }
    return d;
}

static std::vector<uint8_t> be_int(int v)
{
    return {(uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v};
}

static std::vector<uint8_t> box(float s)
{
    std::vector<uint8_t> b(24);
    float f[6] = {-s, -s, -s, s, s, s};
    memcpy(b.data(), f, 24);
    return b;
}

static void test_partprops()
{
    using namespace partprops;
    std::vector<uint8_t> name = {'a', 0, 'b', 0};
    // a carnivore mouth of the pack (bite 3), a small one; a string with flags 0x0D before the ints
    auto want_d = part_prop({{0x04EBB27E, 0x13, name}, {0xB00F0FEC, 0x01, {1}}, {0xB1C3E5B6, 0x09, be_int(3)},
                             {0x02166464, 0x09, be_int(75)}, {0x1CBB2F62, 0x39, box(0.1f)}});
    Part want;
    CHECK(parse(want_d.data(), want_d.size(), 0xF6DE5C63, want));
    CHECK(want.roles.size() == 1 && want.roles[0] == 0xB00F0FEC && want.abil.size() == 1 && want.abil[0].second == 3);
    CHECK(want.cost == 75 && want.has_box && std::fabs(want.size() - 0.3464f) < 0.01f);
    std::vector<Part> have(5);
    auto mk = [&](int i, uint32_t id, std::vector<std::tuple<uint32_t, uint16_t, std::vector<uint8_t>>> pr) {
        auto d = part_prop(pr);
        CHECK(parse(d.data(), d.size(), id, have[i]));
    };
    mk(0, 0x10000001, {{0x02166464, 0x09, be_int(75)}, {0x1CBB2F62, 0x39, box(0.1f)}});                    // a detail
    mk(1, 0x10000002, {{0xB00F0FE9, 0x01, {1}}, {0xB1C3E5B6, 0x09, be_int(3)}, {0x1CBB2F62, 0x39, box(0.1f)}}); // an eye
    mk(2, 0x10000003, {{0xB00F0FEC, 0x01, {1}}, {0xB1C3E5B6, 0x09, be_int(3)}, {0x02166464, 0x09, be_int(75)},
                       {0x1CBB2F62, 0x39, box(1.0f)}});                                                           // a big mouth
    mk(3, 0x10000004, {{0xB00F0FEC, 0x01, {1}}, {0xB1C3E5B6, 0x09, be_int(2)}, {0x02166464, 0x09, be_int(75)},
                       {0x1CBB2F62, 0x39, box(0.12f)}});                                                          // a mouth like it
    mk(4, 0x10FE0005, {{0xB00F0FEC, 0x01, {1}}, {0xB1C3E5B6, 0x09, be_int(3)}, {0x02166464, 0x09, be_int(75)},
                       {0x1CBB2F62, 0x39, box(0.1f)}});                                                           // the same, but an 0xFE byte
    CHECK(nearest(want, have) == 0x10000004); // a mouth stays a mouth, of a similar size, and fits in place
    CHECK(std::isinf(distance(want, have[0])) && std::isinf(distance(want, have[1])));
    have.resize(2);
    CHECK(nearest(want, have) == 0); // no mouth here: none (the caller falls back)
    // untrusted bytes: truncations and a count past the end are refused, never read past the end
    for (size_t n = 0; n < want_d.size(); n++) {
        Part p;
        CHECK(!parse(want_d.data(), n, 1, p));
    }
    std::vector<uint8_t> bad = want_d;
    bad[3] = 0xFF;
    Part p;
    CHECK(!parse(bad.data(), bad.size(), 1, p));
    printf("partprops: ok\n");
}

// ---- 0.7.13 N1: net and session (each FAILS with its switch off: `net_tests --off <name>`, and with --nofix) ----

// a network for one Session: what it sends (with the address) and a queue of datagrams to read (from the address)
struct FakeNet : Transport {
    std::deque<std::pair<Endpoint, std::vector<uint8_t>>> in;
    std::vector<std::pair<Endpoint, std::vector<uint8_t>>> out;
    uint16_t port = 0;
    bool open(uint16_t p, std::string*) override { port = p ? p : 50000; return true; }
    void close() override {}
    bool send_to(const Endpoint& to, const void* d, size_t n) override
    {
        out.push_back({to, std::vector<uint8_t>((const uint8_t*)d, (const uint8_t*)d + n)});
        return true;
    }
    int recv_from(Endpoint& from, void* buf, size_t cap) override
    {
        if (in.empty())
            return 0;
        auto [ep, d] = std::move(in.front());
        in.pop_front();
        size_t n = std::min(cap, d.size());
        if (n)
            memcpy(buf, d.data(), n);
        from = ep;
        return (int)n;
    }
    uint16_t local_port() const override { return port; }
    size_t sent_to(const Endpoint& e) const
    {
        size_t k = 0;
        for (auto& [to, d] : out)
            k += to == e;
        return k;
    }
};
static uint32_t g_fake_ms = 5000;
static uint32_t fake_ms() { return g_fake_ms; }
static Endpoint ep4(uint8_t a, uint8_t b, uint8_t c, uint8_t d, uint16_t port)
{
    Endpoint e;
    uint8_t* p = reinterpret_cast<uint8_t*>(&e.ip);
    p[0] = a; p[1] = b; p[2] = c; p[3] = d;
    e.port = port;
    return e;
}
static void test_guest_leader_damage_return()
{
    using namespace squadron_logic;
    FakeNet links[4];
    Session games[4];
    for (int i = 0; i < 4; ++i) {
        games[i].clock = fake_ms;
        games[i].set_transport(&links[i]);
        games[i].cb.player_state = [](const PlayerState&) {};
    }
    auto route = [&](int src) {
        for (auto& [to, bytes] : links[src].out)
            for (auto& link : links)
                if (link.port == to.port)
                    link.in.emplace_back(ep4(127, 0, 0, 1, links[src].port), std::move(bytes));
        links[src].out.clear();
    };
    Session &host = games[0], &leader = games[1], &victim = games[2];
    std::string err;
    CHECK(host.host(47810, "Host", err));
    for (int i = 1; i <= 3; ++i) {
        CHECK(games[i].join("127.0.0.1:47810", "Guest" + std::to_string(i), err));
        links[i].port = 50000 + i;
        games[i].update();
        route(i);
        host.update();
        route(0);
        for (int j = 1; j <= i; ++j)
            games[j].update();
        CHECK(games[i].my_id() == i);
    }
    if (!leader.conn_to(0) || !host.conn_to(2))
        return;
    const Place A{kSpaceMode, 0x80000011}, B{kSpaceMode, 0x80000022};
    std::vector<PeerPlace> peers{{0, B.mode, B.world, true}, {1, A.mode, A.world, true},
                                 {2, A.mode, A.world, true}, {3, A.mode, A.world, true}};
    auto table = step_leads({}, peers, 0, true);
    FleetVisit visit;
    victim.clock = []() -> uint32_t { return g_fake_ms + 60000; };
    auto move = [&](Place from, Place to) {
        g_fake_ms += 10;
        visit.update(from, to, victim.clock());
        peers[2].world = to.world;
        table = step_leads(table, peers, 1, true);
        PlayerState st;
        st.mode = to.mode;
        st.world = to.world;
        victim.send_state(st);
        victim.flush_now();
        route(2);
        host.update();
        route(0);
        leader.update();
        CHECK(leader.peer_pose_ms(2) == victim.clock());
    };
    move({}, A);
    RelayedDamage hit{{1, A.mode, A.world, 2, 42.f, 9, {1, 2, 3}, 17}, {}};
    auto shoot = [&] {
        Writer packet;
        hit.pose_ms = leader.peer_pose_ms(2);
        hit.write(packet, leader.conn_to(0)->peer_seq32, leader.pose_generation(0, hit.victim));
        CHECK(leader.send_reliable_to(0, MSG_UFO_LEAD, packet));
        leader.flush_now();
    };
    float damage = 0;
    int relayed = 0;
    host.cb.custom = [&](uint8_t type, uint8_t from, Reader& r) {
        RelayedDamage m;
        if (type != MSG_UFO_LEAD || !m.read(r, &host) ||
            !can_forward_damage(from, m.leader, m.victim, {m.mode, m.world}, table, peers))
            return;
        Writer packet;
        m.write(packet, host.conn_to(m.victim)->peer_seq32);
        CHECK(host.send_reliable_to(m.victim, MSG_UFO_LEAD, packet));
        ++relayed;
    };
    victim.cb.custom = [&](uint8_t type, uint8_t from, Reader& r) {
        RelayedDamage m;
        if (type == MSG_UFO_LEAD && from == 0 && m.read(r) && m.victim == 2 && m.leader == 1 &&
            Place{m.mode, m.world} == A && m.for_visit(visit))
            damage += m.dmg;
    };
    auto deliver = [&] {
        route(1);
        host.update();
        route(0);
        victim.update();
    };
    shoot(); // Hold the leader's reliable packet until after the victim returns.
    move(A, B);
    move(B, A);
    deliver();
    CHECK(relayed == 1 && damage == 0);
    shoot();
    deliver();
    CHECK(relayed == 2 && damage == 42);
    // Either leg can be legacy. Never append a fabricated time on the other leg.
    Writer original, legacy, forwarded, extended;
    hit.LeadDamage::write(original);
    hit.write(legacy, false);
    CHECK(legacy.size() == 33 && legacy.data == original.data);
    Reader old(legacy.data.data(), legacy.size());
    CHECK(hit.read(old) && hit.for_visit(visit));
    hit.write(forwarded, true);
    CHECK(forwarded.data == original.data);
    hit.pose_ms = 0; // valid after clock wrap
    hit.write(extended, true);
    for (size_t n = legacy.size() + 1; n < extended.size(); ++n) {
        Reader cut(extended.data.data(), n);
        CHECK(!hit.read(cut));
    }
    Reader wrapped(extended.data.data(), extended.size());
    CHECK(hit.read(wrapped) && hit.for_visit({1, UINT32_MAX}) && !hit.for_visit({1, 1}));
    // Keep the leader's already serialized hit in flight while slot 2 is assigned
    // to an unrelated connection in the same star. Clocks can even coincide.
    static uint32_t victim_ms;
    victim.clock = [] { return victim_ms; };
    for (uint32_t joined : {10000u, 900000u, 1500000u}) {
        victim_ms = 900000;
        move(A, A);
        shoot();
        const int before = relayed;
        const float hp_loss = damage;
        victim.leave("done");
        route(2);
        host.update();
        route(0);
        leader.update();
        CHECK(!host.conn_to(2) && leader.peer_pose_ms(2) == 0);

        victim_ms = joined;
        links[2].in.clear();
        CHECK(victim.join("127.0.0.1:47810", "Replacement" + std::to_string(joined), err));
        links[2].port = 50002;
        victim.update();
        route(2);
        host.update();
        route(0);
        leader.update();
        victim.update();
        CHECK(victim.my_id() == 2 && host.conn_to(2));
        move({}, A);
        Reader untagged(legacy.data.data(), legacy.size());
        CHECK(!hit.read(untagged, &host)); // No legacy fallback to a different player.
        deliver();
        printf("slot 2: old=900000 joined=%u forwarded=%d damage=%.0f\n", joined, relayed - before, damage - hp_loss);
        CHECK(relayed == before && damage == hp_loss);
        shoot();
        deliver();
        CHECK(relayed == before + 1 && damage == hp_loss + 42);
    }
}

// the first datagram of a guest that joins: a real Connection sending its HELLO
static std::vector<uint8_t> hello_datagram(uint32_t conn, const std::string& name, uint32_t build)
{
    Connection c;
    c.conn_id = conn;
    Hello h;
    h.build = build;
    h.name = name;
    Writer w;
    h.write(w);
    c.send_reliable(MSG_HELLO, w);
    std::vector<uint8_t> pkt;
    c.build_packet(g_fake_ms, pkt);
    return pkt;
}
// a datagram with a valid header and no message (what any sender of 31 bytes could make)
static std::vector<uint8_t> header_datagram(uint32_t conn)
{
    Connection c;
    c.conn_id = conn;
    Writer w;
    w.u8(0);
    c.send_unreliable(MSG_PING, w);
    std::vector<uint8_t> pkt;
    c.build_packet(g_fake_ms, pkt);
    return pkt;
}

static bool one_clean_line(const std::string& s)
{
    for (unsigned char c : s)
        if (c < 0x20 || c == 0x7F)
            return false;
    return utf8::valid(s);
}

// BUG-0774: a guest's HELLO name, the host's name in WELCOME and a newcomer's in PLAYER_JOIN come as sent (control
// characters, a newline into the logs and the co-op slot's marker file, broken UTF-8, 255 bytes)
static void test_name_clean()
{
    printf("names from the network are one clean line of at most 24 characters (BUG-0774)\n");
    CHECK(utf8::clean_text("A\nB\x01\x1b[1m\xC2\x85\xE2\x80\xA8" "C", 24) == "AB[1mC");
    CHECK(utf8::clean_text("\x80\xC3", 24).empty());              // a stray continuation byte, a cut sequence
    CHECK(utf8::clean_text("\xC0\xAF" "x", 24) == "x");             // an overlong '/'
    CHECK(utf8::clean_text("\xED\xA0\x80" "y", 24) == "y");         // a surrogate
    CHECK(utf8::clean_text("Zoë 🦖 \xEF\xBF\xBD", 24) == "Zoë 🦖 \xEF\xBF\xBD"); // letters, emoji, a real U+FFFD stay
    CHECK(utf8::count(utf8::clean_text(std::string(300, 'x'), 24)) == 24);
    Session host, a, b;
    std::string err;
    host.build = a.build = b.build = 0x922af7c7;
    std::vector<std::string> host_log, a_log;
    host.cb.log = [&](const std::string& s) { host_log.push_back(s); };
    a.cb.log = [&](const std::string& s) { a_log.push_back(s); };
    CHECK(host.host(0, "Host\nplanet Evil\x07", err));
    std::string addr = "127.0.0.1:" + std::to_string(host.port());
    CHECK(a.join(addr, "Bob\nplanet X\x01", err));
    pump(host, a, 300);
    CHECK(b.join(addr, std::string(60, 'w') + "\r\n", err));
    pump(host, b, 300);
    pump(host, a, 200);
    std::string an = host.name_of(1), bn = host.name_of(2), hn = a.name_of(0), bn_a = a.name_of(2);
    printf("  host sees '%s', '%s'; guest A sees the host '%s', B '%s'\n", an.c_str(), bn.c_str(), hn.c_str(), bn_a.c_str());
    CHECK(an == "Bobplanet X");
    CHECK(utf8::count(bn) == 24 && one_clean_line(bn));
    CHECK(hn == "Hostplanet Evil");
    CHECK(bn_a == bn);
    CHECK(a.name_of(1) == an); // the guest takes its name from the host's roster
    for (auto* log : {&host_log, &a_log})
        for (auto& l : *log)
            CHECK(one_clean_line(l));
    // the LAN game list: a host's name and info line as any machine of the network sends them
    Session lan;
    CHECK(lan.host(0, "Lan\nHost\x01", err)); // BUG-0969: an ephemeral port, asked alone
    lan.lobby_info = "Creature\r\n - World";
    Discovery d;
    CHECK(d.start());
    d.targets = {0x0100007F};
    d.ports = {lan.port()};
    d.interval_ms = 100;
    std::vector<Discovery::Game> found;
    for (int i = 0; i < 200 && found.empty(); i++) {
        d.update(now_ms());
        lan.update();
        d.update(now_ms());
        found = d.games(now_ms());
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    CHECK(found.size() == 1);
    if (!found.empty()) {
        printf("  the LAN list shows '%s' (%s)\n", found[0].info.name.c_str(), found[0].info.info.c_str());
        CHECK(found[0].info.name == "LanHost" && found[0].info.info == "Creature - World");
    }
}

static void test_full_length_unique_names()
{
    printf("session: name suffixes survive WELCOME and PLAYER_JOIN at the UTF-8 limit\n");
    std::string prefix, err;
    for (size_t i = 0; i < utf8::kNameMax - 2; i++)
        prefix += "星";
    const std::string full = prefix + "🌙🌙";
    Session host, guest;
    FakeNet hnet, gnet;
    host.set_transport(&hnet);
    guest.set_transport(&gnet);
    host.clock = guest.clock = fake_ms;
    Endpoint h = ep4(127, 0, 0, 1, 47810), a = ep4(127, 0, 0, 1, 50000);
    CHECK(host.host(h.port, full, err) && guest.join("127.0.0.1:47810", full, err));
    auto pump_frame = [&] {
        guest.update();
        for (auto& pkt : gnet.out)
            hnet.in.push_back({a, std::move(pkt.second)});
        gnet.out.clear();
        host.update();
        for (auto& pkt : hnet.out)
            if (pkt.first == a)
                gnet.in.push_back({h, std::move(pkt.second)});
        hnet.out.clear();
        guest.update_receive();
    };
    pump_frame();
    CHECK(guest.connected() && guest.my_id() == 1 && guest.name_of(0) == full);
    hnet.in.push_back({ep4(127, 0, 0, 1, 50001), hello_datagram(77, full, 0)});
    pump_frame();
    CHECK(host.players().size() == 3 && guest.players().size() == 3);
    CHECK(host.name_of(1) == prefix + " 2" && guest.name_of(1) == host.name_of(1));
    CHECK(host.name_of(2) == prefix + " 3" && guest.name_of(2) == host.name_of(2));
    CHECK(guest.player_key(0) != guest.player_key(1) && guest.player_key(1) != guest.player_key(2));
}

// BUG-0776: a host with its port open to the internet answered a 6-byte discovery query from any address (up to
// 520 bytes back: a reflector, and the host's name, players and world for any scanner)
static void test_discovery_source()
{
    printf("LAN discovery is answered from local networks only, 20 a second at most (BUG-0776)\n");
    std::vector<uint32_t> radmin = {ep4(26, 255, 255, 255, 0).ip};
    CHECK(local_source(ep4(192, 168, 1, 5, 0).ip, {}) && local_source(ep4(10, 1, 2, 3, 0).ip, {}));
    CHECK(local_source(ep4(127, 0, 0, 1, 0).ip, {}) && local_source(ep4(172, 20, 0, 9, 0).ip, {}));
    CHECK(local_source(ep4(169, 254, 3, 4, 0).ip, {}) && local_source(ep4(100, 101, 1, 1, 0).ip, {}));
    CHECK(!local_source(ep4(8, 8, 8, 8, 0).ip, {}) && !local_source(ep4(172, 32, 0, 1, 0).ip, {}));
    CHECK(!local_source(ep4(26, 1, 2, 3, 0).ip, {}) && local_source(ep4(26, 1, 2, 3, 0).ip, radmin));
    CHECK(!local_source(ep4(27, 1, 2, 3, 0).ip, radmin));
    CHECK(!local_source(ep4(8, 8, 8, 8, 0).ip, {ep4(255, 255, 255, 255, 0).ip}));
    FakeNet net;
    Session host;
    host.set_transport(&net);
    host.clock = fake_ms;
    std::string err;
    CHECK(host.host(kDefaultPort, "LanHost", err));
    host.lobby_info = "Creature - Testworld";
    std::vector<uint8_t> q(6, 0);
    uint32_t magic = kDiscoverQuery;
    memcpy(q.data(), &magic, 4);
    Endpoint pub = ep4(8, 8, 8, 8, 40001), lan = ep4(192, 168, 1, 5, 40002), vpn = ep4(26, 1, 2, 3, 40003);
    net.in.push_back({pub, q});
    net.in.push_back({lan, q});
    net.in.push_back({vpn, q});
    host.update();
    size_t to_pub = net.sent_to(pub), to_lan = net.sent_to(lan), to_vpn_before = net.sent_to(vpn);
    host.lan_broadcasts = radmin;
    g_fake_ms += 1000;
    net.in.push_back({vpn, q});
    host.update();
    size_t to_vpn = net.sent_to(vpn) - to_vpn_before;
    g_fake_ms += 1000;
    for (int i = 0; i < 200; i++)
        net.in.push_back({ep4(10, 0, (uint8_t)(i / 250), (uint8_t)(i % 250 + 1), 40100), q});
    size_t before = net.out.size();
    host.update(); // reads 200 of them in one frame
    size_t burst = net.out.size() - before;
    printf("  answers: internet %zu, LAN %zu, VPN subnet %zu without / %zu with its adapter; 200 queries in a second: %zu\n",
           to_pub, to_lan, to_vpn_before, to_vpn, burst);
    CHECK(to_pub == 0);
    CHECK(to_lan == 1);
    CHECK(to_vpn_before == 0 && to_vpn == 1);
    CHECK(burst <= Session::kDiscoverPerSecond);
    CHECK(host.status().find("refused: discovery=") != std::string::npos);
}

// Truncation of a later message invalidates the whole datagram, including
// its piggybacked ACK and the ACK we would send back for its reliable prefix.
static void test_truncated_packet_is_atomic()
{
    printf("connection: reject truncated packets before delivery, ACKs or endpoint replacement\n");
    Connection a, b;
    Writer w;
    w.u32(1);
    a.send_reliable(MSG_PING, w);
    std::vector<uint8_t> packet, response;
    auto ignore = [](uint8_t, Reader&) {};
    CHECK(a.build_packet(1000, packet));
    CHECK(b.on_packet(packet.data(), packet.size(), 1000, ignore));
    b.send_reliable(MSG_PONG, w);
    w.u32(2);
    b.send_reliable(MSG_PONG, w);
    CHECK(b.build_packet(1010, response));
    std::vector<size_t> received;
    auto collect = [&](uint8_t, Reader& r) { received.push_back(r.left()); };
    CHECK(!a.on_packet(response.data(), response.size() - 1, 1020, collect));
    CHECK(received.empty() && !a.stats.packets_recv && !a.last_recv_ms);
    CHECK(a.pending_reliable() == 1);
    a.ack_now();
    CHECK(a.build_packet(1050, packet));
    CHECK(b.on_packet(packet.data(), packet.size(), 1050, ignore));
    CHECK(b.pending_reliable() == 2);
    CHECK(a.on_packet(response.data(), response.size(), 1060, collect));
    CHECK(a.pending_reliable() == 0 && received == std::vector<size_t>({4, 8}));

    FakeNet net;
    Session host;
    host.set_transport(&net);
    host.clock = fake_ms;
    std::string err;
    CHECK(host.host(kDefaultPort, "Host", err));
    Endpoint ep = ep4(127, 0, 0, 1, 50001);
    net.in.push_back({ep, hello_datagram(1, "Alice", 0)});
    host.update();
    CHECK(host.name_of(1) == "Alice");
    g_fake_ms += 2500;
    Connection replacement;
    replacement.conn_id = 2;
    Hello h;
    h.name = "Bob";
    Writer hello;
    h.write(hello);
    replacement.send_reliable(MSG_HELLO, hello);
    replacement.send_reliable(MSG_PING, w);
    CHECK(replacement.build_packet(g_fake_ms, packet));
    net.in.push_back({ep, packet});
    net.in.back().second.pop_back();
    host.update();
    CHECK(host.name_of(1) == "Alice" && host.peer_count() == 1);
    net.in.push_back({ep, packet});
    host.update();
    CHECK(host.name_of(1) == "Bob" && host.peer_count() == 1);
}

// BUG-0778: any datagram with a valid header from a new address or port took one of 16 peer slots for 10 s; with
// 16 of them no player could join or rejoin ("no answer from host")
static void test_halfopen()
{
    printf("junk datagrams and refused HELLOs do not block a join (BUG-0778)\n");
    std::string err;
    for (int round = 0; round < 2; round++) {
        FakeNet net;
        Session host;
        host.set_transport(&net);
        host.clock = fake_ms;
        host.build = 0x922af7c7;
        CHECK(host.host(kDefaultPort, "Host", err));
        for (int i = 0; i < 16; i++) {
            if (round == 0) // 16 header-only datagrams from 16 ports of one address
                net.in.push_back({ep4(203, 0, 113, 9, (uint16_t)(30000 + i)), header_datagram(0x1000u + i)});
            else // 16 HELLOs of a wrong build (refused: half-open until their REJECT is through) from 16 addresses
                net.in.push_back({ep4(198, 51, 100, (uint8_t)(i + 1), 30000), hello_datagram(0x2000u + i, "x", 0x1234)});
        }
        host.update();
        size_t held = host.peer_count();
        g_fake_ms += 500;
        Endpoint guest = ep4(192, 168, 1, 7, 41000);
        net.in.push_back({guest, hello_datagram(0x77, "Bob", 0x922af7c7)});
        host.update();
        bool in = host.players().size() == 2 && host.name_of(1) == "Bob";
        printf("  %s: %zu peer(s) held, then a real guest: %s\n", round == 0 ? "16 header-only datagrams" : "16 refused HELLOs", held,
               in ? "joined" : "NOT joined");
        CHECK(in);
        CHECK(net.sent_to(guest) >= 1);
        CHECK(host.peer_count() <= Session::kMaxPeers);
        if (round == 0)
            CHECK(held == 0);
    }
    // a datagram without a HELLO from a joined guest's address and port with another connection id (spoofed, or late
    // from an older connection) does not replace the guest
    FakeNet net;
    Session host;
    host.set_transport(&net);
    host.clock = fake_ms;
    host.build = 0x922af7c7;
    CHECK(host.host(kDefaultPort, "Host", err));
    Endpoint guest = ep4(192, 168, 1, 7, 41000);
    net.in.push_back({guest, hello_datagram(0x77, "Bob", 0x922af7c7)});
    host.update();
    net.in.push_back({guest, header_datagram(0x99)});
    host.update();
    CHECK(host.players().size() == 2);
}

// BUG-0861: a callback that starts a new session while a packet is delivered (here the guest's cb.connected:
// leave, then host) had the new session closed at the end of the delivery by the old session's deferred leave
static void test_restart_in_callback()
{
    printf("host() / join() inside a delivery callback keep the new session (BUG-0861)\n");
    std::string err;
    for (int variant = 0; variant < 3; variant++) {
        Session host, cli, other;
        host.build = cli.build = other.build = 0x922af7c7;
        CHECK(host.host(0, "h", err));
        CHECK(other.host(0, "o", err));
        std::string addr = "127.0.0.1:" + std::to_string(host.port()), other_addr = "127.0.0.1:" + std::to_string(other.port());
        int connected = 0, disc = 0;
        bool restarted = false;
        cli.cb.disconnected = [&](const std::string&) { disc++; };
        cli.cb.connected = [&] {
            connected++;
            if (restarted)
                return;
            restarted = true;
            std::string e;
            if (variant == 0) {
                cli.leave("callback");
                CHECK(cli.host(0, "rehosted", e));
            } else if (variant == 1) {
                CHECK(cli.host(0, "rehosted", e)); // without a leave first
            } else {
                cli.leave("callback");
                CHECK(cli.join(other_addr, "g", e)); // to another host
            }
        };
        CHECK(cli.join(addr, "g", err));
        for (int i = 0; i < 80; i++) {
            host.update();
            cli.update();
            other.update();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        bool ok = variant < 2 ? cli.role() == Role::Host && cli.players().size() == 1
                              : cli.role() == Role::Client && cli.connected() && other.players().size() == 2;
        printf("  %s: role %s, connected %d, disconnected %d\n",
               variant == 0 ? "leave + host" : variant == 1 ? "host" : "leave + join elsewhere",
               cli.role() == Role::Host ? "host" : cli.role() == Role::Client ? "client" : "none", connected, disc);
        CHECK(restarted);
        CHECK(ok);
        CHECK(disc == 0);
        // the first host saw the guest go (BYE) and keeps running
        CHECK(host.players().size() == 1 && host.role() == Role::Host);
    }
}

// ---- 0.7.14 N2: net and validation (each FAILS with its switch off: `net_tests --off <name>`, and with --nofix) ----

// a guest's HELLO with a rejoin token (0 = none, an older SporeCoop)
static std::vector<uint8_t> hello_tok(uint32_t conn, const std::string& name, uint64_t token)
{
    Connection c;
    c.conn_id = conn;
    Hello h;
    h.build = 0x922af7c7;
    h.name = name;
    h.has_token = token != 0;
    h.token = token;
    Writer w;
    h.write(w);
    c.send_reliable(MSG_HELLO, w);
    std::vector<uint8_t> pkt;
    c.build_packet(g_fake_ms, pkt);
    return pkt;
}
struct FakeHost {
    FakeNet net;
    Session s;
    bool closed = false;
    int leaves = 0;
    explicit FakeHost(int max_players = kMaxPlayers)
    {
        s.set_transport(&net);
        s.clock = fake_ms;
        s.build = 0x922af7c7;
        s.max_players = max_players;
        s.join_closed = [this] { return closed; };
        s.cb.player_leave = [this](uint8_t, uint8_t) { leaves++; };
        std::string err;
        CHECK(s.host(kDefaultPort, "Host", err));
    }
    void in(const Endpoint& e, std::vector<uint8_t> d)
    {
        net.in.push_back({e, std::move(d)});
        s.update();
    }
    bool has(const std::string& name) const
    {
        for (auto& p : s.players())
            if (p.name == name)
                return true;
        return false;
    }
};

// BUG-1001 (NET-1): with late join off, a new game whose name was seen in the session (two friends both "Player") came
// in as "Player 2"; a same-name join while that player was silent for 2 s (a load) was not counted: one over the limit
static void test_join_seen()
{
    printf("after the start a player comes back by its token, a name alone is not enough (BUG-1001)\n");
    Endpoint e1 = ep4(192, 168, 1, 7, 41000), e2 = ep4(192, 168, 1, 8, 41000), e3 = ep4(192, 168, 1, 7, 41001);
    { // two friends named Player: the second is new after the start
        FakeHost h;
        h.in(e1, hello_tok(0x71, "Player", 0xA));
        h.closed = true;
        h.in(e2, hello_tok(0x72, "Player", 0xB));
        size_t n = h.s.players().size();
        printf("  a second \"Player\" (another token) after the start: %s\n", n == 2 ? "refused" : "ADMITTED");
        CHECK(n == 2 && !h.has("Player 2"));
        // the first one's game crashes and comes back with its token (another port): its entry, its name
        g_fake_ms += 2100;
        h.in(e3, hello_tok(0x73, "Player", 0xA));
        printf("  the crash rejoin by token: %zu players, leaves %d\n", h.s.players().size(), h.leaves);
        CHECK(h.s.players().size() == 2 && h.has("Player") && h.leaves == 1);
    }
    { // the player limit: Bob silent for 2 s (a load), another game "Bob" with another token
        FakeHost h(2);
        h.in(e1, hello_tok(0x81, "Bob", 0xA));
        g_fake_ms += 2100;
        h.in(e2, hello_tok(0x82, "Bob", 0xB));
        size_t n = h.s.players().size();
        printf("  limit 2, \"Bob\" silent, another \"Bob\": %zu players\n", n);
        CHECK(n == 2);
    }
    { // without a token (an older SporeCoop): by name, only when nobody of that name is here and it dropped recently
        FakeHost h;
        h.in(e1, hello_tok(0x91, "Old", 0));
        h.closed = true;
        h.in(e2, hello_tok(0x92, "Old", 0));
        bool second = h.s.players().size() == 3;
        g_fake_ms += 31000; // Old's entry times out
        h.s.update();
        CHECK(h.s.players().size() == 1);
        h.in(e3, hello_tok(0x93, "Old", 0));
        bool back = h.s.players().size() == 2 && h.has("Old");
        printf("  no token: a second \"Old\" while one is here %s, \"Old\" after its drop %s\n", second ? "ADMITTED" : "refused",
               back ? "back" : "REFUSED");
        CHECK(!second && back);
        // a name that dropped long ago is a new player
        FakeHost h2;
        h2.in(e1, hello_tok(0x94, "Ann", 0));
        h2.closed = true;
        g_fake_ms += 31000;
        h2.s.update();
        g_fake_ms += Session::kRejoinNameMs + 1000;
        h2.in(e2, hello_tok(0x95, "Ann", 0));
        CHECK(h2.s.players().size() == 1);
    }
}

// BUG-1003 (private ticket)
static void test_replace_checked()
{
    printf("a new connection from a joined guest's endpoint (BUG-1003)\n");
    Endpoint e = ep4(192, 168, 1, 7, 41000);
    { // the guest is live: another connection with another token waits
        FakeHost h;
        h.in(e, hello_tok(0x77, "Bob", 0xA));
        g_fake_ms += 100;
        h.in(e, header_datagram(0x77));
        h.in(e, hello_tok(0x99, "Eve", 0xE));
        bool kept = h.leaves == 0 && h.has("Bob") && !h.has("Eve");
        printf("  live guest: %s\n", kept ? "kept" : "REPLACED");
        CHECK(kept);
        // silent for 2 s: the game is gone, the new connection takes the endpoint
        g_fake_ms += 2100;
        h.in(e, hello_tok(0x99, "Eve", 0xE));
        CHECK(h.leaves == 1 && h.has("Eve"));
    }
    { // the same game (its token) replaces its live entry at once
        FakeHost h;
        h.in(e, hello_tok(0x77, "Bob", 0xA));
        g_fake_ms += 100;
        h.in(e, hello_tok(0x78, "Bob", 0xA));
        CHECK(h.leaves == 1 && h.has("Bob") && h.s.players().size() == 2);
    }
}

// BUG-1005 (NET-3): a WELCOME longer than one reliable piece is split by the host; the joining guest dropped the pieces
// (peer_split was set only by the WELCOME itself) and timed out. Long names (24 emoji) and version texts make it
static void test_welcome_split()
{
    printf("a WELCOME longer than one packet reaches the joining guest (BUG-1005)\n");
    std::string emoji;
    for (int i = 0; i < 24; i++)
        emoji += "\xF0\x9F\xA6\x96";
    std::string ver;
    for (int i = 0; i < 120; i++)
        ver += "\xE2\x82\xAC"; // 360 bytes, str8 sends 255
    Session host, a, b, c;
    host.build = a.build = b.build = c.build = 0x922af7c7;
    host.version = std::string(255, 'v');
    a.version = b.version = c.version = ver;
    std::string err;
    CHECK(host.host(0, emoji, err));
    std::string addr = "127.0.0.1:" + std::to_string(host.port());
    CHECK(a.join(addr, emoji + "a", err));
    tick({&host, &a}, 300);
    CHECK(b.join(addr, "b" + emoji, err));
    tick({&host, &a, &b}, 300);
    CHECK(c.join(addr, "c" + emoji, err));
    tick({&host, &a, &b, &c}, 600);
    printf("  three guests with long names and versions: %d %d %d connected, host %zu players\n", a.connected(), b.connected(),
           c.connected(), host.players().size());
    CHECK(a.connected() && b.connected() && c.connected() && host.players().size() == 4);
}

// BUG-1007 (NET-4): a datagram bigger than the read buffer (WSAEMSGSIZE on Windows) ended the reads of the frame
struct BigNet : FakeNet {
    int recv_from(Endpoint& from, void* buf, size_t cap) override
    {
        if (!in.empty() && in.front().second.size() > cap) {
            in.pop_front();
            return Session::kRecvSkipped; // what UdpSocket returns for it
        }
        return FakeNet::recv_from(from, buf, cap);
    }
};
static void test_recv_skip_big()
{
    printf("a datagram too big for the read buffer does not stop the reads (BUG-1007)\n");
    BigNet net;
    Session host;
    host.set_transport(&net);
    host.clock = fake_ms;
    host.build = 0x922af7c7;
    std::string err;
    CHECK(host.host(kDefaultPort, "Host", err));
    Endpoint junk = ep4(203, 0, 113, 9, 30000), guest = ep4(192, 168, 1, 7, 41000);
    net.in.push_back({junk, std::vector<uint8_t>(3000, 0x55)});
    net.in.push_back({guest, hello_datagram(0x77, "Bob", 0x922af7c7)});
    host.update();
    bool in = host.players().size() == 2;
    printf("  session: a 3000-byte datagram, then a HELLO in the same frame: %s\n", in ? "joined" : "NOT read");
    CHECK(in);
    // the LAN discovery over a real socket (Linux reports the cut datagram as Windows does, MSG_TRUNC)
    Discovery d;
    CHECK(d.start());
    d.targets.clear();
    UdpSocket tx;
    CHECK(tx.open(0, nullptr));
    Endpoint to;
    to.ip = 0x0100007F;
    to.port = d.port();
    std::vector<uint8_t> big(600, 0x55); // over the old 512-byte buffer
    memcpy(big.data(), &kDiscoverReply, 4);
    CHECK(tx.send_to(to, big.data(), big.size()));
    DiscoverReply rep;
    rep.port = 12345;
    rep.name = "LanHost";
    rep.players = 1;
    rep.max_players = 4;
    Writer w;
    rep.write(w);
    CHECK(tx.send_to(to, w.data.data(), w.size()));
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    d.update(now_ms());
    size_t found = d.games(now_ms()).size();
    printf("  discovery: a 600-byte datagram, then a reply: %zu game(s) found, %u skipped\n", found, d.skipped());
    CHECK(found == 1);
}

// BUG-1012 (NET-8): a DBPF index of 4..7 bytes with flag 4 moved the read pointer past the index end
static void test_dbpf_flag4()
{
    printf("a DBPF index with flag 4 and no room for its field (BUG-1012)\n");
    const bool fix = !g_nofix;
    const bool was = dbpf::g_bounds_fix;
    dbpf::g_bounds_fix = fix; // (count 0: the old code moves the pointer only, it reads nothing)
    uint8_t idx[4] = {4, 0, 0, 0};
    dbpf::IndexInfo info;
    info.count = 0;
    std::vector<dbpf::Entry> out;
    bool ok0 = dbpf::parse_index(idx, sizeof idx, info, out);
    info.count = 1;
    bool ok1 = dbpf::parse_index(idx, sizeof idx, info, out);
    dbpf::g_bounds_fix = was;
    printf("  4 bytes, flag 4: count 0 %s, count 1 %s\n", ok0 ? "TAKEN" : "refused", ok1 ? "TAKEN" : "refused");
    CHECK(!ok0 && !ok1);
}

// --shard K/N, --only: which of the tests below run (main's table)
static int g_shard = 1, g_shards = 1;
static std::set<std::string> g_only;
static bool g_times = false;
static bool run_this(const char* name, size_t index)
{
    if (!g_only.empty())
        return g_only.count(name) != 0;
    return (int)(index % g_shards) == g_shard - 1;
}

// ---- 0.7.15 A10 / A11 ----

static uint8_t id_named(const Session& s, const std::string& name)
{
    for (auto& p : s.players())
        if (p.name == name)
            return p.id;
    return 0xFF;
}

// BUG-1107: the host's key of a player's kept state is its rejoin token, not the name it got in join order
static void test_player_key()
{
    printf("kept state key: the same game by its token, not the join-order name (BUG-1107)\n");
    Endpoint e1 = ep4(192, 168, 1, 7, 41000), e2 = ep4(192, 168, 1, 8, 41000), e3 = ep4(192, 168, 1, 8, 41001),
             e4 = ep4(192, 168, 1, 7, 41001), e5 = ep4(192, 168, 1, 9, 41000);
    FakeHost h;
    h.in(e1, hello_tok(0xA1, "Player", 0xA));
    h.in(e2, hello_tok(0xA2, "Player", 0xB));
    uint8_t ia = id_named(h.s, "Player"), ib = id_named(h.s, "Player 2");
    std::string ka = h.s.player_key(ia), kb = h.s.player_key(ib);
    CHECK(ia != 0xFF && ib != 0xFF && ka != kb && ka.rfind("t:", 0) == 0 && kb.rfind("t:", 0) == 0);
    CHECK(ka != "t:000000000000000a" && ka.find("Player") == std::string::npos); // the token itself is not in it
    g_fake_ms += 31000; // both games are gone (no BYE): their entries time out
    h.s.update();
    CHECK(h.s.players().size() == 1);
    // they come back in the other order: B first gets the name "Player", A gets "Player 2"
    h.in(e3, hello_tok(0xA3, "Player", 0xB));
    h.in(e4, hello_tok(0xA4, "Player", 0xA));
    uint8_t nb = id_named(h.s, "Player"), na = id_named(h.s, "Player 2");
    std::string kb2 = h.s.player_key(nb), ka2 = h.s.player_key(na);
    printf("  swapped rejoin: B is now \"%s\" (the name A had), its key %s; A's key %s\n", h.s.name_of(nb).c_str(),
           kb2 == kb ? "its own" : "NOT ITS OWN", ka2 == ka ? "its own" : "NOT ITS OWN");
    CHECK(kb2 == kb && ka2 == ka);
    // a game without a token (an older SporeCoop): by its name; unknown ids: none
    h.in(e5, hello_tok(0xA5, "Old", 0));
    CHECK(h.s.player_key(id_named(h.s, "Old")) == "n:Old");
    CHECK(h.s.player_key(0) == "n:Host" && h.s.player_key(77).empty());
}

// a host that relays a guest's MSG_SPACE to the other guests as spacecoop.cpp does (raw, the sender left out)
static void relay_space(Session& h)
{
    h.cb.custom = [&h](uint8_t type, uint8_t from, Reader& r) {
        if (type != MSG_SPACE)
            return;
        Writer w;
        w.raw(r.cur(), r.left());
        h.broadcast_reliable(MSG_SPACE, w, from);
    };
}

static Writer blob(size_t n)
{
    Writer w;
    w.u8(200); // a kind no feature owns
    w.u8(1);
    std::vector<uint8_t> v(n, 0x5A);
    w.raw(v.data(), v.size());
    return w;
}

// BUG-1108: a guest that stops acknowledging while another sends a lot: the host's queue for it is capped
static void test_queue_cap()
{
    printf("a guest whose queue grows far past normal play is dropped (BUG-1108)\n");
    const bool fix = g_fix.queue_cap;
    const bool was_budget = g_fix.relay_budget;
    g_fix.relay_budget = false; // this test: the queue cap alone
    Session h, a, b;
    a.rejoin_token = 1;
    b.rejoin_token = 2;
    b.timeout_ms = 2000; // a reason lost to a full socket buffer (below) ends in a timeout soon
    h.queue_cap = 2u << 20;
    relay_space(h);
    std::string err, why;
    b.cb.disconnected = [&](const std::string& w) { why = w; };
    CHECK(h.host(0, "Alice", err));
    std::string addr = "127.0.0.1:" + std::to_string(h.port());
    CHECK(a.join(addr, "Bob", err) && b.join(addr, "Carol", err));
    tick({&h, &a, &b}, 400);
    uint8_t ib = b.my_id();
    size_t most = 0;
    for (int i = 0; i < 30; i++) { // 30 x 200 KB from A; B's game is blocked (no reads, no acks)
        a.send_event(MSG_SPACE, blob(200 * 1024));
        tick({&h, &a}, 60);
        if (Connection* c = h.conn_to(ib))
            most = std::max(most, c->pending_bytes());
    }
    tick({&h, &a}, 300);
    bool b_in = id_named(h, "Carol") != 0xFF;
    printf("  queue for the blocked guest: most %zu bytes (cap %zu), still in: %d, drops %u\n", most, h.queue_cap, (int)b_in,
           h.limit_stats().queue_drops);
    if (fix) {
        CHECK(!b_in && h.limit_stats().queue_drops == 1 && most <= h.queue_cap + 256 * 1024);
        // B's game runs again: it reads why. The reason goes as 3 datagrams behind the data in flight: B's socket asks
        // for 4 MB (udp.cpp; Windows gives it), but a Linux kernel caps it at net.core.rmem_max (208 KB on the CI
        // runner): there the full buffer drops the reason and B ends by its timeout instead
        bool small_buf = false;
#ifdef __linux__
        if (FILE* f = fopen("/proc/sys/net/core/rmem_max", "r")) {
            long v = 0;
            small_buf = fscanf(f, "%ld", &v) == 1 && v < (4l << 20);
            fclose(f);
        }
#endif
        for (int i = 0; i < 50 && why.empty(); i++)
            tick({&h, &a, &b}, 100);
        printf("  the dropped guest: '%s'%s\n", why.c_str(), small_buf ? " (rmem_max below 4 MB: a timeout may stand in)" : "");
        CHECK((why.find("too much data") != std::string::npos ||
               (small_buf && why.find("timeout") != std::string::npos)) && !b.connected());
        CHECK(id_named(h, "Bob") != 0xFF); // A is still there: only the queue was over
    } else
        CHECK(!b_in && most <= h.queue_cap + 256 * 1024); // fails: the queue grows past the cap
    g_fix.relay_budget = was_budget;
    h.leave();
    a.leave();
    b.leave();
}

// BUG-1108: the host's budget of what one guest's messages make it queue for the players
static void test_relay_budget()
{
    printf("a guest whose messages make the host queue far more than normal play is dropped (BUG-1108)\n");
    const bool fix = g_fix.relay_budget;
    Session h, a, b;
    a.rejoin_token = 1;
    b.rejoin_token = 2;
    h.relay_rate = 100 * 1024;
    h.relay_burst = 1u << 20;
    relay_space(h);
    std::string err, why;
    a.cb.disconnected = [&](const std::string& w) { why = w; };
    CHECK(h.host(0, "Alice", err));
    std::string addr = "127.0.0.1:" + std::to_string(h.port());
    CHECK(a.join(addr, "Bob", err) && b.join(addr, "Carol", err));
    tick({&h, &a, &b}, 400);
    // normal: 400 KB in 2 s stays in the budget
    for (int i = 0; i < 4; i++) {
        a.send_event(MSG_SPACE, blob(100 * 1024));
        tick({&h, &a, &b}, 500);
    }
    bool kept = id_named(h, "Bob") != 0xFF;
    // then 4 MB at once
    for (int i = 0; i < 20; i++) {
        a.send_event(MSG_SPACE, blob(200 * 1024));
        tick({&h, &a, &b}, 50);
    }
    tick({&h, &a, &b}, 1000);
    bool a_in = id_named(h, "Bob") != 0xFF;
    printf("  400 KB in 2 s: %s; 4 MB at once: %s (drops %u) '%s'; the other guest in: %d\n", kept ? "kept" : "DROPPED",
           a_in ? "STILL IN" : "dropped", h.limit_stats().relay_drops, why.c_str(), (int)(id_named(h, "Carol") != 0xFF));
    CHECK(kept && id_named(h, "Carol") != 0xFF);
    CHECK(!a_in); // fails with net.relay_budget off
    if (fix)
        CHECK(h.limit_stats().relay_drops == 1 && why.find("more data than the session allows") != std::string::npos);
    h.leave();
    a.leave();
    b.leave();
}

// BUG-1108 (owner decision 8): coop.kick drops a guest; it sees why, the others see it leave
static void test_kick()
{
    printf("coop.kick: the host removes a guest, it is told why (BUG-1108)\n");
    Session h, a, b;
    a.rejoin_token = 1;
    b.rejoin_token = 2;
    std::string err, why_a, why_b;
    a.cb.disconnected = [&](const std::string& w) { why_a = w; };
    b.cb.disconnected = [&](const std::string& w) { why_b = w; };
    int a_saw_leave = 0;
    a.cb.player_leave = [&](uint8_t, uint8_t) { a_saw_leave++; };
    CHECK(h.host(0, "Alice", err));
    std::string addr = "127.0.0.1:" + std::to_string(h.port());
    CHECK(a.join(addr, "Bob", err) && b.join(addr, "Bob", err)); // "Bob" and "Bob 2"
    tick({&h, &a, &b}, 400);
    CHECK(kick_command(a, {"2"}).find("only the host") != std::string::npos);
    CHECK(kick_command(h, {"0"}).find("does not remove itself") != std::string::npos);
    CHECK(kick_command(h, {"Nobody"}).find("no guest") != std::string::npos);
    std::string out = kick_command(h, {"Bob", "2"});
    printf("  coop.kick Bob 2: %s", out.c_str());
    CHECK(out.find("removing player") != std::string::npos);
    tick({&h, &a, &b}, 500);
    printf("  kicked guest: '%s' connected=%d; the other: connected=%d saw a leave=%d; host players=%zu kicks=%u\n",
           why_b.c_str(), (int)b.connected(), (int)a.connected(), a_saw_leave, h.players().size(), h.limit_stats().kicks);
    CHECK(!b.connected() && why_b == std::string("rejected: ") + kKickText);
    CHECK(a.connected() && why_a.empty() && a_saw_leave == 1 && h.players().size() == 2 && h.limit_stats().kicks == 1);
    // by id; not a ban: it may join again
    CHECK(kick_command(h, {std::to_string(a.my_id())}).find("removing") != std::string::npos);
    tick({&h, &a}, 400);
    CHECK(!a.connected() && h.players().size() == 1);
    CHECK(a.join(addr, "Bob", err));
    tick({&h, &a}, 400);
    CHECK(a.connected() && h.players().size() == 2);
    // Audit 0.8.10: Session::kick with empty reason still disconnects peer cleanly (no infinite loop)
    uint32_t kicks_before = h.limit_stats().kicks;
    CHECK(h.kick(a.my_id(), ""));
    tick({&h, &a}, 400);
    CHECK(!a.connected() && h.players().size() == 1 && h.limit_stats().kicks == kicks_before + 1);
    h.leave();
    a.leave();
    b.leave();
}

// BUG-1420: a guest whose game stands (its own editor's load) longer than the host's timeout: the host drops it and
// tells it; when the guest's game goes on it reads the host's older packets and the REJECT, so its session ends at once
// with the reason (and it may join again). FAILS with `--off timeout_told`: the older packets make it believe the host
// is there, it plays on a dead link (its own timeout, 120 s with BUG-1419 while the host is in an editor)
static void test_timeout_told()
{
    printf("a guest dropped by the host's timeout while its game stood is told so when it goes on (BUG-1420)\n");
    const bool fix = g_fix.timeout_told;
    Session h, a, b;
    a.rejoin_token = 1;
    b.rejoin_token = 2;
    h.timeout_ms = 1500;
    b.timeout_ms = 20000; // its own timeout is far (a guest whose host is in an editor: BUG-1419)
    std::string err, why;
    b.cb.disconnected = [&](const std::string& w) { why = w; };
    int a_saw_leave = 0;
    a.cb.player_leave = [&](uint8_t, uint8_t r) { a_saw_leave += r == 1 ? 1 : 100; };
    CHECK(h.host(0, "Alice", err));
    std::string addr = "127.0.0.1:" + std::to_string(h.port());
    CHECK(a.join(addr, "Bob", err) && b.join(addr, "Carol", err));
    tick({&h, &a, &b}, 400);
    tick({&h, &a}, 2200); // Carol's game stands: no reads, no sends
    bool b_in = id_named(h, "Carol") != 0xFF;
    tick({&h, &a, &b}, 500); // it goes on
    printf("  host: Carol in %d, told %u; Carol: connected %d '%s'; Bob saw %d timeout leave(s)\n", (int)b_in,
           h.timeouts_told(), (int)b.connected(), why.c_str(), a_saw_leave);
    CHECK(!b_in && a_saw_leave == 1 && id_named(h, "Bob") != 0xFF); // the host's 30 s rule (1.5 s here) as before
    CHECK(!b.connected() && why == std::string("rejected: ") + Session::kTimeoutText); // fails with timeout_told off
    if (fix)
        CHECK(h.timeouts_told() == 1);
    // not a ban: it joins again
    if (!b.connected())
        CHECK(b.join(addr, "Carol", err));
    tick({&h, &a, &b}, 400);
    CHECK(b.connected() && id_named(h, "Carol") != 0xFF);
    h.leave();
    a.leave();
    b.leave();
}

// ---- 0.7.15 B3 / B6: the message manifest's direction gate and the message family revisions ----

// BUG-1136: a guest that sends a type only the host sends (net/messages.def dir Host): the host drops it before any
// handler and counts it; a guest's own type still arrives. FAILS with `--off dir_gate` (the host's handler gets it)
static void test_dir_gate()
{
    printf("the host drops a host-only message type a guest sends (BUG-1136)\n");
    Session h, a;
    std::string err;
    int dna = 0, dna_add = 0, unknown = 0;
    h.cb.custom = [&](uint8_t t, uint8_t, Reader&) {
        dna += t == MSG_DNA || t == MSG_SETTINGS || t == MSG_WELCOME;
        dna_add += t == MSG_DNA_ADD;
        unknown += t == 200;
    };
    CHECK(h.host(0, "Alice", err));
    CHECK(a.join("127.0.0.1:" + std::to_string(h.port()), "Bob", err));
    tick({&h, &a}, 300);
    Writer w;
    w.f32(99999.f);
    a.broadcast_reliable(MSG_DNA, w);      // host-only: the shared DNA total
    a.broadcast_reliable(MSG_SETTINGS, w); // host-only: the session settings
    a.broadcast_reliable(MSG_WELCOME, w);  // host-only, a session type
    a.broadcast_reliable(MSG_DNA_ADD, w);  // a guest's own
    a.broadcast_reliable(200, w);          // a type this build does not know (a newer guest): passes as before
    tick({&h, &a}, 300);
    printf("  host: host-only types delivered %d, guest type %d, unknown %d, dropped %u\n", dna, dna_add, unknown,
           h.dir_drops());
    CHECK(dna == 0 && h.dir_drops() == 3);
    CHECK(dna_add == 1 && unknown == 1);
    CHECK(h.status().find("manifest: dir_drops=3") != std::string::npos);
    h.leave();
    a.leave();
}

// v0.7.14's HELLO / WELCOME readers (protocol.h of the tag, verbatim): they must read a 0.7.15 HELLO / WELCOME
// (CAP_FAMILIES after CAP_VERSION) exactly as one of 0.7.14
struct Hello0714 {
    uint16_t proto = 0;
    uint32_t build = 0;
    std::string name;
    bool ext = false;
    uint32_t caps = 0;
    bool has_token = false;
    uint64_t token = 0;
    std::string version;
    bool read(Reader& r)
    {
        proto = r.u16(); build = r.u32(); name = r.str8();
        if (!r.ok())
            return false;
        caps = 0;
        has_token = false;
        token = 0;
        ext = r.left() >= 4;
        if (ext)
            caps = r.u32();
        if ((caps & CAP_TOKEN) && r.left() >= 8) { // a short payload: no token, not a failed read
            r.raw(&token, 8);
            has_token = true;
        }
        version.clear();
        if ((caps & CAP_VERSION) && r.left() >= 1) {
            Reader v = r; // a bad payload leaves the HELLO readable
            std::string s = v.str8();
            if (v.ok()) {
                version = s;
                r = v;
            }
        }
        return true;
    }
};

// B6 (BUG-1137): CAP_FAMILIES in HELLO / WELCOME: read back, ignored by 0.7.14's readers, absent from a 0.7.14-shaped
// message, and a cut or overlong list leaves the message readable without families
static void test_families_wire()
{
    printf("HELLO / WELCOME family revisions (CAP_FAMILIES): round trip, old readers, bad payloads (BUG-1137)\n");
    std::vector<FamilyRev> fams = {{1, 1, 0}, {3, 2, 5}, {8, 1, 1}};
    Hello h;
    h.name = "Bob";
    h.build = 0xdc04aee5;
    h.has_token = true;
    h.token = 0x1122334455667788ull;
    h.version = "coop 0.7.15, SporeKit 0.7.15, GOG 2024 dc04aee5";
    h.families = fams;
    Writer w;
    h.write(w);
    {
        Reader r(w.data.data(), w.size());
        Hello g;
        CHECK(g.read(r) && g.has_families && g.families == fams && g.version == h.version && g.token == h.token &&
              (g.caps & CAP_FAMILIES) && r.left() == 0);
        Reader r2(w.data.data(), w.size());
        Hello0714 o;
        CHECK(o.read(r2) && o.name == "Bob" && o.version == h.version && o.has_token && o.token == h.token &&
              o.proto == kProtoVersion && o.build == h.build);
    }
    { // 0.7.14's shape (no CAP_FAMILIES): no families, the rest as before
        Hello o = h;
        o.caps &= ~(uint32_t)CAP_FAMILIES;
        Writer wo;
        o.write(wo);
        Reader r(wo.data.data(), wo.size());
        Hello g;
        CHECK(g.read(r) && !g.has_families && g.families.empty() && g.version == h.version);
    }
    for (size_t cut = w.size() - 1; cut + 16 > w.size() && cut > 0; cut--) { // a cut list: readable, no families
        Reader r(w.data.data(), cut);
        Hello g;
        CHECK(g.read(r) && !g.has_families && g.name == "Bob");
    }
    { // a count over kMaxFamilies: no families
        Hello o = h;
        o.families.clear();
        Writer wo;
        o.write(wo);
        wo.data.back() = (uint8_t)(kMaxFamilies + 1);
        for (size_t i = 0; i < (kMaxFamilies + 1) * 5; i++)
            wo.u8(1);
        Reader r(wo.data.data(), wo.size());
        Hello g;
        CHECK(g.read(r) && !g.has_families && g.version == h.version);
    }
    Welcome wl;
    wl.your_id = 2;
    wl.world = 77;
    wl.players = {{0, "H", "vh"}, {2, "B", "vb"}};
    wl.host_version = "vh";
    wl.families = fams;
    Writer ww;
    wl.write(ww);
    Reader rw(ww.data.data(), ww.size());
    Welcome got;
    CHECK(got.read(rw) && got.has_families && got.families == fams && got.host_version == "vh" && got.world == 77 &&
          got.players.size() == 2 && got.players[1].version == "vb" && rw.left() == 0);
    // what 0.7.14's Welcome::read reads (the same code up to the versions; it stops there): the 0.7.14 fields
    Welcome old = wl;
    old.caps &= ~(uint32_t)CAP_FAMILIES;
    Writer wo;
    old.write(wo);
    CHECK(wo.size() + 1 + fams.size() * 5 == ww.size() &&
          std::equal(wo.data.begin() + 9 + 1 + 2 + 1 + 2, wo.data.end(), ww.data.begin() + 9 + 1 + 2 + 1 + 2));
}

// B6 (BUG-1137, owner decision 7): a guest of another family revision in a family the host's stage uses is refused with
// a text naming both versions; one in a family the stage does not use joins and is warned when the host goes there; an
// older guest (no revisions: rev 1 of each) against a bumped host family is refused; a guest refuses an older host by
// the host's first state. FAILS with `--off family_check` (everybody joins, as in 0.7.14)
static void test_family_check()
{
    printf("message family revisions: refused only for a family the stage uses (BUG-1137)\n");
    constexpr uint32_t kCreature = 0x1654C01, kSpace = 0x1654C05;
    auto plant = [](Session& s, uint8_t fam, uint16_t rev) {
        for (auto& f : s.families)
            if (f.family == fam)
                f.rev = rev;
    };
    std::string err;
    { // the host plays Creature with Creature rev 2; the guest has rev 1
        Session h, a;
        h.version = "coop 0.7.16, SporeKit 0.7.16, GOG 2024 dc04aee5";
        a.version = "coop 0.7.15, SporeKit 0.7.15, GOG 2024 dc04aee5";
        h.mode = kCreature;
        plant(h, (uint8_t)Family::creature, 2);
        std::string why, host_line;
        a.cb.disconnected = [&](const std::string& w) { why = w; };
        h.cb.compat = [&](uint8_t, const std::string& t, bool refused) { host_line = refused ? t : ""; };
        CHECK(h.host(0, "Alice", err));
        CHECK(a.join("127.0.0.1:" + std::to_string(h.port()), "Bob", err));
        tick({&h, &a}, 400);
        printf("  guest: '%s'\n  host: '%s'\n", why.c_str(), host_line.c_str());
        CHECK(!a.connected() && h.players().size() == 1 && h.compat_refused() == 1);
        CHECK(why.find("Alice plays SporeCoop 0.7.16; you have SporeCoop 0.7.15: the Creature messages") != std::string::npos &&
              why.find("revision 2 there, 1 here") != std::string::npos);
        CHECK(host_line.find("Bob (SporeCoop 0.7.15) was not let in: the Creature messages") != std::string::npos &&
              host_line.find("revision 1 there, 2 here; you have SporeCoop 0.7.16") != std::string::npos);
        h.leave();
        a.leave();
    }
    { // Space rev 2 on the host while it plays Creature: joins; the host going to Space warns both
        Session h, a;
        h.mode = kCreature;
        plant(h, (uint8_t)Family::space, 2);
        std::string warn, notice;
        h.cb.compat = [&](uint8_t, const std::string& t, bool refused) { warn = refused ? "REFUSED " + t : t; };
        a.cb.custom = [&](uint8_t t, uint8_t, Reader& r) {
            if (t == MSG_NOTICE)
                notice = r.str8();
        };
        CHECK(h.host(0, "Alice", err));
        CHECK(a.join("127.0.0.1:" + std::to_string(h.port()), "Bob", err));
        tick({&h, &a}, 400);
        CHECK(a.connected() && warn.empty());
        h.mode = kSpace;
        tick({&h, &a}, 300);
        printf("  host to Space: '%s' / guest's notice '%s'\n", warn.c_str(), notice.c_str());
        CHECK(a.connected() && warn.find("the Space messages") != std::string::npos &&
              notice.find("the Space messages") != std::string::npos);
        h.leave();
        a.leave();
    }
    { // an older guest (no revisions) against a host whose Creature family is rev 2: refused; unplanted: joins
        Session h, a, b;
        a.send_families = false;
        b.send_families = false;
        h.mode = kCreature;
        plant(h, (uint8_t)Family::creature, 2);
        CHECK(h.host(0, "Alice", err));
        std::string addr = "127.0.0.1:" + std::to_string(h.port());
        CHECK(a.join(addr, "Old", err));
        tick({&h, &a}, 400);
        CHECK(!a.connected());
        h.families = compat::my_families();
        CHECK(b.join(addr, "Old2", err));
        tick({&h, &b}, 400);
        CHECK(b.connected());
        h.leave();
        a.leave();
        b.leave();
    }
    { // an older host (no revisions): the guest refuses it for an always-used family at WELCOME, for a stage family at
      // the host's first state
        Session h, a, b;
        h.send_families = false;
        plant(a, (uint8_t)Family::session, 3);
        plant(b, (uint8_t)Family::creature, 2);
        std::string wa, wb;
        a.cb.disconnected = [&](const std::string& w) { wa = w; };
        b.cb.disconnected = [&](const std::string& w) { wb = w; };
        b.cb.player_state = [](const PlayerState&) {};
        CHECK(h.host(0, "Alice", err));
        std::string addr = "127.0.0.1:" + std::to_string(h.port());
        CHECK(a.join(addr, "Bob", err) && b.join(addr, "Carol", err));
        tick({&h, &a, &b}, 400);
        CHECK(!a.connected() && wa.find("the session messages") != std::string::npos);
        CHECK(b.connected());
        PlayerState st;
        st.mode = kCreature;
        h.send_state(st);
        tick({&h, &b}, 300);
        printf("  older host: '%s' / '%s'\n", wa.c_str(), wb.c_str());
        CHECK(!b.connected() && wb.find("the Creature messages") != std::string::npos &&
              wb.find("revision 1 there, 2 here") != std::string::npos);
        h.leave();
        a.leave();
        b.leave();
    }
}

// BUG-2224: cross-stage active messages (WSTATE / RIVALS_FACTION in npc; VOTE in creature) must enforce
// major-revision compatibility in Cell and Space joins while keeping unrelated stage families, menus, and
// minor-version differences interoperable.
static void test_bug2224_cross_stage_family_compat()
{
    printf("cross-stage family compatibility in Cell and Space joins (BUG-2224)\n");
    constexpr uint32_t kCell = 0x1654C00, kSpace = 0x1654C05;
    auto plant_rev = [](Session& s, Family fam, uint16_t rev) {
        for (auto& f : s.families)
            if (f.family == (uint8_t)fam)
                f.rev = rev;
    };
    auto plant_minor = [](Session& s, Family fam, uint16_t minor) {
        for (auto& f : s.families)
            if (f.family == (uint8_t)fam)
                f.minor = minor;
    };
    auto try_join = [&](uint32_t host_mode, Family fam, uint16_t rev, uint16_t minor, bool expect_connect) {
        Session h, g;
        h.mode = host_mode;
        if (rev)
            plant_rev(h, fam, rev);
        if (minor)
            plant_minor(h, fam, minor);
        std::string err;
        CHECK(h.host(0, "Alice", err));
        CHECK(g.join("127.0.0.1:" + std::to_string(h.port()), "Bob", err));
        tick({&h, &g}, 400);
        CHECK(g.connected() == expect_connect);
        if (!expect_connect)
            CHECK(h.compat_refused() == 1);
        h.leave();
        g.leave();
    };
    // Active cross-stage mismatches MUST be refused:
    try_join(kCell, Family::npc, 2, 0, false);      // MSG_WSTATE cell_spent/cell_spend_ack + RIVALS_FACTION Cell
    try_join(kSpace, Family::npc, 2, 0, false);     // MSG_WSTATE civ_design + RIVALS_FACTION Space
    try_join(kCell, Family::creature, 2, 0, false); // MSG_VOTE Cell->Creature transition + MSG_PROGRESS Cell
    // Passing controls: unrelated families, menu joins, and minor-version differences MUST remain allowed:
    try_join(kCell, Family::tribe, 2, 0, true);
    try_join(kCell, Family::civ, 2, 0, true);
    try_join(kCell, Family::space, 2, 0, true);
    try_join(kSpace, Family::cell, 2, 0, true);
    try_join(0, Family::npc, 2, 0, true);
    try_join(0, Family::creature, 2, 0, true);
    try_join(kCell, Family::npc, 0, 99, true);
    try_join(kSpace, Family::npc, 0, 99, true);
    try_join(kCell, Family::creature, 0, 99, true);
}

// BUG-1282 / BUG-1283 (lab run 20261119-104136): the guest's gate "does the host relay its drama events and send the
// nest alpha bit" (net/compat.h host_relays_world_events) asked peer_families(0), which answers only on the host, so a
// guest of a 0.7.16 host never took the host's events or alpha bits. host_families() is the guest's view of the host's
// WELCOME: a 0.7.16 host passes the gate, a host that sent no revisions (before 0.7.15) and one at npc 1.1
// (0.7.15.2) do not; the host itself has no host_families
static void test_host_families()
{
    printf("guest: the host's family revisions from its WELCOME, the npc 1.2 gate (BUG-1282, BUG-1283)\n");
    std::string err;
    auto npc_minor = [](Session& s, uint16_t minor) {
        for (auto& f : s.families)
            if (f.family == (uint8_t)Family::npc)
                f.minor = minor;
    };
    for (int c = 0; c < 3; c++) { // 0: this build, 1: npc 1.1 (0.7.15.2), 2: no revisions (before 0.7.15)
        Session h, a;
        if (c == 1)
            npc_minor(h, 1);
        if (c == 2)
            h.send_families = false;
        bool has = true;
        std::vector<FamilyRev> fam;
        CHECK(!a.host_families(has, fam)); // not joined yet
        CHECK(h.host(0, "Alice", err));
        CHECK(a.join("127.0.0.1:" + std::to_string(h.port()), "Bob", err));
        tick({&h, &a}, 400);
        CHECK(a.connected());
        CHECK(!h.host_families(has, fam));              // the host has no host
        CHECK(!a.peer_families(0, has, fam));           // the host-only question (the cause of the bug)
        CHECK(a.host_families(has, fam));
        bool gate = compat::host_relays_world_events(fam, has);
        printf("  case %d: has=%d families=%zu gate=%d\n", c, (int)has, fam.size(), (int)gate);
        CHECK(has == (c != 2));
        CHECK(gate == (c == 0));
        if (c == 0)
            CHECK(fam == compat::my_families());
        h.leave();
        a.leave();
    }
}

// BUG-1296 (found by the Lineages fork, PR #196, its BUG-9098): does a world-sized reliable transfer stall on a
// constrained lossy path? A model of such a path (ours, not the fork's): 200 packets/s through a 16-packet queue (a
// full queue drops), 60 ms each way, 1 % random loss both ways; the sender flushes once a 33 ms frame as Session::flush
// does (an unreliable player state first, then up to kAckWindow / 3 packets on an internet round trip), the receiver
// acks each frame and when ack_urgent. 1.5 MB in 1100-byte reliable messages must arrive in order, all of it, at no
// less than half the path's rate, and the player state keeps arriving (it rides every flush). A regression check: the
// transfer does not stall in ours (the fork's rate control there did not make it faster either).
struct BottleneckResult {
    int got = 0;
    double secs = 0;
    uint32_t sent = 0, resends = 0, dropped = 0, states_sent = 0, states_got = 0;
};
static BottleneckResult bottleneck_case(uint32_t seed, uint32_t serve_ms = 5, size_t cap = 16, uint32_t loss_pm = 10,
                                       int msgs = 1500)
{
    BottleneckResult res;
    Connection a, b;
    a.peer_split = b.peer_split = true;
    const int kMsgs = msgs;
    for (int i = 0; i < kMsgs; i++) {
        Writer w;
        w.u32(i);
        std::vector<uint8_t> pad(1096, (uint8_t)i);
        w.raw(pad.data(), pad.size());
        a.send_reliable(MSG_WORLD_CHUNK, w);
    }
    uint32_t rng = seed * 2654435761u;
    auto lost = [&] {
        rng = rng * 1103515245u + 12345u;
        return (rng >> 16) % 1000 < loss_pm;
    };
    struct InFlight {
        uint32_t at;
        std::vector<uint8_t> pkt;
    };
    std::deque<std::vector<uint8_t>> queue; // the bottleneck's queue (A -> B)
    std::vector<InFlight> to_b, to_a;
    uint32_t next_serve = 0;
    int expect = 0;
    bool order_ok = true;
    auto deliver_b = [&](uint8_t type, Reader& r) {
        if (type == MSG_WORLD_CHUNK) {
            int i = (int)r.u32();
            order_ok &= i == expect;
            expect++;
            res.got++;
        } else if (type == MSG_PLAYER_STATE)
            res.states_got++;
    };
    auto none = [](uint8_t, Reader&) {};
    std::vector<uint8_t> pkt;
    const uint32_t t0 = 1000;
    uint32_t now = t0;
    for (; now < t0 + 300000 && res.got < kMsgs; now++) {
        if ((now - t0) % 33 == 0) { // the sender's frame
            Writer st;
            st.u32(now);
            a.send_unreliable(MSG_PLAYER_STATE, st, true);
            res.states_sent++;
            int burst = a.rtt_ms < 40.f ? (int)kAckWindow : (int)kAckWindow / 3;
            for (int i = 0; (i < burst || (i < burst + 64 && a.unreliable_queued() > 0)) && a.build_packet(now, pkt); i++) {
                res.sent++;
                if (queue.size() >= cap)
                    res.dropped++;
                else
                    queue.push_back(pkt);
            }
            a.drop_unreliable();
        }
        if ((now - t0) % 33 == 16 && b.build_packet(now, pkt)) // the receiver's frame
            to_a.push_back({now + 60, pkt});
        if (!queue.empty() && now >= next_serve) { // the bottleneck serves one packet each 5 ms
            if (!lost())
                to_b.push_back({now + 60, queue.front()});
            queue.pop_front();
            next_serve = now + serve_ms;
        }
        for (size_t i = 0; i < to_b.size();)
            if (to_b[i].at <= now) {
                b.on_packet(to_b[i].pkt.data(), to_b[i].pkt.size(), now, deliver_b);
                to_b.erase(to_b.begin() + i);
                if (b.ack_urgent() && b.build_packet(now, pkt))
                    to_a.push_back({now + 60, pkt});
            } else
                i++;
        for (size_t i = 0; i < to_a.size();)
            if (to_a[i].at <= now) {
                if (!lost())
                    a.on_packet(to_a[i].pkt.data(), to_a[i].pkt.size(), now, none);
                to_a.erase(to_a.begin() + i);
            } else
                i++;
    }
    res.secs = (now - t0) / 1000.0;
    res.resends = a.stats.resends;
    if (!order_ok)
        res.got = -1;
    return res;
}
static void test_bulk_bottleneck()
{
    printf("a world-sized transfer through a 200 packet/s bottleneck with a 16-packet queue does not stall (BUG-1296)\n");
    for (uint32_t seed = 1; seed <= 3; seed++) {
        BottleneckResult r = bottleneck_case(seed);
        printf("  seed %u: %d of 1500 in %.1f s (sent %u, resends %u, dropped at the queue %u, player states %u of %u)\n", seed,
               r.got, r.secs, r.sent, r.resends, r.dropped, r.states_got, r.states_sent);
        CHECK(r.got == 1500);
        // the path: 200 packets/s x ~1.1 KB, 1.5 MB in about 7.5 s at best; no stall means at least half that rate
        CHECK(r.secs < 15.0);
        CHECK(r.states_got * 10 >= r.states_sent * 8); // the player state keeps arriving during the transfer
    }
    // a worse path: 50 packets/s, an 8-packet queue, 3 % loss both ways, 600 messages (~660 KB): 12 s at best
    for (uint32_t seed = 1; seed <= 2; seed++) {
        BottleneckResult r = bottleneck_case(seed, 20, 8, 30, 600);
        printf("  slow path, seed %u: %d of 600 in %.1f s (sent %u, resends %u, dropped at the queue %u, player states %u of %u)\n",
               seed, r.got, r.secs, r.sent, r.resends, r.dropped, r.states_got, r.states_sent);
        CHECK(r.got == 600);
        CHECK(r.secs < 30.0);
        CHECK(r.states_got * 10 >= r.states_sent * 7);
    }
}

// BUG-1281: a peer running the Lineages fork (PR #196, based on 0.7.14.1) is refused in both roles before any of its
// messages is used. The HELLO / WELCOME bytes are built here field by field the way the fork's net/protocol.h
// Hello::write / Welcome::write lays them out (fork commit 93690d6a; no fork code is run): caps CAP_SPLIT | CAP_VERSION
// | CAP_LIBRARY (32) | CAP_CAMPAIGN_PROFILE (8, a str8 "<version> / base parts" where ours has the family list).
// FAILS with `--off refuse_fork` (the fork joins as an older 0.7.x, rev 1 of every family)
static const char* kForkVersion = "coop 0.7.14.1-lineages64-dev, SporeKit 0.3.17, GOG 2024 dc04aee5";
static std::vector<uint8_t> fork_hello(const std::string& name, const std::string& version, bool token)
{
    Writer w;
    w.u16(7);           // kProtoVersion (unchanged in the fork)
    w.u32(0);           // build (0: no build check in the tests)
    w.str8(name);
    w.u32(1u | 4u | 32u | 8u | (token ? 2u : 0u));
    if (token) {
        uint64_t t = 0x1122334455667788ull;
        w.raw(&t, 8);
    }
    w.str8(version);                                    // CAP_VERSION
    w.str8("0.7.14.1-lineages64-dev / base parts");     // CAP_CAMPAIGN_PROFILE (bit 8)
    return w.data;
}
static std::vector<uint8_t> fork_welcome(uint8_t your_id)
{
    Writer w;
    w.u8(your_id);
    w.u32(0x12345678); // world
    w.u8(2);
    w.u8(0); w.str8("Fork");
    w.u8(your_id); w.str8("Bob");
    w.u32(1u | 4u | 32u | 8u);
    w.str8(kForkVersion); // CAP_VERSION: the host's, then n x (id, version) of the players
    w.u8(0);
    w.str8("0.7.14.1-lineages64-dev / Creepy & Cute"); // CAP_CAMPAIGN_PROFILE
    return w.data;
}
static void test_fork_refused()
{
    printf("a Lineages fork peer is refused in both roles (BUG-1281)\n");
    { // the wire: the fork's HELLO reads with bit 8 set and no family list; ours and an older one do not look like it
        auto b = fork_hello("Bob", kForkVersion, true);
        Reader r(b.data(), b.size());
        Hello h;
        CHECK(h.read(r) && h.version == kForkVersion && (h.caps & CAP_FAMILIES) && !h.has_families && h.has_token);
        CHECK(compat::is_fork(h.version, h.caps, h.has_families));
        auto b2 = fork_hello("Bob", "coop 0.7.14.1, SporeKit 0.3.17, GOG 2024 dc04aee5", false); // a renamed fork build
        Reader r2(b2.data(), b2.size());
        Hello h2;
        CHECK(h2.read(r2) && compat::is_fork(h2.version, h2.caps, h2.has_families));
        CHECK(compat::is_fork("coop 0.7.14.1-Lineages, SporeKit 0.3.17", CAP_SPLIT | CAP_VERSION, false));
        Hello ours;
        ours.version = "coop 0.7.16, SporeKit 0.7.16, GOG 2024 dc04aee5";
        ours.families = compat::my_families();
        Writer wo;
        ours.write(wo);
        Reader ro(wo.data.data(), wo.size());
        Hello got;
        CHECK(got.read(ro) && got.has_families && !compat::is_fork(got.version, got.caps, got.has_families));
        CHECK(!compat::is_fork("coop 0.7.14.1, SporeKit 0.7.14.1, GOG 2024 dc04aee5", CAP_SPLIT | CAP_VERSION, false));
        CHECK(!compat::is_fork("", 0, false)); // 0.7.2 shape
        auto bw = fork_welcome(1);
        Reader rw(bw.data(), bw.size());
        Welcome wl;
        CHECK(wl.read(rw) && wl.host_version == kForkVersion && !wl.has_families &&
              compat::is_fork(wl.host_version, wl.caps, wl.has_families));
    }
    std::string err;
    { // our host, a fork guest: REJECT with the text, never in the roster
        Session h, f;
        h.version = "coop 0.7.16, SporeKit 0.7.16, GOG 2024 dc04aee5";
        f.test_hello = fork_hello("Bob", kForkVersion, true);
        std::string why, host_line;
        bool joined = false;
        f.cb.disconnected = [&](const std::string& w) { why = w; };
        h.cb.compat = [&](uint8_t, const std::string& t, bool refused) { host_line = refused ? t : ""; };
        h.cb.player_join = [&](const PlayerInfo&) { joined = true; };
        CHECK(h.host(0, "Alice", err));
        CHECK(f.join("127.0.0.1:" + std::to_string(h.port()), "Bob", err));
        tick({&h, &f}, 400);
        printf("  fork guest: '%s'\n  host: '%s'\n", why.c_str(), host_line.c_str());
        CHECK(!f.connected() && !joined && h.players().size() == 1 && h.fork_refused() == 1);
        CHECK(why.find("Alice plays SporeCoop 0.7.16; you have the Lineages fork of SporeCoop (SporeCoop 0.7.14.1-lineages64-dev)") !=
              std::string::npos);
        CHECK(host_line.find("Bob (the Lineages fork of SporeCoop, SporeCoop 0.7.14.1-lineages64-dev) was not let in") !=
              std::string::npos);
        // an ordinary guest still joins the same host
        Session a;
        CHECK(a.join("127.0.0.1:" + std::to_string(h.port()), "Carol", err));
        tick({&h, &a}, 400);
        CHECK(a.connected() && h.players().size() == 2);
        h.leave();
        f.leave();
        a.leave();
    }
    { // a fork host, our guest: the guest leaves at the WELCOME, nothing after it is delivered
        Session h, a;
        h.test_welcome = fork_welcome;
        std::string why;
        bool connected = false, chat = false;
        a.cb.disconnected = [&](const std::string& w) { why = w; };
        a.cb.connected = [&] { connected = true; };
        a.cb.chat = [&](uint8_t, const std::string&) { chat = true; };
        a.version = "coop 0.7.16, SporeKit 0.7.16, GOG 2024 dc04aee5";
        h.cb.player_join = [&](const PlayerInfo&) { h.send_chat("hello"); }; // goes out right behind the WELCOME
        CHECK(h.host(0, "Fork", err));
        CHECK(a.join("127.0.0.1:" + std::to_string(h.port()), "Bob", err));
        tick({&h, &a}, 400);
        printf("  our guest: '%s'\n", why.c_str());
        CHECK(!a.connected() && !connected && !chat && a.fork_refused() == 1);
        CHECK(why.find("Fork plays the Lineages fork of SporeCoop (SporeCoop 0.7.14.1-lineages64-dev); you have SporeCoop 0.7.16") !=
              std::string::npos);
        h.leave();
        a.leave();
    }
}

// WP-Q (BUG-0867): optional session password with connection-bound CAP_JOIN_PROOF, LAN lock flag, and log masking.
// Fails with `--off session_password` and `--nofix`.
static void test_session_password()
{
    printf("test_session_password...\n");
    // 1. Wire round-trip of CAP_JOIN_PROOF and DiscoverReply::flags
    {
        Hello out;
        out.name = "Bob";
        out.version = "coop 0.8.0";
        out.families = compat::my_families();
        out.has_join_proof = true;
        out.join_proof = join_proof(0x12345678u, "secret42");
        CHECK(out.join_proof.size() == 64);
        CHECK(out.join_proof != join_proof(0x12345679u, "secret42")); // connection-id bound
        CHECK(out.join_proof != join_proof(0x12345678u, "secret43"));
        Writer w;
        out.write(w);
        Hello in;
        Reader r(w.data.data(), w.size());
        CHECK(in.read(r));
        CHECK((in.caps & CAP_JOIN_PROOF) != 0 && in.has_join_proof && in.join_proof == out.join_proof);
        // Welcome never carries CAP_JOIN_PROOF
        Welcome wl;
        wl.caps = kMyCaps | CAP_JOIN_PROOF;
        Writer ww;
        wl.write(ww);
        Welcome wlin;
        Reader wr(ww.data.data(), ww.size());
        CHECK(wlin.read(wr) && (wlin.caps & CAP_JOIN_PROOF) == 0);
        // DiscoverReply lock flag round-trip + backward compat without trailing byte
        DiscoverReply dr;
        dr.port = 47810;
        dr.name = "Alice";
        dr.players = 1;
        dr.max_players = 4;
        dr.info = "Creature - Scalinus";
        dr.has_id = true;
        dr.host_id = 0xCAFEBABEu;
        dr.has_flags = true;
        dr.flags = DF_PASSWORD;
        Writer dw;
        dr.write(dw);
        DiscoverReply din;
        Reader drr(dw.data.data(), dw.size());
        CHECK(din.read(drr) && din.has_id && din.host_id == 0xCAFEBABEu && din.has_flags && (din.flags & DF_PASSWORD));
        // Older reply (without trailing flags byte)
        DiscoverReply dold;
        Reader drold(dw.data.data(), dw.size() - 1);
        CHECK(dold.read(drold) && dold.has_id && !dold.has_flags && dold.flags == 0);
    }

    // 2. Live session handshake + replay check + LAN discovery lock flag + no password leak in logs/status
    Session host;
    host.password = "secret42";
    host.lobby_info = "Creature - LockedWorld";
    std::string host_logs, guest_logs;
    host.cb.log = [&](const std::string& l) { host_logs += l + "\n"; };
    std::string err;
    CHECK(host.host(0, "Alice", err));
    const std::string addr = "127.0.0.1:" + std::to_string(host.port());

    // Host status must say password=yes and NEVER contain the raw password
    std::string st = host.status();
    CHECK(st.find("password=yes") != std::string::npos);
    CHECK(st.find("secret42") == std::string::npos);

    auto attempt = [&](const std::string& pw, bool send_caps, const std::vector<uint8_t>& raw_hello,
                       bool& connected, std::string& disc) {
        Session c;
        c.password = pw;
        c.send_caps = send_caps;
        c.test_hello = raw_hello;
        connected = false;
        disc.clear();
        c.cb.log = [&](const std::string& l) { guest_logs += l + "\n"; };
        c.cb.connected = [&] { connected = true; };
        c.cb.disconnected = [&](const std::string& why) { disc = why; };
        CHECK(c.join(addr, "Bob", err));
        for (int i = 0; i < 60 && !connected && disc.empty(); i++) {
            host.update();
            c.update();
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        c.leave();
        for (int i = 0; i < 5; i++) {
            host.update();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    };

    bool ok = false;
    std::string disc;
    // Empty password rejected
    attempt("", true, {}, ok, disc);
    CHECK(!ok && disc.find("Incorrect or missing server password.") != std::string::npos);
    // Wrong password rejected
    attempt("wrongpw", true, {}, ok, disc);
    CHECK(!ok && disc.find("Incorrect or missing server password.") != std::string::npos);
    // Pre-feature client (no HELLO caps) rejected with readable text
    attempt("secret42", false, {}, ok, disc);
    CHECK(!ok && disc.find("Incorrect or missing server password.") != std::string::npos);
    // Replay of a HELLO signed for a different conn_id rejected
    {
        Hello replay;
        replay.name = "Bob";
        replay.families = compat::my_families();
        replay.has_join_proof = true;
        replay.join_proof = join_proof(0xDEAD0001u, "secret42");
        Writer rw;
        replay.write(rw);
        attempt("", true, rw.data, ok, disc);
        CHECK(!ok && disc.find("Incorrect or missing server password.") != std::string::npos);
    }
    // Right password accepted
    attempt("secret42", true, {}, ok, disc);
    CHECK(ok && disc.empty());

    // LAN discovery shows DF_PASSWORD lock flag for password-protected host
    {
        Discovery disc_cli;
        uint32_t lo = 0x0100007Fu;
        disc_cli.targets = {lo};
        disc_cli.ports = {host.port()};
        CHECK(disc_cli.start());
        bool saw_locked = false;
        for (int i = 0; i < 40 && !saw_locked; i++) {
            uint32_t t = now_ms();
            disc_cli.update(t);
            host.update();
            for (auto& g : disc_cli.games(t))
                if (g.info.port == host.port() && g.info.has_flags && (g.info.flags & DF_PASSWORD))
                    saw_locked = true;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        disc_cli.stop();
        CHECK(saw_locked);
    }

    // Raw password must NEVER appear in logs
    CHECK(host_logs.find("secret42") == std::string::npos);
    CHECK(guest_logs.find("secret42") == std::string::npos);
    host.leave();
}

static void test_recent_servers()
{
    printf("test_recent_servers...\n");
    recent::List l;
    CHECK(l.empty());
    CHECK(!l.add("   "));
    CHECK(l.add("192.168.1.10:47810"));
    CHECK(l.add("Friends connect to: SporeCoop.Local:47811, 10.0.0.2:47811"));
    CHECK(l.size() == 2 && l.items()[0] == "SporeCoop.Local:47811" && l.items()[1] == "192.168.1.10:47810");
    // Deduplication is case-insensitive and moves entry to front
    CHECK(l.add("192.168.1.10:47810"));
    CHECK(l.size() == 2 && l.items()[0] == "192.168.1.10:47810");
    CHECK(l.add("sporecoop.local:47811"));
    CHECK(l.size() == 2 && l.items()[0] == "sporecoop.local:47811");
    // Cap at kMaxRecent (8), keeping most recent
    for (int i = 0; i < 10; i++)
        CHECK(l.add("10.0.0." + std::to_string(i + 1) + ":47810"));
    CHECK(l.size() == recent::kMaxRecent);
    CHECK(l.items().front() == "10.0.0.10:47810");
    CHECK(l.items().back() == "10.0.0.3:47810");
    // Save / load round-trip clears unused slots
    std::map<std::string, std::string> ini;
    l.save([&](const char* k, const std::string& v) { ini[k] = v; });
    recent::List l2;
    l2.load([&](const char* k) { return ini.count(k) ? ini[k] : std::string(); });
    CHECK(l2.items() == l.items());
    l2.clear();
    l2.add("127.0.0.1:47816");
    l2.save([&](const char* k, const std::string& v) { ini[k] = v; });
    CHECK(ini["server0"] == "127.0.0.1:47816" && ini["server1"].empty() && ini["server7"].empty());
}

// WP-C (BUG-0869): Cell warm reconnect receipt ledger, guest state machine, MSG_WORLD_DONE tail,
// CAP_RESUME_WORLD HELLO round-trip, and backward compatibility with older peers.
static void test_cell_warm_reconnect()
{
    printf("Cell warm reconnect ledger, guest state, WorldDone, CAP_RESUME_WORLD (BUG-0869)\n");
    using namespace world_resume;
    using WR = world_resume::RejectReason;
    { // 1. receipt generator: non-zero and distinct across serials / counters
        uint64_t r1 = make_receipt(1000, 1, 42);
        uint64_t r2 = make_receipt(1000, 2, 42);
        uint64_t r3 = make_receipt(1001, 1, 42);
        CHECK(r1 != 0 && r2 != 0 && r3 != 0 && r1 != r2 && r1 != r3 && r2 != r3);
    }
    { // 2. host ledger: 32-entry ring buffer cap, matching receipt accepted, mismatches rejected
        HostLedger ledger;
        CHECK(ledger.size() == 0);
        for (uint64_t i = 1; i <= kMaxReceipts + 5; i++) {
            HostEntry e;
            e.receipt = 0xA000000000000000ull + i;
            e.slot_key = "c:\\games\\game0\\karke.spo";
            e.world_id = 0x12345678u;
            e.stage_epoch = 3;
            e.slot_mtime = 133000000000000000ull + i;
            e.save_gen = i;
            e.food_total = (int32_t)(10 * i);
            e.transfer_world_id = 0xDEADBEEFu;
            ledger.record(e);
        }
        CHECK(ledger.size() == kMaxReceipts);
        // First 5 entries were evicted; entry 6 through 37 remain
        CHECK(ledger.find(0xA000000000000001ull) == nullptr);
        CHECK(ledger.find(0xA000000000000005ull) == nullptr);
        CHECK(ledger.find(0xA000000000000006ull) != nullptr);
        const uint64_t latest = 0xA000000000000000ull + (kMaxReceipts + 5);
        const HostEntry* found = ledger.find(latest);
        CHECK(found != nullptr && found->food_total == 370);

        HostQuery q;
        q.enabled = true;
        q.mode = kCellMode;
        q.slot_key = "c:\\games\\game0\\karke.spo";
        q.world_id = 0x12345678u;
        q.stage_epoch = 3;
        q.slot_mtime = 133000000000000000ull + (kMaxReceipts + 5);
        q.save_gen = kMaxReceipts + 5;
        q.save_in_flight = false;

        auto ok = ledger.validate(latest, q);
        CHECK(ok.ok && ok.reason == WR::None && ok.entry == found);

        // Switch OFF -> Disabled
        {
            HostQuery q2 = q;
            q2.enabled = false;
            auto r = ledger.validate(latest, q2);
            CHECK(!r.ok && r.reason == WR::Disabled);
        }
        // Not in Cell -> NotInCell
        {
            HostQuery q2 = q;
            q2.mode = 0x1654C01u; // Creature
            auto r = ledger.validate(latest, q2);
            CHECK(!r.ok && r.reason == WR::NotInCell);
        }
        // Empty / evicted receipt -> EmptyReceipt / UnknownReceipt
        {
            auto r0 = ledger.validate(0, q);
            auto r1 = ledger.validate(0xA000000000000001ull, q);
            CHECK(!r0.ok && r0.reason == WR::EmptyReceipt);
            CHECK(!r1.ok && r1.reason == WR::UnknownReceipt);
        }
        // Wrong world_id -> WorldMismatch
        {
            HostQuery q2 = q;
            q2.world_id = 0x87654321u;
            auto r = ledger.validate(latest, q2);
            CHECK(!r.ok && r.reason == WR::WorldMismatch);
        }
        // Wrong stage_epoch -> EpochMismatch
        {
            HostQuery q2 = q;
            q2.stage_epoch = 4;
            auto r = ledger.validate(latest, q2);
            CHECK(!r.ok && r.reason == WR::EpochMismatch);
        }
        // Wrong slot_key -> SlotMismatch
        {
            HostQuery q2 = q;
            q2.slot_key = "c:\\games\\game1\\karke.spo";
            auto r = ledger.validate(latest, q2);
            CHECK(!r.ok && r.reason == WR::SlotMismatch);
        }
        // Host save happened (save_gen bumped) -> SaveOccurred
        {
            HostQuery q2 = q;
            q2.save_gen = q.save_gen + 1;
            auto r = ledger.validate(latest, q2);
            CHECK(!r.ok && r.reason == WR::SaveOccurred);
        }
        // Slot mtime changed -> SlotModified
        {
            HostQuery q2 = q;
            q2.slot_mtime = q.slot_mtime + 100;
            auto r = ledger.validate(latest, q2);
            CHECK(!r.ok && r.reason == WR::SlotModified);
        }
        // Host save in flight -> SaveInFlight
        {
            HostQuery q2 = q;
            q2.save_in_flight = true;
            auto r = ledger.validate(latest, q2);
            CHECK(!r.ok && r.reason == WR::SaveInFlight);
        }
    }
    { // 3. GuestState lifecycle: PendingLoad -> Active -> survives disconnect -> clears on leave/host-switch
        GuestState gs;
        CHECK(gs.phase() == GuestState::Phase::Empty && gs.active_receipt() == 0);
        gs.arm_pending(0xCAFEBABE12345678ull, "127.0.0.1:47810", "127.0.0.1:47810",
                       "c:\\games\\game1\\karke.spo", 0x11223344u, 1, 1000);
        CHECK(gs.phase() == GuestState::Phase::PendingLoad && gs.active_receipt() == 0);
        // Still in old epoch 1 or load still queued -> stays PendingLoad
        CHECK(!gs.tick(kCellMode, 1, 0x11223344u, "c:\\games\\game1\\karke.spo", true, 1500));
        CHECK(!gs.tick(kCellMode, 1, 0x11223344u, "c:\\games\\game1\\karke.spo", false, 2000));
        // Menu -> Load -> Cell epoch 2 -> transitions to Active
        CHECK(!gs.tick(kMenuMode, 1, 0, "", false, 3000));
        CHECK(!gs.tick(kLoadMode, 1, 0, "", false, 4000));
        CHECK(gs.tick(kCellMode, 2, 0x11223344u, "c:\\games\\game1\\karke.spo", false, 5000));
        CHECK(gs.phase() == GuestState::Phase::Active && gs.active_receipt() == 0xCAFEBABE12345678ull);
        // Survives disconnect while in Cell
        gs.on_session_end(false);
        CHECK(gs.phase() == GuestState::Phase::Active);
        // Switch OFF returns 0 without losing receipt
        CHECK(gs.receipt_for_join(false, "127.0.0.1:47810", "127.0.0.1:47810", kCellMode, 2, 0x11223344u) == 0);
        // Switch ON returns receipt for same host
        CHECK(gs.receipt_for_join(true, "127.0.0.1:47810", "127.0.0.1:47810", kCellMode, 2, 0x11223344u) ==
              0xCAFEBABE12345678ull);
        CHECK(gs.accept_ack(0xCAFEBABE12345678ull));
        CHECK(!gs.accept_ack(0x1111111111111111ull));
        // Editor visit inside Cell preserves Active
        const char* why = nullptr;
        CHECK(!gs.tick(kEditorMode, 2, 0, "", false, 6000, &why) && why == nullptr);
        CHECK(gs.phase() == GuestState::Phase::Active);
        // Leaving Cell to menu clears receipt
        CHECK(!gs.tick(kMenuMode, 2, 0, "", false, 7000, &why) && why != nullptr);
        CHECK(gs.phase() == GuestState::Phase::Empty && gs.active_receipt() == 0);
        // Switching host clears receipt
        gs.arm_pending(0x9988776655443322ull, "127.0.0.1:47810", "host-a",
                       "c:\\games\\game1\\karke.spo", 0x11223344u, 2, 8000);
        CHECK(gs.tick(kCellMode, 3, 0x11223344u, "c:\\games\\game1\\karke.spo", false, 9000));
        CHECK(gs.receipt_for_join(true, "127.0.0.1:47812", "host-b", kCellMode, 3, 0x11223344u) == 0);
        CHECK(gs.phase() == GuestState::Phase::Empty);
    }
    { // 4. WorldDone wire round-trip + backward compat with 4-byte legacy MSG_WORLD_DONE
        WorldDone d;
        d.world_id = 0x55667788u;
        d.has_receipt = true;
        d.resume_receipt = 0x0123456789ABCDEFull;
        d.flags = kFlagResumed;
        Writer w;
        d.write(w);
        CHECK(w.size() == 4 + 8 + 1);
        Reader r(w.data.data(), w.size());
        WorldDone got;
        CHECK(got.read(r) && got.world_id == d.world_id && got.has_receipt &&
              got.resume_receipt == d.resume_receipt && got.resumed() && r.left() == 0);
        // Legacy 4-byte MSG_WORLD_DONE decodes cleanly with no receipt
        Writer oldw;
        oldw.u32(0x11223344u);
        Reader oldr(oldw.data.data(), oldw.size());
        WorldDone oldg;
        CHECK(oldg.read(oldr) && oldg.world_id == 0x11223344u && !oldg.has_receipt && !oldg.resumed());
    }
    { // 5. CAP_RESUME_WORLD HELLO wire round-trip, Welcome stripping, and 0.7.14 backward compat
        Hello h;
        h.build = 0xABCD1234u;
        h.name = "Bob";
        h.version = "coop 0.8.0, SporeKit 0.8.0, GOG 2024 dc04aee5";
        h.has_token = true;
        h.token = 0x1122334455667788ull;
        h.families = compat::my_families();
        h.has_resume_receipt = true;
        h.resume_receipt = 0xFEDCBA9876543210ull;
        Writer w;
        h.write(w);
        Reader r(w.data.data(), w.size());
        Hello g;
        CHECK(g.read(r) && g.has_token && g.token == h.token && g.has_families && g.families == h.families &&
              (g.caps & CAP_RESUME_WORLD) && g.has_resume_receipt && g.resume_receipt == h.resume_receipt &&
              r.left() == 0);
        // 0.7.14 reader still reads HELLO carrying CAP_RESUME_WORLD (ignores unknown bit & trailing bytes)
        Reader r14(w.data.data(), w.size());
        Hello0714 old14;
        CHECK(old14.read(r14) && old14.name == "Bob" && old14.has_token && old14.token == h.token &&
              old14.version == h.version);
        // Truncated resume receipt leaves HELLO readable with has_resume_receipt == false
        Writer trunc = w;
        trunc.data.resize(trunc.data.size() - 3);
        Reader rt(trunc.data.data(), trunc.size());
        Hello gt;
        CHECK(gt.read(rt) && gt.has_families && !gt.has_resume_receipt && gt.resume_receipt == 0);
        // WELCOME never carries CAP_RESUME_WORLD
        Welcome wl;
        wl.your_id = 1;
        wl.world = 0x12345678u;
        wl.caps = kMyCaps | CAP_RESUME_WORLD;
        wl.host_version = "coop 0.8.0";
        wl.families = compat::my_families();
        Writer ww;
        wl.write(ww);
        Reader rw(ww.data.data(), ww.size());
        Welcome wg;
        CHECK(wg.read(rw) && (wg.caps & CAP_RESUME_WORLD) == 0 && wg.has_families);
    }
    { // 6. Live Session handshake: host reads peer_resume_receipt in cb.player_join; old guest has none
        Session h, g1, g2;
        std::string err;
        uint64_t seen_receipt = 0;
        bool seen_has = false;
        h.cb.player_join = [&](const PlayerInfo& pi) {
            seen_has = h.peer_resume_receipt(pi.id, seen_receipt);
        };
        CHECK(h.host(0, "Alice", err));
        g1.resume_receipt = 0xDEADBEEFCAFEBABEull;
        CHECK(g1.join("127.0.0.1:" + std::to_string(h.port()), "Bob", err));
        tick({&h, &g1}, 500);
        CHECK(g1.connected() && seen_has && seen_receipt == 0xDEADBEEFCAFEBABEull);

        // Older guest (no caps) still joins cleanly with no resume receipt
        seen_has = true;
        seen_receipt = 1;
        g2.send_caps = false;
        g2.resume_receipt = 0x1234ull;
        CHECK(g2.join("127.0.0.1:" + std::to_string(h.port()), "OldBob", err));
        tick({&h, &g1, &g2}, 500);
        CHECK(g2.connected() && !seen_has && seen_receipt == 0);
        g1.leave();
        g2.leave();
        h.leave();
    }
}

// BUG-1691: Session::in_welcome() is true during initial MSG_WELCOME roster hydration and false on live MSG_PLAYER_JOIN.
static void test_welcome_hydration_flag()
{
    printf("test_welcome_hydration_flag...\n");
    Session h, g1, g2, g3;
    std::string err;
    CHECK(h.host(0, "Host", err));
    std::string addr = "127.0.0.1:" + std::to_string(h.port());
    CHECK(g1.join(addr, "Bob", err));
    tick({&h, &g1}, 500);
    CHECK(g1.connected());

    int hydrated = 0, live = 0;
    g2.cb.player_join = [&](const PlayerInfo& pi) {
        if (g2.in_welcome())
            hydrated++;
        else
            live++;
        (void)pi;
    };
    CHECK(g2.join(addr, "Carol", err));
    tick({&h, &g1, &g2}, 500);
    CHECK(g2.connected() && !g2.in_welcome());
    CHECK(hydrated == 2 && live == 0); // Host + Bob were already present in MSG_WELCOME

    CHECK(g3.join(addr, "Dave", err));
    tick({&h, &g1, &g2, &g3}, 500);
    CHECK(g3.connected() && hydrated == 2 && live == 1); // Dave joined live after welcome

    g3.leave();
    g2.leave();
    g1.leave();
    h.leave();
}

// BUG-1742: session re-entrancy on drop_peer/timeout, deferred leave in handle_msg, first-frame relay budget,
// and 16-bit reliable queue wraparound ceiling (kMaxRelOut).
static void test_bug1742_session_reentrancy_and_relay_cap()
{
    printf("test_bug1742_session_reentrancy_and_relay_cap...\n");
    // 1. cb.player_leave calling leave() during Host timeout loop and NAT replacement
    {
        FakeNet fn;
        Session h;
        h.set_transport(&fn);
        h.clock = fake_ms;
        std::string err;
        g_fake_ms = 10000;
        h.timeout_ms = 500;
        CHECK(h.host(47810, "Host", err));
        Endpoint ep = ep4(10, 0, 0, 2, 40001);
        fn.in.push_back({ep, hello_datagram(100, "Bob", 0)});
        h.update();
        CHECK(h.players().size() == 2);
        int leaves = 0;
        h.cb.player_leave = [&](uint8_t, uint8_t) {
            leaves++;
            h.leave("reentrant-timeout");
        };
        g_fake_ms += 1000; // trigger host timeout
        h.update();
        CHECK(leaves == 1 && h.role() == Role::None);
    }
    {
        FakeNet fn;
        Session h;
        h.set_transport(&fn);
        h.clock = fake_ms;
        std::string err;
        g_fake_ms = 20000;
        CHECK(h.host(47810, "Host", err));
        Endpoint ep = ep4(10, 0, 0, 3, 40002);
        fn.in.push_back({ep, hello_datagram(200, "Bob", 0)});
        h.update();
        CHECK(h.players().size() == 2);
        int leaves = 0;
        h.cb.player_leave = [&](uint8_t, uint8_t) {
            leaves++;
            h.leave("reentrant-nat");
        };
        g_fake_ms += 3000; // >2s silent so NAT replacement drops old peer
        fn.in.push_back({ep, hello_datagram(201, "Bob", 0)});
        h.update();
        CHECK(leaves == 1 && h.role() == Role::None);
    }
    // 2. cb.connected calling leave() inside MSG_WELCOME aborts remaining cb.player_join / cb.old_peer
    {
        Session h, g1, g2;
        std::string err;
        h.send_caps = false; // would trigger cb.old_peer if MSG_WELCOME kept running after leave()
        CHECK(h.host(0, "Host", err));
        std::string addr = "127.0.0.1:" + std::to_string(h.port());
        CHECK(g1.join(addr, "Bob", err));
        tick({&h, &g1}, 400);
        CHECK(g1.connected());

        int joins = 0, old_peers = 0, conn = 0;
        g2.cb.connected = [&] {
            conn++;
            g2.leave("abort-on-connect");
        };
        g2.cb.player_join = [&](const PlayerInfo&) { joins++; };
        g2.cb.old_peer = [&](uint8_t, const std::string&) { old_peers++; };
        CHECK(g2.join(addr, "Carol", err));
        tick({&h, &g1, &g2}, 400);
        CHECK(conn == 1 && joins == 0 && old_peers == 0 && g2.role() == Role::None);
        g1.leave();
        h.leave();
    }
    // 3. Same-frame MSG_HELLO + relayed burst exceeding relay_burst triggers relay_drops == 1 on frame 1
    if (g_fix.relay_budget) {
        FakeNet fn;
        Session h;
        h.set_transport(&fn);
        h.clock = fake_ms;
        h.relay_burst = 100;
        h.relay_rate = 10;
        std::string err;
        g_fake_ms = 30000;
        CHECK(h.host(47810, "Host", err));
        Endpoint ep1 = ep4(10, 0, 0, 10, 40010);
        fn.in.push_back({ep1, hello_datagram(300, "Anchor", 0)});
        h.update();
        CHECK(h.players().size() == 2);

        Endpoint ep2 = ep4(10, 0, 0, 11, 40011);
        Connection c2;
        c2.conn_id = 301;
        c2.peer_split = true;
        Hello hl;
        hl.name = "Burster";
        hl.families = compat::my_families();
        Writer hw;
        hl.write(hw);
        c2.send_reliable(MSG_HELLO, hw);
        std::vector<uint8_t> pkt;
        CHECK(c2.build_packet(g_fake_ms, pkt));
        fn.in.push_back({ep2, pkt});
        // Queue 30 MSG_ANIM messages in the very same host update() frame as MSG_HELLO
        for (int i = 0; i < 30; i++) {
            AnimEvent ev;
            ev.id = 0;
            ev.anim = (uint32_t)(100 + i);
            Writer aw;
            ev.write(aw);
            c2.send_reliable(MSG_ANIM, aw);
        }
        while (c2.build_packet(g_fake_ms, pkt))
            fn.in.push_back({ep2, pkt});
        h.update();
        CHECK(h.limit_stats().relay_drops == 1);
    }
    // 4. Connection::send_reliable() caps rel_out_ at kMaxRelOut so 16-bit rel_id never wraps onto unacked entries
    {
        Connection c;
        c.peer_split = true;
        Writer w;
        w.u32(42);
        for (size_t i = 0; i < kMaxRelOut + 50; i++)
            c.send_reliable(MSG_CHAT, w);
        CHECK(c.pending_reliable() == kMaxRelOut);
        CHECK(c.stats.rel_overflow == 50);
        CHECK(c.next_rel_id() == (uint16_t)kMaxRelOut);
    }
}

// BUG-1743 / BUG-1750 / BUG-1760: HELLO rel_id!=0, pre-eviction compat check, client welcome/roster bounds,
// non-finite PlayerState drop, and DNS error redaction.
static void test_bug1743_handshake_roster_and_nan_state()
{
    printf("test_bug1743_handshake_roster_and_nan_state...\n");
    // 1. MSG_HELLO with rel_id != 0 must not pass carries_hello or open a half-open peer
    if (g_fix.halfopen_cap) {
        FakeNet fn;
        Session h;
        h.set_transport(&fn);
        h.clock = fake_ms;
        std::string err;
        g_fake_ms = 40000;
        CHECK(h.host(47810, "Host", err));
        Connection c;
        c.conn_id = 400;
        Writer dummy;
        dummy.u8(1);
        c.send_reliable(MSG_PING, dummy); // rel_id = 0
        std::vector<uint8_t> drop_pkt;
        CHECK(c.build_packet(g_fake_ms, drop_pkt)); // consume rel_id = 0 into a packet we do NOT send
        Hello hl;
        hl.name = "BadRelId";
        Writer hw;
        hl.write(hw);
        c.send_reliable(MSG_HELLO, hw); // rel_id = 1!
        std::vector<uint8_t> pkt;
        CHECK(c.build_packet(g_fake_ms + 50, pkt));
        fn.in.push_back({ep4(10, 0, 0, 20, 40020), pkt});
        h.update();
        CHECK(h.players().size() == 1); // never admitted or held
    }
    // 2. Incompatible build HELLO on NAT endpoint replacement must NOT evict live accepted peer
    {
        FakeNet fn;
        Session h;
        h.set_transport(&fn);
        h.clock = fake_ms;
        h.build = 0x11111111u;
        std::string err;
        g_fake_ms = 50000;
        CHECK(h.host(47810, "Host", err));
        Endpoint ep = ep4(10, 0, 0, 21, 40021);
        fn.in.push_back({ep, hello_datagram(500, "Alice", 0x11111111u)});
        h.update();
        CHECK(h.players().size() == 2);
        int leaves = 0;
        h.cb.player_leave = [&](uint8_t, uint8_t) { leaves++; };
        g_fake_ms += 3000; // >2s silent
        fn.in.push_back({ep, hello_datagram(501, "BadBuild", 0x22222222u)});
        h.update();
        CHECK(leaves == 0 && h.players().size() == 2);
    }
    // 3. Duplicate MSG_WELCOME ignored, invalid your_id rejected, MSG_PLAYER_JOIN deduplicated & bounded
    {
        FakeNet fn;
        Session cli;
        cli.set_transport(&fn);
        cli.clock = fake_ms;
        std::string err;
        g_fake_ms = 60000;
        int conn_n = 0, join_n = 0;
        cli.cb.connected = [&] { conn_n++; };
        cli.cb.player_join = [&](const PlayerInfo&) { join_n++; };
        CHECK(cli.join("10.0.0.1:47810", "Bob", err));
        cli.update();
        CHECK(!fn.out.empty());
        uint32_t cid = Connection::peek_conn(fn.out[0].second.data(), fn.out[0].second.size());
        Endpoint host_ep = ep4(10, 0, 0, 1, 47810);

        Connection hc;
        hc.conn_id = cid;
        hc.peer_split = true;
        auto send_from_host = [&](uint8_t type, const Writer& w) {
            hc.send_reliable(type, w);
            std::vector<uint8_t> pkt;
            while (hc.build_packet(g_fake_ms, pkt))
                fn.in.push_back({host_ep, pkt});
            cli.update();
        };
        Welcome wl;
        wl.your_id = 1;
        wl.players = {{0, "Host", ""}, {1, "Bob", ""}};
        wl.families = compat::my_families();
        Writer ww;
        wl.write(ww);
        send_from_host(MSG_WELCOME, ww);
        CHECK(conn_n == 1 && join_n == 1 && cli.players().size() == 2);
        // Duplicate MSG_WELCOME must be ignored
        send_from_host(MSG_WELCOME, ww);
        CHECK(conn_n == 1 && join_n == 1 && cli.players().size() == 2);
        // Invalid player id >= kMaxPlayers must be ignored
        PlayerJoin pj;
        pj.p = {(uint8_t)kMaxPlayers, "OOB", ""};
        Writer pw;
        pj.write(pw);
        send_from_host(MSG_PLAYER_JOIN, pw);
        CHECK(cli.players().size() == 2);
        // Valid player join id=2, then duplicate id=2 updates in place without duplicating
        pj.p = {2, "Carol", ""};
        pw.data.clear();
        pj.write(pw);
        send_from_host(MSG_PLAYER_JOIN, pw);
        CHECK(cli.players().size() == 3 && join_n == 2);
        pj.p = {2, "Carol2", ""};
        pw.data.clear();
        pj.write(pw);
        send_from_host(MSG_PLAYER_JOIN, pw);
        CHECK(cli.players().size() == 3 && join_n == 2 && cli.name_of(2) == "Carol2");
        cli.leave();
    }
    { // Invalid your_id == 0 in MSG_WELCOME must leave cleanly
        FakeNet fn;
        Session cli;
        cli.set_transport(&fn);
        cli.clock = fake_ms;
        std::string err;
        g_fake_ms = 65000;
        CHECK(cli.join("10.0.0.1:47810", "Bob", err));
        cli.update();
        uint32_t cid = Connection::peek_conn(fn.out[0].second.data(), fn.out[0].second.size());
        Connection hc;
        hc.conn_id = cid;
        Welcome wl;
        wl.your_id = 0; // collides with Host
        wl.players = {{0, "Host", ""}};
        wl.families = compat::my_families();
        Writer ww;
        wl.write(ww);
        hc.send_reliable(MSG_WELCOME, ww);
        std::vector<uint8_t> pkt;
        CHECK(hc.build_packet(g_fake_ms, pkt));
        fn.in.push_back({ep4(10, 0, 0, 1, 47810), pkt});
        cli.update();
        CHECK(cli.role() == Role::None);
    }
    // 4. BUG-1750: NaN / +Inf PlayerState is dropped by Session (neither delivered nor relayed)
    {
        Session h, g1, g2;
        std::string err;
        int host_got = 0, g2_got = 0;
        h.cb.player_state = [&](const PlayerState&) { host_got++; };
        g2.cb.player_state = [&](const PlayerState& st) { if (st.id != 0) g2_got++; };
        CHECK(h.host(0, "Host", err));
        std::string addr = "127.0.0.1:" + std::to_string(h.port());
        CHECK(g1.join(addr, "Bob", err) && g2.join(addr, "Carol", err));
        tick({&h, &g1, &g2}, 400);
        CHECK(g1.connected() && g2.connected());
        PlayerState bad_nan;
        bad_nan.pos.x = std::numeric_limits<float>::quiet_NaN();
        g1.send_state(bad_nan);
        PlayerState bad_inf;
        bad_inf.scale = std::numeric_limits<float>::infinity();
        g1.send_state(bad_inf);
        tick({&h, &g1, &g2}, 250);
        CHECK(host_got == 0 && g2_got == 0);
        PlayerState good;
        good.pos = {1.f, 2.f, 3.f};
        good.scale = 1.f;
        g1.send_state(good);
        tick({&h, &g1, &g2}, 250);
        CHECK(host_got > 0 && g2_got > 0);
        g2.leave();
        g1.leave();
        h.leave();
    }
    // 5. BUG-1760: redact_resolve_error masks raw host/IP and preserves timeout suffix
    {
        CHECK(redact_resolve_error("cannot resolve 203.0.113.5") == "cannot resolve <hidden>");
        CHECK(redact_resolve_error("cannot resolve my.home.dns (the name server does not answer)") ==
              "cannot resolve <hidden> (the name server does not answer)");
        CHECK(redact_resolve_error("connection to host lost (timeout)") == "connection to host lost (timeout)");
    }
}

// BUG-1801 (CORE-05, CORE-14): Client drops pre-WELCOME host messages; ClockAns/ClockSync/Digest reject NaN/Inf.
static void test_bug1801_pre_welcome_and_diag_nan()
{
    printf("test_bug1801_pre_welcome_and_diag_nan...\n");
    // 1. CORE-05: Client before MSG_WELCOME drops CHAT, PLAYER_JOIN, PLAYER_STATE, BYE, and custom messages,
    //    then accepts MSG_WELCOME and delivers subsequent messages normally.
    {
        FakeNet fn;
        Session cli;
        cli.set_transport(&fn);
        cli.clock = fake_ms;
        std::string err;
        g_fake_ms = 70000;
        int conn_n = 0, join_n = 0, chat_n = 0, state_n = 0, custom_n = 0, disc_n = 0;
        cli.cb.connected = [&] { conn_n++; };
        cli.cb.player_join = [&](const PlayerInfo&) { join_n++; };
        cli.cb.chat = [&](uint8_t, const std::string&) { chat_n++; };
        cli.cb.player_state = [&](const PlayerState&) { state_n++; };
        cli.cb.custom = [&](uint8_t, uint8_t, Reader&) { custom_n++; };
        cli.cb.disconnected = [&](const std::string&) { disc_n++; };
        CHECK(cli.join("10.0.0.1:47810", "Bob", err));
        cli.update();
        CHECK(!fn.out.empty());
        uint32_t cid = Connection::peek_conn(fn.out[0].second.data(), fn.out[0].second.size());
        Endpoint host_ep = ep4(10, 0, 0, 1, 47810);

        Connection hc;
        hc.conn_id = cid;
        hc.peer_split = true;
        auto send_rel = [&](uint8_t type, const Writer& w) {
            hc.send_reliable(type, w);
            std::vector<uint8_t> pkt;
            while (hc.build_packet(g_fake_ms, pkt))
                fn.in.push_back({host_ep, pkt});
            cli.update();
        };
        auto send_unrel = [&](uint8_t type, const Writer& w) {
            hc.send_unreliable(type, w);
            std::vector<uint8_t> pkt;
            while (hc.build_packet(g_fake_ms, pkt))
                fn.in.push_back({host_ep, pkt});
            cli.update();
        };

        // Pre-WELCOME host packets must all be dropped
        {
            Chat c{0, "early chat"};
            Writer w;
            c.write(w);
            send_rel(MSG_CHAT, w);
        }
        {
            PlayerJoin pj;
            pj.p = {2, "EarlyCarol", ""};
            Writer w;
            pj.write(w);
            send_rel(MSG_PLAYER_JOIN, w);
        }
        {
            PlayerState st;
            st.id = 0;
            st.pos = {1.f, 2.f, 3.f};
            Writer w;
            st.write(w);
            send_unrel(MSG_PLAYER_STATE, w);
        }
        {
            Writer w;
            w.u8(diag::kDigestReq);
            w.u32(1);
            send_rel(MSG_DIAG, w);
        }
        {
            Writer w;
            send_rel(MSG_BYE, w);
        }
        CHECK(conn_n == 0 && join_n == 0 && chat_n == 0 && state_n == 0 && custom_n == 0 && disc_n == 0);
        CHECK(cli.role() == Role::Client && !cli.connected() && cli.players().empty());

        // Now deliver MSG_WELCOME: handshake completes and subsequent messages work
        Welcome wl;
        wl.your_id = 1;
        wl.players = {{0, "Host", ""}, {1, "Bob", ""}};
        wl.families = compat::my_families();
        Writer ww;
        wl.write(ww);
        send_rel(MSG_WELCOME, ww);
        CHECK(conn_n == 1 && join_n == 1 && cli.connected() && cli.my_id() == 1);

        Chat c{0, "after welcome"};
        Writer cw;
        c.write(cw);
        send_rel(MSG_CHAT, cw);
        CHECK(chat_n == 1);
        cli.leave();
    }
    // 2. CORE-05: MSG_REJECT before MSG_WELCOME is still accepted and ends the join cleanly
    {
        FakeNet fn;
        Session cli;
        cli.set_transport(&fn);
        cli.clock = fake_ms;
        std::string err, why;
        g_fake_ms = 75000;
        cli.cb.disconnected = [&](const std::string& r) { why = r; };
        CHECK(cli.join("10.0.0.1:47810", "Bob", err));
        cli.update();
        uint32_t cid = Connection::peek_conn(fn.out[0].second.data(), fn.out[0].second.size());
        Connection hc;
        hc.conn_id = cid;
        Reject rej;
        rej.text = "full";
        Writer rw;
        rej.write(rw);
        hc.send_reliable(MSG_REJECT, rw);
        std::vector<uint8_t> pkt;
        CHECK(hc.build_packet(g_fake_ms, pkt));
        fn.in.push_back({ep4(10, 0, 0, 1, 47810), pkt});
        cli.update();
        CHECK(cli.role() == Role::None && why.find("full") != std::string::npos);
    }
    // 3. CORE-14: ClockReq/ClockAns/ClockSync reject NaN and Inf
    {
        const double dnan = std::numeric_limits<double>::quiet_NaN();
        const double dinf = std::numeric_limits<double>::infinity();
        {
            diag::ClockReq bad{1, dnan}, out;
            Writer w;
            bad.write(w);
            Reader r(w.data.data() + 1, w.size() - 1);
            CHECK(!out.read(r));
        }
        {
            diag::ClockAns bad1{1, dnan, 10.0}, bad2{1, 1.0, dinf}, out;
            Writer w1, w2;
            bad1.write(w1);
            bad2.write(w2);
            Reader r1(w1.data.data() + 1, w1.size() - 1);
            Reader r2(w2.data.data() + 1, w2.size() - 1);
            CHECK(!out.read(r1));
            CHECK(!out.read(r2));
        }
        diag::ClockSync cs;
        cs.add(dnan, 1.0, 10.0);
        cs.add(1.0, dnan, 10.0);
        cs.add(1.0, 1.1, dnan);
        cs.add(1.0, 1.1, dinf);
        cs.add(-dinf, 1.0, 10.0);
        CHECK(!cs.valid() && cs.samples() == 0);
        cs.add(10.0, 10.04, 100.02);
        cs.add(dnan, dnan, dnan);
        cs.add(20.0, 20.02, 110.01);
        CHECK(cs.valid() && cs.samples() == 2);
        CHECK(std::isfinite(cs.rtt()) && std::fabs(cs.rtt() - 0.02) < 1e-6);
        CHECK(std::isfinite(cs.offset()) && std::fabs(cs.offset() - 90.0) < 1e-6);
    }
    // 4. CORE-14: Digest::read rejects non-finite totals and Digest::compare never reports OK on NaN/Inf totals
    {
        const float fnan = std::numeric_limits<float>::quiet_NaN();
        const float finf = std::numeric_limits<float>::infinity();
        diag::Digest wire_bad;
        wire_bad.seq = 1;
        wire_bad.totals = {{diag::kTotalDna, fnan}};
        Writer w;
        wire_bad.write(w);
        diag::Digest parsed;
        Reader r(w.data.data() + 1, w.size() - 1);
        CHECK(!parsed.read(r));

        diag::Digest wire_inf;
        wire_inf.seq = 2;
        wire_inf.totals = {{diag::kTotalDna, finf}};
        Writer wi;
        wire_inf.write(wi);
        Reader ri(wi.data.data() + 1, wi.size() - 1);
        CHECK(!parsed.read(ri));

        diag::Digest h, g;
        h.mode = g.mode = 0x1654C00u;
        h.world = g.world = 0x12345u;
        h.totals = {{diag::kTotalDna, 100.f}};
        g.totals = {{diag::kTotalDna, fnan}};
        std::vector<std::pair<uint8_t, float>> recent = {{diag::kTotalDna, 100.f}, {diag::kTotalDna, fnan}};
        auto c1 = diag::compare(h, g, {}, &recent);
        CHECK(!c1.issues.empty());

        h.totals = {{diag::kTotalDna, fnan}};
        g.totals = {{diag::kTotalDna, fnan}};
        auto c2 = diag::compare(h, g, {}, &recent);
        CHECK(!c2.issues.empty());

        h.totals = {{diag::kTotalDna, 100.f}};
        g.totals = {{diag::kTotalDna, 100.f}, {diag::kTotalCellFood, finf}};
        auto c3 = diag::compare(h, g);
        CHECK(!c3.issues.empty());
    }
}

// NET-02: large burst of reliable + unreliable packets (>1024) before ACKs arrive must not evict unacked SentPkt records
static void test_net02_sent_cap_burst()
{
    printf("NET-02: burst >1024 reliable + unreliable packets without SentPkt eviction\n");
    Connection a, b;
    a.conn_id = b.conn_id = 0x51A2u;
    uint32_t now = 1000;
    const int kRelCount = 1400;
    for (int i = 0; i < kRelCount; i++) {
        Writer w;
        w.u32((uint32_t)i);
        a.send_reliable(MSG_CHAT, w);
    }
    // Queue 500 unreliable packets in parallel to try to crowd out reliable SentPkt tracking
    for (int i = 0; i < 500; i++) {
        Writer w;
        w.u32((uint32_t)i);
        a.send_unreliable(MSG_WORLD_TIME, w);
    }
    std::vector<std::vector<uint8_t>> flight;
    std::vector<uint8_t> pkt;
    for (int tick = 0; tick < 200; tick++) {
        now += 2;
        while (a.build_packet(now, pkt))
            flight.push_back(pkt);
        if (flight.size() >= 1500)
            break;
    }
    // Deliver buffered flight after a short delay, then exchange ACKs cleanly
    now += 80;
    int got_rel = 0;
    int expected_next = 0;
    auto on_b = [&](uint8_t type, Reader& r) {
        if (type == MSG_CHAT) {
            uint32_t idx = r.u32();
            CHECK(r.ok() && (int)idx == expected_next);
            expected_next++;
            got_rel++;
        }
    };
    for (const auto& p : flight)
        b.on_packet(p.data(), p.size(), now, on_b);
    for (int step = 0; step < 300 && (got_rel < kRelCount || a.pending_reliable() > 0); step++) {
        now += 15;
        while (b.build_packet(now, pkt))
            a.on_packet(pkt.data(), pkt.size(), now, [](uint8_t, Reader&) {});
        while (a.build_packet(now, pkt))
            b.on_packet(pkt.data(), pkt.size(), now, on_b);
    }
    CHECK(got_rel == kRelCount);
    CHECK(a.pending_reliable() == 0);
    CHECK(a.rtt_ms > 0.f);
}

// NET-19: sreport zip validation rejects deflate bombs, EOCD comments, local/central mismatches,
// data-descriptor flags, inter-entry/trailing gaps, Windows reserved stems, and CI duplicates,
// while accepting case-insensitive .INI files in settings/.
static void test_net19_sreport_zip_hardening()
{
    printf("NET-19: sreport check_zip hardening and case-insensitive .INI\n");
    auto make_zip = [](const std::vector<std::pair<std::string, std::string>>& entries) {
        std::vector<uint8_t> buf;
        sreport::ZipOut z;
        z.out = [&](const uint8_t* p, size_t n) {
            buf.insert(buf.end(), p, p + n);
            return true;
        };
        for (const auto& kv : entries)
            z.add(kv.first, reinterpret_cast<const uint8_t*>(kv.second.data()), kv.second.size());
        z.finish();
        return buf;
    };
    auto wr16 = [](std::vector<uint8_t>& v, size_t off, uint16_t x) {
        v[off] = (uint8_t)(x & 0xFF);
        v[off + 1] = (uint8_t)(x >> 8);
    };
    auto wr32 = [](std::vector<uint8_t>& v, size_t off, uint32_t x) {
        for (int i = 0; i < 4; i++)
            v[off + i] = (uint8_t)((x >> (8 * i)) & 0xFF);
    };

    // Valid zip including uppercase settings/COOP.INI
    {
        auto ok_zip = make_zip({{"logs/sporekit.log", "ok"}, {"settings/COOP.INI", "lang=en\n"}});
        std::string why;
        std::vector<std::string> names;
        CHECK(sreport::check_zip(ok_zip.data(), ok_zip.size(), &why, &names));
        CHECK(names.size() == 2);
    }
    // Windows reserved device stems rejected (including trailing spaces before extension)
    CHECK(!sreport::allowed_name("logs/CON.log"));
    CHECK(!sreport::allowed_name("logs/CON .log"));
    CHECK(!sreport::allowed_name("settings/COM1.ini"));
    CHECK(!sreport::allowed_name("settings/COM1   .ini"));
    CHECK(!sreport::allowed_name("logs/nul.txt"));
    CHECK(!sreport::allowed_name("logs/LPT9.dmp"));
    CHECK(sreport::allowed_name("settings/COOP.INI"));
    CHECK(sreport::allowed_name("logs/console.log"));

    // Case-insensitive duplicate rejected
    {
        auto dup = make_zip({{"logs/App.log", "a"}, {"logs/app.log", "b"}});
        std::string why;
        CHECK(!sreport::check_zip(dup.data(), dup.size(), &why));
    }
    // EOCD comment rejected
    {
        auto z = make_zip({{"logs/a.log", "hello"}});
        size_t eocd = z.size() - 22;
        wr16(z, eocd + 20, 4);
        z.insert(z.end(), {'J', 'U', 'N', 'K'});
        std::string why;
        CHECK(!sreport::check_zip(z.data(), z.size(), &why));
    }
    // Local header mismatch (mutate local header uncompressed size) rejected
    {
        auto z = make_zip({{"logs/a.log", "hello"}});
        wr32(z, 22, 99); // local header usize != central usize (5)
        std::string why;
        CHECK(!sreport::check_zip(z.data(), z.size(), &why));
    }
    // Data descriptor flag (0x0008) rejected
    {
        auto z = make_zip({{"logs/a.log", "hello"}});
        size_t eocd = z.size() - 22;
        uint32_t cd_off = (uint32_t)z[eocd + 16] | ((uint32_t)z[eocd + 17] << 8) | ((uint32_t)z[eocd + 18] << 16) |
                          ((uint32_t)z[eocd + 19] << 24);
        wr16(z, 6, 0x0808);
        wr16(z, cd_off + 8, 0x0808);
        std::string why;
        CHECK(!sreport::check_zip(z.data(), z.size(), &why));
    }
    // Deflate zip bomb (method=8, small csize, huge usize > 64 MB) rejected
    {
        auto z = make_zip({{"logs/a.log", "hello"}});
        size_t eocd = z.size() - 22;
        uint32_t cd_off = (uint32_t)z[eocd + 16] | ((uint32_t)z[eocd + 17] << 8) | ((uint32_t)z[eocd + 18] << 16) |
                          ((uint32_t)z[eocd + 19] << 24);
        const uint32_t bomb = 70u << 20;
        wr16(z, 8, 8);             // local method = deflate
        wr32(z, 22, bomb);         // local usize
        wr16(z, cd_off + 10, 8);   // central method = deflate
        wr32(z, cd_off + 24, bomb);// central usize
        std::string why;
        CHECK(!sreport::check_zip(z.data(), z.size(), &why));
    }
    // Total uncompressed cap across multiple deflate entries (> 256 MB) rejected
    {
        std::vector<std::pair<std::string, std::string>> ents;
        for (int i = 0; i < 5; i++)
            ents.push_back({"logs/f" + std::to_string(i) + ".log", "x"});
        auto z = make_zip(ents);
        size_t eocd = z.size() - 22;
        uint32_t cd_off = (uint32_t)z[eocd + 16] | ((uint32_t)z[eocd + 17] << 8) | ((uint32_t)z[eocd + 18] << 16) |
                          ((uint32_t)z[eocd + 19] << 24);
        const uint32_t each = 60u << 20; // 5 * 60 MB = 300 MB > 256 MB
        size_t cp = cd_off;
        for (int i = 0; i < 5; i++) {
            uint32_t loc = (uint32_t)z[cp + 42] | ((uint32_t)z[cp + 43] << 8) | ((uint32_t)z[cp + 44] << 16) |
                           ((uint32_t)z[cp + 45] << 24);
            uint16_t nlen = (uint16_t)z[cp + 28] | ((uint16_t)z[cp + 29] << 8);
            wr16(z, loc + 8, 8);
            wr32(z, loc + 22, each);
            wr16(z, cp + 10, 8);
            wr32(z, cp + 24, each);
            cp += 46 + nlen;
        }
        std::string why;
        CHECK(!sreport::check_zip(z.data(), z.size(), &why));
    }
    // Trailing gap before central directory rejected
    {
        auto z = make_zip({{"logs/a.log", "hello"}});
        size_t eocd = z.size() - 22;
        uint32_t cd_off = (uint32_t)z[eocd + 16] | ((uint32_t)z[eocd + 17] << 8) | ((uint32_t)z[eocd + 18] << 16) |
                          ((uint32_t)z[eocd + 19] << 24);
        z.insert(z.begin() + (ptrdiff_t)cd_off, 8, 0xAA);
        size_t new_eocd = z.size() - 22;
        wr32(z, new_eocd + 16, cd_off + 8);
        std::string why;
        CHECK(!sreport::check_zip(z.data(), z.size(), &why));
    }
}

// NET-20 (chat sanitization/length cap) + NET-27 (lobby role clamping)
static void test_net20_chat_and_net27_lobby_clamp()
{
    printf("NET-20/NET-27: MSG_CHAT sanitize/cap and read_lobby role clamp\n");
    // NET-27: read_lobby clamps out-of-range roles (>= 4) to 0 in both fix and legacy paths
    for (bool fix : {false, true}) {
        Writer w;
        w.u8(2);
        w.u8(0); w.u8(1); w.u16(10);
        w.u8(1); w.u8(0); w.u16(25);
        w.u8(99); // invalid role for player 0
        w.u8(2);  // valid role for player 1
        Reader r(w.data.data(), w.size());
        std::vector<LobbyEntry> rows;
        bool has_roles = false;
        CHECK(read_lobby(r, rows, has_roles, fix));
        CHECK(has_roles && rows.size() == 2 && rows[0].role == 0 && rows[1].role == 2);
    }

    // NET-20: Session chat strips control characters, drops control-only messages, caps long payloads
    Session h, g;
    std::string err;
    CHECK(h.host(0, "Host", err));
    std::string a = "127.0.0.1:" + std::to_string(h.port());
    CHECK(g.join(a, "Guest", err));
    std::vector<std::string> h_got, g_got;
    h.cb.chat = [&](uint8_t id, const std::string& t) {
        if (id != h.my_id())
            h_got.push_back(t);
    };
    g.cb.chat = [&](uint8_t id, const std::string& t) {
        if (id != g.my_id())
            g_got.push_back(t);
    };
    tick({&h, &g}, 400);
    CHECK(g.connected());

    g.send_chat("\r\n\x07\x1B");
    g.send_chat("hi\r\nthere\x01!");
    std::string huge(5000, 'A');
    g.send_chat(huge);
    h.send_chat("\r\n\x07");
    h.send_chat("host\r\nline\x02!");
    h.send_chat(huge);
    tick({&h, &g}, 400);

    CHECK(h_got.size() == 2);
    CHECK(g_got.size() == 2);
    if (h_got.size() == 2) {
        CHECK(h_got[0].find('\r') == std::string::npos && h_got[0].find('\n') == std::string::npos);
        CHECK(h_got[0].find('\x01') == std::string::npos);
        CHECK(h_got[1].size() <= 2000 && h_got[1].size() > 0);
    }
    if (g_got.size() == 2) {
        CHECK(g_got[0].find('\r') == std::string::npos && g_got[0].find('\n') == std::string::npos);
        CHECK(g_got[0].find('\x02') == std::string::npos);
        CHECK(g_got[1].size() <= 2000 && g_got[1].size() > 0);
    }
    h.leave();
    g.leave();
}

// NET-21: strict UTF-8 decoder (reject 0xF5..0xFF, overlongs, surrogates, >U+10FFFF) and wire UTF-8 safe truncation
static void test_net21_utf8_and_wire_truncation()
{
    printf("NET-21: strict utf8::next validation and wire UTF-8 safe truncation\n");
    auto cp_of = [](const std::string& s) {
        size_t i = 0;
        uint32_t cp = utf8::next(s, i);
        return std::pair<uint32_t, size_t>{cp, i};
    };
    // Reject invalid 4-byte leads (0xF5..0xFF), overlongs, UTF-16 surrogates, and >U+10FFFF
    CHECK(!utf8::valid(std::string("\xF5\x80\x80\x80", 4)));
    CHECK(!utf8::valid(std::string("\xFF\x80\x80\x80", 4)));
    CHECK(!utf8::valid(std::string("\xC0\xAF", 2)));             // overlong '/'
    CHECK(!utf8::valid(std::string("\xC1\xBF", 2)));             // overlong
    CHECK(!utf8::valid(std::string("\xE0\x80\xAF", 3)));         // overlong 3-byte
    CHECK(!utf8::valid(std::string("\xF0\x80\x80\xAF", 4)));     // overlong 4-byte
    CHECK(!utf8::valid(std::string("\xED\xA0\x80", 3)));         // U+D800 high surrogate
    CHECK(!utf8::valid(std::string("\xED\xBF\xBF", 3)));         // U+DFFF low surrogate
    CHECK(!utf8::valid(std::string("\xF4\x90\x80\x80", 4)));     // U+110000 out of range
    CHECK(cp_of(std::string("\xF5\x80\x80\x80", 4)).first == 0xFFFDu);
    CHECK(cp_of(std::string("\xED\xA0\x80", 3)).first == 0xFFFDu);
    // Valid boundary codepoints still pass
    CHECK(utf8::valid(std::string("\xF4\x8F\xBF\xBF", 4)));      // U+10FFFF
    CHECK(cp_of(std::string("\xF4\x8F\xBF\xBF", 4)).first == 0x10FFFFu);
    CHECK(utf8::valid(std::string("\xED\x9F\xBF", 3)));          // U+D7FF
    CHECK(utf8::valid(std::string("\xEE\x80\x80", 3)));          // U+E000

    // Long multi-byte CJK (3 bytes/char) across wire structs must truncate strictly on UTF-8 codepoint boundaries
    std::string long_cjk;
    for (int i = 0; i < 60; i++)
        long_cjk += "\xE6\x98\x9F"; // U+661F (3 bytes) -> 180 bytes

    // wire::space_map::put_colony / get_colony (caps 64, 64, 32 -> 63, 63, 30 bytes)
    {
        spacemap::Colony c;
        c.planet = 0x01020304u;
        c.name = long_cjk;
        c.star_name = long_cjk;
        c.spice_name = long_cjk;
        Writer w;
        wire::space_map::put_colony(w, c);
        Reader r(w.data.data(), w.size());
        spacemap::Colony got = wire::space_map::get_colony(r);
        CHECK(r.ok());
        CHECK(got.name.size() == 63 && utf8::valid(got.name));
        CHECK(got.star_name.size() == 63 && utf8::valid(got.star_name));
        CHECK(got.spice_name.size() == 30 && utf8::valid(got.spice_name));
    }
    // wire::adventure::HostAdventure (cap kMaxTitleLen = 96 -> 96 bytes, 32 CJK chars)
    {
        wire::adventure::HostAdventure ha;
        ha.active = 1;
        ha.title = long_cjk;
        Writer w;
        ha.write(w);
        Reader r(w.data.data(), w.size());
        wire::adventure::HostAdventure got;
        CHECK(got.read(r));
        CHECK(got.title.size() <= wire::adventure::kMaxTitleLen && utf8::valid(got.title));
    }
    // wire::rivals::Event (cap 128 -> 126 bytes, 42 CJK chars)
    {
        wire::rivals::Event ev;
        ev.code = 1;
        ev.text = long_cjk;
        Writer w;
        ev.write(w);
        Reader r(w.data.data(), w.size());
        wire::rivals::Event got;
        CHECK(got.read(r));
        CHECK(got.text.size() == 126 && utf8::valid(got.text));
    }
    // wire::space_diplomacy::Tribute (cap 64 -> 63 bytes, 21 CJK chars)
    {
        wire::space_diplomacy::Tribute tr;
        tr.npc = 77;
        tr.action = wire::space_diplomacy::Tribute::kStart;
        tr.name = long_cjk;
        Writer w;
        tr.write(w);
        Reader r(w.data.data(), w.size());
        wire::space_diplomacy::Tribute got;
        CHECK(got.read(r));
        CHECK(got.name.size() == 63 && utf8::valid(got.name));
    }
}

// A packet can carry many reliable messages. Their wire ids wrap long before the
// packet sequence does, while a delayed ACK for an earlier copy can still arrive.
static void test_reliable_id_wrap_delayed_ack()
{
    printf("connection: a late ACK must not erase a new message with a reused wire id\n");
    Connection a, b;
    uint32_t now = 1000;
    std::vector<uint8_t> packet, ack, delayed;
    Writer w;
    w.u8(1);
    int delivered = 0;
    auto receive = [&](uint8_t type, Reader& r) {
        if (type == MSG_CHAT) {
            CHECK(r.u8() == (delivered == 65536 ? 2 : 1));
            delivered++;
        }
    };
    auto send = [&] {
        CHECK(a.build_packet(now, packet));
        CHECK(b.on_packet(packet.data(), packet.size(), now, receive));
    };
    auto feedback = [&] {
        b.ack_now();
        CHECK(b.build_packet(now, ack));
        CHECK(a.on_packet(ack.data(), ack.size(), now, receive));
    };
    a.send_reliable(MSG_CHAT, w);
    send();
    CHECK(b.build_packet(now, delayed));
    // Advance beyond the ACK bit window before acknowledging the retransmission.
    for (unsigned i = 0; i <= kAckWindow; i++) {
        a.send_unreliable(MSG_PING, w);
        send();
    }
    now += 2000;
    send();
    feedback();
    CHECK(a.pending_reliable() == 0 && a.stats.resends == 1 && delivered == 1);
    for (int i = 1; i < 65536; i += 128) {
        for (int j = i; j < 65536 && j < i + 128; j++)
            a.send_reliable(MSG_CHAT, w);
        send();
        feedback();
    }
    CHECK(a.next_rel_id() == 0 && a.pending_reliable() == 0 && delivered == 65536);
    w.data[0] = 2;
    a.send_reliable(MSG_CHAT, w);
    CHECK(a.on_packet(delayed.data(), delayed.size(), now, receive));
    CHECK(a.pending_reliable() == 1 && a.pending_bytes() == 1 && !a.rel_acked(0, 1));
    now += 250;
    send();
    feedback();
    CHECK(delivered == 65537 && a.pending_reliable() == 0 && a.rel_acked(0, 1));
}

// Lose WELCOME while a 109 KiB world fills more than 96 ACK bits. The
// pre-WELCOME ACK must not advance the host by thousands of sequence turns.
static void test_world_lost_welcome()
{
    FakeNet hnet, gnet;
    Session host, guest;
    host.set_transport(&hnet);
    guest.set_transport(&gnet);
    host.clock = guest.clock = fake_ms;
    g_fake_ms = 20000;
    std::string err;
    CHECK(host.host(47810, "Host", err) && guest.join("127.0.0.1:47810", "Guest", err));
    auto route = [](FakeNet& src, FakeNet& dst) {
        for (auto& pkt : src.out)
            dst.in.push_back({ep4(127, 0, 0, 1, src.port), std::move(pkt.second)});
        src.out.clear();
    };
    std::vector<uint8_t> world, received;
    bool replied = false;
    host.cb.chat = [&](uint8_t from, const std::string& msg) { replied = from == 1 && msg == "loaded"; };
    guest.cb.custom = [&](uint8_t type, uint8_t, Reader& r) {
        if (type == MSG_WORLD_CHUNK)
            received.insert(received.end(), r.cur(), r.cur() + r.left());
    };
    guest.update();
    route(gnet, hnet);
    host.update_receive();
    Connection* c = host.conn_to(1);
    CHECK(c && c->peer_seq32);
    if (!c)
        return;
    for (unsigned i = 0; i < 109; ++i) {
        Writer chunk;
        chunk.data.resize(i == 0 ? Connection::kMaxSingle : (109 * 1024 - world.size()) / (109 - i), (uint8_t)i);
        world.insert(world.end(), chunk.data.begin(), chunk.data.end());
        c->send_reliable(MSG_WORLD_CHUNK, chunk);
    }
    bool sent = false, saw_upper = false;
    std::vector<uint8_t> delayed;
    for (int frame = 0; frame < 100; ++frame) {
        host.update();
        if (!frame) {
            CHECK(hnet.out.size() > 1 && hnet.out.front().second.at(31) == MSG_WELCOME);
            hnet.out.erase(hnet.out.begin());
        }
        route(hnet, gnet);
        guest.update();
        if (!guest.connected()) {
            for (auto& pkt : gnet.out) {
                if (pkt.second.at(12) != 111)
                    continue;
                // The current guest reserves these bits even if this ACK is
                // delayed. Also feed the host the old guest's actual bitmap.
                CHECK(pkt.second.at(26) == 0 && pkt.second.at(27) == 0);
                pkt.second[26] = 0xff;
                pkt.second[27] = 0x1f;
                delayed = pkt.second;
                saw_upper = true;
            }
        }
        if (!sent && received == world) {
            // A duplicate of the legacy ACK can arrive after the WELCOME ACK.
            route(gnet, hnet);
            hnet.in.push_back({ep4(127, 0, 0, 1, gnet.port), delayed});
            guest.send_chat("loaded");
            sent = true;
        }
        route(gnet, hnet);
        g_fake_ms += 32;
    }
    CHECK(saw_upper);
    CHECK(world.size() == 109 * 1024 && received == world);
    CHECK(replied && host.conn_to(1) && host.conn_to(1)->pending_reliable() == 0);
    CHECK(guest.connected() && guest.conn_to(0)->peer_seq32);
}

static void test_legacy_gameplay_wrap()
{
    FakeNet hnet, gnet;
    Session host, guest;
    host.set_transport(&hnet);
    guest.set_transport(&gnet);
    host.clock = guest.clock = fake_ms;
    guest.send_caps = false;
    std::string err;
    CHECK(host.host(47810, "Host", err) && guest.join("127.0.0.1:47810", "Legacy", err));
    auto route = [](FakeNet& src, FakeNet& dst) {
        for (auto& pkt : src.out)
            dst.in.push_back({ep4(127, 0, 0, 1, src.port), std::move(pkt.second)});
        src.out.clear();
    };
    auto frame = [&] {
        g_fake_ms += 50;
        guest.update();
        route(gnet, hnet);
        host.update();
        route(hnet, gnet);
    };
    frame();
    frame();
    frame();
    CHECK(guest.connected() && guest.conn_to(0) && !guest.conn_to(0)->peer_seq32);
    CHECK(host.conn_to(1) && !host.conn_to(1)->peer_seq32);
    unsigned poses = 0, chats = 0, chunks = 0;
    guest.cb.custom = [&](uint8_t type, uint8_t, Reader&) { chunks += type == MSG_WORLD_CHUNK; };
    guest.cb.player_state = [&](const PlayerState&) { ++poses; };
    host.cb.chat = [&](uint8_t from, const std::string& line) { chats += from == 1 && line == "ok"; };
    constexpr int frames = 131100;
    for (int i = 0; i < frames && guest.connected() && host.conn_to(1); ++i) {
        host.send_state({});
        guest.send_state({});
        if (i % 1000 == 0)
            guest.send_chat("ok");
        // A small transfer straddling zero does not reuse a chunk's packet number.
        if (i == 65525)
            host.send_reliable_to(1, MSG_WORLD_OFFER, {});
        if (i >= 65525 && i < 65540)
            host.send_reliable_to(1, MSG_WORLD_CHUNK, {});
        // Cancel without DONE. A new transfer can fit in one packet after a further turn.
        if (i == 131090) {
            host.send_reliable_to(1, MSG_WORLD_OFFER, {});
            host.send_reliable_to(1, MSG_WORLD_CHUNK, {});
            host.send_reliable_to(1, MSG_WORLD_DONE, {});
        }
        frame();
    }
    frame();
    frame();
    CHECK(guest.connected() && host.conn_to(1));
    CHECK(poses == frames && chats == 132 && chunks == 16);
    CHECK(guest.conn_to(0) && !guest.conn_to(0)->pending_reliable());
}

struct WorldLink {
    FakeNet hnet, gnet;
    Session host, guest;

    static void route(FakeNet& src, FakeNet& dst)
    {
        for (auto& pkt : src.out)
            dst.in.push_back({ep4(127, 0, 0, 1, src.port), std::move(pkt.second)});
        src.out.clear();
    }
    void frame()
    {
        g_fake_ms += 32;
        host.update();
        route(hnet, gnet);
        guest.update();
        route(gnet, hnet);
    }
    explicit WorldLink(bool seq32)
    {
        host.set_transport(&hnet);
        guest.set_transport(&gnet);
        host.clock = guest.clock = fake_ms;
        Hello h;
        h.name = "Guest";
        if (!seq32) {
            h.caps = CAP_SPLIT | CAP_VERSION | CAP_FAMILIES;
            h.version = "0.8.14";
        }
        h.families = guest.families;
        Writer hello;
        h.write(hello);
        guest.test_hello = hello.data;
        std::string err;
        CHECK(host.host(47810, "Host", err) && guest.join("127.0.0.1:47810", h.name, err));
        frame();
        frame();
        frame();
        CHECK(host.conn_to(1) && host.conn_to(1)->peer_seq32 == seq32);
        CHECK(guest.connected() && guest.conn_to(0) && guest.conn_to(0)->peer_seq32 == seq32);
    }
};

static void test_legacy_fleet_rejoin()
{
    using namespace squadron_logic;
    WorldLink link(false); // Guest 1 speaks Space 1.3 but sends only the 33-byte K_DAMAGE.
    auto& host = link.host;
    auto join = [&](uint8_t id, uint32_t conn, bool modern) {
        Hello hello;
        hello.name = "Guest" + std::to_string(conn);
        hello.families = host.families;
        if (!modern)
            hello.caps &= ~CAP_SEQ32;
        Writer w;
        hello.write(w);
        Connection guest;
        guest.conn_id = conn;
        guest.send_reliable(MSG_HELLO, w);
        std::vector<uint8_t> packet;
        CHECK(guest.build_packet(g_fake_ms, packet));
        link.hnet.in.emplace_back(ep4(127, 0, 0, 1, 50000 + conn), std::move(packet));
        host.update();
        CHECK(host.conn_to(id) && host.conn_to(id)->peer_seq32 == modern);
    };
    join(2, 12, false);
    const Place A{kSpaceMode, 0x80000011}, B{kSpaceMode, 0x80000022};
    std::vector<PeerPlace> peers{{0, B.mode, B.world, true}, {1, A.mode, A.world, true}, {2, A.mode, A.world, true}};
    fleet_damage_links(host, peers);
    auto table = step_leads({}, peers, 0, true);
    CHECK(can_forward_damage(1, 1, 2, A, table, peers));
    RelayedDamage hit{{1, A.mode, A.world, 2, 42.f, 9, {1, 2, 3}, 17}, 100u};
    Writer old;
    hit.write(old, false);
    CHECK(old.size() == 33);
    join(3, 13, true);
    CHECK(host.kick(2, "left"));
    host.update();
    join(2, 14, false);
    CHECK(host.pose_generation(1, 2) == 1 && host.pose_generation(3, 2) == 1);
    Reader stale(old.data.data(), old.size());
    RelayedDamage decoded;
    CHECK(!decoded.read(stale, &host));

    // With only old guests in A the victim must keep native NPC damage.
    fleet_damage_links(host, peers);
    auto fallback = step_leads(table, peers, 1, true);
    const auto role = local_role(false, 2, A, false, true, true, announced(fallback));
    CHECK(role.role == FleetRole::None && step_role(FleetRole::Mirror, 1, A, role.role, role.leader, A).drop_mirrors);
    // A modern guest arriving in A can echo the replacement's generation.
    peers.push_back({3, A.mode, A.world, true});
    fleet_damage_links(host, peers);
    table = step_leads(table, peers, 2, true);
    hit.leader = 3;
    Writer fresh;
    hit.write(fresh, true, host.pose_generation(3, 2));
    Reader r(fresh.data.data(), fresh.size());
    float damage = 0;
    if (decoded.read(r, &host) && can_forward_damage(3, decoded.leader, decoded.victim, A, table, peers))
        damage += decoded.dmg;
    printf("legacy fleet rejoin: fallback=%u leader=%u slot 2 damage=%.0f\n", role.leader, table.front().leader, damage);
    CHECK(damage == 42 && !can_forward_damage(1, 1, 2, A, table, peers));
}

static void test_legacy_reordered_world_offer()
{
    for (bool reversed : {false, true}) {
        WorldLink link(false);
        auto& host = link.host;
        auto& guest = link.guest;
        Writer offer, first, second;
        WorldOffer{123, 2000, 1, "World"}.write(offer);
        WorldChunk{0, 0, std::vector<uint8_t>(1000, 1)}.write(first);
        WorldChunk{0, 1000, std::vector<uint8_t>(1000, 2)}.write(second);
        host.send_reliable_to(1, MSG_WORLD_OFFER, offer);
        host.send_reliable_to(1, MSG_WORLD_CHUNK, first);
        link.frame(); // cancel without DONE
        for (int i = 0; i < 65540; ++i) {
            host.send_state({});
            link.frame();
        }

        std::vector<uint8_t> received;
        bool offered = false, done = false;
        guest.cb.custom = [&](uint8_t type, uint8_t, Reader& r) {
            if (type == MSG_WORLD_OFFER)
                offered = true;
            if (type == MSG_WORLD_CHUNK) {
                WorldChunk chunk;
                CHECK(offered && chunk.read(r) && chunk.offset == received.size());
                received.insert(received.end(), chunk.data.begin(), chunk.data.end());
            }
            if (type == MSG_WORLD_DONE)
                done = received.size() == 2000;
        };
        host.send_reliable_to(1, MSG_WORLD_OFFER, offer);
        host.send_reliable_to(1, MSG_WORLD_CHUNK, first);
        host.send_reliable_to(1, MSG_WORLD_CHUNK, second);
        host.send_reliable_to(1, MSG_WORLD_DONE, {});
        host.flush_now();
        CHECK(link.hnet.out.size() == 2 && link.hnet.out.front().second.at(31) == MSG_WORLD_OFFER);
        if (reversed)
            std::reverse(link.hnet.out.begin(), link.hnet.out.end());
        link.frame();
        link.frame();
        std::vector<uint8_t> expected(2000, 2);
        std::fill_n(expected.begin(), 1000, 1);
        CHECK(guest.connected() && host.conn_to(1));
        CHECK(done && received == expected);
    }
}

// Even after a late retransmitted offer fills the gap, the buffered first
// chunk must count from its own datagram for the full-turn replay guard.
static void test_legacy_buffered_chunk_wrap()
{
    Connection sender, receiver;
    // Emulate an old sender without a transmit guard, writing low words only.
    sender.peer_seq32 = sender.seq32_pending = true;
    unsigned chunks = 0;
    auto receive = [&](uint8_t type, Reader&) { chunks += type == MSG_WORLD_CHUNK; };
    std::vector<uint8_t> pkt;
    sender.send_reliable(MSG_WORLD_OFFER, {});
    CHECK(sender.build_packet(1, pkt)); // lost
    sender.send_reliable(MSG_WORLD_CHUNK, {});
    CHECK(sender.build_packet(1, pkt) && receiver.on_packet(pkt.data(), pkt.size(), 1, receive));
    CHECK(chunks == 0);
    for (unsigned i = 0; i < 65535; ++i) {
        sender.send_unreliable(MSG_PLAYER_STATE, {});
        CHECK(sender.build_packet(1, pkt) && receiver.on_packet(pkt.data(), pkt.size(), 1, receive));
    }
    sender.send_reliable(MSG_WORLD_CHUNK, {});
    CHECK(sender.build_packet(2000, pkt)); // offer retry and new chunk one full turn later
    CHECK(!receiver.on_packet(pkt.data(), pkt.size(), 2000, receive));
    CHECK(receiver.legacy_exhausted() && chunks == 1);
}

// Compare preflight with the actual reliable packet builder at the MTU boundary.
static void test_world_packet_count()
{
    for (bool receipt : {false, true}) {
        for (size_t bytes : {0u, 999u, 1000u, 1001u, 2000u}) {
            Connection sender;
            const std::vector<slotfs::File> files{{std::string(106, 'a'), std::vector<uint8_t>(bytes)}};
            Writer offer, header, done;
            WorldOffer{1, (uint32_t)bytes, 1, "World"}.write(offer);
            WorldFile{0, (uint32_t)bytes, files[0].rel}.write(header);
            world_resume::WorldDone{1, receipt, 123}.write(done);
            sender.send_reliable(MSG_WORLD_OFFER, offer);
            sender.send_reliable(MSG_WORLD_FILE, header);
            size_t off = 0;
            do {
                Writer chunk;
                const size_t n = std::min(bytes - off, kWorldChunkBytes);
                WorldChunk{0, (uint32_t)off, std::vector<uint8_t>(n)}.write(chunk);
                sender.send_reliable(MSG_WORLD_CHUNK, chunk);
                off += n;
            } while (off < bytes);
            sender.send_reliable(MSG_WORLD_DONE, done);
            std::vector<uint8_t> packet;
            size_t count = 0;
            while (sender.build_packet(1, packet))
                ++count;
            CHECK(count == (bytes > 1000 || (receipt && bytes >= 999) ? 2u : 1u));
            // The windowed bound reserves one packet per chunk and one for DONE.
            const size_t bound = world_packet_count(offer.size(), files, done.size());
            CHECK(count <= bound && bound == (bytes > kWorldChunkBytes ? 3u : 2u));
        }
    }
}

static void test_legacy_world_window()
{
    // At 150 ms the first 32 messages end after OFFER, FILE and 30 full
    // chunks. The 140-byte tail can no longer ride on the last full chunk.
    std::vector<slotfs::File> files{{"World.spo", {}}, {"Data.bin", {}}};
    files[0].data.resize(30140);
    // With a 143-byte path the final FILE + 999-byte CHUNK fill 1200 bytes,
    // so DONE needs its own packet even when queued in the same window.
    struct Case { uint32_t second, last, bound; };
    const Case cases[] = {{65503000, 0, 65535}, {65502000, 0, 65534}, {65501000, 0, 65533},
                          {65500000, 0, 65532}, {65500000, 999, 65533}, {65499000, 999, 65532}};
    for (const auto& tc : cases) {
        const uint32_t second = tc.second;
        const uint32_t last = tc.last;
        const size_t bound = tc.bound;
        WorldLink link(false);
        auto& host = link.host;
        host.conn_to(1)->rtt_ms = 150;
        CHECK(host.pending_to(1) == 0);
        files[1].data.resize(second);
        files.resize(2);
        if (last)
            files.push_back({std::string(139, 'a') + ".bin", std::vector<uint8_t>(last)});
        Writer offer;
        WorldOffer{42, 30140 + second + last, (uint16_t)files.size(), "World"}.write(offer);
        const size_t packets = world_packet_count(offer.size(), files, 4);
        CHECK(packets == bound);
        unsigned offers = 0, notices = 0, bytes = 0;
        bool done = false;
        link.guest.cb.custom = [&](uint8_t type, uint8_t, Reader& r) {
            offers += type == MSG_WORLD_OFFER;
            notices += type == MSG_NOTICE;
            if (type == MSG_WORLD_CHUNK) {
                WorldChunk chunk;
                CHECK(chunk.read(r));
                bytes += chunk.data.size();
            }
            if (type == MSG_WORLD_DONE)
                done = r.u32() == 42 && bytes == 30140 + second + last;
        };
        const bool sent = send_world_offer(host, 1, 42, "World", files, "Update required");
        printf("legacy 30140 + %u + %u: bound=%zu sent=%d\n", second, last, packets, sent);
        CHECK(sent == (bound == 65532));
        if (!sent) {
            link.frame();
            CHECK(!offers && notices == 1);
            CHECK(link.guest.connected() && host.conn_to(1));
            if (!last)
                continue;
            // Replay the rejected three-file transfer without preflight to
            // verify the actual packet count and the guard before the last ACK.
            link.frame();
            CHECK(!host.pending_to(1));
            CHECK(host.send_reliable_to(1, MSG_WORLD_OFFER, offer));
        }

        const auto start = host.conn_to(1)->stats.packets_sent;
        const auto t0 = g_fake_ms;
        auto flush = [&] {
            host.flush_now();
            g_fake_ms += 75;
            WorldLink::route(link.hnet, link.gnet);
            link.guest.update();
            // Run the host's disconnect check while the ACK is still in flight.
            CHECK(host.pending_to(1) && !host.conn_to(1)->legacy_exhausted());
            host.update_receive();
            CHECK(host.conn_to(1));
            g_fake_ms += 75;
            WorldLink::route(link.gnet, link.hnet);
            host.update_receive();
            CHECK(!host.pending_to(1));
        };
        // Once the WAN window grows, flush one transport burst at a time.
        auto pace = [&] {
            const unsigned limit = g_fake_ms - t0 < 500 ? 32 : host.conn_to(1)->ack_window() / 3;
            if (host.pending_to(1) >= limit)
                flush();
        };
        for (uint16_t i = 0; i < files.size(); ++i) {
            const auto& f = files[i];
            for (uint32_t off = 0; off < f.data.size(); off += kWorldChunkBytes) {
                pace();
                if (!off) {
                    Writer file;
                    WorldFile{i, (uint32_t)f.data.size(), f.rel}.write(file);
                    host.send_reliable_to(1, MSG_WORLD_FILE, file);
                }
                Writer chunk;
                const size_t n = std::min(kWorldChunkBytes, f.data.size() - off);
                WorldChunk{i, off, std::vector<uint8_t>(n)}.write(chunk);
                host.send_reliable_to(1, MSG_WORLD_CHUNK, chunk);
            }
        }
        pace();
        Writer end;
        world_resume::WorldDone{42}.write(end);
        host.send_reliable_to(1, MSG_WORLD_DONE, end);
        if (last && bound == Connection::kLegacyWorldPackets) {
            host.flush_now();
            CHECK(host.conn_to(1)->stats.packets_sent - start == 65533);
            CHECK(host.conn_to(1)->legacy_exhausted());
            host.update_receive();
            CHECK(!host.conn_to(1));
            continue;
        }
        flush();
        // With only two files DONE rides on the final Data.bin chunk.
        CHECK(host.conn_to(1) && host.conn_to(1)->stats.packets_sent - start == (last ? bound : bound - 1));
        CHECK(link.guest.connected() && offers == 1 && !notices && done);
    }
}

static void test_legacy_oversize_world()
{
    WorldLink link(false);
    auto& host = link.host;
    auto& guest = link.guest;
    const char* update = "This world is too large for the guest's version. Update SporeCoop on the guest's computer.";
    unsigned offers = 0, bytes = 0, warnings = 0, notices = 0;
    host.cb.compat = [&](uint8_t peer, const std::string& text, bool refused) {
        warnings += peer == 1 && !refused && text == update;
    };
    guest.cb.custom = [&](uint8_t type, uint8_t, Reader& r) {
        if (type == MSG_NOTICE)
            notices += r.str8() == update;
        if (type == MSG_WORLD_OFFER)
            ++offers;
        if (type == MSG_WORLD_CHUNK) {
            WorldChunk chunk;
            CHECK(chunk.read(r));
            bytes += chunk.data.size();
        }
    };
    std::vector<slotfs::File> files(1);
    files[0].rel = "World.spo";
    constexpr uint32_t size = 66000000;
    static_assert(size <= slotfs::kMaxWorldBytes);
    files[0].data.resize(size);
    if (send_world_offer(host, 1, 42, "World", files, update)) {
        Writer file;
        WorldFile{0, size, files[0].rel}.write(file);
        host.send_reliable_to(1, MSG_WORLD_FILE, file);
        for (unsigned off = 0; guest.connected() && off < size; off += kWorldChunkBytes) {
            Writer chunk;
            WorldChunk{0, off, std::vector<uint8_t>(kWorldChunkBytes)}.write(chunk);
            host.send_reliable_to(1, MSG_WORLD_CHUNK, chunk);
            link.frame();
        }
    }
    link.frame();
    printf("legacy 66 MB: offers=%u bytes=%u warnings=%u notices=%u connected=%d\n",
           offers, bytes, warnings, notices, guest.connected());
    CHECK(offers == 0 && bytes == 0 && warnings == 1 && notices == 1);
    CHECK(guest.connected() && host.conn_to(1));

    // The same save still goes to a peer with extended sequences.
    WorldLink modern(true);
    WorldOffer offered;
    modern.guest.cb.custom = [&](uint8_t type, uint8_t, Reader& r) {
        CHECK(type == MSG_WORLD_OFFER && offered.read(r));
    };
    CHECK(send_world_offer(modern.host, 1, 42, "World", files, update));
    modern.frame();
    CHECK(offered.total_size == size && offered.file_count == 1 && offered.world_id == 42);

    // The second header and full chunk need 1208 bytes together, one
    // extra packet beyond 65531 chunks and the reserve for DONE.
    files[0].data.resize(65530000);
    files.resize(2);
    files[1].rel = std::string(146, 'a') + ".spo";
    files[1].data.resize(1000);
    Writer offer;
    WorldOffer{44, 65531000, 2, "World"}.write(offer);
    CHECK(world_packet_count(offer.size(), files, 4) == 65533);
    CHECK(!send_world_offer(host, 1, 44, "World", files, update));
    link.frame();
    printf("legacy 65531 chunks: offers=%u warnings=%u notices=%u connected=%d\n",
           offers, warnings, notices, guest.connected());
    CHECK(offers == 0 && warnings == 2 && notices == 2 && guest.connected());
    files[1].rel.resize(142); // Exactly 1200 bytes with the chunk.
    CHECK(world_packet_count(offer.size(), files, 4) == 65532);
    CHECK(send_world_offer(host, 1, 45, "World", files, update));
    link.frame();
    CHECK(offers == 1 && notices == 2 && guest.connected());
    files.resize(1);

    // Refusal is scoped to this transfer. Same peer can still receive a smaller world.
    files[0].data.resize(2000);
    CHECK(send_world_offer(host, 1, 43, "Small", files, update));
    link.frame();
    CHECK(offers == 2 && notices == 2 && guest.connected());
}

static void test_legacy_world_wrap()
{
    Connection a, b;
    Writer chunk;
    chunk.data.resize(1024);
    uint32_t delivered = 0;
    auto receive = [&](uint8_t, Reader& r) { CHECK(r.u32() == delivered); ++delivered; };
    auto ignore = [](uint8_t, Reader&) {};
    std::vector<uint8_t> pkt, ack, first;
    for (uint32_t i = 0; i <= 65536; ++i) {
        memcpy(chunk.data.data(), &i, 4);
        a.send_reliable(MSG_WORLD_CHUNK, chunk);
        if (!a.build_packet(i + 1, pkt))
            break;
        if (!i)
            first = pkt;
        if (i == 65536)
            pkt = first; // stale data carries the new chunk's exact wire ids
        b.on_packet(pkt.data(), pkt.size(), i + 1, receive);
        b.ack_now();
        if (!b.build_packet(i + 1, ack))
            break;
        if (i == 128) { // Legacy ACKs still use all 128 bitmap bits.
            CHECK(ack.size() == 31 && ack[10] == 129 && ack[12] == 129);
            CHECK(std::all_of(ack.begin() + 14, ack.begin() + 30, [](uint8_t b) { return b == 0xff; }));
        }
        a.on_packet(ack.data(), ack.size(), i + 1, ignore);
    }
    CHECK(delivered <= UINT16_MAX && delivered > 65000);
    CHECK(a.pending_reliable() != 0);
    b.on_packet(first.data(), first.size(), 70000, receive);
    CHECK(delivered <= UINT16_MAX);

    // An old guest has no extension. The session must explicitly close the
    // transfer while it can still send a reason in unused sequence numbers.
    FakeNet hnet;
    Session host;
    host.set_transport(&hnet);
    host.clock = fake_ms;
    std::string err;
    CHECK(host.host(47810, "Host", err));
    Connection guest;
    guest.conn_id = 123;
    Hello hello;
    hello.name = "Legacy";
    hello.ext = false;
    Writer h;
    hello.write(h);
    guest.send_reliable(MSG_HELLO, h);
    CHECK(guest.build_packet(g_fake_ms, pkt));
    hnet.in.push_back({ep4(127, 0, 0, 1, 50100), pkt});
    host.update();
    auto* c = host.conn_to(1);
    CHECK(c && !c->peer_seq32);
    if (!c)
        return;
    for (auto& sent : hnet.out)
        guest.on_packet(sent.second.data(), sent.second.size(), g_fake_ms, ignore);
    hnet.out.clear();
    for (unsigned i = 0; i < 65536; ++i) {
        c->send_reliable(MSG_WORLD_CHUNK, chunk);
        if (!c->build_packet(g_fake_ms, pkt))
            break;
        guest.on_packet(pkt.data(), pkt.size(), g_fake_ms, ignore);
        guest.ack_now();
        if (!guest.build_packet(g_fake_ms, ack))
            break;
        c->on_packet(ack.data(), ack.size(), g_fake_ms, ignore);
    }
    CHECK(c->stats.packets_sent > 65000);
    host.update();
    CHECK(!host.conn_to(1) && !hnet.out.empty());
    if (!hnet.out.empty())
        CHECK(hnet.out.front().second.at(31) == MSG_REJECT);
}

// A 66 MB world crosses both wire counters. The first packet and its ACK are
// duplicated exactly one full turn later, when the replacement chunk is lost.
static void test_world_packet_wrap()
{
    FakeNet hnet, gnet;
    Session host, guest;
    host.set_transport(&hnet);
    guest.set_transport(&gnet);
    host.clock = guest.clock = fake_ms;
    std::string err;
    CHECK(host.host(47810, "Host", err) && guest.join("127.0.0.1:47810", "Guest", err));
    auto route = [](FakeNet& src, FakeNet& dst) {
        for (auto& pkt : src.out)
            dst.in.push_back({ep4(127, 0, 0, 1, src.port), std::move(pkt.second)});
        src.out.clear();
    };
    guest.update();
    route(gnet, hnet);
    host.update();
    route(hnet, gnet);
    guest.update();
    route(gnet, hnet);
    host.update_receive();
    CHECK(guest.connected() && host.conn_to(1) && guest.conn_to(0));
    if (!host.conn_to(1) || !guest.conn_to(0))
        return;
    auto& a = *host.conn_to(1);
    auto& b = *guest.conn_to(0);
    CHECK(!a.pending_reliable() && !b.pending_reliable());

    // Fleet damage echoes the guest clock, even with a different host clock
    // and reordered poses. Exercise the negotiated session before bulk traffic.
    guest.clock = []() -> uint32_t { return g_fake_ms + 60000; };
    guest.send_state({});
    guest.flush_now();
    ++g_fake_ms;
    guest.send_state({});
    guest.flush_now();
    std::reverse(gnet.out.begin(), gnet.out.end());
    route(gnet, hnet);
    host.update_receive();
    CHECK(host.peer_pose_ms(1) == g_fake_ms + 60000);

    Writer chunk;
    chunk.data.resize(1024);
    uint32_t delivered = 0;
    bool ordered = true;
    auto receive = [&](uint8_t type, Reader& r) {
        if (type != MSG_WORLD_CHUNK || r.u32() != delivered++)
            ordered = false;
    };
    auto ignore = [](uint8_t, Reader&) {};
    std::vector<uint8_t> packet, ack, old_packet, old_ack;
    uint32_t now = g_fake_ms;
    auto feedback = [&] {
        b.ack_now();
        CHECK(b.build_packet(now, ack));
        CHECK(a.on_packet(ack.data(), ack.size(), now, ignore));
    };
    for (uint32_t i = 0; i < 66000; ++i) {
        ++now;
        memcpy(chunk.data.data(), &i, 4);
        a.send_reliable(MSG_WORLD_CHUNK, chunk);
        CHECK(a.build_packet(now, packet));
        if (i == 65536) {
            // Both negotiated packet numbers crossed zero. The oldest
            // 32 ACK bits are now two little-endian high words.
            CHECK(packet[26] == 1 && packet[27] == 0 && packet[28] == 1 && packet[29] == 0);
            CHECK(std::all_of(packet.begin() + 14, packet.begin() + 26, [](uint8_t b) { return b == 0xff; }));
            a.on_packet(old_ack.data(), old_ack.size(), now, ignore);
            CHECK(a.pending_reliable() == 1 && a.pending_bytes() == chunk.size());
            b.on_packet(old_packet.data(), old_packet.size(), now, receive);
            CHECK(delivered == i && ordered);
            now += 2000;
            CHECK(a.build_packet(now, packet));
        }
        CHECK(b.on_packet(packet.data(), packet.size(), now, receive));
        feedback();
        if (i == 0) {
            old_packet = packet;
            old_ack = ack;
        }
    }
    CHECK(delivered == 66000 && ordered && !a.pending_reliable() && a.stats.resends == 1);
}

// Wrap-safe SentPkt expiry (BUG-2117): after a lost reliable packet and a full 65536-packet 16-bit seq wrap
// under rare reliable traffic (1 in 100 packets), SRTT must stay near true 10 ms RTT and retry delay ~100 ms.
static void test_seq_wrap_rtt_stability()
{
    printf("connection: 16-bit seq wrap does not match stale unacked SentPkt or poison RTT\n");
    auto run_ratio = [](int rel_every) {
        Connection a, b;
        a.conn_id = b.conn_id = 0x51525354u;
        a.peer_seq32 = b.peer_seq32 = true;
        uint32_t delivered = 0;
        auto noop = [](uint8_t, Reader&) {};
        auto count_del = [&](uint8_t type, Reader&) {
            if (type == MSG_CHAT)
                delivered++;
        };
        uint32_t now = 1000;
        float max_rtt = 0.f;
        uint32_t expected_rel = 0;
        for (int step = 0; step < 66000; step++) {
            now += 50;
            Writer w;
            w.u32((uint32_t)step);
            bool is_rel = (step % rel_every) == 0;
            if (is_rel) {
                a.send_reliable(MSG_CHAT, w);
                expected_rel++;
            } else {
                a.send_unreliable(MSG_PLAYER_STATE, w);
            }
            std::vector<uint8_t> pkt;
            while (a.build_packet(now, pkt)) {
                // Drop one early reliable packet (step == 0) so an unacked SentPkt would linger across the wrap
                if (step == 0 && a.stats.packets_sent == 1)
                    continue;
                b.on_packet(pkt.data(), pkt.size(), now + 5, count_del);
            }
            std::vector<uint8_t> ack;
            if (b.build_packet(now + 5, ack))
                a.on_packet(ack.data(), ack.size(), now + 10, noop);
            if (step > 100 && a.rtt_ms > max_rtt)
                max_rtt = a.rtt_ms;
        }
        // Drain any trailing reliable message
        for (int k = 0; k < 20; k++) {
            now += 50;
            std::vector<uint8_t> pkt, ack;
            while (a.build_packet(now, pkt))
                b.on_packet(pkt.data(), pkt.size(), now + 5, count_del);
            if (b.build_packet(now + 5, ack))
                a.on_packet(ack.data(), ack.size(), now + 10, noop);
        }
        CHECK(delivered == expected_rel);
        CHECK(max_rtt < 30.f);
        // Post-wrap reliable loss must resend promptly (~100 ms RTO, never 2550 ms!)
        Writer probe;
        probe.u32(0xDEADBEEFu);
        a.send_reliable(MSG_CHAT, probe);
        uint32_t t_send = now + 50;
        std::vector<uint8_t> lost_pkt;
        CHECK(a.build_packet(t_send, lost_pkt)); // dropped
        // Send one following packet so peer ACKs past it (evidence of loss)
        Writer follow;
        follow.u32(1);
        a.send_unreliable(MSG_PLAYER_STATE, follow);
        std::vector<uint8_t> p2, ack2;
        CHECK(a.build_packet(t_send + 20, p2));
        b.on_packet(p2.data(), p2.size(), t_send + 25, count_del);
        CHECK(b.build_packet(t_send + 25, ack2));
        a.on_packet(ack2.data(), ack2.size(), t_send + 30, noop);
        // Must be eligible to resend by t_send + 150 ms
        std::vector<uint8_t> resend_pkt;
        CHECK(a.build_packet(t_send + 150, resend_pkt));
        b.on_packet(resend_pkt.data(), resend_pkt.size(), t_send + 155, count_del);
        CHECK(delivered == expected_rel + 1);
    };
    run_ratio(100);
    run_ratio(10);
}

// Split receive/flush frame order: update_receive() followed by send_state() + flush_now() delivers
// freshly queued state in the same frame (0 extra frame delay) without breaking Session::update().
static void test_session_split_receive_flush()
{
    printf("session: update_receive() + send_state() + flush_now() delivers fresh state same frame\n");
    Session host, guest;
    std::string err;
    CHECK(host.host(0, "Host", err));
    CHECK(guest.join("127.0.0.1:" + std::to_string(host.port()), "Guest", err));
    // Complete handshake via normal update()
    for (int i = 0; i < 60 && !guest.connected(); i++) {
        host.update();
        guest.update();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    CHECK(guest.connected());
    bool got_fresh = false;
    guest.cb.player_state = [&](const PlayerState& st) {
        if (st.id == 0 && st.pos.x == 777.f)
            got_fresh = true;
    };
    // Host runs frame receive first, then builds fresh state, then flushes in the SAME frame
    host.update_receive();
    PlayerState st{};
    st.id = 0;
    st.mode = 0x1654C01;
    st.pos = {777.f, 2.f, 3.f};
    host.send_state(st);
    host.flush_now();
    for (int i = 0; i < 40 && !got_fresh; i++) {
        guest.update_receive();
        if (!got_fresh)
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    CHECK(got_fresh);
    guest.leave("done");
    host.leave("done");
}

// BUG-2130: Host must deliver the initial player pose after WELCOME completes, even when
// HELLO and the first send_state() happen in the same split frame, under fragmentation,
// first-packet loss, reordering, peer removal + rejoin, and mixed handshake phases, while
// preserving the BUG-1801 pre-WELCOME receive filter and 0 ms frame age for established peers.
static void test_bug2130_initial_pose_after_welcome()
{
    printf("session: BUG-2130 initial pose delivered after WELCOME completes\n");

    struct Link {
        FakeNet hnet;
        std::vector<std::unique_ptr<FakeNet>> gnets;
        std::vector<Endpoint> geps;
        Endpoint hep = ep4(127, 0, 0, 1, 47810);

        void route_g2h(size_t gi)
        {
            for (auto& pkt : gnets[gi]->out)
                hnet.in.push_back({geps[gi], std::move(pkt.second)});
            gnets[gi]->out.clear();
        }
        void route_h2g(bool drop_first = false, bool reverse_order = false)
        {
            if (reverse_order && hnet.out.size() > 1)
                std::reverse(hnet.out.begin(), hnet.out.end());
            bool dropped = false;
            for (auto& pkt : hnet.out) {
                if (drop_first && !dropped) {
                    dropped = true;
                    continue;
                }
                for (size_t gi = 0; gi < geps.size(); gi++) {
                    if (pkt.first == geps[gi]) {
                        gnets[gi]->in.push_back({hep, std::move(pkt.second)});
                        break;
                    }
                }
            }
            hnet.out.clear();
        }
    };

    auto make_host = [](Link& lk, Session& host) {
        host.set_transport(&lk.hnet);
        host.clock = fake_ms;
        std::string err;
        CHECK(host.host(47810, "Host", err));
    };
    auto add_guest = [](Link& lk, Session& guest, uint16_t port, const char* name) -> size_t {
        size_t idx = lk.gnets.size();
        lk.gnets.push_back(std::make_unique<FakeNet>());
        lk.gnets.back()->port = port;
        lk.geps.push_back(ep4(127, 0, 0, 1, port));
        guest.set_transport(lk.gnets.back().get());
        guest.clock = fake_ms;
        std::string err;
        CHECK(guest.join("127.0.0.1:47810", name, err));
        // FakeNet::open(0) assigns 50000; assign distinct guest ports cleanly
        lk.gnets.back()->port = port;
        return idx;
    };

    // 1. Baseline repro: zero-latency split frame, HELLO + 1 pose in same frame -> 1 pose within 48 ms
    {
        g_fake_ms = 10000;
        Link lk;
        Session host, guest;
        make_host(lk, host);
        size_t g0 = add_guest(lk, guest, 50101, "Guest");
        unsigned welcomed = 0, received = 0;
        float last_x = 0.f;
        guest.cb.connected = [&] { welcomed++; };
        guest.cb.player_state = [&](const PlayerState& st) {
            received++;
            last_x = st.pos.x;
        };

        guest.update();
        lk.route_g2h(g0);
        host.update_receive();
        CHECK(host.players().size() == 2);
        PlayerState st{};
        st.mode = 0x01654C02u;
        st.pos = {77.f, 0.f, 1.f};
        host.send_state(st);
        host.flush_now();
        lk.route_h2g();
        guest.update();
        lk.route_g2h(g0);

        for (int i = 0; i < 3; i++) {
            g_fake_ms += 16;
            host.update_receive();
            host.flush_now();
            lk.route_h2g();
            guest.update();
            lk.route_g2h(g0);
        }
        CHECK(welcomed == 1);
        CHECK(received == 1 && last_x == 77.f);
    }

    // 2. Freshest pose only: two poses queued before WELCOME ACK -> guest gets only the second (x=88)
    {
        g_fake_ms = 20000;
        Link lk;
        Session host, guest;
        make_host(lk, host);
        size_t g0 = add_guest(lk, guest, 50102, "Guest");
        unsigned welcomed = 0, received = 0;
        float last_x = 0.f;
        guest.cb.connected = [&] { welcomed++; };
        guest.cb.player_state = [&](const PlayerState& st) {
            received++;
            last_x = st.pos.x;
        };

        guest.update();
        lk.route_g2h(g0);
        host.update_receive();
        PlayerState s1{};
        s1.mode = 0x01654C02u;
        s1.pos = {11.f, 0.f, 1.f};
        PlayerState s2 = s1;
        s2.pos.x = 88.f;
        host.send_state(s1);
        host.send_state(s2);
        host.flush_now();
        lk.route_h2g();
        guest.update();
        lk.route_g2h(g0);
        for (int i = 0; i < 4; i++) {
            g_fake_ms += 16;
            host.update_receive();
            host.flush_now();
            lk.route_h2g();
            guest.update();
            lk.route_g2h(g0);
        }
        CHECK(welcomed == 1 && received == 1 && last_x == 88.f);
    }

    // 3. Fragmented WELCOME (> kMaxSingle) + 1 pose -> delivered after all WELCOME fragments complete
    if (!g_nofix) {
        g_fake_ms = 30000;
        Link lk;
        Session host, guest;
        // Build a valid WELCOME > Connection::kMaxSingle (1163 B) using 4 long roster names/versions
        host.test_welcome = [&](uint8_t your_id) {
            Welcome wl;
            wl.your_id = your_id;
            wl.world = 0;
            wl.ext = true;
            wl.host_version = std::string(200, 'H');
            wl.families = host.families;
            wl.players.push_back({0, std::string(180, 'A'), wl.host_version});
            wl.players.push_back({your_id, std::string(180, 'B'), std::string(200, 'G')});
            wl.players.push_back({2, std::string(180, 'C'), std::string(200, 'X')});
            wl.players.push_back({3, std::string(180, 'D'), std::string(200, 'Y')});
            Writer ww;
            wl.write(ww);
            CHECK(ww.size() > Connection::kMaxSingle);
            return ww.data;
        };
        make_host(lk, host);
        size_t g0 = add_guest(lk, guest, 50103, "Guest");
        unsigned welcomed = 0, received = 0;
        float last_x = 0.f;
        guest.cb.connected = [&] { welcomed++; };
        guest.cb.player_state = [&](const PlayerState& st) {
            received++;
            last_x = st.pos.x;
        };

        guest.update();
        lk.route_g2h(g0);
        host.update_receive();
        Connection* hc = host.conn_to(1);
        CHECK(hc && hc->stats.split >= 1);
        PlayerState st{};
        st.mode = 0x01654C02u;
        st.pos = {91.f, 0.f, 2.f};
        host.send_state(st);
        host.flush_now();
        CHECK(lk.hnet.out.size() >= 2);
        lk.route_h2g();
        guest.update();
        lk.route_g2h(g0);
        for (int i = 0; i < 4; i++) {
            g_fake_ms += 16;
            host.update_receive();
            host.flush_now();
            lk.route_h2g();
            guest.update();
            lk.route_g2h(g0);
        }
        CHECK(welcomed == 1 && received == 1 && last_x == 91.f);
    }

    // 4. First-packet loss: drop Host's initial WELCOME datagram -> retransmit delivers WELCOME then pose
    if (!g_nofix) {
        g_fake_ms = 40000;
        Link lk;
        Session host, guest;
        make_host(lk, host);
        size_t g0 = add_guest(lk, guest, 50104, "Guest");
        unsigned welcomed = 0, received = 0;
        float last_x = 0.f;
        guest.cb.connected = [&] { welcomed++; };
        guest.cb.player_state = [&](const PlayerState& st) {
            received++;
            last_x = st.pos.x;
        };

        guest.update();
        lk.route_g2h(g0);
        host.update_receive();
        PlayerState st{};
        st.mode = 0x01654C02u;
        st.pos = {42.f, 0.f, 3.f};
        host.send_state(st);
        host.flush_now();
        lk.route_h2g(/*drop_first=*/true, /*reverse_order=*/false); // drop initial WELCOME
        guest.update();
        lk.route_g2h(g0);
        CHECK(welcomed == 0 && received == 0);
        for (int i = 0; i < 120 && !(welcomed == 1 && received == 1); i++) {
            g_fake_ms += 16;
            host.update_receive();
            host.flush_now();
            lk.route_h2g();
            guest.update();
            lk.route_g2h(g0);
        }
        CHECK(welcomed == 1 && received == 1 && last_x == 42.f);
    }

    // 5. Reordering of fragmented WELCOME + pre-WELCOME filter preservation (BUG-1801)
    if (!g_nofix) {
        g_fake_ms = 50000;
        Link lk;
        Session host, guest;
        host.test_welcome = [&](uint8_t your_id) {
            Welcome wl;
            wl.your_id = your_id;
            wl.world = 0;
            wl.ext = true;
            wl.host_version = std::string(200, 'H');
            wl.families = host.families;
            wl.players.push_back({0, std::string(180, 'A'), wl.host_version});
            wl.players.push_back({your_id, std::string(180, 'B'), std::string(200, 'G')});
            wl.players.push_back({2, std::string(180, 'C'), std::string(200, 'X')});
            wl.players.push_back({3, std::string(180, 'D'), std::string(200, 'Y')});
            Writer ww;
            wl.write(ww);
            return ww.data;
        };
        make_host(lk, host);
        size_t g0 = add_guest(lk, guest, 50105, "Guest");
        unsigned welcomed = 0, received = 0;
        float last_x = 0.f;
        guest.cb.connected = [&] { welcomed++; };
        guest.cb.player_state = [&](const PlayerState& st) {
            received++;
            last_x = st.pos.x;
        };

        guest.update();
        lk.route_g2h(g0);
        host.update_receive();
        PlayerState st{};
        st.mode = 0x01654C02u;
        st.pos = {63.f, 0.f, 4.f};
        host.send_state(st);
        host.flush_now();
        CHECK(lk.hnet.out.size() >= 2);
        // Deliver ONLY the last fragment first (reordered ahead of fragment 0) plus a pre-WELCOME probe pose
        auto pkts = std::move(lk.hnet.out);
        lk.hnet.out.clear();
        lk.gnets[g0]->in.push_back({lk.hep, pkts.back().second});
        // Spoof/inject an unreliable PLAYER_STATE while guest is still !welcomed_ (BUG-1801 must drop it)
        {
            Connection* hc = host.conn_to(1);
            CHECK(hc != nullptr);
            Connection probe;
            probe.conn_id = hc->conn_id;
            PlayerState early{};
            early.id = 0;
            early.pos = {999.f, 0.f, 0.f};
            Writer ew;
            early.write(ew);
            probe.send_unreliable(MSG_PLAYER_STATE, ew);
            std::vector<uint8_t> ep;
            if (probe.build_packet(g_fake_ms, ep))
                lk.gnets[g0]->in.push_back({lk.hep, ep});
        }
        guest.update();
        lk.route_g2h(g0);
        CHECK(welcomed == 0 && received == 0); // BUG-1801 dropped pre-WELCOME pose

        // Now deliver remaining WELCOME fragments
        for (size_t k = 0; k + 1 < pkts.size(); k++)
            lk.gnets[g0]->in.push_back({lk.hep, pkts[k].second});
        guest.update();
        lk.route_g2h(g0);
        CHECK(welcomed == 1);
        for (int i = 0; i < 4; i++) {
            g_fake_ms += 16;
            host.update_receive();
            host.flush_now();
            lk.route_h2g();
            guest.update();
            lk.route_g2h(g0);
        }
        CHECK(welcomed == 1 && received == 1 && last_x == 63.f);
    }

    // 6. Peer removal while initial pose pending + immediate rejoin reusing slot 1 (no state leak)
    {
        g_fake_ms = 60000;
        Link lk;
        Session host, g_old, g_new;
        make_host(lk, host);
        size_t i_old = add_guest(lk, g_old, 50106, "OldGuest");
        g_old.update();
        lk.route_g2h(i_old);
        host.update_receive();
        PlayerState s_old{};
        s_old.mode = 0x01654C02u;
        s_old.pos = {111.f, 0.f, 0.f};
        host.send_state(s_old);
        host.flush_now();
        lk.hnet.out.clear(); // drop WELCOME so old guest never ACKs

        // Kick old guest before WELCOME ACK, then immediately rejoin a new guest reusing slot 1
        CHECK(host.kick(1, "bye"));
        g_fake_ms += 16;
        host.update_receive();
        host.flush_now();
        lk.hnet.out.clear();
        CHECK(host.players().size() == 1);

        size_t i_new = add_guest(lk, g_new, 50107, "NewGuest");
        unsigned welcomed = 0, received = 0;
        float last_x = 0.f;
        g_new.cb.connected = [&] { welcomed++; };
        g_new.cb.player_state = [&](const PlayerState& st) {
            received++;
            last_x = st.pos.x;
        };
        g_new.update();
        lk.route_g2h(i_new);
        host.update_receive();
        CHECK(host.players().size() == 2 && host.players()[1].id == 1);
        PlayerState s_new{};
        s_new.mode = 0x01654C02u;
        s_new.pos = {222.f, 0.f, 0.f};
        host.send_state(s_new);
        host.flush_now();
        lk.route_h2g();
        g_new.update();
        lk.route_g2h(i_new);
        for (int i = 0; i < 4; i++) {
            g_fake_ms += 16;
            host.update_receive();
            host.flush_now();
            lk.route_h2g();
            g_new.update();
            lk.route_g2h(i_new);
        }
        CHECK(welcomed == 1 && received == 1 && last_x == 222.f);
    }

    // 7. Two peers in different handshake phases: established peer gets 0 ms delivery, joining peer gets pose after WELCOME
    {
        g_fake_ms = 70000;
        Link lk;
        Session host, g_est, g_join;
        make_host(lk, host);
        size_t i_est = add_guest(lk, g_est, 50108, "Est");
        // Establish g_est completely (including WELCOME ACK)
        for (int i = 0; i < 5; i++) {
            g_est.update();
            lk.route_g2h(i_est);
            host.update();
            lk.route_h2g();
            g_fake_ms += 16;
        }
        CHECK(g_est.connected());

        unsigned est_rx = 0, join_rx = 0, join_welcomed = 0;
        float est_x = 0.f, join_x = 0.f;
        g_est.cb.player_state = [&](const PlayerState& st) {
            est_rx++;
            est_x = st.pos.x;
        };
        g_join.cb.connected = [&] { join_welcomed++; };
        g_join.cb.player_state = [&](const PlayerState& st) {
            join_rx++;
            join_x = st.pos.x;
        };

        // Now g_join sends HELLO on the exact frame host sends a pose
        size_t i_join = add_guest(lk, g_join, 50109, "Joiner");
        g_join.update();
        lk.route_g2h(i_join);
        host.update_receive();
        PlayerState st{};
        st.mode = 0x01654C02u;
        st.pos = {55.f, 0.f, 0.f};
        host.send_state(st);
        host.flush_now();
        lk.route_h2g();

        // Same-frame (0 ms) check for established peer!
        g_est.update();
        lk.route_g2h(i_est);
        CHECK(est_rx == 1 && est_x == 55.f);

        g_join.update();
        lk.route_g2h(i_join);
        for (int i = 0; i < 4; i++) {
            g_fake_ms += 16;
            host.update_receive();
            host.flush_now();
            lk.route_h2g();
            g_est.update();
            lk.route_g2h(i_est);
            g_join.update();
            lk.route_g2h(i_join);
        }
        CHECK(join_welcomed == 1 && join_rx == 1 && join_x == 55.f);
        CHECK(est_rx == 1); // no duplicate to established peer
    }

    // 8. Established peer preserves 0 ms extra frame age across 16, 33, and 66 ms frames
    for (uint32_t dt : {16u, 33u, 66u}) {
        g_fake_ms = 80000 + dt * 100u;
        Link lk;
        Session host, guest;
        make_host(lk, host);
        size_t g0 = add_guest(lk, guest, (uint16_t)(50120 + dt), "Est");
        for (int i = 0; i < 5; i++) {
            guest.update();
            lk.route_g2h(g0);
            host.update();
            lk.route_h2g();
            g_fake_ms += dt;
        }
        CHECK(guest.connected());
        uint32_t samples = 0, max_age = 0;
        guest.cb.player_state = [&](const PlayerState& st) {
            samples++;
            uint32_t age = g_fake_ms - st.time_ms;
            if (age > max_age)
                max_age = age;
        };
        for (int i = 0; i < 20; i++) {
            g_fake_ms += dt;
            host.update_receive();
            PlayerState st{};
            st.mode = 0x01654C02u;
            st.pos = {(float)i, 0.f, 0.f};
            host.send_state(st);
            host.flush_now();
            lk.route_h2g();
            guest.update_receive();
            guest.flush_now();
            lk.route_g2h(g0);
        }
        CHECK(samples == 20 && max_age == 0);
    }
}

// NET-07: dbpf::Package::load() must fail (return false and leave entries empty) if any index entry
// has an out-of-bounds offset or size, rather than silently skipping invalid entries and returning true.
static void test_net07_dbpf_reject_oob_entries()
{
    printf("dbpf: NET-07 Package::load rejects packages with out-of-bounds entries\n");
    auto put32 = [](std::vector<uint8_t>& v, size_t at, uint32_t x) {
        v[at] = (uint8_t)(x & 0xFF);
        v[at + 1] = (uint8_t)((x >> 8) & 0xFF);
        v[at + 2] = (uint8_t)((x >> 16) & 0xFF);
        v[at + 3] = (uint8_t)((x >> 24) & 0xFF);
    };

    // Positive control: 2 valid entries load cleanly
    std::vector<dbpf::Record> valid_recs = {
        {{0x00000001u, 0x2B978C46u, 0x40626200u}, {1, 2, 3, 4}},
        {{0x00000002u, 0x2B978C46u, 0x40626200u}, {5, 6, 7, 8}},
    };
    {
        dbpf::Package ok;
        CHECK(ok.load(dbpf::write(valid_recs)) && ok.entries().size() == 2);
    }

    // Case 1: Crafted 501-entry DBPF (1 valid entry + 500 OOB entries) must fail load()
    {
        std::vector<dbpf::Record> recs;
        recs.reserve(501);
        for (uint32_t i = 0; i < 501; i++)
            recs.push_back({{i + 1u, 0x2B978C46u, 0x40626200u}, {0x42}});
        std::vector<uint8_t> crafted = dbpf::write(recs);
        dbpf::IndexInfo info{};
        CHECK(dbpf::index_info(crafted.data(), crafted.size(), info) && info.count == 501);
        // Index layout written by dbpf::write: 8-byte header (flags=4 + u32 const), then 28 bytes/entry,
        // with entry offset at +12 and size at +16. Corrupt entries 1..500 to point past EOF.
        for (uint32_t i = 1; i < 501; i++) {
            size_t ent = (size_t)info.offset + 8u + (size_t)i * 28u;
            put32(crafted, ent + 12, (uint32_t)crafted.size() + 64u);
            put32(crafted, ent + 16, 16u | 0x80000000u);
        }
        dbpf::Package pk;
        CHECK(!pk.load(crafted));
        CHECK(pk.entries().empty());
    }

    // Case 2: 2-entry DBPF where entry 0 is valid and entry 1 straddles EOF (offset < n, offset + size > n)
    {
        std::vector<uint8_t> straddle = dbpf::write(valid_recs);
        dbpf::IndexInfo info{};
        CHECK(dbpf::index_info(straddle.data(), straddle.size(), info));
        size_t ent1 = (size_t)info.offset + 8u + 28u;
        put32(straddle, ent1 + 12, (uint32_t)(straddle.size() - 2u));
        put32(straddle, ent1 + 16, 16u | 0x80000000u);
        dbpf::Package pk;
        CHECK(!pk.load(straddle));
        CHECK(pk.entries().empty());
    }
}

// NET-10: A single delayed or crafted ACK for an ancient unacked packet (within kSentSeqMaxAge=16384)
// must not poison SRTT or inflate RTO / silent_rto to minutes; underflowed timestamps must not wrap.
static void test_net10_rtt_rto_clamp()
{
    printf("connection: NET-10 ACK RTT sample clamp and RTO/silent_rto upper cap\n");
    auto noop = [](uint8_t, Reader&) {};
    auto make_ack_pkt = [](uint32_t conn_id, uint16_t seq, uint16_t ack) {
        Writer w;
        w.u32(kMagic);
        w.u16(kProtoVersion);
        w.u32(conn_id);
        w.u16(seq);
        w.u16(ack);
        uint64_t zero = 0;
        w.raw(&zero, 8);
        w.raw(&zero, 8);
        w.u8(0);
        return w.data;
    };

    // 1. Single 10-minute-old crafted ACK (exact NET-10 attack vector)
    {
        Connection a;
        a.conn_id = 0x10101010u;
        Writer w;
        w.u32(1);
        a.send_reliable(MSG_CHAT, w);
        std::vector<uint8_t> pkt;
        uint32_t t0 = 1000;
        CHECK(a.build_packet(t0, pkt)); // seq 1, dropped (stays in sent_rel_)
        uint32_t t_late = t0 + 600000u; // 10 minutes later (< kSentSeqMaxAge packets elapsed)
        auto crafted_ack = make_ack_pkt(a.conn_id, 1, 1);
        CHECK(a.on_packet(crafted_ack.data(), crafted_ack.size(), t_late, noop));
        CHECK(a.rtt_ms <= 650.f); // baseline exploded to 60090 ms

        // Send a new reliable packet that gets lost on a silent link: must resend within <= 5100 ms (never 6 min)
        Writer w2;
        w2.u32(2);
        a.send_reliable(MSG_CHAT, w2);
        uint32_t t_send = t_late + 100u;
        CHECK(a.build_packet(t_send, pkt)); // initial send (dropped)
        uint32_t resends_before = a.stats.resends;
        CHECK(a.build_packet(t_send + 5100u, pkt));
        CHECK(a.stats.resends == resends_before + 1u);
    }

    // 2. Repeated 10-minute-old ACKs must remain bounded (rtt_ms <= 5000 ms, silent_rto <= 5000 ms)
    {
        Connection a;
        a.conn_id = 0x20202020u;
        uint32_t t0 = 1000;
        std::vector<uint8_t> pkt;
        for (uint16_t s = 1; s <= 40; s++) {
            Writer w;
            w.u32(s);
            a.send_reliable(MSG_CHAT, w);
            CHECK(a.build_packet(t0, pkt));
        }
        uint32_t t_late = t0 + 600000u;
        for (uint16_t s = 1; s <= 40; s++) {
            auto ack = make_ack_pkt(a.conn_id, s, s);
            CHECK(a.on_packet(ack.data(), ack.size(), t_late, noop));
        }
        CHECK(a.rtt_ms <= 5000.f);
        Writer w2;
        w2.u32(99);
        a.send_reliable(MSG_CHAT, w2);
        uint32_t t_send = t_late + 100u;
        CHECK(a.build_packet(t_send, pkt));
        uint32_t resends_before = a.stats.resends;
        CHECK(a.build_packet(t_send + 5100u, pkt));
        CHECK(a.stats.resends == resends_before + 1u);
    }

    // 3. Backwards timestamp (now < p.time) must clamp to 0 ms, never wrap to ~4.29e9 ms
    {
        Connection a;
        a.conn_id = 0x30303030u;
        Writer w;
        w.u32(7);
        a.send_reliable(MSG_CHAT, w);
        std::vector<uint8_t> pkt;
        CHECK(a.build_packet(5000u, pkt));
        auto ack = make_ack_pkt(a.conn_id, 1, 1);
        CHECK(a.on_packet(ack.data(), ack.size(), 4990u, noop));
        CHECK(std::isfinite(a.rtt_ms) && a.rtt_ms <= 100.f);
    }
}

// BUG-2229: host stage-compatibility notice suppression must be scoped to a peer connection and
// family rather than a recycled player slot, while still suppressing repeats for an unchanged peer
// and keeping the separate guest-side path intact.
static void test_bug2229_compat_warning_scoped_to_connection()
{
    printf("host stage compat warning scoped to peer connection on slot reuse (BUG-2229)\n");
    constexpr uint32_t kCreature = 0x1654C01, kSpace = 0x1654C05;
    struct Link {
        FakeNet net;
        Session s;
        Link()
        {
            s.set_transport(&net);
            s.clock = fake_ms;
        }
        void join(const std::string& who, uint16_t port)
        {
            std::string err;
            CHECK(s.join("127.0.0.1:47810", who, err));
            net.port = port;
        }
    };
    auto route = [](Link& src, std::initializer_list<Link*> dsts) {
        for (auto& [end, d] : src.net.out)
            for (Link* l : dsts)
                if (l->net.port == end.port)
                    l->net.in.push_back({ep4(127, 0, 0, 1, src.net.port), d});
        src.net.out.clear();
    };
    auto run_case = [&](int mode_kind) {
        // mode_kind: 0 = B in slot 2 (A stays), 1 = A leaves & B reuses slot 1, 2 = A kicked & B reuses slot 1
        g_fake_ms = 5000;
        Link h, a, b;
        std::string err;
        h.s.mode = kCreature;
        for (auto& f : h.s.families)
            if (f.family == (uint8_t)Family::space)
                f.rev++;
        int host_warns = 0;
        uint8_t last_warn_id = 0xFF;
        int a_notices = 0, b_notices = 0;
        h.s.cb.compat = [&](uint8_t id, const std::string& text, bool refused) {
            CHECK(!refused);
            CHECK(text.find("Space") != std::string::npos);
            host_warns++;
            last_warn_id = id;
        };
        a.s.cb.custom = [&](uint8_t t, uint8_t, Reader& r) {
            if (t == MSG_NOTICE && r.str8().find("Space") != std::string::npos)
                a_notices++;
        };
        b.s.cb.custom = [&](uint8_t t, uint8_t, Reader& r) {
            if (t == MSG_NOTICE && r.str8().find("Space") != std::string::npos)
                b_notices++;
        };
        CHECK(h.s.host(47810, "Host", err));
        auto advance = [&]() {
            for (int i = 0; i < 12; i++) {
                g_fake_ms += 16;
                for (Link* p : {&a, &b}) {
                    p->s.update();
                    route(*p, {&h});
                }
                h.s.update();
                route(h, {&a, &b});
            }
        };
        a.join("First", 50001);
        advance();
        CHECK(a.s.connected() && a.s.my_id() == 1);
        h.s.mode = kSpace;
        advance();
        CHECK(host_warns == 1 && last_warn_id == 1 && a_notices == 1);
        // Control: unchanged peer A must NOT receive a repeat warning or notice on re-entry.
        h.s.mode = kCreature;
        advance();
        h.s.mode = kSpace;
        advance();
        CHECK(host_warns == 1 && a_notices == 1);
        h.s.mode = kCreature;
        advance();
        if (mode_kind == 1) {
            a.s.leave("left");
            advance();
            CHECK(h.s.players().size() == 1);
        } else if (mode_kind == 2) {
            CHECK(h.s.kick(1, "bye"));
            advance();
            CHECK(h.s.players().size() == 1);
        }
        b.join("Second", 50002);
        advance();
        CHECK(b.s.connected());
        const uint8_t expected_slot = mode_kind == 0 ? 2 : 1;
        CHECK(b.s.my_id() == expected_slot);
        const int before = host_warns;
        h.s.mode = kSpace;
        advance();
        CHECK(host_warns - before == 1);
        CHECK(last_warn_id == expected_slot);
        CHECK(b_notices == 1);
        CHECK(a_notices == 1);
        // Control: unchanged peer B must NOT repeat either.
        h.s.mode = kCreature;
        advance();
        h.s.mode = kSpace;
        advance();
        CHECK(host_warns - before == 1 && b_notices == 1 && a_notices == 1);
    };
    run_case(0);
    run_case(1);
    run_case(2);

    // Control: separate guest-side path warns once per family on host stage change and does not repeat.
    {
        g_fake_ms = 5000;
        Link h, g;
        std::string err;
        h.s.mode = kCreature;
        for (auto& f : h.s.families)
            if (f.family == (uint8_t)Family::space)
                f.rev++;
        int guest_warns = 0;
        g.s.cb.player_state = [](const PlayerState&) {};
        g.s.cb.compat = [&](uint8_t id, const std::string& text, bool refused) {
            CHECK(id == 0 && !refused && text.find("Space") != std::string::npos);
            guest_warns++;
        };
        CHECK(h.s.host(47810, "Host", err));
        auto advance = [&]() {
            for (int i = 0; i < 12; i++) {
                g_fake_ms += 16;
                g.s.update();
                route(g, {&h});
                h.s.update();
                route(h, {&g});
            }
        };
        g.join("Guest", 50010);
        advance();
        CHECK(g.s.connected());
        PlayerState st;
        st.mode = kCreature;
        h.s.send_state(st);
        advance();
        CHECK(guest_warns == 0);
        st.mode = kSpace;
        h.s.send_state(st);
        advance();
        CHECK(guest_warns == 1);
        st.mode = kCreature;
        h.s.send_state(st);
        advance();
        st.mode = kSpace;
        h.s.send_state(st);
        advance();
        CHECK(guest_warns == 1);
    }
}

// BUG-2151: on a capable link, bind an observer's expected slot generation to reliable roster
// transitions so a delayed pose from a departed occupant (even with a +120 s clock lead) cannot
// attach to the replacement, a premature replacement pose before the roster update cannot attach
// to the departing occupant, old pre-CAP_SEQ32 hosts stay interoperable, and two observers track
// their independent per-link generations cleanly.
static void test_bug2151_delayed_pose_slot_reuse()
{
    printf("delayed pose on reused slot bound to reliable roster generation (BUG-2151)\n");
    struct Link {
        FakeNet net;
        Session s;
        Link()
        {
            s.set_transport(&net);
            s.clock = fake_ms;
        }
        void join(const std::string& who, uint16_t port)
        {
            std::string err;
            CHECK(s.join("127.0.0.1:47810", who, err));
            net.port = port;
        }
    };
    auto route = [](Link& src, std::initializer_list<Link*> dsts) {
        for (auto& [end, d] : src.net.out)
            for (Link* l : dsts)
                if (l->net.port == end.port)
                    l->net.in.push_back({ep4(127, 0, 0, 1, src.net.port), d});
        src.net.out.clear();
    };

    // 1. Core regression: A at x=111 (with +120 s clock lead and synced clock) delivered during
    //    vacancy (when=0), after B joins before B moves (when=1), and after B moves (when=2).
    auto run_delay = [&](int when, bool ahead) {
        g_fake_ms = 5000;
        Link host, obs, a, b;
        std::string err;
        CHECK(host.s.host(47810, "Host", err));
        SnapshotBuffer buf;
        int stale_at_b = 0, fresh_at_b = 0;
        obs.s.cb.player_join = [&](const PlayerInfo& p) {
            if (p.id == 2)
                buf.clear();
        };
        obs.s.cb.player_leave = [&](uint8_t id, uint8_t) {
            if (id == 2)
                buf.clear();
        };
        obs.s.cb.player_state = [&](const PlayerState& p) {
            if (p.id != 2)
                return;
            if (obs.s.name_of(2) == "B") {
                if (p.pos.x == 111.f)
                    stale_at_b++;
                else
                    fresh_at_b++;
            }
            buf.push(p, fake_ms() * 0.001);
        };
        auto frame = [&]() {
            g_fake_ms += 16;
            for (Link* p : {&a, &b, &obs}) {
                p->s.update();
                route(*p, {&host});
            }
            host.s.update();
            route(host, {&a, &b, &obs});
        };
        obs.join("Obs", 50001);
        for (int i = 0; i < 4; i++)
            frame();
        if (ahead)
            a.s.clock = []() { return fake_ms() + 120000u; };
        a.join("A", 50002);
        for (int i = 0; i < 4; i++)
            frame();
        CHECK(obs.s.name_of(2) == "A" && a.s.my_id() == 2);
        CHECK(obs.s.pose_generation(0, 2) == 0);
        PlayerState old;
        old.pos = {111, 15, 5};
        old.flags = PF_IN_WORLD;
        a.s.send_state(old);
        frame();
        auto late = std::move(obs.net.in);
        obs.net.in.clear();
        CHECK(!late.empty());
        auto release = [&]() {
            for (auto& dat : late)
                obs.net.in.push_back(std::move(dat));
            late.clear();
            frame();
        };
        a.s.leave("left");
        frame();
        frame();
        CHECK(obs.s.name_of(2) != "A");
        CHECK(obs.s.pose_generation(0, 2) == 1);
        if (when == 0)
            release();
        b.join("B", 50003);
        for (int i = 0; i < 4; i++)
            frame();
        CHECK(obs.s.name_of(2) == "B" && b.s.my_id() == 2);
        if (when == 1)
            release();
        for (int i = 0; i < 6; i++) {
            PlayerState p;
            p.pos = {(float)(200 + i), 15, 5};
            p.flags = PF_IN_WORLD;
            b.s.send_state(p);
            frame();
            frame();
            if (when == 2 && i == 0)
                release();
        }
        CHECK(stale_at_b == 0);
        CHECK(fresh_at_b == 6);
        CHECK(!buf.empty() && buf.latest().pos.x == 205.f);
        CHECK(obs.s.pose_generation(0, 2) == 1);
    };
    run_delay(0, true);
    run_delay(1, true);
    run_delay(2, true);
    run_delay(1, false);

    // 2. Replacement pose arrives BEFORE reliable PLAYER_LEAVE(A) and PLAYER_JOIN(B) reach observer:
    //    must not attach to A or advance pose_generation prematurely, and must still drop delayed A
    //    after B joins and reach x=205.
    {
        g_fake_ms = 5000;
        Link host, obs, a, b;
        std::string err;
        CHECK(host.s.host(47810, "Host", err));
        SnapshotBuffer buf;
        int b_on_a = 0, stale_at_b = 0, fresh_at_b = 0;
        obs.s.cb.player_join = [&](const PlayerInfo& p) {
            if (p.id == 2)
                buf.clear();
        };
        obs.s.cb.player_leave = [&](uint8_t id, uint8_t) {
            if (id == 2)
                buf.clear();
        };
        obs.s.cb.player_state = [&](const PlayerState& p) {
            if (p.id != 2)
                return;
            if (obs.s.name_of(2) == "A" && p.pos.x >= 200.f)
                b_on_a++;
            if (obs.s.name_of(2) == "B") {
                if (p.pos.x == 111.f)
                    stale_at_b++;
                else
                    fresh_at_b++;
            }
            buf.push(p, fake_ms() * 0.001);
        };
        auto tick_all = [&](bool deliver_to_obs) {
            g_fake_ms += 16;
            for (Link* p : {&a, &b, &obs}) {
                p->s.update();
                route(*p, {&host});
            }
            host.s.update();
            if (deliver_to_obs)
                route(host, {&a, &b, &obs});
            else
                route(host, {&a, &b});
        };
        obs.join("Obs", 50011);
        for (int i = 0; i < 4; i++)
            tick_all(true);
        a.s.clock = []() { return fake_ms() + 120000u; };
        a.join("A", 50012);
        for (int i = 0; i < 4; i++)
            tick_all(true);
        CHECK(obs.s.name_of(2) == "A");
        PlayerState a_pose;
        a_pose.pos = {111, 15, 5};
        a_pose.flags = PF_IN_WORLD;
        a.s.send_state(a_pose);
        tick_all(true);
        tick_all(true);
        // Capture one more delayed A pose before A leaves.
        a.s.send_state(a_pose);
        g_fake_ms += 16;
        a.s.update();
        route(a, {&host});
        host.s.update();
        std::vector<std::pair<Endpoint, std::vector<uint8_t>>> held_a;
        for (auto& [end, d] : host.net.out)
            if (end.port == obs.net.port)
                held_a.push_back({ep4(127, 0, 0, 1, host.net.port), d});
        route(host, {&a});
        CHECK(!held_a.empty() && !buf.empty() && buf.latest().pos.x == 111.f);

        // Hold host -> obs reliable LEAVE(A) and JOIN(B) separately while B joins and sends early poses (gen=1).
        std::vector<std::pair<Endpoint, std::vector<uint8_t>>> held_leave, held_join;
        auto capture_obs = [&](std::vector<std::pair<Endpoint, std::vector<uint8_t>>>& dst) {
            for (auto& [end, d] : host.net.out)
                if (end.port == obs.net.port)
                    dst.push_back({ep4(127, 0, 0, 1, host.net.port), d});
            route(host, {&a, &b});
        };
        a.s.leave("left");
        g_fake_ms += 16;
        a.s.update();
        route(a, {&host});
        host.s.update();
        capture_obs(held_leave);
        b.join("B", 50013);
        for (int i = 0; i < 4; i++) {
            g_fake_ms += 16;
            b.s.update();
            route(b, {&host});
            host.s.update();
            capture_obs(held_join);
        }
        CHECK(b.s.connected() && b.s.my_id() == 2);
        // B sends an unreliable pose (x=200, gen=1) and we deliver ONLY this packet to obs BEFORE LEAVE(A)!
        auto send_early_b = [&](float x) {
            PlayerState early_b;
            early_b.pos = {x, 15, 5};
            early_b.flags = PF_IN_WORLD;
            b.s.send_state(early_b);
            g_fake_ms += 16;
            b.s.update();
            route(b, {&host});
            host.s.update();
            for (auto& [end, d] : host.net.out)
                if (end.port == obs.net.port)
                    obs.net.in.push_back({ep4(127, 0, 0, 1, host.net.port), d});
            host.net.out.clear();
            obs.s.update();
            route(obs, {&host});
        };
        send_early_b(200.f);
        CHECK(obs.s.name_of(2) == "A");
        CHECK(b_on_a == 0);
        CHECK(obs.s.pose_generation(0, 2) == 0);
        CHECK(!buf.empty() && buf.latest().pos.x == 111.f);

        // Deliver ONLY LEAVE(A) (vacancy) and verify another early B pose (x=201, gen=1) is dropped during vacancy.
        for (auto& dat : held_leave)
            obs.net.in.push_back(std::move(dat));
        held_leave.clear();
        obs.s.update();
        route(obs, {&host});
        CHECK(obs.s.name_of(2) != "A" && obs.s.pose_generation(0, 2) == 1 && buf.empty());
        send_early_b(201.f);
        CHECK(buf.empty() && obs.s.pose_generation(0, 2) == 1);

        // Now deliver the held reliable JOIN(B), then release delayed A, then B moves 200..205.
        for (auto& dat : held_join)
            obs.net.in.push_back(std::move(dat));
        held_join.clear();
        for (int i = 0; i < 4; i++)
            tick_all(true);
        CHECK(obs.s.name_of(2) == "B" && obs.s.pose_generation(0, 2) == 1);
        for (auto& dat : held_a)
            obs.net.in.push_back(std::move(dat));
        held_a.clear();
        tick_all(true);
        CHECK(stale_at_b == 0);
        for (int i = 0; i < 6; i++) {
            PlayerState p;
            p.pos = {(float)(200 + i), 15, 5};
            p.flags = PF_IN_WORLD;
            b.s.send_state(p);
            tick_all(true);
            tick_all(true);
        }
        CHECK(stale_at_b == 0 && fresh_at_b == 6 && !buf.empty() && buf.latest().pos.x == 205.f);
    }

    // 3. Interoperability with older hosts (no CAP_SEQ32, no pose generation suffix on wire)
    //    and older observers (no CAP_SEQ32): B must still reach x=205 after slot reuse.
    auto run_legacy = [&](int kind) {
        // kind 0: old 0.7.2 host (send_caps=false, no pose generation suffix)
        // kind 1: authentic old 0.8.14 host (CAP_SPLIT|CAP_VERSION|CAP_FAMILIES, no CAP_SEQ32, no suffix)
        // kind 2: old observer (send_caps=false) on a new host
        // kind 3: hybrid fallback (!peer_seq32 on observer, host still emits pose generation suffix)
        g_fake_ms = 5000;
        Link host, obs, a, b;
        std::string err;
        if (kind == 0)
            host.s.send_caps = false;
        else if (kind == 1 || kind == 3) {
            host.s.test_welcome = [&](uint8_t your_id) {
                Welcome wl;
                wl.your_id = your_id;
                wl.world = host.s.world;
                wl.players = host.s.players();
                wl.ext = true;
                wl.caps = CAP_SPLIT | CAP_VERSION | CAP_FAMILIES; // 0.8.14 caps: no CAP_SEQ32
                wl.host_version = host.s.version;
                wl.families = host.s.families;
                Writer w;
                wl.write(w);
                return w.data;
            };
        } else if (kind == 2)
            obs.s.send_caps = false;
        CHECK(host.s.host(47810, "Host", err));
        SnapshotBuffer buf;
        uint32_t seen_gen = 0;
        int b_seen = 0;
        obs.s.cb.player_join = [&](const PlayerInfo& p) {
            if (p.id == 2) {
                buf.clear();
                seen_gen = obs.s.pose_generation(0, 2);
            }
        };
        obs.s.cb.player_leave = [&](uint8_t id, uint8_t) {
            if (id == 2) {
                buf.clear();
                seen_gen = obs.s.pose_generation(0, 2);
            }
        };
        obs.s.cb.player_state = [&](const PlayerState& p) {
            if (p.id != 2)
                return;
            const uint32_t cur_gen = obs.s.pose_generation(0, 2);
            if (cur_gen != seen_gen) {
                buf.clear();
                seen_gen = cur_gen;
            }
            if (obs.s.name_of(2) == "B" && p.pos.x >= 200.f)
                b_seen++;
            buf.push(p, fake_ms() * 0.001);
        };
        auto frame = [&]() {
            g_fake_ms += 16;
            for (Link* p : {&a, &b, &obs}) {
                p->s.update();
                route(*p, {&host});
            }
            host.s.update();
            route(host, {&a, &b, &obs});
        };
        obs.join("Obs", 50021);
        for (int i = 0; i < 4; i++)
            frame();
        CHECK(obs.s.connected() && obs.s.conn_to(0) && !obs.s.conn_to(0)->peer_seq32);
        if (kind == 1 && host.s.conn_to(1)) {
            // Authentic 0.8.14 host also has peer_seq32=false on its own link and sends no suffix.
            host.s.conn_to(1)->peer_seq32 = false;
            host.s.conn_to(1)->seq32_pending = false;
        }
        if (kind == 3)
            a.s.clock = []() { return fake_ms() + 120000u; };
        a.join("A", 50022);
        for (int i = 0; i < 4; i++)
            frame();
        CHECK(obs.s.name_of(2) == "A");
        PlayerState old;
        old.pos = {111, 15, 5};
        old.flags = PF_IN_WORLD;
        a.s.send_state(old);
        frame();
        auto late = std::move(obs.net.in);
        obs.net.in.clear();
        a.s.leave("left");
        frame();
        frame();
        CHECK(obs.s.name_of(2) != "A");
        CHECK(obs.s.pose_generation(0, 2) == 0);
        b.join("B", 50023);
        for (int i = 0; i < 4; i++)
            frame();
        CHECK(obs.s.name_of(2) == "B");
        if (kind == 3) {
            for (auto& dat : late)
                obs.net.in.push_back(std::move(dat));
            late.clear();
            frame();
            CHECK(!buf.empty() && buf.latest().pos.x == 111.f);
        }
        for (int i = 0; i < 6; i++) {
            PlayerState p;
            p.pos = {(float)(200 + i), 15, 5};
            p.flags = PF_IN_WORLD;
            b.s.send_state(p);
            frame();
            frame();
        }
        CHECK(b_seen == 6 && !buf.empty() && buf.latest().pos.x == 205.f);
        CHECK(obs.s.pose_generation(0, 2) == (kind == 3 ? 1u : 0u));
    };
    run_legacy(0);
    run_legacy(1);
    run_legacy(2);
    run_legacy(3);

    // 4. Two observers with different join times track independent per-link generations across
    //    successive slot replacements (A -> B -> C).
    {
        g_fake_ms = 5000;
        Link host, o1, o2, a, b, c;
        std::string err;
        CHECK(host.s.host(47810, "Host", err));
        SnapshotBuffer buf1, buf2;
        int stale1 = 0, stale2 = 0;
        auto wire_obs = [](Link& o, SnapshotBuffer& buf, int& stale) {
            o.s.cb.player_join = [&](const PlayerInfo& p) {
                if (p.id == 2)
                    buf.clear();
            };
            o.s.cb.player_leave = [&](uint8_t id, uint8_t) {
                if (id == 2)
                    buf.clear();
            };
            o.s.cb.player_state = [&](const PlayerState& p) {
                if (p.id != 2)
                    return;
                const std::string who = o.s.name_of(2);
                if ((who == "B" && p.pos.x == 111.f) || (who == "C" && p.pos.x < 300.f))
                    stale++;
                buf.push(p, fake_ms() * 0.001);
            };
        };
        wire_obs(o1, buf1, stale1);
        wire_obs(o2, buf2, stale2);
        auto frame = [&]() {
            g_fake_ms += 16;
            for (Link* p : {&o1, &o2, &a, &b, &c}) {
                p->s.update();
                route(*p, {&host});
            }
            host.s.update();
            route(host, {&o1, &o2, &a, &b, &c});
        };
        o1.join("O1", 50031);
        for (int i = 0; i < 4; i++)
            frame();
        a.s.clock = []() { return fake_ms() + 120000u; };
        a.join("A", 50032);
        for (int i = 0; i < 4; i++)
            frame();
        CHECK(o1.s.my_id() == 1 && a.s.my_id() == 2);
        PlayerState a_pose;
        a_pose.pos = {111, 15, 5};
        a_pose.flags = PF_IN_WORLD;
        a.s.send_state(a_pose);
        frame();
        auto late_a_o1 = std::move(o1.net.in);
        o1.net.in.clear();
        a.s.leave("left");
        frame();
        frame();
        CHECK(o1.s.pose_generation(0, 2) == 1 && host.s.pose_generation(1, 2) == 1);

        // B reuses slot 2 first; O2 then joins slot 3 after A already departed, so O1 sees
        // generation 1 for slot 2 while O2's per-link generation for slot 2 starts at 0.
        b.s.clock = []() { return fake_ms() + 240000u; };
        b.join("B", 50034);
        for (int i = 0; i < 4; i++)
            frame();
        CHECK(b.s.my_id() == 2 && o1.s.name_of(2) == "B");
        o2.join("O2", 50033);
        for (int i = 0; i < 4; i++)
            frame();
        CHECK(o2.s.my_id() == 3 && o2.s.name_of(2) == "B");
        CHECK(o2.s.pose_generation(0, 2) == 0 && host.s.pose_generation(3, 2) == 0);
        for (auto& dat : late_a_o1)
            o1.net.in.push_back(std::move(dat));
        late_a_o1.clear();
        frame();
        for (int i = 0; i < 6; i++) {
            PlayerState p;
            p.pos = {(float)(200 + i), 15, 5};
            p.flags = PF_IN_WORLD;
            b.s.send_state(p);
            frame();
            frame();
        }
        CHECK(stale1 == 0 && stale2 == 0);
        CHECK(!buf1.empty() && buf1.latest().pos.x == 205.f);
        CHECK(!buf2.empty() && buf2.latest().pos.x == 205.f);

        // Hold B's last pose for BOTH observers, replace B with C, release delayed B to both.
        PlayerState b_last;
        b_last.pos = {205, 15, 5};
        b_last.flags = PF_IN_WORLD;
        b.s.send_state(b_last);
        frame();
        auto late_b_o1 = std::move(o1.net.in);
        auto late_b_o2 = std::move(o2.net.in);
        o1.net.in.clear();
        o2.net.in.clear();
        b.s.leave("left");
        frame();
        frame();
        CHECK(o1.s.pose_generation(0, 2) == 2 && o2.s.pose_generation(0, 2) == 1);
        c.join("C", 50035);
        for (int i = 0; i < 4; i++)
            frame();
        CHECK(c.s.my_id() == 2 && o1.s.name_of(2) == "C" && o2.s.name_of(2) == "C");
        for (auto& dat : late_b_o1)
            o1.net.in.push_back(std::move(dat));
        for (auto& dat : late_b_o2)
            o2.net.in.push_back(std::move(dat));
        frame();
        for (int i = 0; i < 6; i++) {
            PlayerState p;
            p.pos = {(float)(300 + i), 15, 5};
            p.flags = PF_IN_WORLD;
            c.s.send_state(p);
            frame();
            frame();
        }
        CHECK(stale1 == 0 && stale2 == 0);
        CHECK(!buf1.empty() && buf1.latest().pos.x == 305.f);
        CHECK(!buf2.empty() && buf2.latest().pos.x == 305.f);
        CHECK(o1.s.pose_generation(0, 2) == 2 && o2.s.pose_generation(0, 2) == 1);
    }
}

// Exercise the actual production world drain logic from mods/coop/world.cpp with Session, FakeNet, and world_rx::Transfer.
namespace world_drain_harness {
static uint64_t GetTickCount64() { return g_fake_ms; }
struct HostStub {
    void log(int, int, const char*, ...) const {}
};
static HostStub g_host_stub;
static const HostStub* H = &g_host_stub;
static constexpr int M = 0, SK_INFO = 1;

#define WORLD_DRAIN_TEST_ONLY
#include "world.cpp"
#undef WORLD_DRAIN_TEST_ONLY
} // namespace world_drain_harness

// BUG-2161: Track per-connection reliable delivery prefix through MSG_WORLD_DONE (including earlier gaps
// and fragments), ignore later unrelated reliable traffic, survive reliable ID wrap, and release on disconnect/reconnect.
static void test_bug2161_world_drain_prefix_boundary()
{
    printf("world drain reliable prefix boundary (BUG-2161)\n");
    namespace wd = world_drain_harness;

    struct EndpointPeer {
        FakeNet net;
        Session s;
        EndpointPeer()
        {
            s.set_transport(&net);
            s.clock = fake_ms;
        }
        void join(const std::string& who, uint16_t port)
        {
            std::string err;
            CHECK(s.join("127.0.0.1:47810", who, err));
            net.port = port;
        }
    };
    auto route_now = [](EndpointPeer& src, EndpointPeer& dst) {
        for (auto& [ep, data] : src.net.out)
            if (dst.net.port == ep.port)
                dst.net.in.push_back({ep4(127, 0, 0, 1, src.net.port), std::move(data)});
        src.net.out.clear();
    };
    auto connect_pair = [&](EndpointPeer& host, EndpointPeer& guest, uint16_t guest_port, const std::string& name) {
        std::string err;
        CHECK(host.s.host(47810, "Host", err));
        guest.join(name, guest_port);
        for (int i = 0; i < 8; i++) {
            g_fake_ms += 50;
            guest.s.update();
            route_now(guest, host);
            host.s.update();
            route_now(host, guest);
        }
        CHECK(guest.s.connected() && host.s.conn_to(1) != nullptr);
    };

    // Helper modeling session_glue.cpp load_wait against production world::drain_in_flight.
    struct LoadWaitSim {
        bool load_wait = true, load_played = false, joined_phase = false;
        double load_acked = 0.0, load_left = 0.0;
        bool step(uint8_t id, uint32_t mode, uint32_t host_mode, double now)
        {
            if (!load_wait)
                return false;
            if (mode == host_mode)
                load_played = true;
            if (wd::drain_in_flight(id)) {
                load_acked = load_left = 0.0;
                return true;
            }
            if (!load_acked)
                load_acked = now;
            if ((mode == 2u || mode == 3u) && !load_left)
                load_left = now;
            bool loaded = load_left && mode == host_mode;
            bool expired = (load_left && now - load_left > 30.0) || (!load_left && now - load_acked > 120.0);
            if (!loaded && !expired)
                return true;
            load_wait = false;
            joined_phase = load_played;
            return false;
        }
    };

    auto run_rtt_scenario = [&](int one_way_ms, bool continuous_lobby, bool burst_resources, int sim_secs,
                                int& world_ack_ms, int& drain_free_ms, int& load_end_ms, int& lobby_rx) {
        g_fake_ms = 5000;
        wd::g_drain.clear();
        EndpointPeer host, guest;
        connect_pair(host, guest, 50001, "Guest");

        world_rx::Transfer rx;
        int done_count = 0;
        lobby_rx = 0;
        guest.s.cb.custom = [&](uint8_t type, uint8_t, Reader& r) {
            if (type == MSG_WORLD_OFFER)
                CHECK(rx.begin(r, g_fake_ms));
            else if (type == MSG_WORLD_FILE) {
                WorldFile wf;
                CHECK(wf.read(r) && rx.add_file(wf, true));
            } else if (type == MSG_WORLD_CHUNK) {
                WorldChunk wc;
                CHECK(wc.read(r) && rx.append(wc));
            } else if (type == MSG_WORLD_DONE) {
                world_resume::WorldDone wd_msg;
                CHECK(rx.read_done(r, wd_msg) && rx.complete());
                done_count++;
            } else if (type == MSG_LOBBY) {
                lobby_rx++;
            }
        };

        const uint32_t start = g_fake_ms;
        std::vector<slotfs::File> files{{"planet.spo", std::vector<uint8_t>(1000, 0x3A)}};
        uint32_t wid = crc32_update(0, (const uint8_t*)files[0].rel.data(), files[0].rel.size());
        wid = crc32_update(wid, files[0].data.data(), files[0].data.size());
        auto* link = host.s.conn_to(1);
        CHECK(link != nullptr);
        uint16_t lo = link->next_rel_id();
        Session::Link l0;
        CHECK(host.s.link_of(1, l0));
        CHECK(send_world_offer(host.s, 1, wid, "planet", files, "unused"));
        Writer fw, cw, dw;
        WorldFile{0, 1000, files[0].rel}.write(fw);
        WorldChunk ch;
        ch.index = 0;
        ch.offset = 0;
        ch.data = files[0].data;
        ch.write(cw);
        world_resume::WorldDone{wid, false, 0}.write(dw);
        CHECK(host.s.send_reliable_to(1, MSG_WORLD_FILE, fw));
        CHECK(host.s.send_reliable_to(1, MSG_WORLD_CHUNK, cw));
        CHECK(host.s.send_reliable_to(1, MSG_WORLD_DONE, dw));
        uint16_t hi = link->next_rel_id();
        wd::begin_drain(host.s, 1, start, 1, l0);
        CHECK(wd::drain_in_flight(1));

        using Mail = decltype(guest.net.in);
        std::map<int, Mail> down, up;
        LoadWaitSim lw;
        world_ack_ms = drain_free_ms = load_end_ms = -1;
        for (int ms = 0; ms <= sim_secs * 1000; ms += 50) {
            g_fake_ms = start + (uint32_t)ms;
            guest.net.in.swap(down[ms]);
            host.net.in.swap(up[ms]);
            guest.s.update();
            host.s.update_receive();
            if (continuous_lobby && ms % 1050 == 100) {
                Writer w;
                write_lobby(w, {{0, false, 0, 0, 0}, {1, false, host.s.rtt_of(1), 0, 0}}, true, true);
                CHECK(host.s.send_reliable_to(1, MSG_LOBBY, w));
            }
            wd::drain_tick(host.s);
            if (world_ack_ms < 0 && link->rel_acked(lo, hi))
                world_ack_ms = ms;
            if (drain_free_ms < 0 && !wd::drain_in_flight(1))
                drain_free_ms = ms;
            uint32_t guest_mode = ms < 6000 ? 2u : 7u;
            if (!lw.step(1, guest_mode, 7u, (double)g_fake_ms / 1000.0) && load_end_ms < 0)
                load_end_ms = ms;
            if (burst_resources && ms >= 50 && ms < 10000 && ms % 150 == 50) {
                wire::shared_res::Res res;
                res.id = 2;
                res.v = 500.0 + (double)(ms / 150);
                res.has_acks = res.has_causes = true;
                Writer rw;
                res.write(rw);
                host.s.broadcast_reliable(MSG_RES, rw);
            }
            host.s.flush_now();
            route_now(host, guest);
            route_now(guest, host);
            guest.net.in.swap(down[ms + one_way_ms]);
            host.net.in.swap(up[ms + one_way_ms]);
        }
        CHECK(done_count == 1 && rx.files.at(0).data == files[0].data);
    };

    // 1. Control: 200 ms RTT with lobby every 1.05 s -> drain releases promptly and load_wait finishes at 6 s.
    {
        int ack = -1, free_ms = -1, load_ms = -1, lrx = 0;
        run_rtt_scenario(100, true, false, 15, ack, free_ms, load_ms, lrx);
        CHECK(ack >= 0 && ack <= 300);
        CHECK(free_ms == ack);
        CHECK(load_ms == 6000);
    }

    // 2. Short overlap covering the entire menu transition (200 ms RTT + 150 ms resource updates for 10 s):
    //    later traffic must NOT keep drain alive past world ACK or extend load_wait to 130 s.
    {
        int ack = -1, free_ms = -1, load_ms = -1, lrx = 0;
        run_rtt_scenario(100, true, true, 15, ack, free_ms, load_ms, lrx);
        CHECK(ack >= 0 && ack <= 300);
        CHECK(free_ms == ack);
        CHECK(load_ms == 6000);
    }

    // 3. Sustained overlap (1200 ms RTT + continuous lobby every 1.05 s):
    //    later lobby traffic must NOT hold drain to 600 s timeout; drain releases at world ACK (~1.2 s), load at 6 s.
    {
        int ack = -1, free_ms = -1, load_ms = -1, lrx = 0;
        run_rtt_scenario(600, true, false, 15, ack, free_ms, load_ms, lrx);
        CHECK(ack >= 0 && ack <= 1400);
        CHECK(free_ms == ack);
        CHECK(load_ms == 6000);
        CHECK(lrx >= 10);
    }

    // 4. Earlier gap BEFORE MSG_WORLD_DONE must block drain release even when WORLD_DONE itself was ACKed,
    //    and once the earlier gap is filled, drain releases despite later unacked lobby traffic.
    {
        g_fake_ms = 20000;
        wd::g_drain.clear();
        EndpointPeer host, guest;
        connect_pair(host, guest, 50002, "GapGuest");

        int done_seen = 0, pre_seen = 0, post_seen = 0;
        guest.s.cb.chat = [&](uint8_t, const std::string& text) {
            if (text == "before-world")
                pre_seen++;
        };
        guest.s.cb.custom = [&](uint8_t type, uint8_t, Reader&) {
            if (type == MSG_WORLD_DONE)
                done_seen++;
            else if (type == MSG_LOBBY)
                post_seen++;
        };

        // Queue an earlier reliable message and flush it into its own packet, then DROP that packet!
        Writer pre;
        pre.u8(0);
        pre.str16("before-world");
        CHECK(host.s.send_reliable_to(1, MSG_CHAT, pre));
        host.s.flush_now();
        CHECK(!host.net.out.empty());
        host.net.out.clear(); // Dropped on the wire!

        // Now send MSG_WORLD_DONE and register the drain boundary, then deliver DONE + its ACK!
        Session::Link l0;
        CHECK(host.s.link_of(1, l0));
        Writer dw;
        world_resume::WorldDone{0x4242u, false, 0}.write(dw);
        CHECK(host.s.send_reliable_to(1, MSG_WORLD_DONE, dw));
        wd::begin_drain(host.s, 1, g_fake_ms, 1, l0);
        g_fake_ms += 40;
        host.s.flush_now();
        route_now(host, guest);
        guest.s.update(); // Receives & ACKs WORLD_DONE, but buffers it behind the missing MSG_CHAT!
        route_now(guest, host);
        host.s.update_receive();
        wd::drain_tick(host.s);
        CHECK(done_seen == 0);
        CHECK(wd::drain_in_flight(1)); // Gap before DONE MUST keep drain active!

        // Queue later unrelated lobby traffic (unacked) while the earlier gap is retransmitted and ACKed.
        Writer lw;
        write_lobby(lw, {{0, false, 0, 0, 0}, {1, false, 20, 0, 0}}, true, true);
        CHECK(host.s.send_reliable_to(1, MSG_LOBBY, lw));
        // Advance past RTO so the dropped earlier MSG_CHAT resends; deliver ONLY the first resend packet
        // (and hold back a second later lobby packet so pending_reliable() stays > 0!).
        for (int step = 0; step < 30 && done_seen == 0; step++) {
            g_fake_ms += 100;
            host.s.update();
            route_now(host, guest);
            guest.s.update();
            route_now(guest, host);
            // Continuously inject fresh unacked lobby messages so whole-link pending > 0!
            CHECK(host.s.send_reliable_to(1, MSG_LOBBY, lw));
        }
        host.s.update_receive();
        CHECK(pre_seen == 1 && done_seen == 1);
        CHECK(host.s.pending_to(1) > 0); // Unrelated later lobby message still unacked!
        wd::drain_tick(host.s);
        CHECK(!wd::drain_in_flight(1)); // Prefix through DONE is ACKed -> released immediately!
    }

    // 5. Fragmented message in the boundary: losing a middle fragment keeps drain active even when
    //    earlier/later fragments and later traffic are queued; ACKing the missing fragment releases it.
    {
        g_fake_ms = 30000;
        wd::g_drain.clear();
        EndpointPeer host, guest;
        connect_pair(host, guest, 50003, "FragGuest");
        CHECK(host.s.conn_to(1)->peer_split);

        int big_seen = 0;
        guest.s.cb.custom = [&](uint8_t type, uint8_t, Reader& r) {
            if (type == MSG_WORLD_DONE && r.left() == 3000)
                big_seen++;
        };

        Session::Link l0;
        CHECK(host.s.link_of(1, l0));
        Writer big;
        big.data.assign(3000, 0x5Au); // > 2 * kMaxSingle -> 3 reliable fragments
        CHECK(host.s.send_reliable_to(1, MSG_WORLD_DONE, big));
        wd::begin_drain(host.s, 1, g_fake_ms, 3, l0);
        host.s.flush_now();
        CHECK(host.net.out.size() >= 3);
        // Drop the middle fragment (packet index 1), deliver packets 0 and 2!
        auto pkts = std::move(host.net.out);
        host.net.out.clear();
        for (size_t k = 0; k < pkts.size(); k++)
            if (k != 1)
                guest.net.in.push_back({ep4(127, 0, 0, 1, host.net.port), std::move(pkts[k].second)});
        g_fake_ms += 40;
        guest.s.update();
        route_now(guest, host);
        host.s.update_receive();
        wd::drain_tick(host.s);
        CHECK(big_seen == 0 && wd::drain_in_flight(1)); // Missing fragment MUST block drain!

        // Now allow resend of missing fragment while keeping later lobby traffic unacked.
        Writer lw;
        write_lobby(lw, {{0, false, 0, 0, 0}, {1, false, 20, 0, 0}}, true, true);
        for (int step = 0; step < 30 && big_seen == 0; step++) {
            g_fake_ms += 100;
            host.s.update();
            route_now(host, guest);
            guest.s.update();
            route_now(guest, host);
            CHECK(host.s.send_reliable_to(1, MSG_LOBBY, lw));
        }
        host.s.update_receive();
        CHECK(big_seen == 1 && host.s.pending_to(1) > 0);
        wd::drain_tick(host.s);
        CHECK(!wd::drain_in_flight(1));
    }

    // 6. Reliable ID wrap across 65536 (16-bit wire rel_id wrap): gap before wrap blocks;
    //    ACKing prefix across wrap releases drain even with post-wrap unacked traffic.
    {
        g_fake_ms = 40000;
        wd::g_drain.clear();
        EndpointPeer host, guest;
        connect_pair(host, guest, 50004, "WrapGuest");
        auto* hc = host.s.conn_to(1);
        auto* gc = guest.s.conn_to(0);
        CHECK(hc && gc);
        auto noop = [](uint8_t, Reader&) {};
        Writer tiny;
        tiny.u8(1);
        std::vector<uint8_t> pkt, ack;
        // Advance host -> guest reliable counter right up to 65533 (packing ~120 msgs/pkt -> ~550 pkts, < 5 ms).
        while (hc->next_rel_id() != 65533u) {
            uint16_t rem = (uint16_t)(65533u - hc->next_rel_id());
            uint16_t batch = std::min<uint16_t>(rem, 120u);
            for (uint16_t k = 0; k < batch; k++)
                hc->send_reliable(MSG_RES, tiny);
            while (hc->build_packet(g_fake_ms, pkt))
                CHECK(gc->on_packet(pkt.data(), pkt.size(), g_fake_ms, noop));
            gc->ack_now();
            if (gc->build_packet(g_fake_ms, ack))
                CHECK(hc->on_packet(ack.data(), ack.size(), g_fake_ms, noop));
            g_fake_ms += 1;
        }
        CHECK(hc->next_rel_id() == 65533u && hc->pending_reliable() == 0);

        int done_seen = 0;
        guest.s.cb.custom = [&](uint8_t type, uint8_t, Reader&) {
            if (type == MSG_WORLD_DONE)
                done_seen++;
        };

        // Send pre-wrap message 65533 and drop its packet, then send 65534..65536 (wire 65534, 65535, 0 = DONE)!
        CHECK(host.s.send_reliable_to(1, MSG_RES, tiny)); // 65533
        host.s.flush_now();
        host.net.out.clear(); // Drop 65533!

        Session::Link l0;
        CHECK(host.s.link_of(1, l0));
        CHECK(host.s.send_reliable_to(1, MSG_RES, tiny)); // 65534
        CHECK(host.s.send_reliable_to(1, MSG_RES, tiny)); // 65535
        Writer dw;
        world_resume::WorldDone{0x9999u, false, 0}.write(dw);
        CHECK(host.s.send_reliable_to(1, MSG_WORLD_DONE, dw)); // 65536 -> wire 0!
        CHECK(hc->next_rel_id() == 1u);
        wd::begin_drain(host.s, 1, g_fake_ms, 1, l0);

        g_fake_ms += 40;
        host.s.flush_now();
        route_now(host, guest);
        guest.s.update();
        route_now(guest, host);
        host.s.update_receive();
        wd::drain_tick(host.s);
        CHECK(done_seen == 0 && wd::drain_in_flight(1)); // Pre-wrap gap 65533 MUST block!

        // Let 65533 retransmit and ACK while continuously injecting post-wrap lobby messages (wire 1, 2, ...).
        Writer lw;
        write_lobby(lw, {{0, false, 0, 0, 0}, {1, false, 10, 0, 0}}, true, true);
        for (int step = 0; step < 30 && done_seen == 0; step++) {
            g_fake_ms += 100;
            host.s.update();
            route_now(host, guest);
            guest.s.update();
            route_now(guest, host);
            CHECK(host.s.send_reliable_to(1, MSG_LOBBY, lw));
        }
        host.s.update_receive();
        CHECK(done_seen == 1 && host.s.pending_to(1) > 0);
        wd::drain_tick(host.s);
        CHECK(!wd::drain_in_flight(1));
    }

    // 7. Disconnect and same-slot reconnect: boundary must be discarded on departure AND on conn_id replacement
    //    even if a replacement guest immediately occupies slot 1 with unacked low rel_id messages!
    {
        g_fake_ms = 60000;
        wd::g_drain.clear();
        EndpointPeer host, g1, g2;
        connect_pair(host, g1, 50005, "First");
        uint32_t old_conn_id = host.s.conn_to(1)->conn_id;

        // Advance rel_id on g1 so its drain boundary rel_end is > 5.
        Writer pad;
        pad.u8(7);
        for (int k = 0; k < 5; k++)
            CHECK(host.s.send_reliable_to(1, MSG_RES, pad));
        Session::Link l0;
        CHECK(host.s.link_of(1, l0));
        Writer dw;
        world_resume::WorldDone{0x7777u, false, 0}.write(dw);
        CHECK(host.s.send_reliable_to(1, MSG_WORLD_DONE, dw));
        wd::begin_drain(host.s, 1, g_fake_ms, 1, l0);
        CHECK(wd::drain_in_flight(1));

        // 7a. Explicit drop_drain on leave releases immediately.
        wd::drop_drain(1);
        CHECK(!wd::drain_in_flight(1));

        // 7b. Same-slot reconnect WITHOUT explicit drop_drain before drain_tick runs:
        //     g1 leaves and g2 connects into slot 1 with a new conn_id and unacked reliable traffic.
        wd::begin_drain(host.s, 1, g_fake_ms, 1, l0);
        CHECK(wd::drain_in_flight(1));
        g1.s.leave("left");
        route_now(g1, host);
        g_fake_ms += 50;
        host.s.update();
        CHECK(host.s.conn_to(1) == nullptr);

        g2.join("Second", 50006);
        for (int i = 0; i < 8; i++) {
            g_fake_ms += 50;
            g2.s.update();
            route_now(g2, host);
            host.s.update();
            route_now(host, g2);
        }
        CHECK(g2.s.connected() && host.s.conn_to(1) != nullptr);
        CHECK(host.s.conn_to(1)->conn_id != old_conn_id);
        // Queue an unacked reliable message on g2 so g2's rel_out_.front() has a low rel_id < old rel_end!
        CHECK(host.s.send_reliable_to(1, MSG_RES, pad));
        CHECK(host.s.pending_to(1) > 0);
        wd::drain_tick(host.s);
        CHECK(!wd::drain_in_flight(1)); // Old connection's boundary MUST be discarded!
    }
}

// BUG-2230: per-world, per-row freshness for MSG_WSTATE over real net::Connection transport:
// in-order, reversed, duplicate, separate batches, merged herd_evo, rollover, rebind, and older peer.
static void test_bug2230_wsync_row_ordering_and_rebind()
{
    printf("WSTATE per-world per-row freshness over net::Connection (BUG-2230)\n");
    constexpr uint32_t kCell = 0x1654C00u;
    constexpr uint32_t kCreature = 0x1654C01u;

    auto make_scalar = [](uint32_t v0, uint32_t key = 0) {
        wsync::Table t;
        wsync::Entry e;
        e.key = key;
        e.v[0] = v0;
        t.push_back(e);
        return t;
    };

    auto encode_datagrams = [](Connection& tx, uint32_t now_ms, uint32_t mode,
                               const std::vector<wsync::HostSnapshotRow>& rows, wsync::HostSeq& seq) {
        auto batches = wsync::build_batches(mode, rows, seq);
        std::vector<std::vector<uint8_t>> pkts;
        for (const auto& b : batches) {
            Writer w;
            b.pkt.write(w);
            CHECK(w.size() <= wsync::kMaxUnrelWstateBytes);
            tx.send_unreliable(MSG_WSTATE, w);
            std::vector<uint8_t> dgram;
            CHECK(tx.build_packet(now_ms, dgram));
            pkts.push_back(std::move(dgram));
        }
        return pkts;
    };

    // 1. Send 10 then 20: deliver in order, reversed, and duplicate; next application is 20 before refresh.
    for (bool reverse : {false, true}) {
        Connection a, b;
        wsync::HostSeq hseq;
        wsync::GuestRowState guest;
        wsync::Table t10 = make_scalar(10), t20 = make_scalar(20);
        auto p10 = encode_datagrams(a, 1000, kCell, {{6, 2, 0, &t10}}, hseq);
        auto p20 = encode_datagrams(a, 1300, kCell, {{6, 2, 0, &t20}}, hseq);
        CHECK(p10.size() == 1 && p20.size() == 1);

        int applied_cb = 0;
        auto deliver = [&](const std::vector<uint8_t>& pkt, uint32_t now_ms) {
            CHECK(b.on_packet(pkt.data(), pkt.size(), now_ms, [&](uint8_t type, Reader& r) {
                CHECK(type == MSG_WSTATE);
                wsync::Packet dec;
                CHECK(dec.read(r));
                for (auto& pr : dec.rows) {
                    if (pr.id == 6 && pr.nv == 2) {
                        if (wsync::accept_replace_row(guest, dec.mode, now_ms / 1000.0, std::move(pr.entries),
                                                      dec.has_rev, dec.world_gen, dec.rev)) {
                            applied_cb++;
                        }
                    }
                }
            }));
        };

        if (reverse) {
            deliver(p20[0], 1400);
            deliver(p10[0], 1500);
        } else {
            deliver(p10[0], 1400);
            deliver(p20[0], 1500);
        }
        CHECK(!guest.want.empty() && guest.want[0].v[0] == 20u);
        CHECK(applied_cb == (reverse ? 1 : 2));

        // Duplicate delivery of 20 (same rev) and stale 10 must not regress or re-accept.
        const int cb_before_dup = applied_cb;
        Connection b_dup;
        // Deliver identical packet payload directly through Packet::read to test duplicate rev regardless of Connection dup filter.
        {
            wsync::HostSeq dup_seq = hseq;
            (void)dup_seq;
            Writer w20;
            wsync::Packet dup_pkt;
            dup_pkt.mode = kCell;
            dup_pkt.rows.push_back({6, 2, t20});
            dup_pkt.has_rev = true;
            dup_pkt.world_gen = guest.world_gen;
            dup_pkt.rev = guest.rev;
            dup_pkt.write(w20);
            Reader r20(w20.data.data(), w20.size());
            wsync::Packet dec;
            CHECK(dec.read(r20));
            CHECK(!wsync::accept_replace_row(guest, dec.mode, 1.6, std::move(dec.rows[0].entries),
                                             dec.has_rev, dec.world_gen, dec.rev));
        }
        CHECK(guest.want[0].v[0] == 20u && applied_cb == cb_before_dup);

        // Periodic refresh (new host rev, same value 20) refreshes g.t and keeps 20.
        auto pref = encode_datagrams(a, 2600, kCell, {{6, 2, 0, &t20}}, hseq);
        deliver(pref[0], 2700);
        CHECK(guest.want[0].v[0] == 20u && guest.t >= 2.69);
    }

    // 2. Separate batches: disjoint rows across split packets are retained even when batches reorder.
    {
        Connection a, b;
        wsync::HostSeq hseq;
        wsync::GuestRowState rowA, rowB;
        auto make_big_row = [](uint32_t tag) {
            wsync::Table t;
            for (uint32_t i = 0; i < 30; i++) {
                wsync::Entry e;
                e.key = i + 1;
                e.v[0] = tag;
                t.push_back(e);
            }
            return t;
        };
        wsync::Table a10 = make_big_row(10), b100 = make_big_row(100);
        wsync::Table a20 = make_big_row(20), b200 = make_big_row(200);
        // Each row is 3 + 30 * 28 = 843 bytes, so 2 rows MUST split into 2 datagrams (> 1150 bytes).
        auto tick1 = encode_datagrams(a, 1000, kCell, {{4, 6, 0, &a10}, {7, 6, 1, &b100}}, hseq);
        auto tick2 = encode_datagrams(a, 1300, kCell, {{4, 6, 0, &a20}, {7, 6, 1, &b200}}, hseq);
        CHECK(tick1.size() == 2 && tick2.size() == 2);

        auto deliver = [&](const std::vector<uint8_t>& pkt, uint32_t now_ms) {
            CHECK(b.on_packet(pkt.data(), pkt.size(), now_ms, [&](uint8_t, Reader& r) {
                wsync::Packet dec;
                CHECK(dec.read(r));
                for (auto& pr : dec.rows) {
                    if (pr.id == 4)
                        wsync::accept_replace_row(rowA, dec.mode, now_ms / 1000.0, std::move(pr.entries),
                                                  dec.has_rev, dec.world_gen, dec.rev);
                    else if (pr.id == 7)
                        wsync::accept_replace_row(rowB, dec.mode, now_ms / 1000.0, std::move(pr.entries),
                                                  dec.has_rev, dec.world_gen, dec.rev);
                }
            }));
        };
        // Deliver tick 2 batch 2 (Row B = 200) FIRST, then tick 1 batch 1 (Row A = 10):
        // disjoint Row A must still be accepted!
        deliver(tick2[1], 1400);
        deliver(tick1[0], 1500);
        CHECK(!rowB.want.empty() && rowB.want[0].v[0] == 200u);
        CHECK(!rowA.want.empty() && rowA.want[0].v[0] == 10u);

        // Now deliver tick 2 batch 1 (Row A = 20) and stale tick 1 batch 2 (Row B = 100):
        // Row A advances to 20, stale Row B = 100 is rejected!
        deliver(tick2[0], 1600);
        deliver(tick1[1], 1700);
        CHECK(rowA.want[0].v[0] == 20u && rowB.want[0].v[0] == 200u);
    }

    // 3. Merged herd_evo row: reordered packet keeps newer state for overlapping nests while accepting disjoint nests.
    {
        Connection a, b;
        wsync::HostSeq hseq;
        wsync::GuestRowState herd;
        auto make_nest = [](uint32_t sp, uint32_t x, uint32_t gen) {
            wsync::Entry e;
            e.key = sp;
            e.v[0] = x; e.v[1] = 0; e.v[2] = 0;
            e.v[3] = gen;
            return e;
        };
        wsync::Table h1 = {make_nest(101, 10, 1), make_nest(201, 20, 0)};
        wsync::Table h2 = {make_nest(102, 10, 2), make_nest(301, 30, 0)};
        auto p1 = encode_datagrams(a, 1000, kCreature, {{wsync::kRowHerdEvo, 6, 0, &h1}}, hseq);
        auto p2 = encode_datagrams(a, 1300, kCreature, {{wsync::kRowHerdEvo, 6, 0, &h2}}, hseq);

        auto deliver = [&](const std::vector<uint8_t>& pkt, uint32_t now_ms) {
            CHECK(b.on_packet(pkt.data(), pkt.size(), now_ms, [&](uint8_t, Reader& r) {
                wsync::Packet dec;
                CHECK(dec.read(r));
                for (auto& pr : dec.rows)
                    if (pr.id == wsync::kRowHerdEvo)
                        wsync::accept_merged_herd_evo(herd, dec.mode, now_ms / 1000.0, std::move(pr.entries),
                                                      dec.has_rev, dec.world_gen, dec.rev);
            }));
        };
        // Reversed: p2 first, then p1.
        deliver(p2[0], 1400);
        deliver(p1[0], 1500);
        CHECK(herd.want.size() == 3);
        auto find_nest = [&](uint32_t x) -> const wsync::Entry* {
            for (const auto& e : herd.want)
                if (e.v[0] == x)
                    return &e;
            return nullptr;
        };
        const auto* n10 = find_nest(10);
        const auto* n20 = find_nest(20);
        const auto* n30 = find_nest(30);
        CHECK(n10 && n10->key == 102 && n10->v[3] == 2u); // newer nest 10 NOT rolled back to gen 1!
        CHECK(n20 && n20->key == 201 && n20->v[3] == 0u); // disjoint nest 20 accepted from earlier window!
        CHECK(n30 && n30->key == 301 && n30->v[3] == 0u);
    }

    // 4. Rollover (uint32_t rev and world_gen wrap) + host rebind + guest rebind + older (legacy) peer.
    {
        wsync::HostSeq hseq;
        hseq.world_gen = 0xFFFFFFFFu;
        hseq.rev = 0xFFFFFFFDu;
        wsync::GuestRowState guest;
        Connection a, b;

        wsync::Table t1 = make_scalar(1), t2 = make_scalar(2), t3 = make_scalar(3), t4 = make_scalar(4);
        auto p_fe = encode_datagrams(a, 1000, kCell, {{6, 2, 0, &t1}}, hseq); // rev 0xFFFFFFFE
        auto p_ff = encode_datagrams(a, 1100, kCell, {{6, 2, 0, &t2}}, hseq); // rev 0xFFFFFFFF
        auto p_00 = encode_datagrams(a, 1200, kCell, {{6, 2, 0, &t3}}, hseq); // rev 0x00000000
        auto p_01 = encode_datagrams(a, 1300, kCell, {{6, 2, 0, &t4}}, hseq); // rev 0x00000001

        auto deliver = [&](const std::vector<uint8_t>& pkt, uint32_t now_ms) {
            CHECK(b.on_packet(pkt.data(), pkt.size(), now_ms, [&](uint8_t, Reader& r) {
                wsync::Packet dec;
                CHECK(dec.read(r));
                for (auto& pr : dec.rows)
                    wsync::accept_replace_row(guest, dec.mode, now_ms / 1000.0, std::move(pr.entries),
                                              dec.has_rev, dec.world_gen, dec.rev);
            }));
        };
        deliver(p_fe[0], 1050);
        CHECK(!guest.want.empty() && guest.want[0].v[0] == 1u);
        deliver(p_00[0], 1250); // wrapped to 0
        CHECK(guest.want[0].v[0] == 3u);
        deliver(p_ff[0], 1260); // pre-wrap 0xFFFFFFFF arriving after 0 -> rejected!
        CHECK(guest.want[0].v[0] == 3u);
        deliver(p_01[0], 1350);
        CHECK(guest.want[0].v[0] == 4u);

        // Host rebind: world_gen wraps 0xFFFFFFFF -> 0 and rev resets to 1, while a late old-world packet arrives.
        wsync::Table old_late = make_scalar(99);
        auto p_old_late = encode_datagrams(a, 1400, kCell, {{6, 2, 0, &old_late}}, hseq); // wg=0xFFFFFFFF, rev=2
        hseq.on_world_reset();                                                             // wg=0, rev=0
        wsync::Table new_world = make_scalar(5);
        auto p_new_world = encode_datagrams(a, 1500, kCell, {{6, 2, 0, &new_world}}, hseq); // wg=0, rev=1
        deliver(p_new_world[0], 1550);
        CHECK(guest.want[0].v[0] == 5u);
        deliver(p_old_late[0], 1560); // straggler from previous world -> rejected!
        CHECK(guest.want[0].v[0] == 5u);

        // Guest local rebind + older (legacy 0.8.15) host sending no trailer.
        guest = wsync::GuestRowState{};
        Writer legacy_w;
        legacy_w.u8(0);
        legacy_w.u32(kCell);
        legacy_w.u8(1);
        legacy_w.u8(6); legacy_w.u8(2); legacy_w.u8(1);
        legacy_w.u32(0); legacy_w.u32(77); legacy_w.u32(0);
        Reader lr(legacy_w.data.data(), legacy_w.size());
        wsync::Packet ldec;
        CHECK(ldec.read(lr) && !ldec.has_rev && ldec.rows.size() == 1);
        CHECK(wsync::accept_replace_row(guest, ldec.mode, 2.0, std::move(ldec.rows[0].entries),
                                        ldec.has_rev, ldec.world_gen, ldec.rev));
        CHECK(!guest.want.empty() && guest.want[0].v[0] == 77u);
    }
}

// BUG-2231: paged Tribe marker snapshots across net::Connection:
// 11, 12, 13, and multi-page (27) sets converge in forward/reverse table order and reverse packet order;
// lost page never erases other markers; deletions (13->12, 27->25, 12->0) apply only after complete generation;
// world change resets assembly and drops old-world pages; legacy 0.8.15 guest skips continuation pages safely.
static void test_bug2231_wsync_marker_paging()
{
    printf("WSTATE Tribe marker paging and generation completeness (BUG-2231)\n");
    constexpr uint32_t kTribe = 0x1654C02u;

    auto make_spots = [](const std::vector<uint32_t>& keys, bool reverse_input) {
        std::vector<wsync::SpotRecordInput> spots;
        for (uint32_t k : keys) {
            wsync::SpotRecordInput s;
            s.key = k;
            s.has_marker = true;
            s.has_asked = true;
            s.pos_bits[0] = k;
            s.asked_bits[0] = k + 1000u;
            spots.push_back(s);
        }
        if (reverse_input)
            std::reverse(spots.begin(), spots.end());
        return spots;
    };
    auto range_keys = [](uint32_t n) {
        std::vector<uint32_t> ks;
        for (uint32_t i = 1; i <= n; i++)
            ks.push_back(i);
        return ks;
    };
    auto encode_markers = [](Connection& tx, uint32_t now_ms, const wsync::Table& markers, wsync::HostSeq& seq) {
        auto batches = wsync::build_batches(kTribe, {{wsync::kRowMarker, 6, 0, &markers}}, seq);
        std::vector<std::vector<uint8_t>> pkts;
        for (const auto& b : batches) {
            Writer w;
            b.pkt.write(w);
            CHECK(w.size() <= wsync::kMaxWstateBytes);
            tx.send_unreliable(MSG_WSTATE, w);
            std::vector<uint8_t> dgram;
            CHECK(tx.build_packet(now_ms, dgram));
            pkts.push_back(std::move(dgram));
        }
        return pkts;
    };
    auto deliver_one = [](Connection& rx, const std::vector<uint8_t>& pkt, uint32_t now_ms, wsync::GuestRowState& g) {
        CHECK(rx.on_packet(pkt.data(), pkt.size(), now_ms, [&](uint8_t type, Reader& r) {
            CHECK(type == MSG_WSTATE);
            wsync::Packet dec;
            CHECK(dec.read(r));
            for (auto& pr : dec.rows) {
                if (pr.id == wsync::kRowMarker || pr.id == wsync::kRowMarkerPage) {
                    wsync::accept_marker_row(g, dec.mode, now_ms / 1000.0, pr.id, std::move(pr.entries),
                                             dec.has_rev, dec.world_gen, dec.rev,
                                             dec.has_marker_page, dec.marker_page);
                }
            }
        }));
    };
    auto want_keys = [](const wsync::GuestRowState& g) {
        std::set<uint32_t> ks;
        for (const auto& e : g.want)
            ks.insert(e.key);
        return ks;
    };

    // 1. Counts 11, 12, 13, and 27 (3 pages) converge in both forward and reversed table order,
    //    and in both forward and reversed page delivery order.
    for (uint32_t count : {11u, 12u, 13u, 27u}) {
        for (bool rev_table : {false, true}) {
            for (bool rev_pkts : {false, true}) {
                Connection a, b;
                wsync::HostSeq hseq;
                wsync::GuestRowState g;
                wsync::Table markers;
                wsync::collect_eligible_markers(make_spots(range_keys(count), rev_table), markers);
                CHECK(markers.size() == count);
                auto pkts = encode_markers(a, 1000, markers, hseq);
                const size_t expected_pages = (count + wsync::kMarkerRows - 1) / wsync::kMarkerRows;
                CHECK(pkts.size() == expected_pages);
                if (rev_pkts)
                    std::reverse(pkts.begin(), pkts.end());
                for (size_t i = 0; i < pkts.size(); i++)
                    deliver_one(b, pkts[i], (uint32_t)(1100 + i * 10), g);
                CHECK(g.marker.complete);
                auto got = want_keys(g);
                CHECK(got.size() == count);
                CHECK(got.count(1u) == 1 && got.count(count) == 1);
            }
        }
    }

    // 2. Deletion at exact 12-entry boundary (13 -> 12) and down to 0 (12 -> 0).
    {
        Connection a, b;
        wsync::HostSeq hseq;
        wsync::GuestRowState g;
        std::map<uint32_t, bool> placed;

        wsync::Table m13;
        wsync::collect_eligible_markers(make_spots(range_keys(13), false), m13);
        auto p13 = encode_markers(a, 1000, m13, hseq);
        for (auto& pkt : p13)
            deliver_one(b, pkt, 1100, g);
        CHECK(g.marker.complete && want_keys(g).size() == 13);
        for (uint32_t k = 1; k <= 13; k++)
            placed[k] = true;
        CHECK(wsync::markers_to_release(g.want, g.marker.complete, placed).empty());

        // Delete marker 13 -> exactly 12 markers remain (1 page, COMPLETE!).
        wsync::Table m12;
        wsync::collect_eligible_markers(make_spots(range_keys(12), false), m12);
        auto p12 = encode_markers(a, 2000, m12, hseq);
        CHECK(p12.size() == 1);
        deliver_one(b, p12[0], 2100, g);
        CHECK(g.marker.complete && want_keys(g).size() == 12);
        auto rel13 = wsync::markers_to_release(g.want, g.marker.complete, placed);
        CHECK(rel13.size() == 1 && rel13[0] == 13u);
        placed.erase(13u);

        // Late reordered page 1/2 from old generation 13 must NOT resurrect marker 13!
        if (p13.size() >= 2) {
            Connection b_late;
            wsync::Packet old_dec;
            // Deliver raw payload from p13[1] directly to g (bypassing Connection window).
            CHECK(b_late.on_packet(p13[1].data(), p13[1].size(), 2200, [&](uint8_t, Reader& r) {
                CHECK(old_dec.read(r));
            }));
            for (auto& pr : old_dec.rows) {
                CHECK(!wsync::accept_marker_row(g, old_dec.mode, 2.2, pr.id, std::move(pr.entries),
                                                old_dec.has_rev, old_dec.world_gen, old_dec.rev,
                                                old_dec.has_marker_page, old_dec.marker_page));
            }
            CHECK(g.marker.complete && want_keys(g).size() == 12 && !want_keys(g).count(13u));
        }

        // Delete all markers -> 0 markers (1 empty complete page releases remaining 12).
        wsync::Table m0;
        auto p0 = encode_markers(a, 3000, m0, hseq);
        CHECK(p0.size() == 1);
        deliver_one(b, p0[0], 3100, g);
        CHECK(g.marker.complete && g.want.empty());
        CHECK(wsync::markers_to_release(g.want, g.marker.complete, placed).size() == 12);
    }

    // 3. Lose one page of a 3-page generation (27 markers -> delete 5 and 20 -> 25 markers, 3 pages):
    //    partial set MUST NOT erase other markers; recovering the lost page on refresh completes and deletes only 5 & 20.
    {
        Connection a, b;
        wsync::HostSeq hseq;
        wsync::GuestRowState g;
        std::map<uint32_t, bool> placed;

        wsync::Table m27;
        wsync::collect_eligible_markers(make_spots(range_keys(27), false), m27);
        for (auto& pkt : encode_markers(a, 1000, m27, hseq))
            deliver_one(b, pkt, 1100, g);
        CHECK(g.marker.complete && want_keys(g).size() == 27);
        for (uint32_t k = 1; k <= 27; k++)
            placed[k] = true;

        std::vector<uint32_t> k25;
        for (uint32_t k = 1; k <= 27; k++)
            if (k != 5 && k != 20)
                k25.push_back(k);
        wsync::Table m25;
        wsync::collect_eligible_markers(make_spots(k25, false), m25);
        auto p25_a = encode_markers(a, 2000, m25, hseq);
        CHECK(p25_a.size() == 3);
        if (p25_a.size() == 3) {
            // Drop page 1 (middle page); deliver only pages 0 and 2.
            deliver_one(b, p25_a[0], 2100, g);
            deliver_one(b, p25_a[2], 2110, g);
            CHECK(!g.marker.complete);
            // Partial set cannot erase any markers!
            CHECK(wsync::markers_to_release(g.want, g.marker.complete, placed).empty());
            CHECK(want_keys(g).count(15u) == 1); // middle-page marker still retained in want

            // Next refresh (unchanged set, same page_gen): deliver ONLY the missing page 1 (drop 0 and 2).
            auto p25_b = encode_markers(a, 3000, m25, hseq);
            CHECK(p25_b.size() == 3);
            if (p25_b.size() == 3) {
                deliver_one(b, p25_b[1], 3100, g);
                CHECK(g.marker.complete && want_keys(g).size() == 25);
                auto rel = wsync::markers_to_release(g.want, g.marker.complete, placed);
                CHECK(rel.size() == 2 && rel[0] == 5u && rel[1] == 20u);
            }
        }
    }

    // 4. World change clears marker assembly and drops late pages from the previous world.
    {
        Connection a, b;
        wsync::HostSeq hseq;
        wsync::GuestRowState g;

        wsync::Table old_m;
        wsync::collect_eligible_markers(make_spots(range_keys(15), false), old_m);
        auto p_old = encode_markers(a, 1000, old_m, hseq);
        CHECK(p_old.size() == 2);
        if (p_old.size() == 2) {
            deliver_one(b, p_old[0], 1100, g); // partial old world
            CHECK(!g.marker.complete);

            hseq.on_world_reset();
            wsync::Table new_m;
            wsync::collect_eligible_markers(make_spots({101u, 102u}, false), new_m);
            auto p_new = encode_markers(a, 2000, new_m, hseq);
            CHECK(p_new.size() == 1);
            deliver_one(b, p_new[0], 2100, g);
            CHECK(g.marker.complete);
            auto ks = want_keys(g);
            CHECK(ks.size() == 2 && ks.count(101u) == 1 && ks.count(102u) == 1);

            // Delayed page 1 from old world must be rejected.
            deliver_one(b, p_old[1], 2200, g);
            ks = want_keys(g);
            CHECK(g.marker.complete && ks.size() == 2 && !ks.count(13u));
        }
    }
}

// BUG-2157: MSG_VOTE trailing destination stage delivered over reliable Connection transport
// (initial Cell->Creature vote, kVoteResetReady mode toggle, non-transition vote, end, and legacy peer).
static void test_bug2157_vote_next_stage_transport()
{
    printf("MSG_VOTE destination stage over reliable net::Connection (BUG-2157)\n");
    Connection host, guest;
    uint32_t now = 1000;
    std::vector<coop_core::VoteMsg> got;
    auto exchange = [&] {
        std::vector<uint8_t> pkt;
        while (host.build_packet(now, pkt)) {
            CHECK(guest.on_packet(pkt.data(), pkt.size(), now, [&](uint8_t type, Reader& r) {
                CHECK(type == MSG_VOTE);
                coop_core::VoteMsg m;
                CHECK(m.read(r));
                got.push_back(std::move(m));
            }));
            pkt.clear();
            now += 10;
        }
    };

    // 1. Initial Cell -> Creature vote with localized Russian text.
    {
        coop_core::VoteMsg v;
        v.active = true;
        v.left = 60;
        v.text = "Host wants_ru";
        v.editor = 0;
        v.flags = 2; // kVoteAction
        v.round = 1;
        v.has_next_stage = true;
        v.next_stage = (uint8_t)rivals::Stage::Creature;
        Writer w;
        v.write(w);
        host.send_reliable(MSG_VOTE, w);
        exchange();
        CHECK(got.size() == 1 && got.back().active && got.back().has_next_stage &&
              got.back().next_stage == (uint8_t)rivals::Stage::Creature && got.back().round == 1u);
    }

    // 2. Host toggles next-stage mode and broadcasts kVoteResetReady with round 2.
    {
        coop_core::VoteMsg v;
        v.active = true;
        v.left = 60;
        v.text = "Host wants_ru";
        v.editor = 0;
        v.flags = 2 | 8; // kVoteAction | kVoteResetReady
        v.round = 2;
        v.has_next_stage = true;
        v.next_stage = (uint8_t)rivals::Stage::Creature;
        Writer w;
        v.write(w);
        host.send_reliable(MSG_VOTE, w);
        exchange();
        CHECK(got.size() == 2 && got.back().has_next_stage &&
              got.back().next_stage == (uint8_t)rivals::Stage::Creature &&
              (got.back().flags & 8) != 0 && got.back().round == 2u);
    }

    // 3. Vote ends (active=0) -> next_stage clears to Stage::None.
    {
        coop_core::VoteMsg v;
        v.active = false;
        v.left = 0;
        v.text = "Host wants_ru";
        v.editor = 0;
        v.flags = 0;
        v.round = 0;
        v.has_next_stage = true;
        v.next_stage = (uint8_t)rivals::Stage::Creature; // write() forces None when !active
        Writer w;
        v.write(w);
        host.send_reliable(MSG_VOTE, w);
        exchange();
        CHECK(got.size() == 3 && !got.back().active && got.back().has_next_stage &&
              got.back().next_stage == (uint8_t)rivals::Stage::None);
    }

    // 4. Legacy 0.8.15 host (stops after round) -> decoded with has_next_stage == false.
    {
        Writer lw;
        lw.u8(1); lw.u8(50); lw.str8("Host wants to move on to the Creature stage");
        lw.u32(0); lw.u8(2); lw.u32(3);
        host.send_reliable(MSG_VOTE, lw);
        exchange();
        CHECK(got.size() == 4 && got.back().active && !got.back().has_next_stage && got.back().round == 3u);
    }
}

int main(int argc, char** argv)
{
    if (argc == 2 && std::string(argv[1]) == "--fakepeer-host")
        return fakepeer_host();
    // `--off <name>[,<name>]`: one wave 5 switch off (its test must fail), the rest on
    for (int i = 1; i + 1 < argc; i++)
        if (std::string(argv[i]) == "--off") {
            std::string list = argv[i + 1];
            std::map<std::string, bool*> sw = {{"peer_caps", &g_fix.peer_caps},
                                               {"rejoin_token", &g_fix.rejoin_token},
                                               {"addr_label", &g_fix.addr_label},
                                               {"lan_dedup", &g_fix.lan_dedup},
                                               {"name_clean", &g_fix.name_clean},
                                               {"lan_only_disc", &g_fix.lan_only_disc},
                                               {"halfopen_cap", &g_fix.halfopen_cap},
                                               {"restart_gen", &g_fix.restart_gen},
                                               {"join_seen", &g_fix.join_seen},
                                               {"replace_checked", &g_fix.replace_checked},
                                               {"welcome_split", &g_fix.welcome_split},
                                               {"recv_skip_big", &g_fix.recv_skip_big},
                                               {"queue_cap", &g_fix.queue_cap},
                                               {"relay_budget", &g_fix.relay_budget},
                                               {"dir_gate", &g_fix.dir_gate},
                                               {"family_check", &g_fix.family_check},
                                               {"refuse_fork", &g_fix.refuse_fork},
                                               {"timeout_told", &g_fix.timeout_told},
                                               {"session_password", &g_fix.session_password},
                                               {"update_paths", &upd::g_path_fix}};
            for (size_t a = 0; a <= list.size();) {
                size_t b = list.find(',', a);
                if (b == std::string::npos)
                    b = list.size();
                auto it = sw.find(list.substr(a, b - a));
                if (it == sw.end()) {
                    fprintf(stderr, "unknown switch '%s'\n", list.substr(a, b - a).c_str());
                    return 2;
                }
                *it->second = false;
                printf("net fix %s OFF\n", it->first.c_str());
                a = b + 1;
            }
        }
    bool nofix = false;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        char extra;
        if (a == "--nofix" || a == "--old")
            nofix = true;
        else if (a == "--shard" && i + 1 < argc && sscanf(argv[i + 1], "%d/%d%c", &g_shard, &g_shards, &extra) == 2 &&
                 g_shards > 0 && g_shard >= 1 && g_shard <= g_shards)
            i++;
        else if (a == "--only" && i + 1 < argc) {
            std::string list = argv[++i];
            for (size_t pos = 0;;) {
                size_t end = list.find(',', pos);
                g_only.insert(list.substr(pos, end - pos));
                if (end == std::string::npos)
                    break;
                pos = end + 1;
            }
        } else if (a == "--off" && i + 1 < argc)
            i++;
        else if (a == "--fakepeer-host" || a == "--old-dbbf" || a == "--old-refpack")
            ;
        else {
            fprintf(stderr, "net_tests: unknown argument '%s'\n", a.c_str());
            return 2;
        }
    }
    g_times = getenv("NET_TESTS_TIMES") && *getenv("NET_TESTS_TIMES") == '1';
    if (nofix) {
        // the code before the fixes (tests must fail): every bool of Fixes off
        static_assert(std::is_trivially_copyable_v<Fixes>, "Fixes holds only its bools");
        memset((void*)&g_fix, 0, sizeof g_fix);
        g_nofix = true;
        upd::g_dup_fix = false;
        upd::g_path_fix = false;
        upd::g_pick_fix = false;
        // BUG-0214 R6: the decoder bounds fixes stay on (their off side is an out-of-bounds read
        // that aborts the ASan build); --old-dbbf / --old-refpack switch them off one at a time
        printf("netcode fixes OFF\n");
    }
    if (argc == 2 && std::string(argv[1]) == "--old-dbbf") { // must die under ASan
        dbpf::g_bounds_fix = false;
        test_dbbf_wrap();
        printf(g_fail ? "FAILED (%d)\n" : "ALL OK\n", g_fail);
        return g_fail ? 1 : 0;
    }
    if (argc == 2 && std::string(argv[1]) == "--old-refpack") { // must die under ASan
        dbpf::g_refpack_fix = false;
        test_refpack_short();
        printf(g_fail ? "FAILED (%d)\n" : "ALL OK\n", g_fail);
        return g_fail ? 1 : 0;
    }
    // every test by name: `--shard K/N` runs every N-th of them (make test runs the shards in parallel),
    // `--only <name>[,<name>]` chosen ones; NET_TESTS_TIMES=1 prints the time of each
    static const std::pair<const char*, void (*)()> tests[] = {
        {"test_buffer", test_buffer},
        {"test_guest_leader_damage_return", test_guest_leader_damage_return},
        {"test_legacy_fleet_rejoin", test_legacy_fleet_rejoin},
        {"test_unreliable_too_big", test_unreliable_too_big},
        {"test_unreliable_chunks", test_unreliable_chunks},
        {"test_dbpf", test_dbpf},
        {"test_partprops", test_partprops},
        {"test_be_keys", test_be_keys},
        {"test_dbbf", test_dbbf},
        {"test_refpack_untrusted", test_refpack_untrusted},
        {"test_updater", test_updater},
        {"test_updater_dup", test_updater_dup},
        {"test_updater_paths", test_updater_paths},
        {"test_reliability", test_reliability},
        {"test_ackbits", test_ackbits},
        {"test_bulk", test_bulk},
        {"test_bulk_bad_link", test_bulk_bad_link},
        {"test_bulk_busy_receiver", test_bulk_busy_receiver},
        {"test_session", test_session},
        {"test_session_end_in_delivery", test_session_end_in_delivery},
        {"test_rejoin_same_endpoint", test_rejoin_same_endpoint},
        {"test_unique_names", test_unique_names},
        {"test_join_rules", test_join_rules},
        {"test_big_snapshot", test_big_snapshot},
        {"test_interp", test_interp},
        {"test_interp_gap", test_interp_gap},
        {"test_lead_late", test_lead_late},
        {"test_lead_keep", test_lead_keep},
        {"test_lead_fall", test_lead_fall},
        {"test_lead_gap", test_lead_gap},
        {"test_lead_gap_thaw", test_lead_gap_thaw},
        {"test_agl_extrap", test_agl_extrap},
        {"test_discovery", test_discovery},
        {"test_lobby_roles", test_lobby_roles},
        {"test_shared_ledger", test_shared_ledger},
        {"test_shared_join_keep", test_shared_join_keep},
        {"test_big_reliable", test_big_reliable},
        {"test_state_after_leave", test_state_after_leave},
        {"test_velocity_jitter", test_velocity_jitter},
        {"test_velocity_jump_cap", test_velocity_jump_cap},
        {"test_velocity_hitch", test_velocity_hitch},
        {"test_interp_latency_rise", test_interp_latency_rise},
        {"test_alloc_id", test_alloc_id},
        {"test_lost_first_packet", test_lost_first_packet},
        {"test_interp_wrap", test_interp_wrap},
        {"test_refpack_short", test_refpack_short},
        {"test_dbbf_wrap", test_dbbf_wrap},
        {"test_discovery_prune", test_discovery_prune},
        {"test_discovery_dedup", test_discovery_dedup},
        {"test_address_parse", test_address_parse},
        {"test_address_label", test_address_label},
        {"test_old_peer_split", test_old_peer_split},
        {"test_old_peer_session", test_old_peer_session},
        {"test_rejoin_token", test_rejoin_token},
        {"test_rejoin_token_full", test_rejoin_token_full},
        {"test_rejoin_token_edge0", test_rejoin_token_edge0},
        {"test_rejoin_token_edge1", test_rejoin_token_edge1},
        {"test_rejoin_token_edge2", test_rejoin_token_edge2},
        {"test_peer_versions", test_peer_versions},
        {"test_ip_mask", test_ip_mask},
        {"test_join_by_name", test_join_by_name},
        {"test_pick_pack", test_pick_pack},
        {"test_diag_messages", test_diag_messages},
        {"test_diag_clock", test_diag_clock},
        {"test_diag_compare", test_diag_compare},
        {"test_diag_own_dna", test_diag_own_dna},
        {"test_diag_npc_agl", test_diag_npc_agl},
        {"test_diag_terrain_diff", test_diag_terrain_diff},
        {"test_diag_session", test_diag_session},
        {"test_diag_conn_stats", test_diag_conn_stats},
        {"test_full_length_unique_names", test_full_length_unique_names},
        {"test_name_clean", test_name_clean},
        {"test_discovery_source", test_discovery_source},
        {"test_truncated_packet_is_atomic", test_truncated_packet_is_atomic},
        {"test_halfopen", test_halfopen},
        {"test_restart_in_callback", test_restart_in_callback},
        {"test_join_seen", test_join_seen},
        {"test_replace_checked", test_replace_checked},
        {"test_dir_gate", test_dir_gate},
        {"test_families_wire", test_families_wire},
        {"test_family_check", test_family_check},
        {"test_bug2224_cross_stage_family_compat", test_bug2224_cross_stage_family_compat},
        {"test_host_families", test_host_families},
        {"test_welcome_split", test_welcome_split},
        {"test_recv_skip_big", test_recv_skip_big},
        {"test_dbpf_flag4", test_dbpf_flag4},
        {"test_player_key", test_player_key},
        {"test_queue_cap", test_queue_cap},
        {"test_relay_budget", test_relay_budget},
        {"test_kick", test_kick},
        {"test_timeout_told", test_timeout_told},
        {"test_fork_refused", test_fork_refused},
        {"test_session_password", test_session_password},
        {"test_recent_servers", test_recent_servers},
        {"test_bulk_bottleneck", test_bulk_bottleneck},
        {"test_cell_warm_reconnect", test_cell_warm_reconnect},
        {"test_welcome_hydration_flag", test_welcome_hydration_flag},
        {"test_bug1742_session_reentrancy_and_relay_cap", test_bug1742_session_reentrancy_and_relay_cap},
        {"test_bug1743_handshake_roster_and_nan_state", test_bug1743_handshake_roster_and_nan_state},
        {"test_bug1801_pre_welcome_and_diag_nan", test_bug1801_pre_welcome_and_diag_nan},
        {"test_net02_sent_cap_burst", test_net02_sent_cap_burst},
        {"test_net19_sreport_zip_hardening", test_net19_sreport_zip_hardening},
        {"test_net20_chat_and_net27_lobby_clamp", test_net20_chat_and_net27_lobby_clamp},
        {"test_net21_utf8_and_wire_truncation", test_net21_utf8_and_wire_truncation},
        {"test_reliable_id_wrap_delayed_ack", test_reliable_id_wrap_delayed_ack},
        {"test_world_lost_welcome", test_world_lost_welcome},
        {"test_legacy_gameplay_wrap", test_legacy_gameplay_wrap},
        {"test_legacy_reordered_world_offer", test_legacy_reordered_world_offer},
        {"test_legacy_buffered_chunk_wrap", test_legacy_buffered_chunk_wrap},
        {"test_world_packet_count", test_world_packet_count},
        {"test_legacy_world_window", test_legacy_world_window},
        {"test_legacy_oversize_world", test_legacy_oversize_world},
        {"test_legacy_world_wrap", test_legacy_world_wrap},
        {"test_world_packet_wrap", test_world_packet_wrap},
        {"test_seq_wrap_rtt_stability", test_seq_wrap_rtt_stability},
        {"test_session_split_receive_flush", test_session_split_receive_flush},
        {"test_bug2130_initial_pose_after_welcome", test_bug2130_initial_pose_after_welcome},
        {"test_net07_dbpf_reject_oob_entries", test_net07_dbpf_reject_oob_entries},
        {"test_net10_rtt_rto_clamp", test_net10_rtt_rto_clamp},
        {"test_bug2229_compat_warning_scoped_to_connection", test_bug2229_compat_warning_scoped_to_connection},
        {"test_bug2151_delayed_pose_slot_reuse", test_bug2151_delayed_pose_slot_reuse},
        {"test_bug2161_world_drain_prefix_boundary", test_bug2161_world_drain_prefix_boundary},
        {"test_bug2230_wsync_row_ordering_and_rebind", test_bug2230_wsync_row_ordering_and_rebind},
        {"test_bug2231_wsync_marker_paging", test_bug2231_wsync_marker_paging},
        {"test_bug2157_vote_next_stage_transport", test_bug2157_vote_next_stage_transport},
    };
    for (const auto& name : g_only) {
        if (std::none_of(std::begin(tests), std::end(tests), [&](auto& t) { return name == t.first; })) {
            fprintf(stderr, "net_tests: unknown test '%s'\n", name.c_str());
            return 2;
        }
    }
    size_t executed = 0;
    for (size_t i = 0; i < sizeof tests / sizeof tests[0]; i++) {
        if (!run_this(tests[i].first, i))
            continue;
        auto t0 = std::chrono::steady_clock::now();
        tests[i].second();
        ++executed;
        if (g_times)
            printf("TIME %8.3f s %s\n",
                   std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(), tests[i].first);
    }
    if (!executed) {
        fprintf(stderr, "net_tests: no tests selected\n");
        return 2;
    }
    printf(g_fail ? "FAILED (%d)\n" : "ALL OK\n", g_fail);
    return g_fail ? 1 : 0;
}
