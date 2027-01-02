// Decoder fuzzer for everything that parses bytes from another player or from the internet
// (make test, built with -fsanitize=address,undefined; docs/04-netcode.md#netcode-fuzzing).
//
// For every codec: write -> read round trip (re-encoding gives the same bytes, nothing left over),
// every strict prefix is rejected, and mutations of valid encodings (bit flips, byte changes,
// insertions, deletions, truncations, random tails) never read out of bounds; what a decoder
// accepts encodes and decodes again to the same thing. Then random datagrams into
// Connection::on_packet and into host and guest Sessions over a fake transport (Session::set_transport).
// The game modules' payloads: the Space features and the shared pools decode into the portable structs of
// mods/coop/wire/*.h (C6, docs/04-netcode.md#netcode-wire-structs), fuzzed here as the protocol structs are (fuzz_wire).
// Not covered: Tribe, Civ, Cell and NPC handlers still read their payloads next to game calls.
//
// Deterministic (fixed seeds, about 3 s). `fuzz_decoders --iters N` changes the mutation count per codec,
// `--seed S` the seed. Built with -DFUZZ_LIBFUZZER -fsanitize=fuzzer it is a libFuzzer target instead.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "../updater/pack.h"
#include "net/connection.h"
#include "net/dbpf.h"
#include "net/diagmsg.h"
#include "net/interp.h"
#include "net/lobby.h"
#include "net/partprops.h"
#include "net/protocol.h"
#include "net/session.h"
#include "net/sreport.h"
#include "net/utf8.h"
#include "net/validate.h"
#include "net/wire/mods.h"
#include "fields_wire.h"
#include "wire/adventure.h"
#include "wire/adv_editor.h"
#include "library_core.h"
#include "wire/common.h"
#include "wire/history.h"
#include "wire/rivals.h"
#include "wire/rivals_faction.h"
#include "wire/shared_res.h"
#include "wire/creature_social.h"
#include "wire/tribe_anim.h"
#include "wire/tribe_cmd.h"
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
#include "adventure_logic.h"
#include "adv_editor_logic.h"
#include "cell_rivals_logic.h"
#include "civ_logic.h"
#include "civ_rivals_logic.h"
#include "creature_rivals_logic.h"
#include "dna_own.h"
#include "wire/dna.h"
#include "find_core.h"
#include "own_progress_logic.h"
#include "revive_logic.h"
#include "settings_core.h"
#include "space_allies.h"
#include "space_logic.h"
#include "tribe_logic.h"
#include "tribe_rivals_logic.h"
#include "world_resume.h"

using namespace net;

static int g_fail = 0;
#define CHECK(c, ...)                                                    \
    do {                                                                 \
        if (!(c)) {                                                      \
            if (g_fail++ < 30) {                                         \
                printf("  FAIL %s:%d: %s ", __FILE__, __LINE__, #c);     \
                printf(__VA_ARGS__);                                     \
                printf("\n");                                            \
            }                                                            \
        }                                                                \
    } while (0)

struct Rng {
    uint64_t s;
    explicit Rng(uint64_t seed) : s(seed * 0x9E3779B97F4A7C15ull + 1) {}
    uint64_t next()
    {
        uint64_t z = (s += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
    uint32_t below(uint32_t n) { return n ? (uint32_t)(next() % n) : 0; }
    uint8_t u8() { return (uint8_t)next(); }
    uint16_t u16() { return (uint16_t)next(); }
    uint32_t u32() { return (uint32_t)next(); }
    float f32()
    {
        // mostly plain numbers, sometimes any bit pattern (NaN, inf, denormals)
        if (below(8) == 0) {
            uint32_t b = u32();
            float f;
            memcpy(&f, &b, 4);
            return f;
        }
        return (float)((int)below(20001) - 10000) / 7.f;
    }
    std::string str(size_t max)
    {
        size_t n = below(4) == 0 ? max : below((uint32_t)max + 1);
        std::string s(n, ' ');
        for (auto& c : s)
            c = (char)u8();
        return s;
    }
};

// the bytes in a heap block of exactly their size: ASan reports any read past the end
struct Exact {
    std::unique_ptr<uint8_t[]> p;
    size_t n;
    explicit Exact(const std::vector<uint8_t>& v) : p(new uint8_t[v.empty() ? 1 : v.size()]), n(v.size())
    {
        if (n)
            memcpy(p.get(), v.data(), n);
    }
    // an empty input as a pointer to a 0-byte allocation, not a 1-byte one
    const uint8_t* data() const { return p.get(); }
};

static std::vector<uint8_t> mutate(Rng& R, std::vector<uint8_t> v)
{
    int ops = 1 + (int)R.below(R.below(4) == 0 ? 8 : 2);
    for (int k = 0; k < ops; k++) {
        switch (R.below(8)) {
        case 0: case 1: // bit flip
            if (!v.empty())
                v[R.below((uint32_t)v.size())] ^= (uint8_t)(1u << R.below(8));
            break;
        case 2: // a byte to an interesting value
            if (!v.empty()) {
                static const uint8_t vals[] = {0, 1, 0x7F, 0x80, 0xFE, 0xFF};
                v[R.below((uint32_t)v.size())] = vals[R.below(6)];
            }
            break;
        case 3: // random byte
            if (!v.empty())
                v[R.below((uint32_t)v.size())] = R.u8();
            break;
        case 4: // truncate
            v.resize(R.below((uint32_t)v.size() + 1));
            break;
        case 5: // insert bytes
        {
            size_t at = R.below((uint32_t)v.size() + 1), n = 1 + R.below(8);
            for (size_t i = 0; i < n; i++)
                v.insert(v.begin() + (long)at, R.u8());
            break;
        }
        case 6: // delete bytes
            if (!v.empty()) {
                size_t at = R.below((uint32_t)v.size()), n = 1 + R.below(8);
                v.erase(v.begin() + (long)at, v.begin() + (long)std::min(v.size(), at + n));
            }
            break;
        case 7: // a 16/32-bit field to 0xFFFF... (lengths and counts)
            if (v.size() >= 4) {
                size_t at = R.below((uint32_t)v.size() - 3);
                uint32_t x = R.below(2) ? 0xFFFFFFFFu : R.u32();
                memcpy(&v[at], &x, R.below(2) ? 2 : 4);
            }
            break;
        }
    }
    return v;
}

// ---------------------------------------------------------------- protocol structs
template <class T>
static std::vector<uint8_t> enc(const T& x)
{
    Writer w;
    x.write(w);
    return w.data;
}

struct CodecStats {
    int roundtrips = 0, prefixes = 0, mutations = 0, accepted = 0;
};

template <class T>
static void fuzz_struct(const char* name, Rng& R, int iters, const std::function<T(Rng&)>& gen,
                        const std::function<size_t(const T&)>& base_len = nullptr)
{
    CodecStats st;
    std::vector<std::vector<uint8_t>> corpus;
    for (int i = 0; i < 64; i++) {
        T x = gen(R);
        auto b = enc(x);
        Exact e(b);
        Reader r(e.data(), e.n);
        T y;
        bool ok = y.read(r);
        CHECK(ok, "%s: a valid encoding (%zu bytes) is rejected", name, b.size());
        CHECK(r.left() == 0, "%s: %zu bytes left after reading", name, r.left());
        CHECK(enc(y) == b, "%s: re-encoding differs", name);
        st.roundtrips++;
        // every strict prefix must be rejected
        for (size_t k = 0; k < b.size(); k++) {
            std::vector<uint8_t> pre(b.begin(), b.begin() + (long)k);
            Exact ep(pre);
            Reader rp(ep.data(), ep.n);
            T z;
            // an appended extension (HELLO / WELCOME caps, BUG-0219): a prefix that still holds the
            // base fields is an older peer's message and must be read
            if (base_len && k >= base_len(x))
                CHECK(z.read(rp), "%s: base prefix %zu/%zu rejected", name, k, b.size());
            else
                CHECK(!z.read(rp), "%s: prefix %zu/%zu accepted", name, k, b.size());
            st.prefixes++;
        }
        corpus.push_back(b);
    }
    for (int i = 0; i < iters; i++) {
        auto m = mutate(R, corpus[R.below((uint32_t)corpus.size())]);
        Exact e(m);
        Reader r(e.data(), e.n);
        T y;
        st.mutations++;
        if (!y.read(r))
            continue;
        st.accepted++;
        // accepted: it is a value of the type, so it encodes and decodes to itself
        auto b = enc(y);
        Exact e2(b);
        Reader r2(e2.data(), e2.n);
        T z;
        CHECK(z.read(r2) && r2.left() == 0 && enc(z) == b, "%s: accepted mutation does not round trip", name);
    }
    printf("  %-14s %3d round trips, %5d prefixes, %6d mutations (%d accepted)\n", name, st.roundtrips, st.prefixes,
           st.mutations, st.accepted);
}

static Vec3 v3(Rng& R) { return {R.f32(), R.f32(), R.f32()}; }
static Quat q4(Rng& R) { return {R.f32(), R.f32(), R.f32(), R.f32()}; }

// MSG_NPC_STATE: u32 time_ms, u8 count, count x NpcState (npc.cpp writes it, its guest reads it so)
struct NpcStateBatch {
    uint32_t time_ms = 0;
    std::vector<NpcState> v;
    void write(Writer& w) const
    {
        w.u32(time_ms);
        w.u8((uint8_t)v.size());
        for (auto& s : v)
            s.write(w);
    }
    bool read(Reader& r)
    {
        time_ms = r.u32();
        uint8_t n = r.u8();
        v.clear();
        for (int i = 0; i < n && r.ok(); i++) {
            NpcState s;
            if (!s.read(r))
                break;
            v.push_back(s);
        }
        return r.ok();
    }
};

static NpcState npc_state(Rng& R)
{
    NpcState s;
    s.net_id = R.u16(); s.pos = v3(R); s.rot = q4(R); s.vel = v3(R); s.health = R.f32(); s.flags = R.u8();
    return s;
}

// BUG-0219: the HELLO / WELCOME extension, explicit cases (0.7.2 shapes, short token, unknown bits,
// trailing garbage); Welcome::world stays at the same offset in all of them
static void hello_welcome_ext()
{
    auto rd = [](const std::vector<uint8_t>& b, auto& x) {
        Reader r(b.data(), b.size());
        return x.read(r);
    };
    Writer base;
    base.u16(kProtoVersion); base.u32(0x922af7c7); base.str8("Bob");
    Hello h;
    CHECK(rd(base.data, h) && h.caps == 0 && !h.has_token && h.name == "Bob", "Hello 0.7.2");
    Writer t = base;
    t.u32(CAP_SPLIT | CAP_TOKEN); t.u32(7); // a token cut short
    CHECK(rd(t.data, h) && h.caps == (CAP_SPLIT | CAP_TOKEN) && !h.has_token, "Hello short token");
    Writer u = base;
    uint64_t tok = 0x1122334455667788ull;
    u.u32(CAP_SPLIT | CAP_TOKEN | 0x80000000u); u.raw(&tok, 8); u.u32(0xDEADBEEF); u.u8(1); // unknown bit, garbage
    CHECK(rd(u.data, h) && h.has_token && h.token == tok && (h.caps & CAP_SPLIT), "Hello unknown bits");
    Writer wb;
    wb.u8(2); wb.u32(0xABCD1234); wb.u8(1); wb.u8(0); wb.str8("Host");
    Welcome w;
    CHECK(rd(wb.data, w) && w.caps == 0 && w.world == 0xABCD1234 && w.players.size() == 1, "Welcome 0.7.2");
    Writer wx = wb;
    wx.u32(CAP_SPLIT | 0x40u); wx.u8(9); wx.u8(9);
    CHECK(rd(wx.data, w) && (w.caps & CAP_SPLIT) && w.world == 0xABCD1234 && w.your_id == 2, "Welcome ext");
    Welcome mine;
    mine.world = 0xABCD1234;
    Writer wm;
    mine.write(wm);
    CHECK(wm.data.size() >= 5 && memcmp(wm.data.data() + 1, wb.data.data() + 1, 4) == 0, "Welcome::world offset");
    // B6 (BUG-1137): CAP_FAMILIES after CAP_VERSION's payload; a cut list or a bad version payload: no families
    Writer f = base;
    f.u32(CAP_VERSION | CAP_FAMILIES); f.str8("coop 0.7.15"); f.u8(2); f.u8(1); f.u16(1); f.u16(0); f.u8(8); f.u16(2); f.u16(1);
    CHECK(rd(f.data, h) && h.has_families && h.families.size() == 2 && h.families[1].family == 8 && h.families[1].rev == 2 &&
              h.version == "coop 0.7.15", "Hello families");
    Writer fc = f;
    fc.data.pop_back();
    CHECK(rd(fc.data, h) && !h.has_families && h.version == "coop 0.7.15", "Hello families cut");
    Writer fb = base;
    fb.u32(CAP_VERSION | CAP_FAMILIES); fb.u8(200); fb.u8(1); // a version longer than the message
    CHECK(rd(fb.data, h) && !h.has_families && h.version.empty() && h.name == "Bob", "Hello families after a bad version");
    // WP-Q (BUG-0867): CAP_JOIN_PROOF after CAP_FAMILIES; truncated proof leaves HELLO readable with has_join_proof=false
    Writer fp = f;
    fp.data[base.data.size()] |= CAP_JOIN_PROOF; // add CAP_JOIN_PROOF bit to caps u32
    fp.str8("0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
    CHECK(rd(fp.data, h) && h.has_families && h.has_join_proof && h.join_proof.size() == 64, "Hello join proof");
    Writer fpc = fp;
    fpc.data.pop_back();
    CHECK(rd(fpc.data, h) && h.has_families && !h.has_join_proof && h.join_proof.empty(), "Hello join proof cut");
}

static void fuzz_protocol(uint64_t seed, int iters)
{
    printf("protocol structs (%d mutations each)\n", iters);
    Rng R(seed);
    fuzz_struct<DiscoverReply>("DiscoverReply", R, iters, [](Rng& R) {
        DiscoverReply d; d.proto = R.u16(); d.port = R.u16(); d.name = R.str(255); d.players = R.u8();
        d.max_players = R.u8(); d.info = R.str(255);
        d.has_id = R.below(2); d.host_id = d.has_id ? R.u32() : 0; // BUG-0210 appended id
        d.has_flags = d.has_id && R.below(2); d.flags = d.has_flags ? R.u8() : 0; return d; // BUG-0867 lock flag
    }, [](const DiscoverReply& d) {
        return (size_t)(4 + 2 + 2 + 1 + std::min<size_t>(d.name.size(), 255) + 2 + 1 + std::min<size_t>(d.info.size(), 255));
    });
    fuzz_struct<Hello>("Hello", R, iters, [](Rng& R) {
        Hello h; h.proto = R.u16(); h.build = R.u32(); h.name = R.str(255);
        h.ext = R.below(4) != 0; // without: a 0.7.2 HELLO
        h.caps = R.below(2) ? kMyCaps : R.u32();
        h.has_token = R.below(2); h.token = ((uint64_t)R.u32() << 32) | R.u32();
        if (R.below(2)) h.version = R.str(60);
        bool seen[256]{};
        for (int n = (int)R.below(12), i = 0; i < n; i++) {
            uint8_t fid = (uint8_t)(1 + R.below(255));
            while (seen[fid])
                fid = (fid == 255) ? 1 : (uint8_t)(fid + 1);
            seen[fid] = true;
            h.families.push_back({fid, (uint16_t)(1 + R.below(65535)), R.u16()}); // B6, BUG-1878
        }
        h.has_join_proof = R.below(2); if (h.has_join_proof) h.join_proof = R.str(64); // BUG-0867
        return h;
    }, [](const Hello& h) { return (size_t)(2 + 4 + 1 + std::min<size_t>(h.name.size(), 255)); });
    fuzz_struct<Welcome>("Welcome", R, iters, [](Rng& R) {
        Welcome w; w.your_id = R.u8(); w.world = R.u32();
        for (int n = (int)R.below(R.below(8) ? 5 : 256), i = 0; i < n; i++) w.players.push_back({R.u8(), R.str(40)});
        w.ext = R.below(4) != 0;
        w.caps = R.below(2) ? kMyCaps : R.u32();
        bool seen[256]{};
        for (int n = (int)R.below(12), i = 0; i < n; i++) {
            uint8_t fid = (uint8_t)(1 + R.below(255));
            while (seen[fid])
                fid = (fid == 255) ? 1 : (uint8_t)(fid + 1);
            seen[fid] = true;
            w.families.push_back({fid, (uint16_t)(1 + R.below(65535)), R.u16()}); // B6, BUG-1878
        }
        return w;
    }, [](const Welcome& w) {
        size_t n = 1 + 4 + 1;
        for (size_t i = 0; i < w.players.size() && i < 255; i++)
            n += 1 + 1 + std::min<size_t>(w.players[i].name.size(), 255);
        return n;
    });
    hello_welcome_ext();
    fuzz_struct<Reject>("Reject", R, iters, [](Rng& R) { Reject x; x.reason = R.u8(); x.text = R.str(255); return x; });
    // the version (CAP_VERSION, 0.7.4) is appended: a prefix with id and name is a 0.7.3 PLAYER_JOIN
    fuzz_struct<PlayerJoin>(
        "PlayerJoin", R, iters,
        [](Rng& R) { PlayerJoin x; x.p = {R.u8(), R.str(255), R.below(2) ? R.str(60) : std::string()}; return x; },
        [](const PlayerJoin& x) { return (size_t)2 + x.p.name.size(); });
    fuzz_struct<PlayerLeave>("PlayerLeave", R, iters, [](Rng& R) { PlayerLeave x; x.id = R.u8(); x.reason = R.u8(); return x; });
    fuzz_struct<PlayerState>("PlayerState", R, iters, [](Rng& R) {
        PlayerState s; s.id = R.u8(); s.time_ms = R.u32(); s.pos = v3(R); s.rot = q4(R); s.vel = v3(R);
        s.flags = R.u8(); s.anim = R.u8(); s.health = R.f32(); s.max_health = R.f32(); s.species = R.u32();
        s.mode = R.u32(); s.world = R.u32(); s.scale = R.f32(); s.agl = R.f32(); s.body = R.f32(); return s;
    }, [](const PlayerState&) { return (size_t)67; }); // BUG-0519: the scale is appended, BUG-0425: the agl after it, BUG-0733: the body after that (all optional)
    fuzz_struct<Chat>("Chat", R, iters, [](Rng& R) { Chat c; c.id = R.u8(); c.text = R.str(4000); return c; });
    fuzz_struct<NpcSpawn>("NpcSpawn", R, iters, [](Rng& R) {
        NpcSpawn s; s.net_id = R.u16(); s.key[0] = R.u32(); s.key[1] = R.u32(); s.key[2] = R.u32(); s.scale = R.f32();
        s.flags = R.u8(); s.pos = v3(R); s.rot = q4(R); s.health = R.f32(); s.max_health = R.f32(); return s;
    });
    fuzz_struct<NpcState>("NpcState", R, iters, npc_state);
    fuzz_struct<NpcStateBatch>("NpcStateBatch", R, iters, [](Rng& R) {
        NpcStateBatch b; b.time_ms = R.u32();
        for (int n = (int)R.below(26), i = 0; i < n; i++) b.v.push_back(npc_state(R));
        return b;
    });
    fuzz_struct<DamageReq>("DamageReq", R, iters, [](Rng& R) {
        DamageReq d; d.net_id = R.u16(); d.damage = R.f32(); d.type = (int32_t)R.u32(); return d;
    });
    fuzz_struct<Damage>("Damage", R, iters, [](Rng& R) {
        Damage d; d.player = R.u8(); d.damage = R.f32(); d.type = (int32_t)R.u32(); d.attacker = R.u16();
        d.ability = R.u32(); // BUG-0555: appended, an older host's 11 bytes are read too
        return d;
    }, [](const Damage&) { return (size_t)11; });
    fuzz_struct<AnimEvent>("AnimEvent", R, iters, [](Rng& R) {
        AnimEvent a; a.id = R.u8(); a.anim = R.u32(); a.block = (int32_t)R.u32(); a.flags = R.u8(); return a;
    });
    fuzz_struct<WorldOffer>("WorldOffer", R, iters, [](Rng& R) {
        WorldOffer o; o.world_id = R.u32(); o.total_size = R.u32(); o.file_count = R.u16(); o.planet = R.str(255); return o;
    });
    fuzz_struct<WorldFile>("WorldFile", R, iters, [](Rng& R) {
        WorldFile f; f.index = R.u16(); f.size = R.u32(); f.path = R.str(255); return f;
    });
    fuzz_struct<WorldChunk>("WorldChunk", R, iters, [](Rng& R) {
        WorldChunk c; c.index = R.u16(); c.offset = R.u32(); c.data.resize(R.below(1100));
        for (auto& b : c.data) b = R.u8();
        return c;
    });
}

// ---------------------------------------------------------------- other portable decoders
// MSG_LOBBY (lobby.h), MSG_CREATION pieces (validate.h chunk_add), the sender time after a snapshot
// chunk (interp.h snapshot_time) and the UTF-8 helpers every received name and chat text goes through
// MSG_DIAG payloads (net/diagmsg.h, support diagnostics): the kind byte is read by the dispatcher
template <class T> struct NoKind {
    T x;
    void write(Writer& w) const
    {
        Writer t;
        x.write(t);
        w.raw(t.data.data() + 1, t.size() - 1);
    }
    bool read(Reader& r) { return x.read(r); }
};

static void fuzz_diag(uint64_t seed, int iters)
{
    printf("MSG_DIAG payloads (%d mutations each)\n", iters);
    namespace dg = net::diag;
    Rng R(seed);
    fuzz_struct<NoKind<dg::Mark>>("diag Mark", R, iters, [](Rng& R) {
        NoKind<dg::Mark> m; m.x.origin = R.u8(); m.x.t_session = R.u32() / 7.0; m.x.name = R.str(40); m.x.text = R.str(200);
        return m;
    });
    fuzz_struct<NoKind<dg::ClockAns>>("diag ClockAns", R, iters, [](Rng& R) {
        NoKind<dg::ClockAns> a; a.x.seq = R.u32(); a.x.t_echo = R.u32() / 3.0; a.x.t_session = R.u32() / 5.0; return a;
    });
    fuzz_struct<NoKind<dg::ResultMsg>>("diag Result", R, iters, [](Rng& R) {
        NoKind<dg::ResultMsg> m; m.x.seq = R.u32(); m.x.state = R.u8(); m.x.objects = R.u16(); m.x.text = R.str(400); return m;
    });
    fuzz_struct<NoKind<dg::Digest>>("diag Digest", R, iters, [](Rng& R) {
        NoKind<dg::Digest> d;
        d.x.seq = R.u32(); d.x.self = R.u8(); d.x.mode = R.u32(); d.x.world = R.u32(); d.x.vote = R.u8(); d.x.vote_editor = R.u32();
        for (int n = (int)R.below(3), i = 0; i < n; i++) d.x.totals.push_back({R.u8(), (float)R.below(1000)});
        for (int n = (int)R.below(R.below(4) ? 20 : 400), i = 0; i < n; i++)
            d.x.entries.push_back({R.below(3) ? R.u32() : dg::make_key('n', R.u32()), (float)R.below(5000) - 2500, (float)R.below(500),
                                   (float)R.below(5000) - 2500, R.below(2) ? ((float)R.below(60000) - 30000) / 100.f : dg::kEntryNoAgl}); // BUG-1216
        for (int n = (int)R.below(4), i = 0; i < n; i++) d.x.out.push_back(R.u8());
        d.x.scale = R.below(2) ? (float)R.below(20000) / 4 : 0.f;
        d.x.stands = (uint8_t)R.below(2); // BUG-1339
        return d;
    }, [](const NoKind<dg::Digest>& d) { // BUG-0606: the appended world scale; BUG-1216: the agl trailer after it
        size_t ag = 0;
        for (auto& e : d.x.entries)
            ag += dg::key_kind(e.key) == 'n' && dg::entry_agl_known(e.agl) && std::fabs(e.agl) < 320.f;
        return enc(d).size() - 4 - 2 - 4 * ag - 1; // (BUG-1339: the stands byte last)
    });
}

static void fuzz_misc(uint64_t seed, int iters)
{
    printf("lobby table, creation pieces, snapshot time, UTF-8 text\n");
    Rng R(seed);
    int lobbies = 0, completes = 0;
    for (int i = 0; i < iters; i++) {
        std::vector<LobbyEntry> pl;
        for (int n = (int)R.below(R.below(8) ? 5 : 256), k = 0; k < n; k++)
            pl.push_back({R.u8(), R.below(2) != 0, (int)R.below(70000) - 1, R.u8()});
        Writer w;
        write_lobby(w, pl, R.below(2) != 0);
        auto m = R.below(3) ? mutate(R, w.data) : w.data;
        for (int fix = 0; fix < 2; fix++) {
            Exact e(m);
            Reader r(e.data(), e.n);
            std::vector<LobbyEntry> out;
            bool roles = false;
            if (read_lobby(r, out, roles, fix != 0)) {
                lobbies++;
                CHECK(out.size() <= 255 && 4 * out.size() + 1 <= e.n, "lobby: %zu entries from %zu bytes", out.size(), e.n);
            }
        }
    }
    for (int i = 0; i < iters / 8; i++) { // one buffer in pieces: in order, shuffled, repeated, forged
        ChunkRx rx;
        const size_t chunk = 1 + R.below(R.below(2) ? 900 : 16);
        const uint32_t max_total = 1u << 16;
        uint32_t total = R.below(R.below(4) ? 5000 : max_total + 2), id = R.below(3);
        for (int k = 0; k < 40; k++) {
            uint32_t off = (uint32_t)(chunk * R.below(total / chunk + 2));
            size_t n = total > off ? std::min<size_t>(chunk, total - off) : 0;
            if (R.below(5) == 0)
                n = R.below((uint32_t)chunk * 2 + 1);
            if (R.below(8) == 0)
                off = R.u32();
            uint32_t t = R.below(10) ? total : R.u32();
            std::vector<uint8_t> piece(n);
            for (auto& b : piece)
                b = R.u8();
            Exact e(piece);
            Chunk c = chunk_add(rx, R.below(10) ? id : R.u32(), t, off, e.data(), e.n, chunk, max_total);
            if (rx.started) {
                CHECK(rx.data.size() == rx.total && rx.have <= rx.total && rx.total <= max_total,
                      "chunk_add: total %u, have %u, %zu bytes", rx.total, rx.have, rx.data.size());
            }
            if (c == Chunk::Complete) {
                completes++;
                CHECK(rx.have == rx.total, "chunk_add: complete with %u of %u", rx.have, rx.total);
            }
        }
    }
    for (int i = 0; i < iters; i++) {
        std::vector<uint8_t> b(R.below(64));
        for (auto& x : b)
            x = R.u8();
        Exact e(b);
        Reader r(e.data(), e.n);
        r.skip(R.below(8));
        double t = snapshot_time(r, R.below(70));
        CHECK(t == -1 || (t >= 0 && t <= 4294967.3), "snapshot_time %f", t);
    }
    for (int i = 0; i < iters; i++) {
        std::string s = R.str(R.below(4) ? 40 : 300);
        if (R.below(2)) // mostly multi-byte text
            for (auto& c : s)
                c = (char)(0x80 | (uint8_t)c) ;
        std::string name = utf8::player_name(s);
        CHECK(utf8::count(name) <= utf8::kNameMax && name.size() <= s.size(), "player_name: %zu code points",
              utf8::count(name));
        for (unsigned char c : name)
            CHECK(c >= 0x20 && c != 0x7F, "player_name kept a control byte %02X", c);
        size_t max = R.below(300);
        size_t cut = utf8::cut_bytes(s, max);
        CHECK(cut <= s.size() && (s.size() <= max ? cut == s.size() : cut <= max), "cut_bytes %zu of %zu", cut, s.size());
        if (utf8::valid(s))
            CHECK(utf8::valid(s.substr(0, cut)), "cut_bytes cut a valid text inside a character");
        size_t n = R.below(30);
        CHECK(utf8::count(utf8::head(s, n)) <= n, "head");
        CHECK(utf8::columns(s) >= 0 && (size_t)utf8::columns(s) <= 2 * s.size(), "columns");
        Writer w;
        w.str8(s);
        w.str16(s);
        Reader r(w.data.data(), w.size());
        std::string a = r.str8(), b = r.str16();
        CHECK(r.ok() && r.left() == 0 && a.size() <= 255 && b == s.substr(0, b.size()), "str8/str16 of %zu bytes", s.size());
    }
    printf("  %d lobby tables (%d accepted), %d piece buffers (%d complete), %d snapshot times, %d texts\n", iters,
           lobbies, iters / 8, completes, iters, iters);
}

// ---------------------------------------------------------------- dbpf / RefPack
// a valid RefPack stream of random data: literal runs and back references; returns the plain bytes
static std::vector<uint8_t> refpack_encode_random(Rng& R, std::vector<uint8_t>& plain)
{
    plain.clear();
    std::vector<uint8_t> cmd;
    size_t target = 1 + R.below(R.below(4) ? 600 : 20000);
    auto put_lit = [&](size_t k) {
        for (size_t i = 0; i < k; i++) {
            uint8_t b = R.below(3) ? (uint8_t)('a' + R.below(4)) : R.u8();
            cmd.push_back(b);
            plain.push_back(b);
        }
    };
    auto put_copy = [&](size_t off, size_t len) {
        size_t from = plain.size() - off;
        for (size_t i = 0; i < len; i++)
            plain.push_back(plain[from + i]);
    };
    while (plain.size() < target) {
        uint32_t kind = plain.empty() ? 3 : R.below(4);
        if (kind == 0 && plain.size() + 3 >= 1) { // 2-byte code: off <= 1024, len 3..10, lit 0..3
            size_t lit = R.below(4), len = 3 + R.below(8);
            size_t off = 1 + R.below((uint32_t)std::min<size_t>(1024, plain.size() + lit));
            cmd.push_back((uint8_t)(((off - 1) >> 3 & 0x60) | ((len - 3) << 2) | lit));
            cmd.push_back((uint8_t)((off - 1) & 0xFF));
            put_lit(lit);
            put_copy(off, len);
        } else if (kind == 1) { // 3-byte code: off <= 16384, len 4..67, lit 0..3
            size_t lit = R.below(4), len = 4 + R.below(64);
            size_t off = 1 + R.below((uint32_t)std::min<size_t>(16384, plain.size() + lit));
            cmd.push_back((uint8_t)(0x80 | (len - 4)));
            cmd.push_back((uint8_t)((lit << 6) | ((off - 1) >> 8)));
            cmd.push_back((uint8_t)((off - 1) & 0xFF));
            put_lit(lit);
            put_copy(off, len);
        } else if (kind == 2) { // 4-byte code: off <= 131072, len 5..1028, lit 0..3
            size_t lit = R.below(4), len = 5 + R.below(1024);
            size_t off = 1 + R.below((uint32_t)std::min<size_t>(131072, plain.size() + lit));
            size_t o = off - 1, l = len - 5;
            cmd.push_back((uint8_t)(0xC0 | ((o >> 16 & 1) << 4) | ((l >> 8 & 3) << 2) | lit));
            cmd.push_back((uint8_t)(o >> 8 & 0xFF));
            cmd.push_back((uint8_t)(o & 0xFF));
            cmd.push_back((uint8_t)(l & 0xFF));
            put_lit(lit);
            put_copy(off, len);
        } else { // literal run: 4..112 bytes, a multiple of 4
            size_t k = 4 * (1 + R.below(28));
            cmd.push_back((uint8_t)(0xE0 | (k / 4 - 1)));
            put_lit(k);
        }
    }
    size_t tail = R.below(4); // stop code with 0..3 literals
    cmd.push_back((uint8_t)(0xFC | tail));
    put_lit(tail);
    std::vector<uint8_t> out;
    uint32_t size = (uint32_t)plain.size();
    if (size > 0xFFFFFF || R.below(4) == 0) {
        out = {0x90, 0xFB, (uint8_t)(size >> 24), (uint8_t)(size >> 16), (uint8_t)(size >> 8), (uint8_t)size};
    } else {
        out = {0x10, 0xFB, (uint8_t)(size >> 16), (uint8_t)(size >> 8), (uint8_t)size};
    }
    out.insert(out.end(), cmd.begin(), cmd.end());
    return out;
}

static void fuzz_refpack(uint64_t seed, int iters)
{
    printf("RefPack decoder\n");
    Rng R(seed);
    std::vector<std::vector<uint8_t>> corpus;
    int accepted = 0;
    for (int i = 0; i < 64; i++) {
        std::vector<uint8_t> plain, out;
        auto c = refpack_encode_random(R, plain);
        Exact e(c);
        CHECK(dbpf::refpack_decode(e.data(), e.n, out) && out == plain, "refpack round trip %d (%zu -> %zu)", i,
              c.size(), plain.size());
        // prefixes (sampled) are rejected; the decoder stops at the declared size, so a stream that
        // lacks only its bare stop code (0xFC, no literals) is complete and accepted
        for (size_t k = 0; k < c.size(); k += 1 + c.size() / 64) {
            if (k + 1 == c.size() && c.back() == 0xFC)
                continue;
            std::vector<uint8_t> pre(c.begin(), c.begin() + (long)k);
            Exact ep(pre);
            CHECK(!dbpf::refpack_decode(ep.data(), ep.n, out), "refpack prefix %zu/%zu accepted", k, c.size());
        }
        corpus.push_back(c);
    }
    for (int i = 0; i < iters; i++) {
        auto m = mutate(R, corpus[R.below((uint32_t)corpus.size())]);
        Exact e(m);
        std::vector<uint8_t> out;
        if (dbpf::refpack_decode(e.data(), e.n, out))
            accepted++;
        CHECK(out.size() <= (64u << 20), "refpack output too big");
    }
    printf("  %d round trips, %d mutations (%d accepted)\n", (int)corpus.size(), iters, accepted);
}

static std::vector<uint8_t> random_package(Rng& R)
{
    std::vector<dbpf::Record> recs;
    for (int n = 1 + (int)R.below(6), i = 0; i < n; i++) {
        dbpf::Record rec;
        rec.key = {R.u32(), R.below(2) ? 0x2B978C46u : R.u32(), R.below(2) ? 0x40626200u : R.u32()};
        rec.data.resize(R.below(300));
        for (auto& b : rec.data)
            b = R.u8();
        if (R.below(3) == 0 && rec.data.size() >= 12) { // a key for find_keys
            uint32_t t = 0x2B978C46u, g = 0x40626200u, inst = R.u32();
            size_t at = R.below((uint32_t)rec.data.size() - 11);
            memcpy(&rec.data[at], &t, 4);
            memcpy(&rec.data[at + 4], &inst, 4);
            memcpy(&rec.data[at + 8], &g, 4);
        }
        if (R.below(3) == 0) { // pollen_metadata names
            static const uint8_t mark[8] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFE};
            rec.data.insert(rec.data.end(), mark, mark + 8);
            for (int s = 0; s < 2; s++) {
                uint32_t len = R.below(20);
                for (int b = 3; b >= 0; b--)
                    rec.data.push_back((uint8_t)(len >> (8 * b)));
                for (uint32_t k = 0; k < 2 * len; k++)
                    rec.data.push_back(R.u8());
            }
        }
        recs.push_back(rec);
    }
    return dbpf::write(recs);
}

// mutations that aim at the header fields the readers trust: index offset, size and count (DBPF
// 0x24 count, 0x28/0x40 offset, 0x2C size; DBBF 0x28 size, 0x38 offset)
static void mutate_header(Rng& R, std::vector<uint8_t>& f)
{
    if (f.size() < 96)
        return;
    static const size_t fields[] = {0x24, 0x28, 0x2C, 0x30, 0x38, 0x3C, 0x40};
    size_t at = fields[R.below(7)];
    uint32_t vals[] = {0, 1, 0x7FFFFFFF, 0xFFFFFFFF, 0xFFFFFFF0, (uint32_t)f.size(), (uint32_t)f.size() - 1, R.u32()};
    uint32_t v = vals[R.below(8)];
    memcpy(&f[at], &v, 4);
    if (R.below(4) == 0)
        memcpy(f.data(), "DBBF", 4);
    if (R.below(8) == 0) { // a DBBF 64-bit index offset near 2^64 (BUG-0208: offset + size wrapped)
        memcpy(f.data(), "DBBF", 4);
        uint64_t o = ~0ull - R.below(200);
        memcpy(&f[0x38], &o, 8);
    }
}

static void fuzz_dbpf(uint64_t seed, int iters)
{
    printf("DBPF packages (load, read, find_keys, metadata_names)\n");
    Rng R(seed);
    int loaded = 0, records = 0;
    for (int i = 0; i < iters; i++) {
        auto f = random_package(R);
        if (i % 4 != 0) // every 4th package stays valid: its records read back
            f = mutate(R, f);
        if (R.below(2))
            mutate_header(R, f);
        Exact e(f);
        std::vector<uint8_t> copy(e.data(), e.data() + e.n);
        dbpf::Package pkg;
        if (pkg.load(copy)) {
            loaded++;
            for (auto& en : pkg.entries()) {
                std::vector<uint8_t> out;
                pkg.read(en, out);
                records++;
            }
        }
        dbpf::IndexInfo info;
        if (dbpf::index_info(e.data(), e.n, info) && info.offset <= e.n && info.size <= e.n - info.offset) {
            std::vector<dbpf::Entry> entries;
            dbpf::parse_index(e.data() + info.offset, info.size, info, entries);
        }
        std::vector<uint32_t> inst;
        dbpf::find_keys(copy, 0x2B978C46u, 0x40626200u, inst);
        std::string a, n;
        dbpf::metadata_names(copy, a, n);
    }
    printf("  %d packages (%d loaded, %d records read)\n", iters, loaded, records);
}


// ---------------------------------------------------------------- the session report (BUG-0767)
// a guest's report zip and its messages come from another player's PC: the content check and the host's round
static void fuzz_sreport(uint64_t seed, int iters)
{
    printf("session report (check_zip, the host's round)\n");
    namespace sr = net::sreport;
    Rng R(seed);
    int passed = 0;
    for (int i = 0; i < iters; i++) {
        std::vector<uint8_t> z;
        sr::ZipOut o;
        o.out = [&z](const uint8_t* p, size_t n) {
            z.insert(z.end(), p, p + n);
            return true;
        };
        const char* names[] = {"README.txt", "logs/sporekit.log", "report-1.txt", "settings/coop.ini", "shots/a.jpg"};
        int k = 1 + (int)R.below(5);
        for (int j = 0; j < k; j++) {
            std::string d = R.str(300);
            o.add(names[j], (const uint8_t*)d.data(), d.size());
        }
        o.finish();
        if (i % 4 != 0)
            z = mutate(R, z);
        Exact e(z);
        std::string why;
        passed += sr::check_zip(e.data(), e.n, &why);
        // the same bytes through a round, in random pieces and kinds
        sr::Round r;
        r.id = 1;
        sr::Guest g;
        g.id = 1;
        g.name = "x";
        r.guests.push_back(g);
        r.on_answer(1, sr::Answer{1, 1, (uint32_t)(R.below(3) ? e.n : R.below(1u << 26))}, 1);
        for (size_t off = 0; off < e.n;) {
            sr::Piece p;
            p.round = 1;
            p.offset = (uint32_t)(R.below(10) ? off : R.below(e.n + 10));
            p.n = (uint16_t)std::min<size_t>(1 + R.below(sr::kChunkBytes), e.n - off);
            p.data = e.data() + off;
            r.on_piece(1, p, 2);
            off += p.n;
        }
        r.on_done(1, sr::Done{1, R.below(2) ? sr::crc32(e.data(), e.n) : (uint32_t)R.next()}, 3);
        if (r.guests[0].st == sr::State::Sent && !sr::check_zip(r.guests[0].data.data(), r.guests[0].data.size(), &why))
            CHECK(false, "sreport: a sent report that does not pass the check%s", "");
    }
    printf("  %d archives (%d passed the check)\n", iters, passed);
}

// ---------------------------------------------------------------- part descriptions (BUG-0559)
// a part's property list comes from the other player (the part this game lacks): parse + nearest
static void fuzz_partprops(uint64_t seed, int iters)
{
    printf("part descriptions (partprops::parse, nearest)\n");
    Rng R(seed);
    std::vector<std::vector<uint8_t>> corpus;
    auto be = [](std::vector<uint8_t>& d, uint32_t v, int n) {
        for (int i = n - 1; i >= 0; i--)
            d.push_back((uint8_t)(v >> (8 * i)));
    };
    for (int c = 0; c < 8; c++) { // valid lists: a role, abilities, a cost, a string, a box
        std::vector<uint8_t> d;
        be(d, 5, 4);
        be(d, 0xB00F0FE9 + c, 4), be(d, 0x01, 2), be(d, 0, 2), d.push_back(1);
        be(d, 0xB1C3E5B5, 4), be(d, 0x09, 2), be(d, 0, 2), be(d, (uint32_t)c, 4);
        be(d, 0x02166464, 4), be(d, 0x09, 2), be(d, 0, 2), be(d, 25u * c, 4);
        be(d, 0x04EBB27E, 4), be(d, 0x13, 2), be(d, 0x0D, 2), be(d, 2, 4), be(d, 0x61006200, 4);
        be(d, 0x1CBB2F62, 4), be(d, 0x39, 2), be(d, 0x1C, 2), be(d, 1, 4), be(d, 24, 4);
        for (int k = 0; k < 6; k++)
            be(d, 0x3DCCCCCD ^ (k < 3 ? 0x80000000u : 0), 4); // +-0.1 (bytes as they come)
        corpus.push_back(d);
    }
    std::vector<partprops::Part> have;
    int ok = 0;
    for (int i = 0; i < iters; i++) {
        auto m = R.below(4) ? mutate(R, corpus[R.below((uint32_t)corpus.size())]) : corpus[R.below((uint32_t)corpus.size())];
        Exact e(m);
        partprops::Part p;
        if (partprops::parse(e.data(), e.n, R.next() & 0xFFFFFFFF, p)) {
            ok++;
            (void)p.size();
            if (have.size() < 64)
                have.push_back(p);
            (void)partprops::nearest(p, have);
        }
    }
    printf("  %d lists (%d parsed)\n", iters, ok);
}

// ---------------------------------------------------------------- update pack, release JSON
static void fuzz_pack(uint64_t seed, int iters)
{
    printf("update pack and release JSON\n");
    Rng R(seed);
    std::vector<std::vector<uint8_t>> corpus;
    for (int i = 0; i < 8; i++) {
        upd::Pack p;
        p.version = "0." + std::to_string(R.below(20)) + ".1";
        for (int n = 1 + (int)R.below(4), k = 0; k < n; k++) {
            upd::PackFile f;
            f.path = k == 0 ? "SporebinEP1/mods/coop.dll" : "SporebinEP1/mods/x" + std::to_string(k) + ".ini";
            f.flags = R.below(2);
            f.data.resize(R.below(200));
            for (auto& b : f.data)
                b = R.u8();
            p.files.push_back(f);
        }
        auto b = upd::write_pack(p);
        upd::Pack q;
        std::string err;
        CHECK(upd::parse_pack(b, q, err) && q.files.size() == p.files.size(), "pack round trip: %s", err.c_str());
        corpus.push_back(b);
    }
    int ok = 0;
    for (int i = 0; i < iters; i++) {
        auto m = mutate(R, corpus[R.below((uint32_t)corpus.size())]);
        upd::Pack q;
        std::string err;
        ok += upd::parse_pack(m, q, err);
    }
    std::string json = R"({"tag_name":"v0.7.3","html_url":"https://example.invalid/r","assets":[)"
                       R"({"name":"SporeCoop-0.7.3.pack","browser_download_url":"https://example.invalid/p"},)"
                       R"({"name":"SHA256SUMS.txt","browser_download_url":"https://example.invalid/s"}]})";
    for (int i = 0; i < iters; i++) {
        auto m = mutate(R, std::vector<uint8_t>(json.begin(), json.end()));
        std::string s(m.begin(), m.end());
        upd::Release rel;
        upd::parse_release(s, rel);
        std::vector<upd::Release> rels;
        upd::parse_releases("[" + s + "]", rels);
        upd::parse_releases_atom("https://github.com/WoodyWizard/SporeCoop/releases/latest", s, rels);
        upd::sums_lookup(s, "SporeCoop-0.7.3.pack");
        upd::compare_versions(std::string(m.begin(), m.begin() + (long)std::min<size_t>(m.size(), 12)), "0.7.3");
    }
    printf("  %d packs (%d accepted), %d JSON answers\n", iters, ok, iters);
}

// ---------------------------------------------------------------- Connection::on_packet
static void fuzz_connection(uint64_t seed, int iters)
{
    printf("random datagrams into Connection::on_packet\n");
    Rng R(seed);
    // valid packets of a real sender, then mutated
    Connection tx;
    tx.conn_id = 0x1234567;
    std::vector<std::vector<uint8_t>> corpus;
    std::vector<uint8_t> pkt;
    for (int i = 0; i < 200; i++) {
        for (int n = (int)R.below(6), k = 0; k < n; k++) {
            Writer w;
            for (int b = (int)R.below(R.below(8) ? 40 : 1100); b > 0; b--)
                w.u8(R.u8());
            if (R.below(2))
                tx.send_reliable((uint8_t)R.below(60), w);
            else
                tx.send_unreliable((uint8_t)R.below(60), w);
        }
        if (tx.build_packet(1000 + i * 300, pkt))
            corpus.push_back(pkt);
    }
    int accepted = 0, delivered = 0;
    Connection rx;
    rx.conn_id = tx.conn_id;
    for (int i = 0; i < iters; i++) {
        std::vector<uint8_t> m;
        if (R.below(10) == 0) { // garbage after a valid header prefix
            m.assign(corpus[0].begin(), corpus[0].begin() + 10);
            for (int b = (int)R.below(1300); b > 0; b--)
                m.push_back(R.u8());
        } else
            m = mutate(R, corpus[R.below((uint32_t)corpus.size())]);
        Exact e(m);
        bool ok = rx.on_packet(e.data(), e.n, 5000 + i, [&](uint8_t, Reader& r) {
            // a handler reads the whole payload (ASan checks the bytes are there: inside the datagram,
            // or a copy of an out-of-order or joined reliable message), never more than a message holds
            CHECK(r.left() <= kMaxReliable, "payload of %zu bytes", r.left());
            std::vector<uint8_t> sink(r.left());
            r.raw(sink.data(), sink.size());
            delivered++;
        });
        accepted += ok;
        if (R.below(16) == 0)
            rx.build_packet(5000 + i, pkt);
        if (R.below(500) == 0) { // a fresh receiver now and then (state builds up otherwise)
            rx = Connection();
            rx.conn_id = tx.conn_id;
        }
    }
    printf("  %d datagrams (%d accepted, %d messages delivered)\n", iters, accepted, delivered);
}

// ---------------------------------------------------------------- Sessions over a fake transport
static uint32_t g_clock = 1000;
static uint32_t fake_clock() { return g_clock; }

struct FakeTransport : Transport {
    std::deque<std::pair<Endpoint, std::vector<uint8_t>>> in;
    std::vector<std::vector<uint8_t>> out;
    uint16_t port = 0;
    bool open(uint16_t p, std::string*) override { port = p ? p : 50000; return true; }
    void close() override {}
    bool send_to(const Endpoint&, const void* d, size_t n) override
    {
        out.emplace_back((const uint8_t*)d, (const uint8_t*)d + n);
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
};

// a datagram of `conn` carrying the given messages (type, reliable, rel_id, payload)
struct Msg {
    uint8_t type;
    bool rel;
    uint16_t rel_id;
    std::vector<uint8_t> payload;
};
static std::vector<uint8_t> datagram(uint32_t conn, uint16_t seq, const std::vector<Msg>& msgs)
{
    Writer w;
    w.u32(kMagic); w.u16(kProtoVersion); w.u32(conn); w.u16(seq); w.u16(0);
    uint64_t z = 0;
    w.raw(&z, 8); w.raw(&z, 8);
    w.u8((uint8_t)msgs.size());
    for (auto& m : msgs) {
        w.u8(m.type); w.u8(m.rel); w.u16((uint16_t)m.payload.size());
        if (m.rel) w.u16(m.rel_id);
        w.raw(m.payload.data(), m.payload.size());
    }
    return w.data;
}

// random messages of the session's own types (and others) with random payloads: what the session
// layer parses itself (HELLO, WELCOME, REJECT, JOIN, LEAVE, STATE, CHAT, PING, BYE, ANIM)
static Msg random_msg(Rng& R, uint16_t& rel)
{
    static const uint8_t types[] = {MSG_HELLO, MSG_WELCOME, MSG_REJECT, MSG_PLAYER_JOIN, MSG_PLAYER_LEAVE,
                                    MSG_PLAYER_STATE, MSG_CHAT, MSG_PING, MSG_PONG, MSG_ANIM, 99};
    Msg m;
    m.type = types[R.below(sizeof types)];
    m.rel = R.below(4) != 0;
    m.rel_id = R.below(8) ? rel++ : R.u16();
    Writer w;
    switch (m.type) {
    case MSG_HELLO: { Hello h; h.name = R.str(20); h.proto = R.below(4) ? kProtoVersion : R.u16(); h.write(w); break; }
    case MSG_WELCOME: {
        Welcome wl; wl.your_id = R.u8();
        for (int n = (int)R.below(6), i = 0; i < n; i++) wl.players.push_back({R.u8(), R.str(10)});
        wl.write(w); break;
    }
    case MSG_PLAYER_JOIN: { PlayerJoin j; j.p = {R.u8(), R.str(10)}; j.write(w); break; }
    case MSG_PLAYER_LEAVE: { PlayerLeave l; l.id = R.u8(); l.write(w); break; }
    default: for (int n = (int)R.below(60); n > 0; n--) w.u8(R.u8());
    }
    m.payload = w.data;
    if (R.below(3) == 0)
        m.payload = mutate(R, m.payload);
    return m;
}

static void fuzz_session(uint64_t seed, int iters)
{
    printf("random datagrams into a host and a guest Session\n");
    Rng R(seed);
    int joins = 0, leaves = 0, peak = 0;
    for (int role = 0; role < 2; role++) {
        FakeTransport tr;
        Session s;
        s.set_transport(&tr);
        s.clock = fake_clock;
        s.timeout_ms = 3000;
        std::string err;
        s.cb.player_join = [&](const PlayerInfo&) { joins++; };
        s.cb.player_leave = [&](uint8_t, uint8_t) { leaves++; };
        std::vector<uint32_t> conns = {1, 2, 3, 4};
        std::vector<uint16_t> rel(64, 0), seq(64, 0);
        auto start = [&] {
            if (role == 0)
                CHECK(s.host(kDefaultPort, "host", err), "host: %s", err.c_str());
            else
                CHECK(s.join("127.0.0.1", "guest", err), "join: %s", err.c_str());
        };
        start();
        uint32_t guest_conn = 0;
        for (int i = 0; i < iters; i++) {
            g_clock += R.below(50);
            if (s.role() == Role::None) { // a guest left (BYE, REJECT, timeout): again
                start();
                tr.out.clear();
            }
            if (role == 1 && tr.out.size() && Connection::looks_valid(tr.out[0].data(), tr.out[0].size()))
                guest_conn = Connection::peek_conn(tr.out[0].data(), tr.out[0].size());
            int k = (int)R.below((uint32_t)conns.size());
            uint32_t conn = role == 1 ? (R.below(8) ? guest_conn : R.u32()) : (R.below(16) ? conns[k] : R.u32());
            Endpoint from{0x0100007F, (uint16_t)(role == 1 ? kDefaultPort : 40000 + k)};
            if (R.below(10) == 0)
                from.port = (uint16_t)(40000 + R.below(20));
            std::vector<Msg> msgs;
            for (int n = (int)R.below(4); n > 0; n--)
                msgs.push_back(random_msg(R, rel[k + 4 * role]));
            auto d = datagram(conn, seq[k]++, msgs);
            if (R.below(4) == 0)
                d = mutate(R, d);
            if (R.below(50) == 0) { // a LAN discovery query
                d.assign(6, 0);
                uint32_t q = kDiscoverQuery;
                memcpy(d.data(), &q, 4);
            }
            tr.in.emplace_back(from, d);
            s.update();
            peak = std::max(peak, (int)s.peer_count());
            CHECK(s.peer_count() <= 17, "%zu peers", s.peer_count());
            CHECK(s.players().size() <= 64, "%zu players", s.players().size());
            tr.out.clear();
        }
        s.leave("end");
    }
    printf("  %d datagrams each, joins=%d leaves=%d, peak peers=%d\n", iters, joins, leaves, peak);
}

// ---------------------------------------------------------------- game module payloads (mods/coop/wire, C6)
// every struct of a wire header: round trips, every strict prefix below its base rejected, mutations; one block per
// header, in kind order. kWireDecoders is the same list for the libFuzzer build (its first byte 12: the second byte
// picks the struct).
template <class T> static bool wire_dec(Reader& r) { T x; return x.read(r); }
using WireDec = bool (*)(Reader&);
// MSG_FIELDS (fields_wire.h) as one packet: encode()'s bytes for a batch that fits one, decode() reads them
struct FieldsPacket {
    fields_wire::Batch b;
    void write(Writer& w) const
    {
        w.u8(b.kind);
        w.u8((uint8_t)b.fids.size());
        for (uint8_t f : b.fids)
            w.u8(f);
        w.u16((uint16_t)b.ids.size());
        for (size_t j = 0; j < b.ids.size(); j++) {
            w.u16(b.ids[j]);
            for (size_t k = 0; k < b.fids.size(); k++)
                w.f32(b.vals[j * b.fids.size() + k]);
        }
    }
    bool read(Reader& r) { return fields_wire::decode(r, b); }
};

struct RivalsFactionHdr {
    ::rivals::Stage stage = ::rivals::Stage::Cell;
    uint8_t subkind = 1;
    void write(net::Writer& w) const { wire::rivals_faction::write_header(w, stage, subkind); }
    bool read(net::Reader& r) { return wire::rivals_faction::read_header(r, stage, subkind); }
};

[[maybe_unused]] static const WireDec kWireDecoders[] = {
    // wire/space_map.h
    wire_dec<wire::space_map::Roster>, wire_dec<wire::space_map::RosterReq>, wire_dec<wire::space_map::Kept>,
    wire_dec<wire::space_map::KeptDone>, wire_dec<wire::space_map::ColonyPart>,
    +[](Reader& r) -> bool {
        std::vector<uint8_t> d(r.cur(), r.cur() + r.left());
        r.skip(r.left());
        std::vector<wire::space_map::City> v;
        return wire::space_map::get_cities(d, v);
    },
    // wire/space_trade.h
    wire_dec<wire::space_trade::Tool>, wire_dec<wire::space_trade::ToolAck>, wire_dec<wire::space_trade::Sell>,
    wire_dec<wire::space_trade::SellAck>, wire_dec<wire::space_trade::Offer>, wire_dec<wire::space_trade::OfferAck>,
    wire_dec<wire::space_trade::OfferCancel>, wire_dec<wire::space_trade::InvMsg>, wire_dec<wire::space_trade::InvKept>,
    wire_dec<wire::space_trade::InvDone>,
    // wire/space_badges.h
    wire_dec<wire::space_badges::Table>, wire_dec<wire::space_badges::Kept>, wire_dec<wire::space_badges::Done>,
    // wire/space_rivalry.h
    wire_dec<wire::space_rivalry::State>, wire_dec<wire::space_rivalry::Req>, wire_dec<wire::space_rivalry::Event>,
    wire_dec<wire::space_rivalry::Hit>, wire_dec<wire::space_rivalry::Money>, wire_dec<wire::space_rivalry::MergeFix>,
    wire_dec<wire::space_rivalry::Ask>, wire_dec<wire::space_rivalry::Set>,
    // wire/space_core.h
    wire_dec<wire::space_core::Down>, wire_dec<wire::space_core::Raid>, wire_dec<wire::space_core::Mission>,
    wire_dec<wire::space_core::Terra>, wire_dec<wire::space_core::Gift>, wire_dec<wire::space_core::Sculpt>,
    wire_dec<wire::space_core::Colour>, wire_dec<wire::space_core::AdvMission>, wire_dec<wire::space_core::MissionClaim>,
    // wire/space_contracts.h
    wire_dec<wire::space_contracts::State>, wire_dec<wire::space_contracts::Accept>, wire_dec<wire::space_contracts::Result>,
    // wire/space_diplomacy.h
    wire_dec<wire::space_diplomacy::Event>, wire_dec<wire::space_diplomacy::State>, wire_dec<wire::space_diplomacy::Snap>,
    wire_dec<wire::space_diplomacy::Contact>, wire_dec<wire::space_diplomacy::Tribute>,
    // wire/space_finale.h
    wire_dec<wire::space_finale::State>,
    // wire/space_allies.h
    wire_dec<wire::space_allies::Raids>, wire_dec<wire::space_allies::Defended>,
    wire_dec<wire::space_allies::PlaceColony>,
    // wire/space_planets.h
    wire_dec<wire::space_planets::Spice>, wire_dec<wire::space_planets::SpiceTaken>, wire_dec<wire::space_planets::StarGen>,
    wire_dec<wire::space_planets::StarSpecies>, wire_dec<wire::space_planets::SolarOrbits>,
    // wire/space_eco.h
    wire_dec<wire::space_eco::Eco>,
    // wire/space_ufo.h (BUG-1288)
    wire_dec<wire::space_ufo::LeadState>, wire_dec<wire::space_ufo::LeadHit>, wire_dec<wire::space_ufo::LeadDamage>,
    wire_dec<wire::space_ufo::Leads>,
    // wire/shared_res.h, fields_wire.h
    wire_dec<wire::shared_res::Res>, wire_dec<wire::shared_res::ResAdd>, wire_dec<FieldsPacket>,
    // wire/history.h (MSG_PLAYER_HISTORY, WP-H1)
    wire_dec<wire::history::Record>, wire_dec<wire::history::Cell>, wire_dec<wire::history::Pick>,
    // wire/adventure.h (MSG_ADVENTURE, WP-A of 0.7.99 + BUG-1607)
    wire_dec<wire::adventure::Hello>, wire_dec<wire::adventure::Welcome>, wire_dec<wire::adventure::Propose>,
    wire_dec<wire::adventure::Commit>, wire_dec<wire::adventure::ActChange>, wire_dec<wire::adventure::Outcome>,
    wire_dec<wire::adventure::Death>, wire_dec<wire::adventure::Hit>, wire_dec<wire::adventure::ActorBatch>,
    wire_dec<wire::adventure::HostAdventure>, wire_dec<wire::adventure::ActorAnimBatch>,
    // wire/rivals.h (MSG_RIVALS, WP-R1 of 0.8.0) & wire/rivals_faction.h (MSG_RIVALS_FACTION)
    wire_dec<wire::rivals::Snapshot>, wire_dec<wire::rivals::RelReq>, wire_dec<wire::rivals::InfReq>,
    wire_dec<wire::rivals::DraftReq>, wire_dec<wire::rivals::Event>, wire_dec<RivalsFactionHdr>,
    // wire/tribe_anim.h (MSG_TRIBE_ANIM, BUG-1160)
    wire_dec<wire::tribe_anim::Wait>, wire_dec<wire::tribe_anim::Air>, wire_dec<wire::tribe_anim::Hold>,
    // wire/creature_social.h & wire/tribe_cmd.h (BUG-1999)
    wire_dec<wire::creature_social::Engage>, wire_dec<wire::creature_social::Cancel>, wire_dec<wire::creature_social::Act>,
    wire_dec<wire::creature_social::Prompt>, wire_dec<wire::creature_social::Progress>, wire_dec<wire::creature_social::Result>,
    wire_dec<wire::tribe_cmd::Command>,
    // wire/adv_editor.h (MSG_ADV_EDITOR, WP-AE of 0.8.0)
    wire_dec<wire::adv_editor::HelloSync>, wire_dec<wire::adv_editor::SnapshotChunk>, wire_dec<wire::adv_editor::OpReq>,
    wire_dec<wire::adv_editor::OpApplied>, wire_dec<wire::adv_editor::LeaseMsg>, wire_dec<wire::adv_editor::DragPreview>,
    wire_dec<wire::adv_editor::OpReject>,
    // v0.8.7 GA Play & Editor extended codecs (adventure_logic.h, BUG-1702)
    wire_dec<adventure::ext::Presence>, wire_dec<adventure::ext::LeaderInfo>, wire_dec<adventure::ext::RelayEnvelope>,
    wire_dec<adventure::ext::ProposeDelta>, wire_dec<adventure::ext::Uncredit>, wire_dec<adventure::ext::DeathDelta>,
    wire_dec<adventure::ext::PropEvent>, wire_dec<adventure::ext::AbilityFx>, wire_dec<adventure::ext::TimeSync>,
    wire_dec<adventure::ext::VehicleSample>, wire_dec<adventure::ext::VehicleBatch>,
    wire_dec<adventure::ext::PartyLifeMsg>,
    wire_dec<adv_editor_ext::EdPresence>, wire_dec<adv_editor_ext::EdLeader>, wire_dec<adv_editor_ext::BlobChunk>,
    wire_dec<adv_editor_ext::TestPlayMsg>,
    // v0.8.7 Civ/Space planner, ornaments, comm actions & Rivals codecs (BUG-1702)
    +[](Reader& r) -> bool { civlogic::SpacePlannerSyncMsg x; return civlogic::read_space_planner_sync(r, x); },
    +[](Reader& r) -> bool { civ_rivals_logic::PlannerSyncMsg x; return civ_rivals_logic::read_planner_sync(r, x); },
    +[](Reader& r) -> bool { std::array<civ_rivals_logic::PlayerNation, civ_rivals_logic::kMaxPlayers> x{}; return civ_rivals_logic::read_assign(r, x); },
    +[](Reader& r) -> bool { uint8_t p = 0; std::vector<std::pair<uint32_t, float>> rows; return civ_rivals_logic::read_npc_rels(r, p, rows); },
    +[](Reader& r) -> bool { civ_rivals_logic::GiftMsg x; return civ_rivals_logic::read_gift(r, x); },
    +[](Reader& r) -> bool { civ_rivals_logic::DraftApplyMsg x; return civ_rivals_logic::read_draft_apply(r, x); },
    +[](Reader& r) -> bool { civ_rivals_logic::DiploGiftMsg x; return civ_rivals_logic::read_diplo_gift(r, x); },
    +[](Reader& r) -> bool { civ_rivals_logic::SpecPickMsg x; return civ_rivals_logic::read_spec_pick(r, x); },
    +[](Reader& r) -> bool { civ_rivals_logic::DiploSpendMsg x; return civ_rivals_logic::read_diplo_spend(r, x); },
    +[](Reader& r) -> bool { civ_rivals_logic::SwAckMsg x; return civ_rivals_logic::read_sw_ack(r, x); },
    +[](Reader& r) -> bool { civ_rivals_logic::PieActionMsg x; return civ_rivals_logic::read_pie_action(r, x); },
    +[](Reader& r) -> bool { civ_rivals_logic::CommActionMsg x; return civ_rivals_logic::read_comm_action(r, x); },
    +[](Reader& r) -> bool { civ_rivals_logic::TradePromptMsg x; return civ_rivals_logic::read_trade_prompt(r, x); },
    +[](Reader& r) -> bool { civ_rivals_logic::NationMemory x; return civ_rivals_logic::read_saved_nations(r, x); },
    // v0.8.7 Tribe Rivals, Cell Rivals, Creature Rivals codecs (BUG-1702)
    +[](Reader& r) -> bool { uint32_t rev = 0; std::vector<tribe_rivals::AssignEntry> x; return tribe_rivals::read_assign(r, rev, x); },
    +[](Reader& r) -> bool { uint8_t p = 0; std::vector<tribe_rivals::NpcRelEntry> x; return tribe_rivals::read_npc_rels(r, p, x); },
    +[](Reader& r) -> bool { tribe_rivals::GiftMsg x; return tribe_rivals::read_gift(r, x); },
    +[](Reader& r) -> bool { tribe_rivals::PvpHitMsg x; return tribe_rivals::read_pvp_hit(r, x); },
    +[](Reader& r) -> bool { tribe_rivals::DraftApplyMsg x; return tribe_rivals::read_draft_apply(r, x); },
    +[](Reader& r) -> bool { tribe_rivals::FoodSyncMsg x; return tribe_rivals::read_food_sync(r, x); },
    +[](Reader& r) -> bool { cell_rivals_logic::ProgressMsg x; return cell_rivals_logic::read_progress(r, x); },
    +[](Reader& r) -> bool { cell_rivals_logic::PvpHitMsg x; return cell_rivals_logic::read_pvp_hit(r, x); },
    +[](Reader& r) -> bool { cell_rivals_logic::PvpKillMsg x; return cell_rivals_logic::read_pvp_kill(r, x); },
    +[](Reader& r) -> bool { cell_rivals_logic::DraftApplyMsg x; return cell_rivals_logic::read_draft_apply(r, x); },
    +[](Reader& r) -> bool { cell_rivals_logic::FoodRollbackMsg x; return cell_rivals_logic::read_food_rollback(r, x); },
    +[](Reader& r) -> bool { cell_rivals_logic::RestoreProgressMsg x; return cell_rivals_logic::read_restore_progress(r, x); },
    +[](Reader& r) -> bool { uint32_t d = 0; return cell_rivals_logic::read_payout_ack(r, d); },
    +[](Reader& r) -> bool { float c = 0; uint32_t s = 0; return creature_rivals_logic::read_charge_dna(r, c, s); },
    +[](Reader& r) -> bool { uint32_t s = 0; float d = 0; return creature_rivals_logic::read_charge_dna_ack(r, s, d); },
    +[](Reader& r) -> bool { std::vector<creature_rivals_logic::AssignEntry> x; return creature_rivals_logic::read_assign(r, x); },
    +[](Reader& r) -> bool { std::vector<creature_rivals_logic::SpeciesEntry> x; return creature_rivals_logic::read_npc_rels(r, x); },
    +[](Reader& r) -> bool { creature_rivals_logic::ProgressMsg x; return creature_rivals_logic::read_progress(r, x); },
    +[](Reader& r) -> bool { creature_rivals_logic::DraftApplyMsg x; return creature_rivals_logic::read_draft_apply(r, x); },
    +[](Reader& r) -> bool { creature_rivals_logic::PvpHitMsg x; return creature_rivals_logic::read_pvp_hit(r, x); },
    // PRB-10: v0.8.12 and core portable wire decoders
    +[](Reader& r) -> bool {
        std::vector<uint8_t> d(r.cur(), r.cur() + r.left());
        r.skip(r.left());
        std::vector<wire::space_map::City> v;
        std::vector<spaceallies::CityExtra> ex;
        return spaceallies::get_cities_v2(d, v, ex);
    },
    wire_dec<world_resume::WorldDone>,
    wire_dec<wire::dna::Total>,
    +[](Reader& r) -> bool { return dna_own::Tail::read(r).has; },
    +[](Reader& r) -> bool { own_progress::Values v; return own_progress::read_values(r, v); },
    +[](Reader& r) -> bool { bool a = false; std::vector<own_progress::Player> p; return own_progress::read_table(r, a, p); },
    +[](Reader& r) -> bool { revive::Verdict v; return revive::read_verdict(r, v); },
    +[](Reader& r) -> bool { std::vector<revive::Line> l; return revive::read_lines(r, l); },
    +[](Reader& r) -> bool { settings::Values g; bool s[settings::kCount]{}; bool st = false; return settings::read_msg(r, g, s, st); },
    +[](Reader& r) -> bool { findx::Colors c; return findx::read_table(r, c); },
    +[](Reader& r) -> bool { civlogic::GeyserCaptureRow row; return civlogic::read_geyser_capture_row(r, row); },
    +[](Reader& r) -> bool { civlogic::NpcCommAlertMsg msg; return civlogic::read_npc_comm_alert(r, msg); },
    +[](Reader& r) -> bool { cell_rivals_logic::CellCarryoverMsg m; return cell_rivals_logic::read_cell_carryover(r, m); },
    +[](Reader& r) -> bool { int32_t d = 0; return cell_rivals_logic::read_cell_carryover_ack(r, d); },
    +[](Reader& r) -> bool { adventure::OutcomeFailDetail d; adventure::read_outcome_fail_tail(r, 6u, d); return d.has_reason; },
    wire_dec<adv_editor_ext::AdventureMeta>,
    +[](Reader& r) -> bool { adv_editor::OpExtra ex; adv_editor::read_op_extra_tail(r, ex); return ex.has_elevation || ex.clone_src_uid != 0; },
    +[](Reader& r) -> bool { float e = 0.f; bool h = false; adv_editor::read_preview_elevation_tail(r, e, h); return h; },
    +[](Reader& r) -> bool {
        uint8_t n = r.u8();
        if (!r.ok() || n == 0 || n > wire::adv_editor::kMaxMarkersPerChunk)
            return false;
        std::vector<float> el;
        adv_editor::read_snapshot_elevations_tail(r, n, el);
        return !el.empty();
    },
    // net/wire/mods.h (Family 11: MSG_MOD_MANIFEST 83, MSG_MOD_NET 84, MSG_MOD_SYNC 85, MSG_MOD_BLOB 86 + sync v1.1 payloads)
    wire_dec<wire::mods::ModManifestMsg>, wire_dec<wire::mods::ModNetPacket>, wire_dec<wire::mods::ModSyncMsg>,
    wire_dec<wire::mods::ModBlobMsg>, wire_dec<wire::mods::PuppetExtPayload>,
    wire_dec<wire::mods::WorldObjectPayload>, wire_dec<wire::mods::CreationSidecarPayload>,
};

// fuzz_struct with a rule per prefix length instead of one base length (MSG_RES: the head alone is an older host's
// message, a cut ack list is refused, a cut cause list is read)
template <class T>
static void fuzz_struct_px(const char* name, Rng& R, int iters, const std::function<T(Rng&)>& gen,
                           const std::function<bool(const T&, size_t)>& prefix_ok)
{
    CodecStats st;
    std::vector<std::vector<uint8_t>> corpus;
    for (int i = 0; i < 64; i++) {
        T x = gen(R);
        auto b = enc(x);
        Exact e(b);
        Reader r(e.data(), e.n);
        T y;
        CHECK(y.read(r), "%s: a valid encoding (%zu bytes) is rejected", name, b.size());
        CHECK(r.left() == 0, "%s: %zu bytes left after reading", name, r.left());
        CHECK(enc(y) == b, "%s: re-encoding differs", name);
        st.roundtrips++;
        for (size_t k = 0; k < b.size(); k++) {
            std::vector<uint8_t> pre(b.begin(), b.begin() + (long)k);
            Exact ep(pre);
            Reader rp(ep.data(), ep.n);
            T z;
            bool ok = z.read(rp);
            CHECK(ok == prefix_ok(x, k), "%s: prefix %zu/%zu %s", name, k, b.size(), ok ? "accepted" : "rejected");
            st.prefixes++;
        }
        corpus.push_back(b);
    }
    for (int i = 0; i < iters; i++) {
        auto m = mutate(R, corpus[R.below((uint32_t)corpus.size())]);
        Exact e(m);
        Reader r(e.data(), e.n);
        T y;
        st.mutations++;
        if (!y.read(r))
            continue;
        st.accepted++;
        auto b = enc(y);
        Exact e2(b);
        Reader r2(e2.data(), e2.n);
        T z;
        CHECK(z.read(r2) && enc(z) == b, "%s: accepted mutation does not round trip", name);
    }
    printf("  %-14s %3d round trips, %5d prefixes, %6d mutations (%d accepted)\n", name, st.roundtrips, st.prefixes,
           st.mutations, st.accepted);
}

static wire::Key3 key3(Rng& R)
{
    wire::Key3 k;
    for (auto& x : k.v)
        x = R.below(4) ? R.u32() : 0;
    return k;
}
static double f64(Rng& R) { return (double)((int)R.below(2000001) - 1000000) / 8.0; }

// the structs of wire/space_core.h, space_contracts.h, space_diplomacy.h, space_finale.h, space_allies.h,
// space_planets.h, shared_res.h and MSG_FIELDS
static void fuzz_wire_modules(Rng& R, int iters)
{
    namespace c = wire::space_core;
    fuzz_struct<c::Down>("core Down", R, iters, [](Rng& R) { return c::Down{R.u8(), R.u8()}; });
    fuzz_struct<c::Raid>("core Raid", R, iters, [](Rng& R) { return c::Raid{R.u32(), R.u8()}; });
    fuzz_struct<c::Mission>("core Mission", R, iters, [](Rng& R) {
        c::Mission m; m.reward = R.f32();
        for (int n = (int)R.below(R.below(8) ? 9 : 40), i = 0; i < n; i++) m.tools.push_back(key3(R));
        if (R.below(2))
            m.mission_id = R.u32();
        if (R.below(2)) {
            m.owner_pol = R.u32();
            m.source_planet = R.u32();
            m.mission_flags = R.u32();
        }
        return m;
    }, [](const c::Mission& m) { return (size_t)5 + 12 * m.tools.size(); });
    fuzz_struct<c::Terra>("core Terra", R, iters, [](Rng& R) { return c::Terra{R.u32(), {R.f32(), R.f32(), R.f32()}}; });
    fuzz_struct<c::Gift>("core Gift", R, iters, [](Rng& R) { return c::Gift{R.u8(), key3(R), (int32_t)R.below(1200) - 100}; });
    fuzz_struct<c::Sculpt>("core Sculpt", R, iters, [](Rng& R) {
        c::Sculpt s; s.place = R.u32(); s.effect = R.u32();
        for (auto& b : s.xf) b = R.u8();
        return s;
    });
    fuzz_struct<c::Colour>("core Colour", R, iters, [](Rng& R) { return c::Colour{R.u32(), R.u32(), R.u32(), R.u32()}; });
    fuzz_struct<c::AdvMission>("core AdvMission", R, iters, [](Rng& R) {
        return c::AdvMission{R.u32() | 1u, R.u32(), R.u32(), R.u32() | 1u, R.u32() | 1u};
    });
    fuzz_struct<c::MissionClaim>("core MissionClaim", R, iters, [](Rng& R) {
        return c::MissionClaim{R.u32() | 1u, R.u32() | 1u, R.u32(), (uint8_t)R.below(2)};
    });

    namespace k = wire::space_contracts;
    fuzz_struct<k::State>("contracts State", R, iters, [](Rng& R) {
        k::State s; s.id = R.u32(); s.type = (uint8_t)R.below(3); s.state = R.u8(); s.reason = R.u8(); s.needed = R.u8();
        s.money = R.u32(); s.tool = R.u32(); s.secs = R.u32();
        for (int n = (int)R.below(5), i = 0; i < n; i++) s.crew.push_back(R.u8());
        for (int n = (int)R.below(17) + (s.type == k::kTypeArmada), i = 0; i < n && i < 16; i++)
            s.targets.push_back({R.u32(), R.u8(), R.u32()});
        s.wave = R.u8(); s.waves = R.u8(); s.left = R.u8(); s.up = R.u8();
        return s;
    });
    fuzz_struct<k::Accept>("contracts Accept", R, iters, [](Rng& R) { return k::Accept{R.u32()}; });
    fuzz_struct<k::Result>("contracts Result", R, iters, [](Rng& R) {
        k::Result x{R.u32(), R.u8(), R.u8(), R.u32(), R.u32(), R.u8(), {}};
        for (int n = (int)R.below(5), i = 0; i < n; i++) x.crew.push_back(R.u8());
        return x;
    });

    namespace d = wire::space_diplomacy;
    fuzz_struct<d::Event>("diplo Event", R, iters, [](Rng& R) { return d::Event{R.u32(), R.u8(), R.u32(), R.f32(), R.str(60)}; });
    fuzz_struct<d::State>("diplo State", R, iters, [](Rng& R) { return d::State{R.u32(), R.u8(), R.u8(), R.str(60)}; });
    fuzz_struct<d::Snap>("diplo Snap", R, iters, [](Rng& R) {
        d::Snap s; s.last = R.u8(); s.reply_to = R.u8();
        for (int n = (int)R.below(6), i = 0; i < n; i++) {
            d::SnapRec h; h.npc = R.u32(); h.flags = R.u32();
            for (int m = (int)R.below(R.below(8) ? 6 : 101), j = 0; j < m; j++) h.ev.push_back({R.u32(), R.f32()});
            s.recs.push_back(std::move(h));
        }
        return s;
    });
    fuzz_struct<d::Contact>("diplo Contact", R, iters, [](Rng& R) { return d::Contact{R.u32(), R.u8(), R.str(60)}; });
    fuzz_struct<d::Tribute>("diplo Tribute", R, iters, [](Rng& R) {
        return d::Tribute{R.u32(), (uint8_t)(1 + R.below(3)), R.str(d::Tribute::kMaxName)};
    });

    namespace f = wire::space_finale;
    fuzz_struct<f::State>("finale State", R, iters, [](Rng& R) { return f::State{R.u8(), R.u8(), R.u32(), R.u32(), R.f32()}; });

    namespace a = wire::space_allies;
    fuzz_struct<a::Raids>("allies Raids", R, iters, [](Rng& R) {
        a::Raids x;
        for (int n = (int)R.below(R.below(8) ? 6 : 51), i = 0; i < n; i++) x.raids.push_back({R.u32(), R.u8()});
        return x;
    });
    fuzz_struct<a::Defended>("allies Defended", R, iters, [](Rng& R) { return a::Defended{R.u8(), R.u32()}; });
    auto fin_f32 = [](Rng& R) { return (float)((int)R.below(20001) - 10000) / 7.f; };
    fuzz_struct<a::PlaceColony>("allies PlaceColony", R, iters,
                                [&](Rng& R) { return a::PlaceColony{R.u32(), {fin_f32(R), fin_f32(R), fin_f32(R)}}; });

    namespace p = wire::space_planets;
    fuzz_struct<p::Spice>("planets Spice", R, iters, [&](Rng& R) {
        p::Spice s; s.pol = R.u32();
        for (int n = (int)R.below(R.below(8) ? 6 : 49), i = 0; i < n; i++) {
            std::vector<float> v;
            for (int m = (int)R.below(17), j = 0; j < m; j++) v.push_back(fin_f32(R));
            s.colonies.push_back({R.u32(), std::move(v)});
        }
        return s;
    });
    fuzz_struct<p::SpiceTaken>("planets Taken", R, iters, [&](Rng& R) {
        p::SpiceTaken t{R.u32(), R.u32(), {}};
        for (int m = (int)R.below(17), j = 0; j < m; j++) t.left.push_back(fin_f32(R));
        return t;
    });
    fuzz_struct<p::StarGen>("planets StarGen", R, iters, [](Rng& R) {
        return p::StarGen{R.u32(), R.u8(), {R.u32(), R.u32(), R.u32()}};
    });
    fuzz_struct<p::StarSpecies>("planets StarSpecies", R, iters, [](Rng& R) {
        wire::Key3 k = key3(R);
        if (!k.v[0] && !k.v[1] && !k.v[2])
            k.v[0] = R.u32() | 1u;
        return p::StarSpecies{R.u32() | 1u, k};
    });
    fuzz_struct<p::SolarOrbits>("planets SolarOrbits", R, iters, [](Rng& R) {
        p::SolarOrbits so;
        so.star = R.u32() | 1u;
        size_t n = R.below(p::kMaxSolarPlanets + 1);
        for (size_t i = 0; i < n; i++) {
            float x = (float)((int)R.below(20001) - 10000) / 7.f;
            float y = (float)((int)R.below(20001) - 10000) / 7.f;
            float z = (float)((int)R.below(20001) - 10000) / 7.f;
            so.planets.push_back({R.u32() | 1u, x, y, z});
        }
        return so;
    });

    namespace e = wire::space_eco;
    fuzz_struct<e::Eco>("eco Eco", R, iters, [](Rng& R) {
        e::Eco x;
        x.planet = R.u32();
        for (auto* v : {&x.plants, &x.animals})
            for (int n = (int)R.below((uint32_t)e::kMaxSpecies + 1), i = 0; i < n; i++) {
                e::Species sp;
                sp.key.v[0] = R.u32(); sp.key.v[1] = R.u32(); sp.key.v[2] = R.u32();
                for (float& f : sp.pos) f = (float)R.below(2000) - 1000.f;
                v->push_back(sp);
            }
        return x;
    });

    namespace u = wire::space_ufo; // BUG-1288 (the agy branch's cases, and K_LEADS)
    fuzz_struct<u::LeadState>("ufo LeadState", R, iters, [](Rng& R) {
        u::LeadState x;
        x.leader = (uint8_t)(1 + R.below(15));
        x.mode = R.u32();
        x.world = R.u32() | 1u;
        size_t n = 1 + R.below(R.below(8) ? 64u : (uint32_t)u::kMaxStateBody);
        x.body.resize(n);
        for (auto& b : x.body)
            b = R.u8();
        return x;
    });
    fuzz_struct<u::LeadHit>("ufo LeadHit", R, iters, [](Rng& R) {
        u::LeadHit x;
        x.leader = (uint8_t)(1 + R.below(15));
        x.mode = R.u32();
        x.world = R.u32() | 1u;
        x.shooter = (uint8_t)(1 + R.below(15));
        if (x.shooter == x.leader)
            x.shooter = (uint8_t)(x.leader + 1);
        x.ship_id = R.u16();
        x.dmg = (float)R.below(100001);
        x.type = (int32_t)R.u32();
        for (float& d : x.dir)
            d = ((float)R.below(2001) - 1000.f) / 100.f;
        return x;
    });
    fuzz_struct<u::LeadDamage>("ufo LeadDamage", R, iters, [](Rng& R) {
        u::LeadDamage x;
        x.leader = (uint8_t)(1 + R.below(15));
        x.mode = R.u32();
        x.world = R.u32() | 1u;
        x.victim = (uint8_t)(1 + R.below(15));
        if (x.victim == x.leader)
            x.victim = (uint8_t)(x.leader + 1);
        x.dmg = (float)R.below(100001);
        x.type = (int32_t)R.u32();
        for (float& d : x.dir)
            d = ((float)R.below(2001) - 1000.f) / 100.f;
        x.attacker = R.u16();
        return x;
    });
    fuzz_struct<u::Leads>("ufo Leads", R, iters, [](Rng& R) {
        u::Leads x;
        size_t n = R.below(u::kMaxLeads + 1);
        for (size_t i = 0; i < n; i++)
            x.rows.push_back({R.u32(), R.u32() | 1u, (uint8_t)(1 + R.below(15))});
        return x;
    });

    namespace s = wire::shared_res;
    fuzz_struct_px<s::Res>("shared Res", R, iters, [](Rng& R) {
        s::Res x; x.id = R.u8(); x.v = f64(R);
        x.has_acks = R.below(4) != 0;
        if (x.has_acks)
            for (int n = (int)R.below(5), i = 0; i < n; i++) x.acks.push_back({R.u8(), R.u32()});
        x.has_causes = x.has_acks && R.below(3) != 0;
        if (x.has_causes)
            for (int n = (int)R.below(17), i = 0; i < n; i++) x.causes.push_back({R.u8(), f64(R)});
        return x;
    }, [](const s::Res& x, size_t k) {
        size_t acks_end = 9 + 1 + 5 * x.acks.size();
        return k == 9 || (x.has_acks && k >= acks_end); // the head alone; the acks and any part of the causes
    });
    fuzz_struct<s::ResAdd>("shared ResAdd", R, iters, [](Rng& R) {
        s::ResAdd x{R.u8(), f64(R), R.below(4) != 0, 0};
        x.seq = x.has_seq ? R.u32() : 0;
        return x;
    }, [](const s::ResAdd&) { return (size_t)9; });

    fuzz_struct<FieldsPacket>("MSG_FIELDS", R, iters, [](Rng& R) {
        FieldsPacket p; p.b.kind = R.u8();
        for (int n = 1 + (int)R.below(fields_wire::kMaxFields), i = 0; i < n; i++) p.b.fids.push_back(R.u8());
        for (int n = (int)R.below(20), i = 0; i < n; i++) {
            p.b.ids.push_back(R.u16());
            for (size_t j = 0; j < p.b.fids.size(); j++) p.b.vals.push_back(R.f32());
        }
        return p;
    });
}

// wire/space_map.h
static void fuzz_wire_space_map(Rng& R, int iters)
{
    namespace m = wire::space_map;
    auto colony = [](Rng& R) {
        spacemap::Colony c;
        c.planet = R.u32(); c.star = c.planet & 0xFFFFFFu; c.name = R.str(64); c.star_name = R.str(64);
        for (auto& k : c.spice) k = R.u32();
        c.spice_name = R.str(32); c.cities = R.u16(); c.home = R.below(2);
        return c;
    };
    fuzz_struct<m::Roster>("map Roster", R, iters, [&](Rng& R) {
        m::Roster x; x.version = R.u32(); x.parts = (uint8_t)(1 + R.below(255)); x.part = (uint8_t)R.below(x.parts);
        if (R.below(2)) x.part = 0;
        if (x.part == 0) {
            x.head.home_star = R.u32(); x.head.home_planet = R.u32(); x.head.place = R.u32();
            x.head.galaxy_pos = v3(R); x.head.empire_name = R.str(64); x.head.star_now_name = R.str(64);
            x.head.color = R.u32(); x.head.political_id = R.u32(); x.head.money = (int)R.u32();
        }
        for (int n = (int)R.below(R.below(32) ? 6 : 256), i = 0; i < n; i++) x.colonies.push_back(colony(R));
        return x;
    });
    fuzz_struct<m::Kept>("map Kept", R, iters, [](Rng& R) {
        m::Kept x; x.to = R.u8();
        for (int n = (int)R.below(R.below(16) ? 12 : 201), i = 0; i < n; i++) x.planets.push_back(R.u32());
        return x;
    });
    fuzz_struct<m::KeptDone>("map KeptDone", R, iters, [](Rng& R) {
        m::KeptDone x;
        for (int n = (int)R.below(R.below(16) ? 12 : 201), i = 0; i < n; i++) x.failed.push_back(R.u32());
        return x;
    });
    fuzz_struct<m::ColonyPart>("map ColonyPart", R, iters, [](Rng& R) {
        m::ColonyPart x;
        x.to = R.u8();
        x.planet = R.u32();
        x.hash = R.u32();
        size_t n = R.below(R.below(8) ? 64u : (uint32_t)(m::kPartBytes + 1));
        x.offset = (uint16_t)R.below((uint32_t)(m::kBlobMax - n + 1));
        x.total = (uint16_t)(x.offset + n + R.below((uint32_t)(m::kBlobMax - x.offset - n + 1)));
        x.bytes.resize(n);
        for (auto& b : x.bytes)
            b = R.u8();
        return x;
    });
    struct CitiesBlob {
        std::vector<m::City> v;
        void write(Writer& w) const
        {
            auto b = m::put_cities(v);
            w.raw(b.data(), b.size());
        }
        bool read(Reader& r)
        {
            std::vector<uint8_t> d(r.cur(), r.cur() + r.left());
            r.skip(r.left());
            return m::get_cities(d, v);
        }
    };
    fuzz_struct<CitiesBlob>("map Cities", R, iters / 2, [](Rng& R) {
        CitiesBlob x;
        int n = (int)R.below(4);
        for (int i = 0; i < n; i++) {
            m::City c;
            for (float& f : c.pos)
                f = (float)((int)R.below(20001) - 10000) / 10.f;
            c.rot[0] = 0.f; c.rot[1] = 0.f; c.rot[2] = 0.f; c.rot[3] = 1.f;
            c.spice = (float)R.below(500);
            c.max_size = (int32_t)R.below(65);
            c.size = (int32_t)R.below((uint32_t)(c.max_size + 1));
            c.turrets = R.u8();
            c.income = (int32_t)R.u32();
            c.happy = (float)((int)R.below(201) - 100) / 10.f;
            c.specialty = (int32_t)R.below(4) - 1;
            c.wall = R.u32();
            c.name = R.str(32);
            int nb = (int)R.below(4);
            for (int b = 0; b < nb; b++) {
                std::vector<uint8_t> e(m::kBuildingBytes);
                for (auto& by : e)
                    by = R.u8();
                c.buildings.push_back(std::move(e));
            }
            x.v.push_back(std::move(c));
        }
        return x;
    });
    namespace h = wire::history;
    fuzz_struct<h::Record>("history Record", R, iters, [](Rng& R) {
        h::Record x;
        x.flags = R.u8();
        for (uint32_t& c : x.cards)
            c = R.u32();
        x.social = (float)((int)R.below(2001) - 1000) / 10.f;
        x.combat = (float)((int)R.below(2001) - 1000) / 10.f;
        return x;
    });
    fuzz_struct<h::Cell>("history Cell", R, iters, [](Rng& R) { return h::Cell{R.u32()}; });
    fuzz_struct<h::Pick>("history Pick", R, iters, [](Rng& R) {
        return h::Pick{{R.u32(), R.u32(), R.u32(), R.u32()}};
    });
}

// wire/space_trade.h
static void fuzz_wire_space_trade(Rng& R, int iters)
{
    namespace t = wire::space_trade;
    auto inv = [](Rng& R) {
        t::Inv v; v.slots = R.u16();
        for (int n = (int)R.below(R.below(32) ? 12 : 251), i = 0; i < n; i++)
            v.items.push_back({R.u8(), key3(R), (int)R.below(100001), (int)R.below(100002) - 1});
        return v;
    };
    fuzz_struct<t::Tool>("trade Tool", R, iters, [](Rng& R) {
        t::Tool x; x.to = R.u8(); x.id = R.u32(); x.key = key3(R); x.n = 1 + (int)R.below(999); x.name = R.str(255); return x;
    });
    fuzz_struct<t::ToolAck>("trade ToolAck", R, iters, [](Rng& R) {
        t::ToolAck x; x.to = R.u8(); x.id = R.u32(); x.got = (int)R.u32(); x.back = (int)R.u32(); return x;
    });
    auto sell = [](Rng& R) {
        t::Sell x; x.to = R.u8(); x.id = R.u32(); x.planet = R.u32(); x.key = key3(R); x.n = 1 + (int)R.below(999);
        x.price = (int)R.below(2000000); x.name = R.str(255); return x;
    };
    fuzz_struct<t::Sell>("trade Sell", R, iters, sell);
    fuzz_struct<t::Offer>("trade Offer", R, iters, [&](Rng& R) { t::Offer x; static_cast<t::Sell&>(x) = sell(R); return x; });
    fuzz_struct<t::SellAck>("trade SellAck", R, iters, [](Rng& R) {
        t::SellAck x; x.to = R.u8(); x.id = R.u32(); x.got = (int)R.u32(); return x;
    });
    fuzz_struct<t::OfferAck>("trade OfferAck", R, iters, [](Rng& R) {
        t::OfferAck x; x.to = R.u8(); x.id = R.u32(); x.got = (int)R.u32(); x.reason = R.u8(); return x;
    });
    fuzz_struct<t::OfferCancel>("trade OfferCancel", R, iters, [](Rng& R) { t::OfferCancel x; x.to = R.u8(); x.id = R.u32(); return x; });
    fuzz_struct<t::InvMsg>("trade InvMsg", R, iters, [&](Rng& R) {
        t::InvMsg x; x.to = R.u8(); x.id = R.u32(); x.fresh = R.below(2); x.inv = inv(R); return x;
    });
    fuzz_struct<t::InvKept>("trade InvKept", R, iters, [&](Rng& R) {
        t::InvKept x; x.to = R.u8(); x.id = R.u32(); x.have = R.below(3) != 0; if (x.have) x.inv = inv(R); return x;
    });
    fuzz_struct<t::InvDone>("trade InvDone", R, iters, [](Rng& R) {
        t::InvDone x; x.to = R.u8(); x.id = R.u32(); x.restored = R.u16(); x.failed = R.u16(); return x;
    }, [](const t::InvDone&) { return (size_t)5; }); // the two counts were never read: an older shape is used
}

// wire/space_badges.h
static void fuzz_wire_space_badges(Rng& R, int iters)
{
    namespace b = wire::space_badges;
    auto list = [](Rng& R, bool state) {
        std::vector<std::pair<uint32_t, int32_t>> v;
        for (int n = (int)R.below(R.below(64) ? 20 : 1001), i = 0; i < n; i++)
            v.push_back({R.u32(), state ? (int32_t)R.below(17) : (int32_t)R.u32()});
        return v;
    };
    auto tables = [&](Rng& R) {
        b::Badges t; t.badge = list(R, true); t.stage = list(R, false); t.event = list(R, false); t.card = R.u32(); return t;
    };
    fuzz_struct<b::Table>("badges Table", R, iters / 2, [&](Rng& R) {
        b::Table x; x.to = R.u8(); x.serial = R.u32(); x.fresh = R.below(2); x.b = tables(R); return x;
    });
    fuzz_struct<b::Kept>("badges Kept", R, iters / 2, [&](Rng& R) {
        b::Kept x; x.to = R.u8(); x.serial = R.u32(); x.have = R.below(3) != 0; if (x.have) x.b = tables(R); return x;
    });
    fuzz_struct<b::Done>("badges Done", R, iters, [](Rng& R) { b::Done x; x.to = R.u8(); x.serial = R.u32(); return x; });
}

// wire/space_rivalry.h
static void fuzz_wire_space_rivalry(Rng& R, int iters)
{
    namespace v = wire::space_rivalry;
    fuzz_struct<v::State>("rivalry State", R, iters, [](Rng& R) {
        v::State x; x.rivals = R.below(2); x.split = R.u16(); x.total = (int32_t)R.u32(); x.share = (int32_t)R.u32(); x.merge = R.u16();
        for (int n = (int)R.below(R.below(32) ? 5 : 256), i = 0; i < n; i++) x.credits.push_back({R.u8(), (int32_t)R.u32()});
        for (int n = (int)R.below(7), i = 0; i < n; i++) x.rels.push_back({R.u8(), R.u8(), R.u8()});
        for (int n = (int)R.below(5), i = 0; i < n; i++) x.props.push_back({R.u8(), R.u8(), R.u8()});
        return x;
    });
    fuzz_struct<v::Req>("rivalry Req", R, iters, [](Rng& R) { v::Req x; x.action = R.u8(); x.target = R.u8(); return x; });
    fuzz_struct<v::Event>("rivalry Event", R, iters, [](Rng& R) { v::Event x; x.what = R.u8(); x.a = R.u8(); x.b = R.u8(); return x; });
    fuzz_struct<v::Hit>("rivalry Hit", R, iters, [](Rng& R) {
        v::Hit x; x.victim = R.u8(); x.dmg = 0.5f + (float)R.below(100000); x.type = (int)R.u32();
        for (auto& d : x.dir) d = R.f32();
        return x;
    });
    fuzz_struct<v::Money>("rivalry Money", R, iters, [](Rng& R) { v::Money x; x.v = (int)R.u32(); return x; });
    fuzz_struct<v::MergeFix>("rivalry MergeFix", R, iters, [](Rng& R) { v::MergeFix x; x.d = (int)R.below(199999999) - 99999999; return x; });
    fuzz_struct<v::Set>("rivalry Set", R, iters, [](Rng& R) { v::Set x; x.to = R.u8(); x.have = R.u8(); x.v = (int)R.u32(); return x; });
}

// wire/adventure.h (MSG_ADVENTURE 79, WP-A)
static void fuzz_wire_adventure(Rng& R, int iters)
{
    namespace a = wire::adventure;
    auto hdr = [](Rng& R) {
        a::RunHeader h;
        h.mission.v[0] = R.u32();
        h.mission.v[1] = R.u32();
        h.mission.v[2] = R.u32();
        h.run_id = R.u32() | 1u;
        return h;
    };
    auto goal = [](Rng& R) {
        a::GoalData g;
        g.act = R.below(a::kMaxAct + 1);
        g.slot = R.below(a::kMaxGoalSlot + 1);
        g.kind = R.below(16);
        g.target = R.u32();
        g.secondary = R.u32();
        g.required = R.below(1000);
        g.object_id = R.u32();
        g.count = R.below(1000);
        return g;
    };
    fuzz_struct<a::Hello>("adventure Hello", R, iters, [&](Rng& R) {
        a::Hello x; x.hdr = hdr(R); if (R.below(4) == 0) x.hdr.run_id = 0; x.visitor_id = R.u32(); x.last_seq = R.u32(); return x;
    });
    fuzz_struct<a::Welcome>("adventure Welcome", R, iters, [&](Rng& R) {
        a::Welcome x; x.hdr = hdr(R); x.visitor_id = R.u32(); x.act = R.below(a::kMaxAct + 1); x.state = R.below(7); x.seq = R.u32(); return x;
    });
    fuzz_struct<a::Propose>("adventure Propose", R, iters, [&](Rng& R) {
        a::Propose x; x.hdr = hdr(R); x.goal = goal(R); return x;
    });
    fuzz_struct<a::Commit>("adventure Commit", R, iters, [&](Rng& R) {
        a::Commit x; x.hdr = hdr(R); x.seq = R.u32() | 1u; x.goal = goal(R); return x;
    });
    fuzz_struct<a::ActChange>("adventure ActChange", R, iters, [&](Rng& R) {
        a::ActChange x; x.hdr = hdr(R); x.seq = R.u32() | 1u; x.act = R.below(a::kMaxAct + 1); return x;
    });
    fuzz_struct<a::Outcome>("adventure Outcome", R, iters, [&](Rng& R) {
        a::Outcome x; x.hdr = hdr(R); x.seq = R.u32() | 1u; x.state = R.below(2) ? 5 : 6; return x;
    });
    fuzz_struct<a::Death>("adventure Death", R, iters, [&](Rng& R) {
        a::Death x; x.hdr = hdr(R); x.seq = R.u32(); x.object_id = R.u32() | 1u; x.deaths = (uint8_t)(1 + R.below(a::kMaxDeaths)); return x;
    });
    fuzz_struct<a::Hit>("adventure Hit", R, iters, [&](Rng& R) {
        a::Hit x; x.hdr = hdr(R); x.marker_hash = R.u32(); x.class_id = (int32_t)R.below(1000);
        x.host_key = R.u32() | 1u; x.damage = 0.5f + (float)R.below(10000); x.dmg_type = (int32_t)R.u32(); return x;
    });
    fuzz_struct<a::ActorBatch>("adventure ActorBatch", R, iters / 2, [&](Rng& R) {
        a::ActorBatch x; x.hdr = hdr(R); x.time_ms = R.u32();
        int n = (int)R.below(a::kMaxActorsPerBatch + 1);
        for (int i = 0; i < n; i++) {
            a::ActorSample s;
            s.host_key = R.u32() | 1u;
            s.marker_hash = R.u32();
            s.class_id = (int32_t)R.below(200);
            for (float& f : s.pos) f = (float)((int)R.below(20001) - 10000) / 7.f;
            for (float& f : s.rot) f = (float)((int)R.below(201) - 100) / 100.f;
            for (float& f : s.vel) f = (float)((int)R.below(2001) - 1000) / 10.f;
            s.hp = (float)R.below(5000);
            s.max_hp = (float)R.below(5000);
            s.flags = (uint8_t)((R.below(2) ? a::kActorFlagDead : 0) | (R.below(2) ? a::kActorFlagHoldingItem : 0));
            x.actors.push_back(s);
        }
        return x;
    });
    fuzz_struct<a::ActorAnimBatch>("adventure ActorAnimBatch", R, iters / 2, [&](Rng& R) {
        a::ActorAnimBatch x; x.hdr = hdr(R);
        int n = (int)R.below(a::kMaxActorAnimsPerBatch + 1);
        for (int i = 0; i < n; i++) {
            a::ActorAnim e;
            e.host_key = R.u32() | 1u;
            e.anim = R.u32() | 1u;
            e.how = (uint8_t)R.below(3);
            e.a = R.u8();
            e.b = (int32_t)R.u32();
            x.anims.push_back(e);
        }
        return x;
    });

    // wire/rivals.h (MSG_RIVALS 80, WP-R1 of 0.8.0, BUG-0794)
    namespace rv = wire::rivals;
    auto mkstr = [](Rng& R, uint32_t mx) {
        std::string s;
        uint32_t len = R.below(mx + 1);
        s.reserve(len);
        for (uint32_t i = 0; i < len; i++)
            s.push_back((char)('a' + R.below(26)));
        return s;
    };
    fuzz_struct<rv::Snapshot>("wire::rivals::Snapshot", R, iters, [&](Rng& R) {
        rv::Snapshot x;
        x.version = rv::kWireVersion;
        x.rev = R.u32();
        for (int i = 0; i < ::rivals::kStages; i++)
            x.stage_modes[i] = (uint8_t)R.below(2);
        x.catchup_secs = (uint16_t)(::rivals::kMinCatchupSecs + R.below(::rivals::kMaxCatchupSecs - ::rivals::kMinCatchupSecs + 1));
        x.draft_picks = (uint8_t)R.below(::rivals::kMaxDraftPicks + 1);
        x.base_distance = (uint8_t)R.below(3);
        for (int i = 0; i < ::rivals::kRelPairs; i++)
            x.rel_pairs[i] = (uint8_t)R.below(3);
        int pn = (int)R.below(4);
        for (int i = 0; i < pn; i++) {
            uint8_t a = (uint8_t)R.below(4);
            uint8_t b = (uint8_t)((a + 1 + R.below(3)) % 4);
            x.proposals.push_back({a, b, (uint8_t)(1 + R.below(2))});
        }
        int bn = (int)R.below(3);
        for (int i = 0; i < bn; i++) {
            auto [a, b] = ::rivals::pair_from_index((int)R.below(::rivals::kRelPairs));
            x.breaks.push_back({a, b, R.below(2) ? a : b, (uint16_t)R.below(6000)});
        }
        for (int i = 0; i < ::rivals::kMaxPlayers; i++) {
            x.inf_balance[i] = (int32_t)R.below(500);
            x.inf_buys[i] = (uint16_t)R.below(20);
        }
        int prn = (int)R.below(4);
        for (int i = 0; i < prn; i++)
            x.protections.push_back({(uint8_t)R.below(4), R.u32(), (uint16_t)R.below(6000)});
        x.race_stage = R.below(6) < 5 ? (uint8_t)R.below(5) : (uint8_t)255;
        x.race_winner = R.below(5) < 4 ? (uint8_t)R.below(4) : (uint8_t)255;
        x.race_finished = (uint8_t)R.below(5);
        x.race_flags = (uint8_t)R.below(4);
        x.catchup_remaining_tenths = (uint16_t)R.below(6000);
        for (int i = 0; i < ::rivals::kMaxPlayers; i++) {
            x.progress[i].present = (uint8_t)R.below(2);
            x.progress[i].finish_rank = (uint8_t)R.below(5);
            x.progress[i].primary = (float)R.below(1000) / 10.f;
            x.progress[i].secondary = (float)R.below(5000);
            x.progress[i].stat_a = (uint16_t)R.below(50);
            x.progress[i].stat_b = (uint16_t)R.below(50);
            x.progress[i].extra = (float)R.below(1000);
        }
        x.draft_active = (uint8_t)R.below(2);
        x.draft_stage = R.below(6) < 5 ? (uint8_t)R.below(5) : (uint8_t)255;
        x.draft_winner = R.below(5) < 4 ? (uint8_t)R.below(4) : (uint8_t)255;
        x.draft_total_picks = (uint16_t)R.below(12);
        x.draft_winner_payout = (int32_t)R.below(5000);
        x.draft_remaining_tenths = (uint16_t)R.below(600);
        int in = (int)R.below(5);
        for (int i = 0; i < in; i++)
            x.draft_items.push_back({R.u32(), (uint8_t)R.below(5), mkstr(R, 16)});
        for (int i = 0; i < ::rivals::kMaxPlayers; i++) {
            x.draft_players[i].picks_left = (uint8_t)R.below(6);
            x.draft_players[i].done = (uint8_t)R.below(2);
            int kn = (int)R.below(4);
            for (int k = 0; k < kn; k++)
                x.draft_players[i].picked.push_back(R.u32());
            x.pending_payout[i] = (int32_t)R.below(5000);
        }
        for (int i = 0; i < ::rivals::kMaxPlayers; i++)
            x.chronicle_totals[i] = (int32_t)R.below(2000);
        int hn = (int)R.below(4);
        for (int i = 0; i < hn; i++)
            x.chronicle_history.push_back({R.below(6) < 5 ? (uint8_t)R.below(5) : (uint8_t)255, (uint8_t)R.below(4),
                                           (int32_t)R.below(300), mkstr(R, 24)});
        return x;
    });
    fuzz_struct<rv::RelReq>("wire::rivals::RelReq", R, iters, [](Rng& R) {
        return rv::RelReq{(uint8_t)(1 + R.below(8)), (uint8_t)R.below(4)};
    });
    fuzz_struct<rv::InfReq>("wire::rivals::InfReq", R, iters, [](Rng& R) {
        return rv::InfReq{(uint8_t)(1 + R.below(4)), R.u32(), R.below(5) < 4 ? (uint8_t)R.below(4) : (uint8_t)255};
    });
    fuzz_struct<rv::DraftReq>("wire::rivals::DraftReq", R, iters, [](Rng& R) {
        return rv::DraftReq{(uint8_t)R.below(2), R.u32()};
    });
    fuzz_struct<rv::Event>("wire::rivals::Event", R, iters, [&](Rng& R) {
        return rv::Event{(uint8_t)(1 + R.below(6)), (uint8_t)R.below(4), (uint8_t)R.below(4), (int32_t)R.u32(),
                         mkstr(R, 40)};
    });
}

static void fuzz_library(uint64_t seed, int iters)
{
    printf("shared creations library index and wire codecs (%d mutations each)\n", iters);
    Rng R(seed);
    std::vector<uint8_t> valid_png = {
        0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A,
        0, 0, 0, 13, 'I', 'H', 'D', 'R',
        0, 0, 0, 1, 0, 0, 0, 1, 8, 6, 0, 0, 0, 0, 0, 0, 0,
        0, 0, 0, 0, 'I', 'E', 'N', 'D', 0, 0, 0, 0,
    };
    uint64_t valid_hash = library::content_hash64(valid_png.data(), valid_png.size());

    std::vector<std::vector<uint8_t>> idx_corpus;
    std::vector<std::vector<uint8_t>> list_corpus;
    std::vector<std::vector<uint8_t>> png_corpus;
    for (int i = 0; i < 6; ++i) {
        std::vector<library::IndexEntry> entries;
        for (int k = 0; k < i; ++k) {
            library::IndexEntry e;
            e.hash = valid_hash ^ (uint64_t)(k + 1);
            e.imported = {0x100u + (uint32_t)k, 0x2B978C46u, 0x40626200u};
            e.source_group = 0x40626200u;
            e.flags = library::kFlagImported;
            e.sender = "Peer" + std::to_string(k);
            e.name = "Critter" + std::to_string(k);
            entries.push_back(e);
        }
        auto enc = library::encode_index(entries);
        std::vector<library::IndexEntry> dec;
        CHECK(library::decode_index(enc.data(), enc.size(), dec) && dec.size() == entries.size(),
              "library index round-trip");
        idx_corpus.push_back(std::move(enc));

        library::ListMsg lm;
        lm.subkind = (i & 1) ? library::kListWant : library::kListHave;
        if (lm.subkind == library::kListHave)
            lm.have.push_back({valid_hash, 0x40626200u, 1});
        else
            lm.want.push_back(valid_hash);
        auto lenc = library::encode_list(lm);
        library::ListMsg ldec;
        CHECK(library::decode_list(lenc.data(), lenc.size(), ldec) && ldec.subkind == lm.subkind,
              "library list round-trip");
        list_corpus.push_back(std::move(lenc));

        library::PngMsg pm;
        pm.hash = valid_hash;
        pm.group = 0x40626200u;
        pm.flags = 1;
        pm.sender = "Guest";
        pm.name = "Blob";
        pm.png = valid_png;
        auto penc = library::encode_png_msg(pm);
        library::PngMsg pdec;
        CHECK(library::decode_png_msg(penc.data(), penc.size(), pdec) && pdec.hash == pm.hash && pdec.png == pm.png,
              "library png round-trip");
        png_corpus.push_back(std::move(penc));
    }

    int idx_ok = 0, list_ok = 0, png_ok = 0;
    for (int i = 0; i < iters; ++i) {
        {
            auto m = mutate(R, idx_corpus[R.below((uint32_t)idx_corpus.size())]);
            Exact e(m);
            std::vector<library::IndexEntry> out;
            if (library::decode_index(e.data(), e.n, out)) {
                idx_ok++;
                auto re = library::encode_index(out);
                std::vector<library::IndexEntry> out2;
                CHECK(library::decode_index(re.data(), re.size(), out2) && out2.size() == out.size(),
                      "library index re-encode");
            }
        }
        {
            auto m = mutate(R, list_corpus[R.below((uint32_t)list_corpus.size())]);
            Exact e(m);
            library::ListMsg out;
            if (library::decode_list(e.data(), e.n, out)) {
                list_ok++;
                auto re = library::encode_list(out);
                library::ListMsg out2;
                CHECK(library::decode_list(re.data(), re.size(), out2) && out2.subkind == out.subkind,
                      "library list re-encode");
            }
        }
        {
            auto m = mutate(R, png_corpus[R.below((uint32_t)png_corpus.size())]);
            Exact e(m);
            library::PngMsg out;
            if (library::decode_png_msg(e.data(), e.n, out)) {
                png_ok++;
                auto re = library::encode_png_msg(out);
                library::PngMsg out2;
                CHECK(library::decode_png_msg(re.data(), re.size(), out2) && out2.hash == out.hash,
                      "library png re-encode");
            }
        }
    }
    printf("  %d index (%d ok), %d list (%d ok), %d png (%d ok)\n", iters, idx_ok, iters, list_ok, iters, png_ok);
}

static void fuzz_wire_mods(Rng& R, int iters)
{
    auto ascii_str = [](Rng& R, size_t min_len, size_t max_len) {
        size_t n = min_len + (max_len > min_len ? R.below((uint32_t)(max_len - min_len + 1)) : 0u);
        std::string s(n, 'a');
        for (char& c : s)
            c = (char)('a' + R.below(26));
        return s;
    };
    auto fin_f32 = [](Rng& R, float lo = -5000.f, float hi = 5000.f) {
        return lo + (hi - lo) * ((float)R.below(100001u) / 100000.f);
    };
    namespace wm = wire::mods;
    fuzz_struct_px<wm::ModManifestMsg>(
        "mods Manifest", R, iters,
        [&](Rng& R) {
            wm::ModManifestMsg m;
            m.msg_flags = (uint8_t)(R.u8() & wm::MF_VALID_MASK);
            m.sender_peer = (uint8_t)R.below(8);
            m.mismatch_policy = (uint8_t)R.below(wm::kMaxMismatchPolicy + 1u);
            m.diff_status = (uint8_t)R.below(wm::kMaxDiffStatus + 1u);
            m.mod_proto_ver = (uint16_t)(1u + R.below(4));
            m.required_count = (uint16_t)R.below(16);
            m.optional_count = (uint16_t)R.below(16);
            m.required_set_hash = ((uint64_t)R.u32() << 32) | R.u32();
            m.status_text = ascii_str(R, 0, 48);
            int ne = (int)R.below(6);
            for (int i = 0; i < ne; i++) {
                wm::ModManifestEntry e;
                e.id = ascii_str(R, 2, 24);
                e.version = ascii_str(R, 1, 12);
                e.kind = (uint8_t)R.below(wm::kMaxModKind + 1u);
                e.tier = (uint8_t)R.below(wm::kMaxModTier + 1u);
                e.content_hash64 = ((uint64_t)R.u32() << 32) | R.u32();
                e.flags = (uint8_t)(R.u8() & wm::EF_VALID_MASK);
                int nc = (int)R.below(4);
                for (int c = 0; c < nc; c++)
                    e.channels.push_back({R.u16(), ascii_str(R, 1, 16)});
                m.entries.push_back(std::move(e));
            }
            if (R.below(2) == 0) {
                // Single-page (legacy v1.0 layout when manifest_seq == 0, or v1.1 trailer when seq != 0).
                m.page_index = 0;
                m.page_count = 1;
                m.total_entries = (uint32_t)m.entries.size();
                m.manifest_seq = R.below(2) ? 0u : (1u + R.below(100));
            } else {
                // Multi-page v1.1 manifest (2..16 pages).
                m.page_count = (uint16_t)(2u + R.below((uint32_t)(wm::kMaxManifestPages - 1u)));
                m.page_index = (uint16_t)R.below(m.page_count);
                uint32_t lo = std::max<uint32_t>(1u, (uint32_t)m.entries.size());
                uint32_t hi = (uint32_t)m.page_count * (uint32_t)wm::kMaxManifestEntries;
                m.total_entries = lo + R.below(hi - lo + 1u);
                m.manifest_seq = R.u32();
            }
            return m;
        },
        [](const wm::ModManifestMsg& x, size_t k) {
            if (!x.has_pagination_trailer())
                return false;
            return k + wm::ModManifestMsg::kPaginationTrailerBytes == enc(x).size();
        });
    fuzz_struct<wm::ModNetPacket>("mods NetPkt", R, iters, [&](Rng& R) {
        static const uint8_t kRoutes[3] = {wm::NF_TO_HOST, wm::NF_BROADCAST, wm::NF_TO_PEER};
        wm::ModNetPacket p;
        p.mod_id_hash = R.u32() | 1u;
        p.channel_id = R.u16();
        p.opcode = R.u16();
        bool rel = R.below(2) != 0;
        p.flags = (uint8_t)(kRoutes[R.below(3)] | (rel ? wm::NF_RELIABLE : 0u));
        p.target_peer = (uint8_t)R.below(8);
        p.sender_peer = (uint8_t)R.below(8);
        size_t n = R.below(rel ? 512u : 128u);
        p.payload.resize(n);
        for (uint8_t& b : p.payload)
            b = R.u8();
        return p;
    });
    fuzz_struct<wm::ModSyncMsg>("mods Sync", R, iters, [&](Rng& R) {
        wm::ModSyncMsg s;
        s.subkind = (uint8_t)R.below(wm::SYNC_MAX + 1u);
        s.mod_id_hash = R.u32() | 1u;
        s.target_net_id = R.u32();
        s.seq = R.u32();
        s.key = ascii_str(R, 1, 32);
        size_t cap = std::min<size_t>(128u, wm::ModSyncMsg::max_value_for_subkind(s.subkind));
        size_t n = R.below((uint32_t)(cap + 1u));
        s.value.resize(n);
        for (uint8_t& b : s.value)
            b = R.u8();
        return s;
    });
    fuzz_struct<wm::ModBlobMsg>("mods Blob", R, iters, [&](Rng& R) {
        wm::ModBlobMsg b;
        b.subkind = (uint8_t)R.below(wm::BLOB_MAX + 1u);
        b.flags = (uint8_t)(R.u8() & wm::BF_VALID_MASK);
        b.sender_peer = (uint8_t)R.below(8);
        b.target_peer = (uint8_t)R.below(8);
        b.mod_id_hash = R.u32() | 1u;
        b.blob_hash64 = (((uint64_t)R.u32() << 32) | R.u32()) | 1ull;
        if (b.subkind == wm::BLOB_CHUNK) {
            b.chunk_count = (uint16_t)(1u + R.below(8u));
            b.chunk_index = (uint16_t)R.below(b.chunk_count);
            size_t n = 1u + R.below(256u);
            if (b.chunk_count == 1) {
                b.total_size = (uint32_t)n;
            } else {
                uint32_t hi = (uint32_t)b.chunk_count * (uint32_t)wm::kMaxBlobChunkBytes;
                uint32_t extra = R.below(std::min<uint32_t>(4096u, hi - (uint32_t)n + 1u));
                b.total_size = (uint32_t)n + extra;
            }
            b.payload.resize(n);
            for (uint8_t& x : b.payload)
                x = R.u8();
        } else {
            if (R.below(2) == 0) {
                b.chunk_count = 0;
                b.chunk_index = 0;
                b.total_size = R.below(wm::kMaxBlobBytes + 1u);
            } else {
                b.chunk_count = (uint16_t)(1u + R.below(16u));
                b.chunk_index = (uint16_t)R.below(b.chunk_count);
                b.total_size = R.below((uint32_t)b.chunk_count * (uint32_t)wm::kMaxBlobChunkBytes + 1u);
            }
        }
        return b;
    });
    fuzz_struct<wm::PuppetExtPayload>("mods PuppetExt", R, iters, [&](Rng& R) {
        wm::PuppetExtPayload p;
        p.player_id = (uint8_t)R.below(8);
        p.pose_flags = R.u32();
        p.extra[0] = fin_f32(R);
        p.extra[1] = fin_f32(R);
        p.extra[2] = fin_f32(R);
        p.state_id = R.u32();
        size_t n = R.below((uint32_t)(wm::kMaxPuppetCustomBytes + 1u));
        p.custom.resize(n);
        for (uint8_t& x : p.custom)
            x = R.u8();
        return p;
    });
    fuzz_struct<wm::WorldObjectPayload>("mods WorldObj", R, iters, [&](Rng& R) {
        wm::WorldObjectPayload o;
        o.op = (uint8_t)R.below(wm::OBJ_OP_MAX + 1u);
        o.owner_peer = (uint8_t)R.below(8);
        o.flags = R.u32();
        o.object_id = (o.op == wm::OBJ_OP_SNAPSHOT_END && R.below(2) == 0)
                          ? 0ull
                          : ((((uint64_t)R.u32() << 32) | R.u32()) | 1ull);
        o.planet_id = R.u32();
        o.type_id = R.u32();
        o.model_instance = R.u32();
        o.model_type = R.u32();
        o.model_group = R.u32();
        for (int i = 0; i < 3; i++)
            o.pos[i] = fin_f32(R);
        for (int i = 0; i < 4; i++)
            o.rot[i] = fin_f32(R, -1.f, 1.f);
        o.scale = fin_f32(R, 0.f, 100.f);
        o.revision = R.u32();
        if (o.op != wm::OBJ_OP_REMOVE && o.op != wm::OBJ_OP_SNAPSHOT_END) {
            size_t n = R.below((uint32_t)(wm::kMaxWorldObjectCustomBytes + 1u));
            o.custom_data.resize(n);
            for (uint8_t& x : o.custom_data)
                x = R.u8();
        }
        return o;
    });
    fuzz_struct<wm::CreationSidecarPayload>("mods Sidecar", R, iters, [&](Rng& R) {
        wm::CreationSidecarPayload s;
        s.creation_instance = R.u32() | 1u;
        s.creation_type = R.u32();
        s.creation_group = R.u32();
        s.flags = (uint8_t)(R.u8() & wm::SIDECAR_FLAG_VALID_MASK);
        s.blob_hash64 = (s.flags & wm::SIDECAR_FLAG_HAS_BLOB) ? ((((uint64_t)R.u32() << 32) | R.u32()) | 1ull) : 0ull;
        s.blob_size = (s.flags & wm::SIDECAR_FLAG_HAS_BLOB) ? R.below(wm::kMaxBlobBytes + 1u) : 0u;
        s.revision = R.u32();
        s.mime_or_tag = ascii_str(R, 0, wm::kMaxSidecarTagLen);
        if (!(s.flags & wm::SIDECAR_FLAG_REMOVE)) {
            size_t n = R.below(512u);
            s.metadata.resize(n);
            for (uint8_t& x : s.metadata)
                x = R.u8();
        }
        return s;
    });
}

static void fuzz_wire(uint64_t seed, int iters)
{
    printf("game module payloads, mods/coop/wire (%d mutations each)\n", iters);
    Rng R(seed);
    fuzz_wire_space_map(R, iters);
    fuzz_wire_space_trade(R, iters);
    fuzz_wire_space_badges(R, iters);
    fuzz_wire_space_rivalry(R, iters);
    fuzz_wire_modules(R, iters);
    fuzz_wire_adventure(R, iters);
    fuzz_wire_mods(R, iters);
    {
        namespace ae = wire::adv_editor;
        auto hdr = [](Rng& R) {
            ae::DraftHeader h;
            h.draft_key.v[0] = R.u32();
            h.draft_key.v[1] = R.u32();
            h.draft_key.v[2] = R.u32();
            h.session_id = R.u32() | 1u;
            return h;
        };
        auto mk_op = [](Rng& R, bool concrete) {
            ae::OpData o;
            static const uint8_t kAll[] = {ae::OP_CREATE_MARKER, ae::OP_DELETE_MARKER, ae::OP_TRANSFORM_MARKER,
                                           ae::OP_ADD_ACT, ae::OP_DELETE_ACT, ae::OP_SET_CAPTAIN,
                                           ae::OP_UNDO, ae::OP_REDO};
            o.kind = kAll[R.below(concrete ? 6 : 8)];
            o.uid = R.u32() | 1u;
            o.class_id = (int32_t)R.below(64);
            o.key.v[0] = R.u32();
            o.key.v[1] = R.u32();
            o.key.v[2] = R.u32();
            o.act = (uint8_t)R.below(ae::kMaxActs);
            o.pos[0] = (float)(int)R.below(200) - 100.f;
            o.pos[1] = (float)(int)R.below(200) - 100.f;
            o.pos[2] = (float)(int)R.below(200) - 100.f;
            o.rot[0] = 0.f; o.rot[1] = 0.f; o.rot[2] = 0.f; o.rot[3] = 1.f;
            o.scale = 0.5f + (float)R.below(10) * 0.25f;
            return o;
        };
        fuzz_struct<ae::HelloSync>("adv_editor HelloSync", R, iters, [&](Rng& R) {
            ae::HelloSync x; x.hdr = hdr(R); x.last_rev = R.u32(); return x;
        });
        fuzz_struct<ae::SnapshotChunk>("adv_editor SnapshotChunk", R, iters / 2, [&](Rng& R) {
            ae::SnapshotChunk x; x.hdr = hdr(R); x.rev = R.u32();
            x.num_acts = (uint8_t)(1 + R.below(ae::kMaxActs));
            x.current_act = (uint8_t)R.below(x.num_acts);
            x.captain_key.v[0] = R.u32(); x.captain_key.v[1] = R.u32(); x.captain_key.v[2] = R.u32();
            x.chunk_total = (uint8_t)(1 + R.below(4));
            x.chunk_idx = (uint8_t)R.below(x.chunk_total);
            int n = (int)R.below(ae::kMaxMarkersPerChunk + 1);
            for (int i = 0; i < n; i++) {
                ae::MarkerRec m;
                m.uid = R.u32() | 1u; m.class_id = (int32_t)R.below(64);
                m.class_key.v[0] = R.u32(); m.class_key.v[1] = R.u32(); m.class_key.v[2] = R.u32();
                m.act = (uint8_t)R.below(x.num_acts);
                m.pos[0] = (float)i; m.pos[1] = 1.f; m.pos[2] = 2.f;
                m.rot[0] = 0.f; m.rot[1] = 0.f; m.rot[2] = 0.f; m.rot[3] = 1.f;
                m.scale = 1.f;
                x.markers.push_back(m);
            }
            return x;
        });
        fuzz_struct<ae::OpReq>("adv_editor OpReq", R, iters, [&](Rng& R) {
            ae::OpReq x; x.hdr = hdr(R); x.client_op_id = R.u32(); x.op = mk_op(R, false); return x;
        });
        fuzz_struct<ae::OpApplied>("adv_editor OpApplied", R, iters, [&](Rng& R) {
            ae::OpApplied x; x.hdr = hdr(R); x.rev = R.u32() | 1u; x.actor_id = (uint8_t)R.below(4);
            x.client_op_id = R.u32(); x.flags = (uint8_t)R.below(3);
            x.actor_undo_depth = R.u8(); x.actor_redo_depth = R.u8();
            x.op = mk_op(R, true); return x;
        });
        fuzz_struct<ae::LeaseMsg>("adv_editor LeaseMsg", R, iters, [&](Rng& R) {
            ae::LeaseMsg x; x.hdr = hdr(R); x.action = (uint8_t)(1 + R.below(6));
            x.uid = R.u32() | 1u; x.owner_id = (uint8_t)R.below(4); x.ttl_ms = R.below(ae::kMaxLeaseTtlMs + 1);
            return x;
        });
        fuzz_struct<ae::DragPreview>("adv_editor DragPreview", R, iters, [&](Rng& R) {
            ae::DragPreview x; x.hdr = hdr(R); x.actor_id = (uint8_t)R.below(4); x.uid = R.u32() | 1u;
            x.pos[0] = 1.f; x.pos[1] = 2.f; x.pos[2] = 3.f;
            x.rot[0] = 0.f; x.rot[1] = 0.f; x.rot[2] = 0.f; x.rot[3] = 1.f; x.scale = 1.f;
            return x;
        });
        fuzz_struct<ae::OpReject>("adv_editor OpReject", R, iters, [&](Rng& R) {
            ae::OpReject x; x.hdr = hdr(R); x.client_op_id = R.u32();
            x.reason = (uint8_t)(1 + R.below(6)); x.holder_id = (uint8_t)R.below(4); x.uid = R.u32();
            return x;
        });
    }
    // wire/adventure.h K_HOST_ADV (BUG-1607)
    fuzz_struct<wire::adventure::HostAdventure>("adventure HostAdventure", R, iters, [](Rng& R) {
        wire::adventure::HostAdventure x;
        x.active = (uint8_t)R.below(2);
        if (x.active) {
            x.raw_key.v[0] = R.u32() | 1u; x.raw_key.v[1] = 0x366A930Du; x.raw_key.v[2] = 0x408A0000u;
            x.mission.v[0] = R.u32() | 1u; x.mission.v[1] = 0x366A930Du; x.mission.v[2] = R.u32();
            uint32_t len = R.below((uint32_t)wire::adventure::kMaxTitleLen + 1);
            x.title.reserve(len);
            for (uint32_t i = 0; i < len; i++)
                x.title.push_back((char)('a' + R.below(26)));
        }
        return x;
    });
    // wire/rivals_faction.h (MSG_RIVALS_FACTION 81)
    fuzz_struct<RivalsFactionHdr>("rivals_faction Header", R, iters, [](Rng& R) {
        return RivalsFactionHdr{(::rivals::Stage)R.below(::rivals::kStages), (uint8_t)(1 + R.below(255))};
    });
    // wire/tribe_anim.h (MSG_TRIBE_ANIM 71)
    namespace ta = wire::tribe_anim;
    fuzz_struct<ta::Wait>("tribe_anim Wait", R, iters, [](Rng& R) {
        return ta::Wait{R.below(2) ? (uint8_t)ta::K_GAMEOVER : (uint8_t)ta::K_HOST_PAUSE, R.u8()};
    });
    fuzz_struct<ta::Air>("tribe_anim Air", R, iters, [](Rng& R) {
        ta::Air x;
        int n = (int)R.below(32);
        for (int i = 0; i < n; i++)
            x.v.push_back({(uint16_t)R.below(1000), (float)((int)R.below(2000) - 1000) / 10.f});
        return x;
    });
    fuzz_struct<ta::Hold>("tribe_anim Hold", R, iters, [](Rng& R) {
        ta::Hold x;
        x.with_item = R.below(2) != 0;
        int n = (int)R.below(32);
        for (int i = 0; i < n; i++)
            x.v.push_back({(uint16_t)R.below(1000), R.u32(), x.with_item ? R.u8() : (uint8_t)0});
        return x;
    });
    // wire/creature_social.h (MSG_SOCIAL, BUG-1999)
    namespace cs = wire::creature_social;
    fuzz_struct<cs::Engage>(
        "social Engage", R, iters,
        [](Rng& R) {
            cs::Engage x;
            x.id = R.u16();
            x.has_pack_limit = R.below(2) != 0;
            x.pack_limit = (uint8_t)R.below(4);
            x.has_seq = x.has_pack_limit && R.below(2) != 0;
            x.seq = x.has_seq ? (uint16_t)(1 + R.below(65534)) : 0;
            return x;
        },
        [](const cs::Engage&) { return 3u; });
    fuzz_struct<cs::Cancel>(
        "social Cancel", R, iters,
        [](Rng& R) {
            return cs::Cancel{R.u16(), R.below(2) ? (uint16_t)(1 + R.below(65534)) : (uint16_t)0};
        },
        [](const cs::Cancel&) { return 3u; });
    fuzz_struct<cs::Act>(
        "social Act", R, iters,
        [](Rng& R) {
            cs::Act x;
            x.id = R.u16();
            x.ability_type = R.u32();
            x.has_details = R.below(2) != 0;
            if (x.has_details) {
                x.key = R.u32();
                x.pts = (float)((int)R.below(200) - 100) / 10.f;
                x.seq = R.below(2) ? (uint16_t)(1 + R.below(65534)) : 0;
            }
            return x;
        },
        [](const cs::Act&) { return 7u; });
    fuzz_struct<cs::Prompt>(
        "social Prompt", R, iters,
        [](Rng& R) {
            uint8_t cnt = (uint8_t)(1 + R.below(6));
            uint8_t idx = (uint8_t)R.below(cnt);
            return cs::Prompt{R.u16(), idx, cnt, R.u32(), R.u32(), R.u32(),
                              R.below(2) ? (uint16_t)(1 + R.below(65534)) : (uint16_t)0};
        },
        [](const cs::Prompt&) { return 17u; });
    fuzz_struct<cs::Progress>(
        "social Progress", R, iters,
        [](Rng& R) {
            uint8_t needed = (uint8_t)(1 + R.below(10));
            uint8_t done = (uint8_t)R.below(needed + 1);
            return cs::Progress{R.u16(), done, needed, R.below(2) ? (uint16_t)(1 + R.below(65534)) : (uint16_t)0};
        },
        [](const cs::Progress&) { return 5u; });
    fuzz_struct<cs::Result>(
        "social Result", R, iters,
        [](Rng& R) {
            return cs::Result{R.u16(), (uint8_t)R.below(4), R.below(2) != 0, R.u32(), (float)R.below(500),
                              R.below(2) ? (uint16_t)(1 + R.below(65534)) : (uint16_t)0};
        },
        [](const cs::Result&) { return 13u; });
    // wire/tribe_cmd.h (MSG_TRIBE_CMD, BUG-1999)
    namespace tc = wire::tribe_cmd;
    fuzz_struct<tc::Command>(
        "tribe_cmd Cmd", R, iters,
        [](Rng& R) {
            tc::Command x;
            bool mv = R.below(3) == 0;
            x.kind = mv ? tc::kKindMoveTool : (uint8_t)R.below(8);
            int n = (int)R.below(12);
            for (int i = 0; i < n; i++)
                x.ids.push_back(R.u16());
            x.action = (int32_t)R.below(64);
            x.target = {(uint8_t)R.below(3), R.u16(), R.u32(),
                        {(float)((int)R.below(200) - 100), (float)((int)R.below(200) - 100),
                         (float)((int)R.below(200) - 100)}};
            x.pos = {(float)((int)R.below(200) - 100), (float)((int)R.below(200) - 100),
                     (float)((int)R.below(200) - 100)};
            if (mv) {
                x.has_move_ext = true;
                x.rot = {0.f, 0.f, 0.f, 1.f};
                x.has_final = R.below(2) != 0;
                x.is_final = x.has_final && R.below(2) != 0;
            }
            return x;
        },
        [](const tc::Command& x) {
            size_t base = 37u + 2u * x.ids.size();
            return x.kind == tc::kKindMoveTool ? base + 16u : base;
        });
}

// Generic helper for free-function write(Writer&, T) / read(Reader&, T) codecs (BUG-1702).
template <class T, class WriteFn, class ReadFn>
static void fuzz_codec(const char* name, Rng& R, int iters, const std::function<T(Rng&)>& gen, WriteFn write_fn,
                       ReadFn read_fn, bool check_prefixes = true)
{
    CodecStats st;
    std::vector<std::vector<uint8_t>> corpus;
    for (int i = 0; i < 48; i++) {
        T x = gen(R);
        Writer w;
        write_fn(w, x);
        auto b = w.data;
        Exact e(b);
        Reader r(e.data(), e.n);
        T y{};
        CHECK(read_fn(r, y), "%s: valid encoding (%zu bytes) rejected", name, b.size());
        CHECK(r.left() == 0, "%s: %zu bytes left after reading", name, r.left());
        Writer w2;
        write_fn(w2, y);
        CHECK(w2.data == b, "%s: re-encoding differs", name);
        st.roundtrips++;
        if (check_prefixes) {
            for (size_t k = 0; k < b.size(); k++) {
                std::vector<uint8_t> pre(b.begin(), b.begin() + (long)k);
                Exact ep(pre);
                Reader rp(ep.data(), ep.n);
                T z{};
                CHECK(!read_fn(rp, z), "%s: strict prefix %zu/%zu accepted", name, k, b.size());
                st.prefixes++;
            }
        }
        corpus.push_back(std::move(b));
    }
    for (int i = 0; i < iters; i++) {
        auto m = mutate(R, corpus[R.below((uint32_t)corpus.size())]);
        Exact e(m);
        Reader r(e.data(), e.n);
        T y{};
        st.mutations++;
        if (!read_fn(r, y))
            continue;
        st.accepted++;
        Writer w2;
        write_fn(w2, y);
        Exact e2(w2.data);
        Reader r2(e2.data(), e2.n);
        T z{};
        CHECK(read_fn(r2, z) && r2.left() == 0, "%s: accepted mutation failed re-decode", name);
    }
    printf("  %-22s %3d round trips, %5d prefixes, %6d mutations (%d accepted)\n", name, st.roundtrips, st.prefixes,
           st.mutations, st.accepted);
}

// BUG-1702: Full v0.8.7 decoder fuzz coverage across GA Play/Editor, Civ/Space Planner/Ornaments/Comm,
// Tribe Rivals/Anim split, Cell Rivals, and Creature Rivals codecs.
static void fuzz_v087_logic(uint64_t seed, int iters)
{
    printf("v0.8.7 logic codecs (%d mutations each)\n", iters);
    Rng R(seed);
    auto mk_run_hdr = [](Rng& R) {
        wire::adventure::RunHeader h;
        h.mission = key3(R);
        h.run_id = R.u32() | 1u;
        return h;
    };
    auto mk_goal = [](Rng& R) {
        wire::adventure::GoalData g;
        g.act = R.below(wire::adventure::kMaxAct + 1);
        g.slot = R.below(wire::adventure::kMaxGoalSlot + 1);
        g.kind = R.below(10);
        g.target = R.u32();
        g.secondary = R.u32();
        g.required = 1u + R.below(10);
        g.object_id = R.u32();
        g.count = R.below(10);
        return g;
    };
    auto fin = [](Rng& R, float lo = -500.f, float hi = 500.f) {
        return lo + (hi - lo) * ((float)R.below(10001) / 10000.f);
    };

    // ---- GA Play & Editor extended codecs (adventure_logic.h) ----
    namespace ae = adventure::ext;
    namespace ed = adv_editor_ext;
    fuzz_struct<ae::Presence>("ga Presence", R, iters, [&](Rng& R) {
        ae::Presence x;
        x.active = (uint8_t)R.below(2);
        x.state = (uint8_t)R.below(11);
        x.raw_key = key3(R);
        x.mission = key3(R);
        x.title = R.str(wire::adventure::kMaxTitleLen);
        return x;
    });
    fuzz_struct<ae::LeaderInfo>("ga LeaderInfo", R, iters, [&](Rng& R) {
        return ae::LeaderInfo{key3(R), (uint8_t)R.below(8), (uint8_t)R.below(17)};
    });
    fuzz_struct<ae::RelayEnvelope>("ga RelayEnv", R, iters, [&](Rng& R) {
        ae::RelayEnvelope x;
        x.target_peer = R.u8();
        x.orig_sender = R.u8();
        x.inner_kind = R.u8();
        x.reliable = (uint8_t)R.below(2);
        size_t n = R.below(64);
        x.payload.resize(n);
        for (auto& b : x.payload)
            b = R.u8();
        return x;
    });
    fuzz_struct<ae::ProposeDelta>("ga ProposeDelta", R, iters, [&](Rng& R) {
        int8_t d = R.below(2) ? (int8_t)(1 + R.below(16)) : (int8_t)-(1 + (int)R.below(16));
        return ae::ProposeDelta{mk_run_hdr(R), mk_goal(R), d};
    });
    fuzz_struct<ae::Uncredit>("ga Uncredit", R, iters, [&](Rng& R) {
        return ae::Uncredit{mk_run_hdr(R), R.u32() | 1u, mk_goal(R)};
    });
    fuzz_struct<ae::DeathDelta>("ga DeathDelta", R, iters, [&](Rng& R) {
        return ae::DeathDelta{mk_run_hdr(R), R.u32() | 1u, (uint8_t)(1 + R.below(16)), (uint8_t)R.below(5)};
    });
    fuzz_struct<ae::PropEvent>("ga PropEvent", R, iters, [&](Rng& R) {
        ae::PropEvent x;
        x.hdr = mk_run_hdr(R);
        x.subtype = (uint8_t)(ae::PROP_DAMAGE + R.below(ae::PROP_PAD_FX - ae::PROP_DAMAGE + 1));
        x.obj_id = R.u32();
        x.class_id = (int32_t)R.below(64);
        x.pos[0] = fin(R); x.pos[1] = fin(R); x.pos[2] = fin(R);
        x.hp = fin(R, 0.f, 5000.f);
        x.max_hp = fin(R, 0.f, 5000.f);
        x.actor_id = (uint8_t)R.below(8);
        x.extra = R.u32();
        return x;
    });
    fuzz_struct<ae::AbilityFx>("ga AbilityFx", R, iters, [&](Rng& R) {
        ae::AbilityFx x;
        x.hdr = mk_run_hdr(R);
        x.op = (uint8_t)(ae::AB_STUN + R.below(ae::AB_POSSE_DISMISS - ae::AB_STUN + 1));
        x.target_host_key = R.u32();
        x.class_id = (int32_t)R.below(64);
        x.ability_type = R.u32();
        x.duration = fin(R, 0.f, 600.f);
        x.magnitude = fin(R, 0.f, 5000.f);
        x.dir[0] = fin(R, -1.f, 1.f); x.dir[1] = fin(R, -1.f, 1.f); x.dir[2] = fin(R, -1.f, 1.f);
        return x;
    });
    fuzz_struct<ae::TimeSync>("ga TimeSync", R, iters, [&](Rng& R) {
        ae::TimeSync x;
        x.hdr = mk_run_hdr(R);
        x.op = R.below(2) ? (uint8_t)ae::TIME_PAUSE : (uint8_t)ae::TIME_SPEED;
        x.value = x.op == ae::TIME_PAUSE ? (int32_t)R.below(2) : (int32_t)R.below(3);
        return x;
    });
    fuzz_struct<ae::VehicleBatch>("ga VehicleBatch", R, iters / 2, [&](Rng& R) {
        ae::VehicleBatch x;
        x.hdr = mk_run_hdr(R);
        x.time_ms = R.u32();
        int n = (int)R.below(8);
        for (int i = 0; i < n; i++) {
            ae::VehicleSample s;
            s.host_key = R.u32() | 1u;
            s.marker_hash = R.u32();
            s.class_id = (int32_t)R.below(64);
            s.pos[0] = fin(R); s.pos[1] = fin(R); s.pos[2] = fin(R);
            s.rot[0] = 0.f; s.rot[1] = 0.f; s.rot[2] = 0.f; s.rot[3] = 1.f;
            s.hp = fin(R, 0.f, 5000.f);
            s.max_hp = fin(R, 0.f, 5000.f);
            s.flags = (uint8_t)R.below(2);
            x.vehicles.push_back(s);
        }
        return x;
    });
    fuzz_struct<ae::PartyLifeMsg>("ga PartyLifeMsg", R, iters, [&](Rng& R) {
        return ae::PartyLifeMsg{
            mk_run_hdr(R),
            (uint8_t)(ae::LIFE_STATE + R.below(ae::LIFE_OUT_OF_LIVES - ae::LIFE_STATE + 1)),
            (uint8_t)R.below(8),
            (uint8_t)R.below(33),
            R.u8(),
        };
    });
    fuzz_struct<ed::EdPresence>("ed EdPresence", R, iters, [&](Rng& R) {
        return ed::EdPresence{key3(R), (uint8_t)R.below(2)};
    });
    fuzz_struct<ed::EdLeader>("ed EdLeader", R, iters, [&](Rng& R) {
        return ed::EdLeader{key3(R), (uint8_t)R.below(8), (uint8_t)R.below(17)};
    });
    fuzz_struct<ed::BlobChunk>("ed BlobChunk", R, iters / 2, [&](Rng& R) {
        ed::BlobChunk c;
        c.draft_key = key3(R);
        c.session_id = R.u32() | 1u;
        c.blob_id = R.u32() | 1u;
        c.blob_kind = R.below(2) ? (uint8_t)ed::BLOB_RESOURCE : (uint8_t)ed::BLOB_TERRAFORM;
        c.actor_id = (uint8_t)R.below(8);
        c.chunk_total = (uint16_t)(1 + R.below(8));
        c.chunk_idx = (uint16_t)R.below(c.chunk_total);
        c.total_bytes = 1u + R.below(4096);
        c.crc32 = R.u32();
        size_t n = 1u + R.below(128);
        c.data.resize(n);
        for (auto& b : c.data)
            b = R.u8();
        return c;
    });
    fuzz_struct<ed::TestPlayMsg>("ed TestPlay", R, iters, [&](Rng& R) {
        return ed::TestPlayMsg{key3(R), R.u32() | 1u, (uint8_t)R.below(2)};
    });
    // Also fuzz split_blob -> BlobAssembler round-trip + corrupted chunks
    {
        ed::BlobAssembler asm_;
        for (int i = 0; i < 32; i++) {
            std::vector<uint8_t> raw(1 + R.below(2500));
            for (auto& b : raw)
                b = R.u8();
            auto chunks = ed::split_blob(key3(R), 1u, (uint32_t)(i + 1), ed::BLOB_RESOURCE, 1, raw);
            std::vector<uint8_t> out;
            bool done = false;
            for (const auto& ch : chunks)
                done = asm_.push(ch, out);
            CHECK(done && out == raw, "ed BlobAssembler round-trip");
        }
    }

    // ---- Civ & Space Planner / Ornaments / Comm / Rivals codecs ----
    fuzz_codec<civlogic::SpacePlannerSyncMsg>(
        "civ SpacePlanner", R, iters / 2,
        [&](Rng& R) {
            civlogic::SpacePlannerSyncMsg m;
            m.place = R.u32() | 0x40000000u;
            m.city_pos = {fin(R), fin(R), fin(R)};
            int nr = (int)R.below(4);
            for (int i = 0; i < nr; i++)
                m.removed.push_back({R.u32(), {fin(R), fin(R), fin(R)}});
            int nm = (int)R.below(4);
            for (int i = 0; i < nm; i++)
                m.moved.push_back({R.u32(), {fin(R), fin(R), fin(R)}, {fin(R), fin(R), fin(R)}});
            int na = (int)R.below(4);
            for (int i = 0; i < na; i++)
                m.added.push_back({R.u32(), {fin(R), fin(R), fin(R)}, {R.u32(), R.u32(), R.u32()}});
            int nrt = (int)R.below(4);
            for (int i = 0; i < nrt; i++)
                m.removed_turrets.push_back({fin(R), fin(R), fin(R)});
            m.turret_delta = (int8_t)((int)R.below(17) - 8);
            return m;
        },
        [](Writer& w, const civlogic::SpacePlannerSyncMsg& m) {
            civlogic::write_space_planner_sync(w, m);
        },
        [](Reader& r, civlogic::SpacePlannerSyncMsg& out) {
            if (r.u8() != civlogic::kCmdSpacePlannerSync || !r.ok())
                return false;
            return civlogic::read_space_planner_sync(r, out);
        });

    namespace crl = civ_rivals_logic;
    fuzz_codec<crl::PlannerSyncMsg>(
        "civ PlannerSync", R, iters / 2,
        [&](Rng& R) {
            crl::PlannerSyncMsg m;
            m.ci = (uint8_t)R.below(16);
            int nr = (int)R.below(3);
            for (int i = 0; i < nr; i++)
                m.removed.push_back({R.u32(), {fin(R), fin(R), fin(R)}, fin(R, 0.f, 5000.f)});
            int nm = (int)R.below(3);
            for (int i = 0; i < nm; i++)
                m.moved.push_back({R.u32(), {fin(R), fin(R), fin(R)}, {fin(R), fin(R), fin(R)}});
            int na = (int)R.below(3);
            for (int i = 0; i < na; i++)
                m.added.push_back({R.u32(), {fin(R), fin(R), fin(R)}, fin(R, 0.f, 5000.f)});
            m.turret_delta = (int8_t)((int)R.below(11) - 5);
            int nt = (int)R.below(3);
            for (int i = 0; i < nt; i++)
                m.removed_turrets.push_back({fin(R), fin(R), fin(R)});
            m.net_spend = fin(R, -10000.f, 10000.f);
            if (R.below(2)) {
                m.wall_style = R.u32() | 1u;
                int nro = (int)R.below(3);
                for (int i = 0; i < nro; i++)
                    m.removed_ornaments.push_back({fin(R), fin(R), fin(R)});
                int nao = (int)R.below(3);
                for (int i = 0; i < nao; i++)
                    m.added_ornaments.push_back({R.u32() | 1u, {fin(R), fin(R), fin(R)}});
            }
            return m;
        },
        [](Writer& w, const crl::PlannerSyncMsg& m) { crl::write_planner_sync(w, m); },
        [](Reader& r, crl::PlannerSyncMsg& out) {
            if (r.u8() != crl::kCmdPlannerSync || !r.ok())
                return false;
            return crl::read_planner_sync(r, out);
        },
        /*check_prefixes=*/false); // optional ornament magic tail allows base prefix

    fuzz_codec<crl::PieActionMsg>(
        "civ PieAction", R, iters,
        [&](Rng& R) {
            return crl::PieActionMsg{(crl::PieOp)(1 + R.below(4)), R.u8(), R.u32(), {fin(R), fin(R), fin(R)}};
        },
        [](Writer& w, const crl::PieActionMsg& m) { crl::write_pie_action(w, m); },
        [](Reader& r, crl::PieActionMsg& out) {
            if (r.u8() != crl::kCmdPieAction || !r.ok())
                return false;
            return crl::read_pie_action(r, out);
        });

    fuzz_codec<crl::CommActionMsg>(
        "civ CommAction", R, iters,
        [&](Rng& R) {
            static const uint32_t kActs[] = {0x91386D6Cu, 0xE7977907u, 0x3EF09234u, 0x70C14C34u,
                                             0x410C4A65u, 0x26B14441u, 0xCADAC8A0u, 0x6BA64250u};
            return crl::CommActionMsg{kActs[R.below(8)], R.u32(), R.u32(), R.u8(), fin(R, -5000.f, 5000.f)};
        },
        [](Writer& w, const crl::CommActionMsg& m) { crl::write_comm_action(w, m); },
        [](Reader& r, crl::CommActionMsg& out) { return crl::read_comm_action(r, out); });

    fuzz_codec<crl::TradePromptMsg>(
        "civ TradePrompt", R, iters,
        [](Rng& R) { return crl::TradePromptMsg{R.u32() | 1u, (uint8_t)R.below(20)}; },
        [](Writer& w, const crl::TradePromptMsg& m) { crl::write_trade_prompt(w, m); },
        [](Reader& r, crl::TradePromptMsg& out) { return crl::read_trade_prompt(r, out); });

    fuzz_codec<crl::GiftMsg>(
        "civ Gift", R, iters,
        [&](Rng& R) {
            return crl::GiftMsg{(uint8_t)R.below(crl::kMaxPlayers),
                                R.below(2) ? crl::GiftKind::Money : crl::GiftKind::Spice, fin(R, 1.f, 5000.f)};
        },
        [](Writer& w, const crl::GiftMsg& m) { crl::write_gift(w, m); },
        [](Reader& r, crl::GiftMsg& out) { return crl::read_gift(r, out); });

    fuzz_codec<crl::DiploGiftMsg>(
        "civ DiploGift", R, iters,
        [&](Rng& R) { return crl::DiploGiftMsg{(uint8_t)R.below(crl::kMaxPlayers), fin(R, 1.f, 5000.f)}; },
        [](Writer& w, const crl::DiploGiftMsg& m) { crl::write_diplo_gift(w, m); },
        [](Reader& r, crl::DiploGiftMsg& out) { return crl::read_diplo_gift(r, out); });

    fuzz_codec<crl::SwAckMsg>(
        "civ SwAck", R, iters,
        [](Rng& R) { return crl::SwAckMsg{(uint8_t)R.below(12)}; },
        [](Writer& w, const crl::SwAckMsg& m) { crl::write_sw_ack(w, m); },
        [](Reader& r, crl::SwAckMsg& out) { return crl::read_sw_ack(r, out); });

    fuzz_codec<crl::NationMemory>(
        "civ SavedNations", R, iters / 2,
        [&](Rng& R) {
            crl::NationMemory mem;
            int n = (int)R.below(5);
            for (int i = 0; i < n; i++)
                mem.by_key["p" + std::to_string(i)] = {R.u32() | 1u, {fin(R), fin(R), fin(R)},
                                                       (int8_t)(R.below(4) == 0 ? -1 : (int)R.below(3))};
            return mem;
        },
        [](Writer& w, const crl::NationMemory& m) { crl::write_saved_nations(w, m); },
        [](Reader& r, crl::NationMemory& out) { return crl::read_saved_nations(r, out); });

    // ---- Tribe Rivals & Tribe anim split codecs ----
    namespace trl = tribe_rivals;
    fuzz_codec<trl::GiftMsg>(
        "tribe Gift", R, iters,
        [](Rng& R) {
            return trl::GiftMsg{(uint8_t)R.below(rivals::kMaxPlayers), (uint8_t)R.below(rivals::kMaxPlayers),
                                R.below(2) ? trl::GiftKind::Food : trl::GiftKind::Tool, (int32_t)R.below(100)};
        },
        [](Writer& w, const trl::GiftMsg& m) { trl::write_gift(w, m); },
        [](Reader& r, trl::GiftMsg& out) { return trl::read_gift(r, out); });

    fuzz_codec<trl::PvpHitMsg>(
        "tribe PvpHit", R, iters,
        [&](Rng& R) {
            auto k = (trl::PvpHitKind)(1 + R.below(4));
            float amt = k == trl::PvpHitKind::RaidFood ? fin(R, 1.f, 25.f) : fin(R, 1.f, 500.f);
            return trl::PvpHitMsg{(uint8_t)R.below(rivals::kMaxPlayers), (uint8_t)R.below(rivals::kMaxPlayers), k,
                                  R.u16(), amt};
        },
        [](Writer& w, const trl::PvpHitMsg& m) { trl::write_pvp_hit(w, m); },
        [](Reader& r, trl::PvpHitMsg& out) { return trl::read_pvp_hit(r, out); });

    fuzz_codec<trl::FoodSyncMsg>(
        "tribe FoodSync", R, iters,
        [](Rng& R) {
            return trl::FoodSyncMsg{(trl::CustomOp)(1 + R.below(7)), (uint8_t)R.below(rivals::kMaxPlayers),
                                    (int32_t)R.u32(), R.u32()};
        },
        [](Writer& w, const trl::FoodSyncMsg& m) { trl::write_food_sync(w, m); },
        [](Reader& r, trl::FoodSyncMsg& out) { return trl::read_food_sync(r, out); });

    // Fuzz tribe_logic::split_anim_payload on random/mutated payloads
    for (int i = 0; i < iters / 4; i++) {
        std::vector<uint8_t> raw(R.below(600));
        for (auto& b : raw)
            b = R.u8();
        auto chunks = tribe_logic::split_anim_payload(raw.data(), raw.size(), 64);
        CHECK(raw.empty() || !chunks.empty(), "tribe split_anim_payload empty output");
    }

    // ---- Cell Rivals & Creature Rivals codecs ----
    namespace cel = cell_rivals_logic;
    fuzz_codec<cel::PvpKillMsg>(
        "cell PvpKill", R, iters,
        [&](Rng& R) {
            return cel::PvpKillMsg{(uint8_t)R.below(rivals::kMaxPlayers), fin(R), fin(R), fin(R),
                                   fin(R, 0.1f, 50.f), (uint8_t)R.below(17)};
        },
        [](Writer& w, const cel::PvpKillMsg& m) { cel::write_pvp_kill(w, m); },
        [](Reader& r, cel::PvpKillMsg& out) { return cel::read_pvp_kill(r, out); });

    fuzz_codec<cel::FoodRollbackMsg>(
        "cell FoodRollback", R, iters,
        [](Rng& R) { return cel::FoodRollbackMsg{-(int32_t)(1 + R.below(50)), R.below(2) != 0}; },
        [](Writer& w, const cel::FoodRollbackMsg& m) { cel::write_food_rollback(w, m.delta, m.plant); },
        [](Reader& r, cel::FoodRollbackMsg& out) { return cel::read_food_rollback(r, out); },
        /*check_prefixes=*/false); // optional trailing plant byte

    namespace cre = creature_rivals_logic;
    fuzz_codec<cre::ProgressMsg>(
        "creature Progress", R, iters,
        [&](Rng& R) {
            cre::ProgressMsg m;
            m.brain_level = (uint8_t)R.below(6);
            m.dna = fin(R, 0.f, 5000.f);
            m.evo_bar = fin(R, 0.f, 5000.f);
            m.parts_total = (uint16_t)R.below(64);
            int n = (int)R.below(6);
            for (int i = 0; i < n; i++)
                m.parts.push_back({R.u32(), R.u32()});
            return m;
        },
        [](Writer& w, const cre::ProgressMsg& m) { cre::write_progress(w, m); },
        [](Reader& r, cre::ProgressMsg& out) { return cre::read_progress(r, out); });

    fuzz_codec<cre::PvpHitMsg>(
        "creature PvpHit", R, iters,
        [&](Rng& R) {
            return cre::PvpHitMsg{(uint8_t)R.below(rivals::kMaxPlayers), (uint8_t)R.below(rivals::kMaxPlayers),
                                  fin(R, 1.f, 500.f), (int32_t)R.below(8)};
        },
        [](Writer& w, const cre::PvpHitMsg& m) { cre::write_pvp_hit(w, m); },
        [](Reader& r, cre::PvpHitMsg& out) { return cre::read_pvp_hit(r, out); });

    // PRB-10: Space colony v2 cities and AdvDbpfAsm chunk reassembler
    {
        std::vector<std::vector<uint8_t>> city_corpus;
        for (int i = 0; i < 32; i++) {
            std::vector<wire::space_map::City> cities;
            std::vector<spaceallies::CityExtra> extras;
            int nc = 1 + (int)R.below(4);
            for (int c = 0; c < nc; c++) {
                wire::space_map::City ct{};
                ct.pos[0] = fin(R, -100.f, 100.f);
                ct.pos[1] = fin(R, -100.f, 100.f);
                ct.pos[2] = fin(R, -100.f, 100.f);
                ct.wall = R.u32();
                ct.name = R.str(16);
                cities.push_back(ct);
                spaceallies::CityExtra ex{};
                for (size_t s = 0; s < spaceallies::kCitySummaryCount; s++)
                    ex.summary[s] = (uint16_t)R.below(8);
                int no = (int)R.below(4);
                for (int o = 0; o < no; o++) {
                    std::array<uint8_t, spaceallies::kCityOrnamentBytes> orn{};
                    for (auto& b : orn)
                        b = R.u8();
                    ex.ornaments.push_back(orn);
                }
                extras.push_back(std::move(ex));
            }
            auto blob = spaceallies::put_cities_v2(cities, extras);
            std::vector<wire::space_map::City> dec_c;
            std::vector<spaceallies::CityExtra> dec_e;
            CHECK(spaceallies::get_cities_v2(blob, dec_c, dec_e) && dec_c.size() == cities.size(),
                  "get_cities_v2 round trip failed");
            city_corpus.push_back(std::move(blob));
        }
        for (int i = 0; i < iters; i++) {
            auto m = mutate(R, city_corpus[R.below((uint32_t)city_corpus.size())]);
            std::vector<wire::space_map::City> dec_c;
            std::vector<spaceallies::CityExtra> dec_e;
            if (spaceallies::get_cities_v2(m, dec_c, dec_e)) {
                auto re = spaceallies::put_cities_v2(dec_c, dec_e);
                std::vector<wire::space_map::City> dec_c2;
                std::vector<spaceallies::CityExtra> dec_e2;
                CHECK(spaceallies::get_cities_v2(re, dec_c2, dec_e2), "get_cities_v2 re-decode failed");
            }
        }
        spacelogic::AdvDbpfAsm dbpf_asm;
        std::vector<uint8_t> done_buf;
        for (int i = 0; i < iters / 2; i++) {
            uint32_t sid = R.below(4) ? (1u + R.below(12)) : R.u32();
            uint32_t gid = R.u32();
            uint32_t total = R.below(4) ? (1u + R.below(4096)) : R.u32();
            uint32_t off = R.below(2) ? (R.below(6) * (uint32_t)spacelogic::AdvDbpfAsm::kChunkBytes) : R.u32();
            size_t len = R.below(spacelogic::AdvDbpfAsm::kChunkBytes + 16);
            std::vector<uint8_t> chunk(len);
            for (auto& b : chunk)
                b = R.u8();
            uint32_t hash = R.below(2) ? spacelogic::AdvDbpfAsm::fnv1a(chunk.data(), chunk.size()) : R.u32();
            dbpf_asm.add_chunk(sid, gid, hash, total, off, chunk.data(), chunk.size(), (double)(i % 60), done_buf);
        }
    }
}

#ifdef FUZZ_LIBFUZZER
// make fuzz: one target for all decoders, the first byte picks the decoder
extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    if (size < 1)
        return 0;
    std::vector<uint8_t> v(data + 1, data + size);
    Reader r(v.data(), v.size());
    switch (data[0] % 21) {
    case 0: { Hello x; x.read(r); break; }
    case 1: { Welcome x; x.read(r); break; }
    case 2: { PlayerState x; x.read(r); break; }
    case 3: { NpcSpawn x; x.read(r); break; }
    case 4: { NpcStateBatch x; x.read(r); break; }
    case 5: { WorldChunk x; x.read(r); break; }
    case 6: { DiscoverReply x; x.read(r); break; }
    case 7: { std::vector<uint8_t> out; dbpf::refpack_decode(v.data(), v.size(), out); break; }
    case 8: { dbpf::Package p; if (p.load(v)) for (auto& e : p.entries()) { std::vector<uint8_t> o; p.read(e, o); } break; }
    case 9: { std::vector<uint32_t> i; dbpf::find_keys(v, 0x2B978C46u, 0x40626200u, i); std::string a, b; dbpf::metadata_names(v, a, b); break; }
    case 10: { upd::Pack p; std::string e; upd::parse_pack(v, p, e); break; }
    case 11: {
        Connection rx;
        rx.conn_id = v.size() >= 10 ? Connection::peek_conn(v.data(), v.size()) : 0;
        rx.on_packet(v.data(), v.size(), 1000, [](uint8_t, Reader& pr) { std::vector<uint8_t> s(pr.left()); pr.raw(s.data(), s.size()); });
        break;
    }
    case 12: { // a game module payload (mods/coop/wire + portable logic codecs): the next byte picks the struct
        constexpr size_t n = sizeof kWireDecoders / sizeof kWireDecoders[0];
        if (v.empty())
            break;
        Reader rw(v.data() + 1, v.size() - 1);
        if (WireDec d = kWireDecoders[v[0] % n])
            d(rw);
        break;
    }
    case 13: {
        std::vector<library::IndexEntry> idx;
        library::ListMsg lm;
        library::PngMsg pm;
        library::decode_index(v.data(), v.size(), idx);
        library::decode_list(v.data(), v.size(), lm);
        library::decode_png_msg(v.data(), v.size(), pm);
        break;
    }
    case 14: { // net::diag (MSG_DIAG payloads)
        if (v.empty())
            break;
        Reader rd(v.data() + 1, v.size() - 1);
        switch (v[0] % 4) {
        case 0: { net::diag::Mark m; m.read(rd); break; }
        case 1: { net::diag::ClockAns a; a.read(rd); break; }
        case 2: { net::diag::ResultMsg m; m.read(rd); break; }
        case 3: { net::diag::Digest d; d.read(rd); break; }
        }
        break;
    }
    case 15: { // net::sreport (check_zip + Round state machine)
        namespace sr = net::sreport;
        std::string why;
        sr::check_zip(v.data(), v.size(), &why);
        sr::Round rd;
        rd.id = 1;
        rd.guests.push_back(sr::Guest{1, "g"});
        rd.on_answer(1, sr::Answer{1, true, (uint32_t)v.size()}, 1.0);
        for (size_t off = 0; off < v.size(); off += sr::kChunkBytes) {
            sr::Piece p{};
            p.round = 1;
            p.offset = (uint32_t)off;
            p.n = (uint16_t)std::min<size_t>(sr::kChunkBytes, v.size() - off);
            p.data = v.data() + off;
            rd.on_piece(1, p, 2.0);
        }
        rd.on_done(1, sr::Done{1, sr::crc32(v.data(), v.size())}, 3.0);
        break;
    }
    case 16: { // misc (lobby table, creation chunk_add, snapshot_time, utf8 helpers)
        std::vector<LobbyEntry> lob;
        bool roles = false;
        Reader rl(v.data(), v.size());
        read_lobby(rl, lob, roles, true);
        Reader rt(v.data(), v.size());
        (void)snapshot_time(rt, v.empty() ? 0 : (v[0] % 64));
        ChunkRx crx;
        if (v.size() >= 12) {
            Reader rc(v.data(), v.size());
            uint32_t id = rc.u32(), total = rc.u32(), off = rc.u32();
            chunk_add(crx, id, total, off, rc.cur(), rc.left(), 900, 1u << 16);
        }
        std::string s(v.begin(), v.end());
        (void)utf8::player_name(s);
        (void)utf8::cut_bytes(s, v.empty() ? 0 : v[0]);
        (void)utf8::head(s, v.empty() ? 0 : (v[0] & 31));
        (void)utf8::columns(s);
        break;
    }
    case 17: { // partprops
        partprops::Part p;
        if (partprops::parse(v.data(), v.size(), 0x12345678u, p)) {
            std::vector<partprops::Part> have{p};
            (void)partprops::nearest(p, have);
        }
        break;
    }
    case 18: { // Session datagram fuzzing (host or guest)
        if (v.empty())
            break;
        g_clock = 1000;
        FakeTransport tr;
        Session s;
        s.set_transport(&tr);
        s.clock = fake_clock;
        s.timeout_ms = 3000;
        std::string err;
        bool as_guest = (v[0] & 1) != 0;
        bool ok = as_guest ? s.join("127.0.0.1", "guest", err) : s.host(kDefaultPort, "host", err);
        if (ok) {
            g_clock += 16;
            Endpoint from{0x0100007F, as_guest ? kDefaultPort : (uint16_t)40001};
            tr.in.emplace_back(from, std::vector<uint8_t>(v.begin() + 1, v.end()));
            s.update();
            s.leave("end");
        }
        break;
    }
    case 19: { // spaceallies::get_cities_v2
        std::vector<wire::space_map::City> cities;
        std::vector<spaceallies::CityExtra> extras;
        if (spaceallies::get_cities_v2(v, cities, extras)) {
            auto re = spaceallies::put_cities_v2(cities, extras);
            std::vector<wire::space_map::City> c2;
            std::vector<spaceallies::CityExtra> e2;
            spaceallies::get_cities_v2(re, c2, e2);
        }
        break;
    }
    case 20: { // spacelogic::AdvDbpfAsm
        if (v.size() < 20)
            break;
        Reader ra(v.data(), v.size());
        uint32_t sid = ra.u32(), gid = ra.u32(), hash = ra.u32(), total = ra.u32(), off = ra.u32();
        spacelogic::AdvDbpfAsm dbpf_asm;
        std::vector<uint8_t> done_buf;
        dbpf_asm.add_chunk(sid, gid, hash, total, off, ra.cur(), ra.left(), 1.0, done_buf);
        break;
    }
    }
    return 0;
}
#else
int main(int argc, char** argv)
{
    uint64_t seed = 1;
    int iters = 6000; // per codec: ~100k struct mutations in all
    if (argc == 2 && !strcmp(argv[1], "--nofix")) { // the code before the bugs this test found
        dbpf::g_bounds_fix = false;
        printf("fixes OFF\n");
    }
    for (int i = 1; i + 1 < argc; i += 2) {
        if (!strcmp(argv[i], "--seed"))
            seed = strtoull(argv[i + 1], nullptr, 0);
        else if (!strcmp(argv[i], "--iters"))
            iters = atoi(argv[i + 1]);
    }
    fuzz_protocol(seed, iters);
    fuzz_diag(seed + 7, iters);
    fuzz_misc(seed + 6, iters);
    fuzz_refpack(seed + 1, iters);
    fuzz_dbpf(seed + 2, iters);
    fuzz_partprops(seed + 23, iters);
    fuzz_sreport(seed + 29, iters);
    fuzz_library(seed + 37, iters);
    // BUG-1744: untrusted wire pre-allocation regression checks (64 MiB RefPack header, 25 MiB sreport answer, 8 MiB trailing chunk)
    {
        uint8_t rp_64m[6] = {0x90, 0xFB, 0x04, 0x00, 0x00, 0x00}; // 4-byte BE size = 64 MiB
        std::vector<uint8_t> out;
        CHECK(!dbpf::refpack_decode(rp_64m, sizeof rp_64m, out) && out.capacity() <= 65536,
              "refpack_decode 64 MiB header pre-allocated %zu", out.capacity());

        sreport::Round rd;
        rd.id = 1;
        rd.guests.push_back(sreport::Guest{1, "Guest"});
        sreport::Answer ans{1, true, sreport::kMaxReport};
        CHECK(rd.on_answer(1, ans, 1.0) == sreport::Why::None && rd.guests[0].data.capacity() <= 65536,
              "sreport::on_answer 25 MiB pre-allocated %zu", rd.guests[0].data.capacity());

        ChunkRx rx;
        uint8_t one = 0x5A;
        // 1-byte trailing chunk claiming 8 MiB total must be dropped with zero allocation
        CHECK(chunk_add(rx, 9, 8u << 20, (8u << 20) - 1, &one, 1, 900, 8u << 20) == Chunk::Drop && !rx.started &&
                  rx.data.capacity() == 0,
              "chunk_add 8 MiB trailing chunk allocated %zu", rx.data.capacity());
        // Sequential >64 KiB buffer grows incrementally and completes cleanly
        const uint32_t big = 100000;
        std::vector<uint8_t> payload(big, 0x3C);
        Chunk last = Chunk::Partial;
        for (uint32_t off = 0; off < big; off += 900) {
            size_t n = std::min<size_t>(900, big - off);
            last = chunk_add(rx, 10, big, off, payload.data() + off, n, 900, 8u << 20);
        }
        CHECK(last == Chunk::Complete && rx.data.size() == big && rx.data == payload,
              "chunk_add >64 KiB sequential failed");
    }
    fuzz_wire(seed + 31, iters);
    fuzz_v087_logic(seed + 41, iters);
    fuzz_pack(seed + 3, iters / 2);
    fuzz_connection(seed + 4, iters * 5);
    fuzz_session(seed + 5, iters * 2);
    printf(g_fail ? "fuzz_decoders: FAILED (%d)\n" : "fuzz_decoders: ALL OK\n", g_fail);
    return g_fail ? 1 : 0;
}
#endif
