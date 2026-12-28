// Phase 0 Infrastructure, Crypto, and Core Equivalence Tests.
// Locks down bit-exact SHA-256, IEEE 802.3 CRC32, sreport ZIP/Round validation,
// UTF-8 helpers, and core lifecycle / guard / ledger / chat / role / lobby / perf /
// world-gating invariants ahead of major refactoring waves.
//
// Build & run under ASan+UBSan:
//   g++ -std=c++20 -O1 -g -Wall -Werror -fsanitize=address,undefined -Imods/coop -o /tmp/infra_crypto_equivalence_tests mods/coop/net/crc32.cpp updater/sha256.cpp tests/infra_crypto_equivalence_tests.cpp
//   /tmp/infra_crypto_equivalence_tests

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "../updater/sha256.h"
#include "call_guard.h"
#include "chat_state.h"
#include "diag_perf.h"
#include "host_world.h"
#include "lifecycle.h"
#include "lobby_state.h"
#include "net/protocol.h"
#include "net/sreport.h"
#include "net/utf8.h"
#include "own_world.h"
#include "player_life.h"
#include "role_logic.h"
#include "swap_ledger.h"

namespace {

int g_checks = 0;
int g_failed = 0;

void check_impl(bool cond, const char* expr, int line)
{
    g_checks++;
    if (!cond) {
        g_failed++;
        std::fprintf(stderr, "FAIL line %d: %s\n", line, expr);
    }
}

#define CHECK(expr) check_impl(static_cast<bool>(expr), #expr, __LINE__)

// Reference incremental SHA-256 matching sporekit/sha256.cpp and updater/sha256.cpp
// so we can verify arbitrary chunked update() equivalence against upd::sha256_hex single-shot.
struct RefSha256 {
    uint32_t h[8];
    uint64_t len = 0;
    uint8_t buf[64]{};
    size_t n = 0;

    RefSha256()
    {
        static const uint32_t init[8] = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                                         0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
        for (int i = 0; i < 8; i++)
            h[i] = init[i];
    }

    static uint32_t ror(uint32_t x, int r) { return (x >> r) | (x << (32 - r)); }

    void block(const uint8_t* p)
    {
        static const uint32_t k[64] = {
            0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u,
            0xab1c5ed5u, 0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu,
            0x9bdc06a7u, 0xc19bf174u, 0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu,
            0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau, 0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
            0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu,
            0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u, 0xa2bfe8a1u, 0xa81a664bu,
            0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u, 0x19a4c116u,
            0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
            0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u,
            0xc67178f2u};
        uint32_t w[64];
        for (int i = 0; i < 16; i++)
            w[i] = ((uint32_t)p[i * 4] << 24) | ((uint32_t)p[i * 4 + 1] << 16) |
                   ((uint32_t)p[i * 4 + 2] << 8) | p[i * 4 + 3];
        for (int i = 16; i < 64; i++) {
            uint32_t s0 = ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ (w[i - 15] >> 3);
            uint32_t s1 = ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; i++) {
            uint32_t S1 = ror(e, 6) ^ ror(e, 11) ^ ror(e, 25);
            uint32_t ch = (e & f) ^ (~e & g);
            uint32_t t1 = hh + S1 + ch + k[i] + w[i];
            uint32_t S0 = ror(a, 2) ^ ror(a, 13) ^ ror(a, 22);
            uint32_t mj = (a & b) ^ (a & c) ^ (b & c);
            uint32_t t2 = S0 + mj;
            hh = g;
            g = f;
            f = e;
            e = d + t1;
            d = c;
            c = b;
            b = a;
            a = t1 + t2;
        }
        h[0] += a;
        h[1] += b;
        h[2] += c;
        h[3] += d;
        h[4] += e;
        h[5] += f;
        h[6] += g;
        h[7] += hh;
    }

    void update(const uint8_t* p, size_t sz)
    {
        len += sz;
        while (sz) {
            size_t t = 64 - n < sz ? 64 - n : sz;
            std::memcpy(buf + n, p, t);
            n += t;
            p += t;
            sz -= t;
            if (n == 64) {
                block(buf);
                n = 0;
            }
        }
    }

    std::string final_hex()
    {
        uint64_t bits = len * 8;
        uint8_t pad = 0x80;
        update(&pad, 1);
        uint8_t z = 0;
        while (n != 56)
            update(&z, 1);
        uint8_t lb[8];
        for (int i = 0; i < 8; i++)
            lb[i] = (uint8_t)(bits >> (56 - 8 * i));
        update(lb, 8);
        uint8_t out[32];
        for (int i = 0; i < 8; i++) {
            out[i * 4] = (uint8_t)(h[i] >> 24);
            out[i * 4 + 1] = (uint8_t)(h[i] >> 16);
            out[i * 4 + 2] = (uint8_t)(h[i] >> 8);
            out[i * 4 + 3] = (uint8_t)h[i];
        }
        char hex[65];
        for (int i = 0; i < 32; i++)
            std::snprintf(hex + i * 2, 3, "%02x", out[i]);
        return hex;
    }
};

std::string sha256_chunked(const uint8_t* p, size_t n, const std::vector<size_t>& chunk_pattern)
{
    RefSha256 s;
    size_t off = 0;
    size_t idx = 0;
    while (off < n) {
        size_t want = chunk_pattern[idx % chunk_pattern.size()];
        idx++;
        if (want == 0) {
            s.update(nullptr, 0);
            continue;
        }
        size_t take = std::min(want, n - off);
        s.update(p + off, take);
        off += take;
    }
    s.update(nullptr, 0);
    return s.final_hex();
}

// Helper to build raw custom ZIP bytes for adversarial check_zip tests (including deflate bombs & bad flags).
struct RawZipEntry {
    std::string name;
    std::vector<uint8_t> comp_data;
    uint16_t flags = 0x0800;
    uint16_t method = 0;
    uint32_t crc = 0;
    uint32_t csize = 0;
    uint32_t usize = 0;
    uint16_t local_flags = 0x0800;
    uint16_t local_method = 0;
    uint32_t local_crc = 0;
    uint32_t local_csize = 0;
    uint32_t local_usize = 0;
    uint16_t comment_len = 0;
    uint16_t disk_start = 0;
    uint16_t ver_made = 20;
    uint32_t ext_attr = 0;
    std::vector<uint8_t> extra;
    std::vector<uint8_t> local_extra;
    bool auto_fields = true;
};

void put16(std::vector<uint8_t>& o, uint32_t v)
{
    o.push_back((uint8_t)(v & 0xFF));
    o.push_back((uint8_t)((v >> 8) & 0xFF));
}

void put32(std::vector<uint8_t>& o, uint32_t v)
{
    put16(o, v & 0xFFFFu);
    put16(o, (v >> 16) & 0xFFFFu);
}

std::vector<uint8_t> build_raw_zip(const std::vector<RawZipEntry>& entries,
                                   size_t leading_gap = 0,
                                   size_t between_gap = 0,
                                   size_t trailing_gap = 0,
                                   uint16_t eocd_comment_len = 0)
{
    std::vector<uint8_t> out(leading_gap, 0xAA);
    std::vector<uint8_t> cd;

    for (size_t idx = 0; idx < entries.size(); idx++) {
        if (idx > 0 && between_gap > 0)
            out.insert(out.end(), between_gap, 0xBB);
        const auto& e = entries[idx];
        uint32_t crc = e.auto_fields ? net::crc32_update(0, e.comp_data.data(), e.comp_data.size()) : e.crc;
        uint32_t csize = e.auto_fields ? (uint32_t)e.comp_data.size() : e.csize;
        uint32_t usize = e.auto_fields ? (uint32_t)e.comp_data.size() : e.usize;
        uint16_t lflags = e.auto_fields ? e.flags : e.local_flags;
        uint16_t lmethod = e.auto_fields ? e.method : e.local_method;
        uint32_t lcrc = e.auto_fields ? crc : e.local_crc;
        uint32_t lcsize = e.auto_fields ? csize : e.local_csize;
        uint32_t lusize = e.auto_fields ? usize : e.local_usize;

        uint32_t loc = (uint32_t)out.size();
        put32(out, 0x04034B50u);
        put16(out, 20);
        put16(out, lflags);
        put16(out, lmethod);
        put16(out, 0);
        put16(out, 0x21);
        put32(out, lcrc);
        put32(out, lcsize);
        put32(out, lusize);
        put16(out, (uint16_t)e.name.size());
        put16(out, (uint16_t)e.local_extra.size());
        out.insert(out.end(), e.name.begin(), e.name.end());
        out.insert(out.end(), e.local_extra.begin(), e.local_extra.end());
        out.insert(out.end(), e.comp_data.begin(), e.comp_data.end());

        put32(cd, 0x02014B50u);
        put16(cd, e.ver_made);
        put16(cd, 20);
        put16(cd, e.flags);
        put16(cd, e.method);
        put16(cd, 0);
        put16(cd, 0x21);
        put32(cd, crc);
        put32(cd, csize);
        put32(cd, usize);
        put16(cd, (uint16_t)e.name.size());
        put16(cd, (uint16_t)e.extra.size());
        put16(cd, e.comment_len);
        put16(cd, e.disk_start);
        put16(cd, 0);
        put32(cd, e.ext_attr);
        put32(cd, loc);
        cd.insert(cd.end(), e.name.begin(), e.name.end());
        cd.insert(cd.end(), e.extra.begin(), e.extra.end());
        cd.insert(cd.end(), e.comment_len, 'c');
    }

    out.insert(out.end(), trailing_gap, 0xCC);
    uint32_t cd_off = (uint32_t)out.size();
    out.insert(out.end(), cd.begin(), cd.end());

    put32(out, 0x06054B50u);
    put16(out, 0);
    put16(out, 0);
    put16(out, (uint16_t)entries.size());
    put16(out, (uint16_t)entries.size());
    put32(out, (uint32_t)cd.size());
    put32(out, cd_off);
    put16(out, eocd_comment_len);
    out.insert(out.end(), eocd_comment_len, 'z');
    return out;
}

// ---------------- 1. SHA-256 NIST FIPS 180-4 & incremental equivalence ----------------

void test_sha256_nist_and_incremental()
{
    auto hex_str = [](const std::string& s) {
        return upd::sha256_hex(reinterpret_cast<const uint8_t*>(s.data()), s.size());
    };

    // NIST FIPS 180-4 golden vectors
    const std::string v_empty = "";
    const std::string v_abc = "abc";
    const std::string v_448 = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    const std::string v_896 =
        "abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmno"
        "ijklmnopjklmnopqklmnopqrlmnopqrsmnopqrstnopqrstu";
    const std::string v_1m(1000000u, 'a');

    CHECK(upd::sha256_hex(nullptr, 0) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(upd::sha256_hex(std::vector<uint8_t>{}) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(hex_str(v_empty) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(hex_str(v_abc) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK(hex_str(v_448) == "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    CHECK(hex_str(v_896) == "cf5b16a778af8380036ce59e7b0492370b249b11e8f07a51afac45037afee9d1");
    CHECK(hex_str(v_1m) == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");

    // Block-padding boundary lengths (55, 56, 63, 64, 65 bytes) and binary 0..255
    CHECK(hex_str(std::string(55, 'x')) == "d5e285683cd4efc02d021a5c62014694958901005d6f71e89e0989fac77e4072");
    CHECK(hex_str(std::string(56, 'x')) == "04c26261370ee7541549d16dee320c723e3fd14671e66a099afe0a377c16888e");
    CHECK(hex_str(std::string(63, 'x')) == "75220b47218278e656f2013bb8f0c455a25eaf01e86c64924e9d48d89776d6f2");
    CHECK(hex_str(std::string(64, 'x')) == "7ce100971f64e7001e8fe5a51973ecdfe1ced42befe7ee8d5fd6219506b5393c");
    CHECK(hex_str(std::string(65, 'x')) == "9537c5fdf120482f7d58d25e9ed583f52c02b4e304ea814db1633ad565aed7e9");

    std::vector<uint8_t> seq256(256);
    for (size_t i = 0; i < 256; i++)
        seq256[i] = (uint8_t)i;
    CHECK(upd::sha256_hex(seq256) == "40aff2e9d2d8922e47afd4648e6967497158785fbd1da870e7110266bf944880");

    // Incremental chunked update() equivalence vs single-shot upd::sha256_hex
    const std::vector<std::vector<size_t>> patterns = {
        {1},
        {0, 1, 2, 3, 5, 7, 13},
        {55, 1, 63, 1, 64, 1, 65},
        {64},
        {128, 0, 17, 61},
    };
    const std::vector<std::pair<const uint8_t*, size_t>> inputs = {
        {nullptr, 0},
        {reinterpret_cast<const uint8_t*>(v_abc.data()), v_abc.size()},
        {reinterpret_cast<const uint8_t*>(v_448.data()), v_448.size()},
        {reinterpret_cast<const uint8_t*>(v_896.data()), v_896.size()},
        {seq256.data(), seq256.size()},
    };
    for (const auto& [ptr, sz] : inputs) {
        std::string single = upd::sha256_hex(ptr, sz);
        for (const auto& pat : patterns)
            CHECK(sha256_chunked(ptr, sz, pat) == single);
    }
    // Chunked equivalence on 1,000,000 'a's across prime & block-misaligned chunks
    CHECK(sha256_chunked(reinterpret_cast<const uint8_t*>(v_1m.data()), v_1m.size(), {4093, 64, 1, 8191, 0, 56}) ==
          "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");

    // Deterministic multi-block binary stress check (119..131 byte boundary sweep)
    for (size_t len = 118; len <= 132; len++) {
        std::vector<uint8_t> buf(len);
        for (size_t i = 0; i < len; i++)
            buf[i] = (uint8_t)((i * 37u + 11u) & 0xFFu);
        std::string single = upd::sha256_hex(buf);
        CHECK(single.size() == 64);
        CHECK(sha256_chunked(buf.data(), buf.size(), {1, 5, 59, 3}) == single);
    }
}

// ---------------- 2. CRC32 IEEE 802.3 golden vectors & sreport equivalence ----------------

void test_crc32_ieee_and_sreport_equiv()
{
    const char* check_str = "123456789";
    const uint8_t zbyte = 0x00;
    const uint8_t ffbyte = 0xFF;
    std::vector<uint8_t> seq256(256);
    for (size_t i = 0; i < 256; i++)
        seq256[i] = (uint8_t)i;

    // Golden IEEE 802.3 vectors on net::crc32_update
    CHECK(net::crc32_update(0, nullptr, 0) == 0x00000000u);
    CHECK(net::crc32_update(0, reinterpret_cast<const uint8_t*>(check_str), 9) == 0xCBF43926u);
    CHECK(net::crc32_update(0, &zbyte, 1) == 0xD202EF8Du);
    CHECK(net::crc32_update(0, &ffbyte, 1) == 0xFF000000u);
    CHECK(net::crc32_update(0, seq256.data(), seq256.size()) == 0x29058C73u);

    // Exact match on net::sreport::crc32
    CHECK(net::sreport::crc32(nullptr, 0) == 0x00000000u);
    CHECK(net::sreport::crc32(reinterpret_cast<const uint8_t*>(check_str), 9) == 0xCBF43926u);
    CHECK(net::sreport::crc32(&zbyte, 1) == 0xD202EF8Du);
    CHECK(net::sreport::crc32(&ffbyte, 1) == 0xFF000000u);
    CHECK(net::sreport::crc32(seq256.data(), seq256.size()) == 0x29058C73u);

    // Incremental split-point equivalence across all 0..256 boundaries
    for (size_t split = 0; split <= seq256.size(); split++) {
        uint32_t c_net = net::crc32_update(0, seq256.data(), split);
        c_net = net::crc32_update(c_net, seq256.data() + split, seq256.size() - split);
        uint32_t c_sr = net::sreport::crc32(seq256.data(), split, 0);
        c_sr = net::sreport::crc32(seq256.data() + split, seq256.size() - split, c_sr);
        CHECK(c_net == 0x29058C73u);
        CHECK(c_sr == 0x29058C73u);
    }

    // Pseudo-random cross-check of net::crc32_update vs net::sreport::crc32
    uint32_t rng = 0x12345678u;
    for (size_t iter = 0; iter < 64; iter++) {
        size_t len = (iter * 67u) % 1024u;
        std::vector<uint8_t> buf(len);
        for (size_t i = 0; i < len; i++) {
            rng = rng * 1664525u + 1013904223u;
            buf[i] = (uint8_t)(rng >> 24);
        }
        uint32_t a = net::crc32_update(0, buf.data(), buf.size());
        uint32_t b = net::sreport::crc32(buf.data(), buf.size());
        CHECK(a == b);
    }

    // Cross-check: ZipOut::add_stream using CRC computed strictly by net::crc32_update
    // must be accepted by sreport::check_zip!
    std::vector<uint8_t> zip_bytes;
    net::sreport::ZipOut z;
    z.out = [&](const uint8_t* p, size_t n) {
        zip_bytes.insert(zip_bytes.end(), p, p + n);
        return true;
    };
    const uint32_t crc_from_net = net::crc32_update(0, seq256.data(), seq256.size());
    CHECK(z.add_stream("crashes/dump.dmp", (uint32_t)seq256.size(), crc_from_net,
                       [&](const auto& sink) { return sink(seq256.data(), 100) && sink(seq256.data() + 100, 156); }));
    CHECK(z.finish());
    std::string why;
    std::vector<std::string> names;
    CHECK(net::sreport::check_zip(zip_bytes.data(), zip_bytes.size(), &why, &names));
    CHECK(names.size() == 1 && names[0] == "crashes/dump.dmp");

    // The host report is scanned and then reopened for streaming. A same-size replacement
    // between those reads must fail the archive instead of publishing a corrupt member.
    net::sreport::ZipOut changed;
    changed.out = [](const uint8_t*, size_t) { return true; };
    auto replacement = seq256;
    replacement.back() ^= 1;
    CHECK(!changed.add_stream("crashes/dump.dmp", (uint32_t)replacement.size(), crc_from_net,
                              [&](const auto& sink) { return sink(replacement.data(), replacement.size()); }));
    CHECK(!changed.finish() && changed.entries() == 0);

    // Even an empty file may grow or disappear between the scan and the second open.
    for (uint32_t expected : {0u, 1u}) {
        for (int tail : {0, 1, -1}) {
            net::sreport::ZipOut zip;
            zip.out = [](const uint8_t*, size_t) { return true; };
            unsigned reads = 0;
            bool ok = zip.add_stream("report-2.txt", expected, net::crc32_update(0, seq256.data(), expected),
                                     [&](const auto& sink) {
                return sc::stream_file_exact(expected, [&](uint8_t* buf, uint32_t want, uint32_t& got) {
                    CHECK(want == 1);
                    bool eof = reads++ == expected;
                    buf[0] = seq256[0];
                    got = eof && tail != 1 ? 0 : 1;
                    return !eof || tail != -1;
                }, sink);
            });
            CHECK(reads == expected + 1);
            CHECK(ok == (tail == 0) && zip.finish() == ok);
        }
    }

    // Once the sink rejects a chunk, a producer cannot hide the failure by returning success.
    net::sreport::ZipOut oversized;
    bool forwarded = false;
    oversized.out = [&](const uint8_t*, size_t n) {
        forwarded |= n == SIZE_MAX;
        return true;
    };
    CHECK(!oversized.add_stream("report-1.txt", 1, net::crc32_update(0, seq256.data(), 1), [&](const auto& sink) {
        CHECK(sink(seq256.data(), 1));
        CHECK(!sink(seq256.data(), SIZE_MAX));
        return true;
    }));
    CHECK(!forwarded && !oversized.finish());
}

// ---------------- 3. sreport::check_zip, ZipOut, entry_name, Round ----------------

void test_sreport_zip_and_round()
{
    using namespace net::sreport;

    // 3a. Valid stored ZIP with every allowed directory and extension + ZipOut::add vs add_stream equivalence
    const std::vector<std::pair<std::string, std::string>> valid_files = {
        {"README.txt", "SporeCoop problem report"},
        {"LEFT_OUT.txt", "none"},
        {"report-20261226.txt", "report body"},
        {"crash-20261226.txt", "crash body"},
        {"logs/coop.log", "line 1\nline 2\n"},
        {"previous/prev.log", "previous run"},
        {"crashes/minidump.txt", "stack trace"},
        {"crashes/minidump.dmp", std::string("\x4D\x44\x4D\x50\x00\x01\x02", 7)},
        {"reports/r1.txt", "saved report"},
        {"shots/bug.jpg", std::string("\xFF\xD8\xFF\xE0\x00\x10JFIF", 10)},
        {"settings/coop.ini", "[coop]\nport=47810\n"},
        {"settings/UPPER.INI", "[ui]\nlang=en\n"},
    };

    std::vector<uint8_t> zip_add, zip_stream;
    ZipOut za, zs;
    za.out = [&](const uint8_t* p, size_t n) {
        zip_add.insert(zip_add.end(), p, p + n);
        return true;
    };
    zs.out = [&](const uint8_t* p, size_t n) {
        zip_stream.insert(zip_stream.end(), p, p + n);
        return true;
    };
    for (const auto& entry : valid_files) {
        const auto& name = entry.first;
        const auto& body = entry.second;
        const auto* ptr = reinterpret_cast<const uint8_t*>(body.data());
        const size_t body_sz = body.size();
        CHECK(za.add(name, ptr, body_sz));
        uint32_t crc = net::crc32_update(0, ptr, body_sz);
        CHECK(zs.add_stream(name, (uint32_t)body_sz, crc,
                            [ptr, body_sz](const auto& sink) { return sink(ptr, body_sz); }));
    }
    CHECK(za.finish());
    CHECK(zs.finish());
    CHECK(za.entries() == valid_files.size());
    CHECK(zs.entries() == valid_files.size());
    CHECK(za.bytes() == zs.bytes());
    CHECK(zip_add == zip_stream);

    std::string why;
    std::vector<std::string> names;
    CHECK(check_zip(zip_add.data(), zip_add.size(), &why, &names));
    CHECK(names.size() == valid_files.size());
    for (size_t i = 0; i < valid_files.size(); i++)
        CHECK(names[i] == valid_files[i].first);

    // 3b. Bad CRC32 rejections
    {
        auto bad_payload = zip_add;
        // Corrupt first byte of README.txt payload (right after 30 + strlen("README.txt") = 40)
        bad_payload[40] ^= 0x01;
        why.clear();
        CHECK(!check_zip(bad_payload.data(), bad_payload.size(), &why));
        CHECK(why == "entry checksum");
    }
    {
        // Local header CRC mismatches central directory CRC
        RawZipEntry e;
        e.name = "README.txt";
        e.comp_data = {'h', 'i'};
        e.auto_fields = false;
        e.crc = net::crc32_update(0, e.comp_data.data(), e.comp_data.size());
        e.local_crc = e.crc ^ 1u;
        e.csize = e.usize = e.local_csize = e.local_usize = 2;
        auto z = build_raw_zip({e});
        why.clear();
        CHECK(!check_zip(z.data(), z.size(), &why));
        CHECK(why == "local header mismatch");
    }

    // 3c. INF-01 hardening: reject ALL DEFLATE (method 8), extra fields (xlen/lxlen, e.g. Info-ZIP 0x7075),
    // and Unix symlinks, since sc_zip.hpp only emits stored DOS archives with zero extra fields.
    {
        // Attack vector 1a: DEFLATE fake header / small payload (method 8 must be rejected outright)
        RawZipEntry deflate_fake;
        deflate_fake.name = "logs/compressed.log";
        deflate_fake.comp_data = {0x03, 0x00, 0x01, 0x02};
        deflate_fake.auto_fields = false;
        deflate_fake.method = deflate_fake.local_method = 8;
        deflate_fake.csize = deflate_fake.local_csize = 4;
        deflate_fake.usize = deflate_fake.local_usize = 256;
        deflate_fake.crc = deflate_fake.local_crc = 0xDEADBEEFu;
        auto z = build_raw_zip({deflate_fake});
        why.clear();
        CHECK(!check_zip(z.data(), z.size(), &why));
        CHECK(why == "method 8");
    }
    {
        // Attack vector 1b: Single deflate entry exceeding kMaxEntryUncompressed (64 MiB + 1)
        RawZipEntry bomb;
        bomb.name = "logs/bomb.log";
        bomb.comp_data = {0x00, 0x00};
        bomb.auto_fields = false;
        bomb.method = bomb.local_method = 8;
        bomb.csize = bomb.local_csize = 2;
        bomb.usize = bomb.local_usize = (uint32_t)(kMaxEntryUncompressed + 1);
        bomb.crc = bomb.local_crc = 0;
        auto z = build_raw_zip({bomb});
        why.clear();
        CHECK(!check_zip(z.data(), z.size(), &why));
        CHECK(why == "method 8");
    }
    {
        // Attack vector 1c: 5 deflate entries each 60 MiB (300 MiB total)
        std::vector<RawZipEntry> multi_bomb;
        for (int i = 0; i < 5; i++) {
            RawZipEntry e;
            e.name = "logs/part" + std::to_string(i) + ".log";
            e.comp_data = {0x01};
            e.auto_fields = false;
            e.method = e.local_method = 8;
            e.csize = e.local_csize = 1;
            e.usize = e.local_usize = 60u << 20;
            e.crc = e.local_crc = 0;
            multi_bomb.push_back(e);
        }
        auto z = build_raw_zip(multi_bomb);
        why.clear();
        CHECK(!check_zip(z.data(), z.size(), &why));
        CHECK(why == "method 8");
    }
    {
        // Attack vector 2a: Info-ZIP 0x7075 Unicode Path extra field in central header overriding filename
        std::string fake_path = "../../pwn.bat";
        std::vector<uint8_t> upath;
        put16(upath, 0x7075u);
        put16(upath, (uint16_t)(5 + fake_path.size()));
        upath.push_back(1);
        put32(upath, net::crc32_update(0, reinterpret_cast<const uint8_t*>("logs/a.log"), 10));
        upath.insert(upath.end(), fake_path.begin(), fake_path.end());

        RawZipEntry cd_extra;
        cd_extra.name = "logs/a.log";
        cd_extra.comp_data = {'o', 'k'};
        cd_extra.extra = upath;
        auto z_cd = build_raw_zip({cd_extra});
        why.clear();
        CHECK(!check_zip(z_cd.data(), z_cd.size(), &why));
        CHECK(why == "entry extra field");

        // Attack vector 2b: Non-zero local extra field (lxlen != 0)
        RawZipEntry loc_extra;
        loc_extra.name = "logs/a.log";
        loc_extra.comp_data = {'o', 'k'};
        loc_extra.local_extra = upath;
        auto z_loc = build_raw_zip({loc_extra});
        why.clear();
        CHECK(!check_zip(z_loc.data(), z_loc.size(), &why));
        CHECK(why == "local extra field");
    }
    {
        // Attack vector 3: Unix symlink entry (ver_made host OS = 3, S_IFLNK = 0120000 in upper 16 bits)
        RawZipEntry sym;
        sym.name = "logs/a.log";
        const char* target = "/etc/passwd";
        sym.comp_data.assign(target, target + strlen(target));
        sym.ver_made = (3u << 8) | 20u;
        sym.ext_attr = 0120777u << 16;
        auto z_sym = build_raw_zip({sym});
        why.clear();
        CHECK(!check_zip(z_sym.data(), z_sym.size(), &why));
        CHECK(why == "unix symlink");

        // Positive control: Unix regular file (S_IFREG = 0100644) with stored method and zero extra fields is valid
        RawZipEntry reg = sym;
        reg.ext_attr = 0100644u << 16;
        auto z_reg = build_raw_zip({reg});
        why.clear();
        CHECK(check_zip(z_reg.data(), z_reg.size(), &why));
    }

    // 3d. Path traversal, Windows reserved names, and disallowed extensions
    const std::vector<std::string> rejected_names = {
        "../README.txt",
        "logs/../README.txt",
        "logs/..log",
        "logs/sub/coop.log",
        "logs\\coop.log",
        "C:README.txt",
        "/README.txt",
        ".README.txt",
        "logs/.hidden.log",
        "logs/ leadspace.log",
        "logs/trailspace.log ",
        "logs/traildot.log.",
        // Windows reserved device names (with extensions, spaces, mixed case)
        "CON.txt",
        "logs/CON.log",
        "reports/COM1 .txt",
        "reports/com9.txt",
        "crashes/NUL.dmp",
        "settings/PRN.ini",
        "logs/AUX.log",
        "reports/LPT1.txt",
        "shots/lpt9   .jpg",
        // Disallowed extensions or folders (note: shots only allows .jpg, not .png)
        "shots/screen.png",
        "logs/coop.LOG",
        "logs/evil.exe",
        "evil.dll",
        "settings/coop.txt",
        "unknown/a.txt",
        "other.txt",
    };
    for (const auto& bad_name : rejected_names) {
        CHECK(!allowed_name(bad_name));
        RawZipEntry e;
        e.name = bad_name;
        e.comp_data = {'x'};
        auto z = build_raw_zip({e});
        why.clear();
        CHECK(!check_zip(z.data(), z.size(), &why));
        CHECK(why == "entry name not of a report");
    }

    // 3e. Duplicate and case-colliding names
    {
        RawZipEntry a{"logs/coop.log", {'a'}};
        RawZipEntry b{"logs/coop.log", {'b'}};
        auto z = build_raw_zip({a, b});
        why.clear();
        CHECK(!check_zip(z.data(), z.size(), &why));
        CHECK(why == "entry twice");
    }
    {
        RawZipEntry a{"settings/Coop.ini", {'a'}};
        RawZipEntry b{"settings/coop.INI", {'b'}};
        auto z = build_raw_zip({a, b});
        why.clear();
        CHECK(!check_zip(z.data(), z.size(), &why));
        CHECK(why == "entry twice");
    }

    // 3f. Structural tampering: gaps, EOCD comment, bad flags, bad method, Zip64 sentinel
    {
        RawZipEntry a{"README.txt", {'a'}};
        RawZipEntry b{"LEFT_OUT.txt", {'b'}};
        CHECK(!check_zip(build_raw_zip({a}, 1, 0, 0, 0).data(), build_raw_zip({a}, 1, 0, 0, 0).size(), &why));
        CHECK(why == "leading gap");
        auto z_mid = build_raw_zip({a, b}, 0, 2, 0, 0);
        CHECK(!check_zip(z_mid.data(), z_mid.size(), &why));
        CHECK(why == "gap between entries");
        auto z_trail = build_raw_zip({a}, 0, 0, 3, 0);
        CHECK(!check_zip(z_trail.data(), z_trail.size(), &why));
        CHECK(why == "trailing gap before central directory");
        auto z_cmt = build_raw_zip({a}, 0, 0, 0, 4);
        CHECK(!check_zip(z_cmt.data(), z_cmt.size(), &why));
        CHECK(why == "no end of central directory");

        RawZipEntry enc{"README.txt", {'a'}};
        enc.flags = 0x0001; // encrypted
        auto z_enc = build_raw_zip({enc});
        CHECK(!check_zip(z_enc.data(), z_enc.size(), &why));
        CHECK(why == "unsupported entry flags");

        RawZipEntry desc{"README.txt", {'a'}};
        desc.flags = 0x0008; // data descriptor
        auto z_desc = build_raw_zip({desc});
        CHECK(!check_zip(z_desc.data(), z_desc.size(), &why));
        CHECK(why == "unsupported entry flags");

        RawZipEntry bad_m{"README.txt", {'a'}};
        bad_m.method = 99;
        auto z_m = build_raw_zip({bad_m});
        CHECK(!check_zip(z_m.data(), z_m.size(), &why));
        CHECK(why == "method 99");
    }

    // 3g. entry_name sanitization & Round transfer state machine
    {
        std::set<std::string> taken;
        CHECK(entry_name("Host-", "Alice Smith!", 0, taken) == "Host-Alice_Smith.zip");
        CHECK(entry_name("Host-", "Alice Smith!", 0, taken) == "Host-Alice_Smith-2.zip");
        CHECK(entry_name("Guest-", "!!!", 3, taken) == "Guest-player3.zip");

        Round rd;
        rd.id = 7;
        rd.t0 = 100.0;
        rd.guests = {
            Guest{1, "Bob", State::Asked, Why::None, "", 0, {}, 100.0},
            Guest{2, "Carol", State::Asked, Why::None, "", 0, {}, 100.0},
            Guest{3, "Dave", State::Asked, Why::None, "", 0, {}, 100.0},
            Guest{4, "Eve", State::Asked, Why::None, "", 0, {}, 100.0},
        };
        CHECK(!rd.finished());

        // Bob sends a valid report ZIP in chunks
        CHECK(rd.on_answer(1, Answer{7, 1, (uint32_t)zip_add.size()}, 101.0) == Why::None);
        for (size_t off = 0; off < zip_add.size(); off += kChunkBytes) {
            uint16_t n = (uint16_t)std::min(kChunkBytes, zip_add.size() - off);
            Piece pc{7, (uint32_t)off, zip_add.data() + off, n, {}};
            CHECK(rd.on_piece(1, pc, 102.0) == Why::None);
        }
        uint32_t whole_crc = net::crc32_update(0, zip_add.data(), zip_add.size());
        CHECK(rd.on_done(1, Done{7, whole_crc}, 103.0) == Why::None);
        CHECK(rd.find(1)->st == State::Sent);

        // Carol declines
        CHECK(rd.on_answer(2, Answer{7, 0, 0}, 101.0) == Why::None);
        CHECK(rd.find(2)->st == State::NotSent);

        // Dave announces too big
        CHECK(rd.on_answer(3, Answer{7, 1, kMaxReport + 1}, 101.0) == Why::TooBig);
        CHECK(rd.find(3)->st == State::Refused);

        // Eve times out after kAnswerWait
        rd.tick(100.0 + kAnswerWait + 1.0);
        CHECK(rd.find(4)->st == State::TimedOut);
        CHECK(rd.finished());
        CHECK(rd.count(State::Sent) == 1);
    }
}

// ---------------- 4. UTF-8 invariants ----------------

void test_utf8_invariants()
{
    // "Hi" + 2-byte Cyrillic "Ж" (D0 96) + 3-byte CJK "中" (E4 B8 AD) + 4-byte emoji U+1F600 (F0 9F 98 80)
    const std::string mixed = "Hi\xD0\x96\xE4\xB8\xAD\xF0\x9F\x98\x80";
    CHECK(utf8::valid(mixed));
    CHECK(utf8::count(mixed) == 5);
    CHECK(utf8::columns(mixed) == 2 + 1 + 2 + 1); // wide(CJK)=2, emoji=1
    CHECK(utf8::overlay_width(mixed) == 6 * 9);
    CHECK(utf8::head(mixed, 3) == "Hi\xD0\x96");
    CHECK(utf8::cut_bytes(mixed, 3) == 2); // never cuts inside 2-byte char
    CHECK(utf8::cut_bytes(mixed, 4) == 4);
    CHECK(utf8::cut_bytes(mixed, 6) == 4); // never cuts inside 3-byte char
    CHECK(utf8::cut_bytes(mixed, 7) == 7);
    CHECK(utf8::cut_bytes(mixed, 10) == 7); // never cuts inside 4-byte char
    CHECK(utf8::cut_bytes(mixed, 11) == 11);

    // Invalid UTF-8 sequences rejected by valid() and stripped by clean_text()
    CHECK(!utf8::valid("\x80"));             // stray continuation
    CHECK(!utf8::valid("\xC0\xAF"));         // overlong '/'
    CHECK(!utf8::valid("\xED\xA0\x80"));     // UTF-16 surrogate U+D800
    CHECK(!utf8::valid("\xF4\x90\x80\x80")); // > U+10FFFF
    CHECK(utf8::valid("\xEF\xBF\xBD"));      // valid U+FFFD replacement char

    const std::string dirty = std::string("A\n\r\t\x7F") + "\xC2\x85" + "\xE2\x80\xA8" + "\x80" + "B\xD0\x96";
    CHECK(utf8::clean_text(dirty, 24) == "AB\xD0\x96");
    CHECK(utf8::net_name(std::string(40, 'Z')).size() == utf8::kNameMax);

    auto wrapped = utf8::wrap_fields("alpha | beta | gamma", " | ", 13 * 9);
    CHECK(wrapped.size() == 2);
    CHECK(wrapped[0] == "alpha | beta");
    CHECK(wrapped[1] == "gamma");
}

// ---------------- 5. Lifecycle & PlayerState registrations ----------------

int g_sess_held = 0;
int g_world_held = 0;
int g_both_held = 0;
bool g_sess_fix = true;
bool g_leaky_fix = false;
int g_leaky_held = 0;
std::vector<std::string> g_hook_log;
bool g_nested_fire_armed = false;
bool g_throw_armed = false;

SESSION_STATE(
    "test.session", &g_sess_fix,
    [] {
        g_hook_log.push_back("reset:session");
        g_sess_held = 0;
    },
    []() -> size_t { return (size_t)g_sess_held; });

SESSION_STATE(
    "test.leaky_session", &g_leaky_fix,
    [] {
        g_hook_log.push_back("reset:leaky");
        g_leaky_held = 0;
    },
    []() -> size_t { return (size_t)g_leaky_held; });

WORLD_STATE(
    "test.world", nullptr,
    [] {
        g_hook_log.push_back("reset:world");
        g_world_held = 0;
    },
    []() -> size_t { return (size_t)g_world_held; });

LIFECYCLE_STATE_D(
    "test.both_digest", lifecycle::kSession | lifecycle::kWorld, nullptr,
    [] {
        g_hook_log.push_back("reset:both");
        g_both_held = 0;
    },
    []() -> size_t { return (size_t)g_both_held; },
    []() -> uint32_t { return g_both_held ? (uint32_t)(0x100u + g_both_held) : 0u; });

LIFECYCLE_HOOK(
    "test.pre_early", lifecycle::kSessionEnd | lifecycle::kWorldChange, -20,
    [](const lifecycle::Ctx& c) {
        g_hook_log.push_back("pre_early:" + std::to_string(c.event));
        if (g_nested_fire_armed) {
            g_nested_fire_armed = false;
            lifecycle::Ctx nested;
            nested.event = lifecycle::kPlayerJoin;
            nested.player = 9;
            lifecycle::fire(nested, true);
        }
    },
    false);

LIFECYCLE_HOOK(
    "test.pre_tie_a", lifecycle::kSessionEnd, -10,
    [](const lifecycle::Ctx&) { g_hook_log.push_back("pre_tie_a"); },
    false);

LIFECYCLE_HOOK(
    "test.pre_tie_b", lifecycle::kSessionEnd, -10,
    [](const lifecycle::Ctx&) { g_hook_log.push_back("pre_tie_b"); },
    false);

LIFECYCLE_HOOK(
    "test.post_thrower", lifecycle::kSessionEnd, 5,
    [](const lifecycle::Ctx&) {
        g_hook_log.push_back("post_thrower");
        if (g_throw_armed) {
            g_throw_armed = false;
            throw std::runtime_error("simulated fault");
        }
    },
    false);

LIFECYCLE_HOOK(
    "test.post_game", lifecycle::kSessionEnd | lifecycle::kWorldChange | lifecycle::kPlayerJoin | lifecycle::kPlayerLeave,
    10,
    [](const lifecycle::Ctx& c) {
        g_hook_log.push_back("post_game:" + std::to_string(c.event) + ":" + std::to_string(c.player));
    },
    true);

std::map<uint8_t, int> g_player_mod_a;
std::map<uint8_t, int> g_player_mod_b;

PLAYER_STATE(
    "test.pmod_a",
    [](uint8_t id) { g_player_mod_a.erase(id); },
    [](uint8_t id) -> size_t { return g_player_mod_a.count(id); });

PLAYER_STATE(
    "test.pmod_b",
    [](uint8_t id) { g_player_mod_b.erase(id); },
    [](uint8_t id) -> size_t { return g_player_mod_b.count(id); });

void test_lifecycle_and_player_life()
{
    // 5a. Ordering: negative hooks < order-0 state resets < non-negative hooks; equal order preserves registration order
    g_hook_log.clear();
    g_sess_held = 3;
    g_world_held = 4;
    g_both_held = 5;
    g_leaky_fix = true;
    g_leaky_held = 2;

    lifecycle::Ctx c;
    c.event = lifecycle::kSessionEnd;
    lifecycle::fire(c, true);

    CHECK(g_sess_held == 0);
    CHECK(g_both_held == 0);
    CHECK(g_leaky_held == 0);
    CHECK(g_world_held == 4); // kSessionEnd must NOT reset WORLD_STATE

    auto pos = [&](const std::string& tag) -> ptrdiff_t {
        auto it = std::find(g_hook_log.begin(), g_hook_log.end(), tag);
        return it == g_hook_log.end() ? -1 : (it - g_hook_log.begin());
    };
    CHECK(pos("pre_early:1") >= 0);
    CHECK(pos("pre_tie_a") > pos("pre_early:1"));
    CHECK(pos("pre_tie_b") > pos("pre_tie_a")); // stable order for equal priority -10
    CHECK(pos("reset:session") > pos("pre_tie_b"));
    CHECK(pos("post_thrower") > pos("reset:session"));
    CHECK(pos("post_game:1:255") > pos("post_thrower"));

    // 5b. Residual state detection when a fix switch blocks reset
    g_sess_held = 1;
    g_leaky_fix = false;
    g_leaky_held = 7;
    lifecycle::reset(lifecycle::kSession, true);
    CHECK(g_sess_held == 0);
    CHECK(g_leaky_held == 7);
    auto res = lifecycle::residual(lifecycle::kSession);
    CHECK(res.size() == 1 && std::string(res[0].name) == "test.leaky_session" && res[0].count == 7);
    CHECK(lifecycle::left(lifecycle::kSession).find("test.leaky_session 7\n") != std::string::npos);

    auto fp_dirty = lifecycle::fingerprint();
    CHECK(fp_dirty.holding >= 1);
    CHECK(fp_dirty.lines.find("test.leaky_session 00000007\n") != std::string::npos);

    // Clearing via reset_all with all switches on leaves zero residuals and zero holding
    g_leaky_fix = true;
    lifecycle::reset_all(true);
    CHECK(lifecycle::residual(lifecycle::kSession).empty());
    CHECK(lifecycle::residual(lifecycle::kWorld).empty());
    auto fp_clean = lifecycle::fingerprint();
    CHECK(fp_clean.holding == 0);
    CHECK(fp_clean.lines.empty());

    // 5c. Fanout::game_queue enqueue / drain via pump_game
    g_hook_log.clear();
    CHECK(!lifecycle::fire_player(false, lifecycle::kPlayerJoin, 2)); // switch off -> does nothing
    CHECK(!lifecycle::fire_player(true, lifecycle::kSessionEnd, 2));  // non-player event -> false
    CHECK(lifecycle::fire_player(true, lifecycle::kPlayerJoin, 2));
    CHECK(lifecycle::fire_player(true, lifecycle::kPlayerLeave, 3));
    CHECK(lifecycle::fanout().game_queue.size() == 2);
    CHECK(g_hook_log.empty()); // needs_game hooks did not run inside game_ok=false

    lifecycle::pump_game();
    CHECK(lifecycle::fanout().game_queue.empty());
    CHECK(g_hook_log.size() == 2);
    CHECK(g_hook_log[0] == "post_game:4:2");
    CHECK(g_hook_log[1] == "post_game:8:3");

    // 5d. Purge on kSessionEnd: queued stale kWorldChange and kPlayerLeave must NEVER fire after kSessionEnd
    g_hook_log.clear();
    {
        lifecycle::Ctx wc;
        wc.event = lifecycle::kWorldChange;
        lifecycle::fire(wc, false); // queued
    }
    CHECK(lifecycle::fire_player(true, lifecycle::kPlayerLeave, 1)); // queued after kWorldChange
    CHECK(lifecycle::fanout().game_queue.size() == 2);
    {
        lifecycle::Ctx se;
        se.event = lifecycle::kSessionEnd;
        lifecycle::fire(se, true); // purges BOTH queued entries
    }
    CHECK(lifecycle::fanout().game_queue.empty());
    lifecycle::pump_game();
    CHECK(pos("post_game:8:1") == -1);
    CHECK(pos("post_game:2:255") == -1);

    // 5e. Purge on kWorldChange: drops queued non-kSessionEnd hooks, preserves queued kSessionEnd hooks
    g_hook_log.clear();
    {
        lifecycle::Ctx se;
        se.event = lifecycle::kSessionEnd;
        lifecycle::fire(se, false); // queued
    }
    CHECK(lifecycle::fire_player(true, lifecycle::kPlayerLeave, 4)); // queued
    CHECK(lifecycle::fanout().game_queue.size() == 2);
    {
        lifecycle::Ctx wc;
        wc.event = lifecycle::kWorldChange;
        lifecycle::fire(wc, true); // must purge kPlayerLeave(4), preserve kSessionEnd
    }
    CHECK(lifecycle::fanout().game_queue.size() == 1);
    CHECK(lifecycle::fanout().game_queue[0].second.event == lifecycle::kSessionEnd);
    lifecycle::pump_game();
    CHECK(pos("post_game:1:255") >= 0);
    CHECK(pos("post_game:8:4") == -1);

    // 5f. Nested fire() is deferred FIFO (no re-entrant fan-out) and throwing hook does not abort fan-out
    g_hook_log.clear();
    g_nested_fire_armed = true;
    g_throw_armed = true;
    uint32_t faults_before = lifecycle::fanout().faults;
    uint32_t nested_before = lifecycle::fanout().nested;
    {
        lifecycle::Ctx se;
        se.event = lifecycle::kSessionEnd;
        lifecycle::fire(se, true);
    }
    CHECK(lifecycle::fanout().nested == nested_before + 1);
    CHECK(lifecycle::fanout().faults == faults_before + 1);
    CHECK(lifecycle::fanout().last_fault == "test.post_thrower");
    // Nested kPlayerJoin(9) must run AFTER the full outer kSessionEnd finished
    CHECK(pos("post_game:1:255") >= 0);
    CHECK(pos("post_game:4:9") > pos("post_game:1:255"));

    // 5g. WorldWatch
    lifecycle::WorldWatch ww;
    CHECK(!ww.changed(10)); // first call records
    CHECK(!ww.changed(10));
    CHECK(ww.changed(11));
    CHECK(!ww.changed(11));

    // 5h. PLAYER_STATE registry isolation across player IDs
    g_player_mod_a[1] = 10;
    g_player_mod_a[2] = 20;
    g_player_mod_b[1] = 30;
    g_player_mod_b[2] = 40;
    CHECK(player_life::held(1).find("test.pmod_a 1\n") != std::string::npos);
    CHECK(player_life::held(1).find("test.pmod_b 1\n") != std::string::npos);
    player_life::forget_all(1);
    CHECK(player_life::held(1).empty());
    CHECK(g_player_mod_a.count(2) == 1 && g_player_mod_b.count(2) == 1);
    player_life::forget_all(2);
    CHECK(player_life::held(2).empty());
}

// ---------------- 6. CallGuard invariants ----------------

bool g_cg_flag = false;
int g_cg_depth = 0;
CALL_GUARD("test.cg_flag", g_cg_flag);
CALL_GUARD_DEPTH("test.cg_depth", g_cg_depth);

void test_call_guard()
{
    CHECK(!g_cg_flag && g_cg_depth == 0);
    {
        callguard::Hold h(g_cg_flag);
        CHECK(g_cg_flag);
    }
    CHECK(!g_cg_flag);

    // Hold with explicit on=false
    g_cg_flag = true;
    {
        callguard::Hold h(g_cg_flag, false);
        CHECK(!g_cg_flag);
    }
    CHECK(!g_cg_flag);

    // Nested Depth re-entrancy
    {
        callguard::Depth d1(g_cg_depth);
        CHECK(g_cg_depth == 1);
        {
            callguard::Depth d2(g_cg_depth);
            CHECK(g_cg_depth == 2);
            {
                callguard::Depth d3(g_cg_depth);
                CHECK(g_cg_depth == 3);
            }
            CHECK(g_cg_depth == 2);
        }
        CHECK(g_cg_depth == 1);
    }
    CHECK(g_cg_depth == 0);

    // Simulate SEH unwind leaving both bool and depth guards leaked
    CHECK(!callguard::unwind("test.does_not_exist", 1));
    CHECK(callguard::unwind("test.cg_flag", 1));
    CHECK(callguard::unwind("test.cg_depth", 2));
    {
        callguard::Hold h(g_cg_flag);
        callguard::Depth d1(g_cg_depth);
        callguard::Depth d2(g_cg_depth);
        CHECK(g_cg_flag && g_cg_depth == 2);
    }
    CHECK(g_cg_flag && g_cg_depth == 2); // leaked after simulated unwind

    // reset(false) must NOT clear leaked guards
    CHECK(callguard::reset(false) == 0);
    CHECK(g_cg_flag && g_cg_depth == 2);

    // reset(true) clears all leaked guards and records stats
    size_t n = callguard::reset(true);
    CHECK(n == 2);
    CHECK(!g_cg_flag && g_cg_depth == 0);
    CHECK(callguard::state().last.find("test.cg_flag") != std::string::npos);
    CHECK(callguard::state().last.find("test.cg_depth") != std::string::npos);
    CHECK(callguard::status().find("test.cg_flag set=0 cleared=1") != std::string::npos);
    CHECK(callguard::status().find("test.cg_depth set=0 cleared=1") != std::string::npos);
    CHECK(callguard::reset(true) == 0);
}

// ---------------- 7. SwapLedger invariants ----------------

void test_swap_ledger()
{
    struct Rec {
        std::vector<int> order;
        int slots[4] = {0, 0, 0, 0};
    } rec;

    auto undo = [](void* p, uintptr_t v) {
        auto* r = static_cast<Rec*>(p);
        int idx = (int)(v >> 8);
        int val = (int)(v & 0xFF);
        r->order.push_back(idx);
        r->slots[idx] = val;
    };

    swapledger::Ledger<4> led;
    // 7a. 0-based mark == 0 validity
    size_t m0 = led.open(undo, &rec, (0u << 8) | 10u, "e0");
    CHECK(m0 == 0);
    CHECK(led.n == 1);
    led.close(m0, 1);
    CHECK(led.n == 0);
    CHECK(rec.order.empty()); // normal return: caller restores itself, undo not run
    CHECK(led.restored == 0);

    // 7b. LIFO unwind order via tick()
    rec.order.clear();
    for (int i = 0; i < 4; i++) {
        size_t m = led.open(undo, &rec, (uintptr_t)((i << 8) | (50 + i)), "slot");
        CHECK(m == (size_t)i);
    }
    // Capacity full: extra open returns N safely without OOB
    CHECK(led.open(undo, &rec, 0, "overflow") == 4);
    CHECK(led.n == 4);

    // guard == false keeps leftovers
    led.guard = false;
    CHECK(led.tick() == 0);
    CHECK(led.n == 4);

    led.guard = true;
    CHECK(led.tick() == 4);
    CHECK(led.n == 0);
    CHECK(led.restored == 4);
    CHECK((rec.order == std::vector<int>{3, 2, 1, 0})); // strict LIFO
    for (int i = 0; i < 4; i++)
        CHECK(rec.slots[i] == 50 + i);

    // 7c. Inner SEH / abnormal unwind restored by outer close()
    rec.order.clear();
    size_t outer = led.open(undo, &rec, (0u << 8) | 1u, "outer");
    size_t inner1 = led.open(undo, &rec, (1u << 8) | 2u, "inner1");
    size_t inner2 = led.open(undo, &rec, (2u << 8) | 3u, "inner2");
    CHECK(outer == 0 && inner1 == 1 && inner2 == 2);
    // Simulate abnormal unwind skipping inner2's close
    led.fault = true;
    led.close(inner2, 1);
    CHECK(led.n == 3); // fault consumed, inner2 and inner1 left open

    // Outer returns normally: restores inner2 then inner1 in LIFO order, drops own entry 0
    led.close(outer, 1);
    CHECK(led.n == 0);
    CHECK(led.restored == 6); // 4 from tick + 2 from inner unwind
    CHECK((rec.order == std::vector<int>{2, 1}));
    CHECK(rec.slots[2] == 3 && rec.slots[1] == 2);
    CHECK(std::string(led.last) == "inner1");
}

// ---------------- 8. ChatState & ChatWrapCache invariants ----------------

void test_chat_state()
{
    ChatState cs;
    CHECK(cs.empty());
    CHECK(cs.revision == 1);

    // System message 2.5s dedup window
    CHECK(cs.push("Player joined", 0xFFFFFF, 0xFF, 10.0, MessageType::System));
    CHECK(!cs.push("Player joined", 0xFFFFFF, 0xFF, 12.49, MessageType::System)); // suppressed (< 2.5s)
    CHECK(cs.push("Other notice", 0xFFFFFF, 0xFF, 12.49, MessageType::System));   // different text passes
    CHECK(cs.push("Player joined", 0xFFFFFF, 0xFF, 12.50, MessageType::System));  // >= 2.5s passes
    CHECK(cs.push("Player joined", 0xFFFFFF, 0xFF, 5.0, MessageType::System));    // clock jump backwards passes

    // MessageType::Player is NEVER deduplicated even at identical timestamp
    for (int i = 0; i < 5; i++)
        CHECK(cs.push("gg!", 0x00FF00, 1, 20.0, MessageType::Player));
    CHECK(cs.size() == 9);

    // reset() clears messages AND system dedup cache
    uint64_t rev_before = cs.revision;
    CHECK(cs.push("Session reset test", 0, 0xFF, 30.0, MessageType::System));
    CHECK(!cs.push("Session reset test", 0, 0xFF, 30.1, MessageType::System));
    cs.reset();
    CHECK(cs.empty());
    CHECK(cs.recent_system.empty());
    CHECK(cs.revision > rev_before);
    CHECK(cs.push("Session reset test", 0, 0xFF, 30.1, MessageType::System)); // accepted immediately after reset!

    // kRecentSystemCap = 16 eviction
    cs.reset();
    for (int i = 0; i < 17; i++)
        CHECK(cs.push("sys-" + std::to_string(i), 0, 0xFF, 100.0 + i * 0.01, MessageType::System));
    CHECK(cs.recent_system.size() == ChatState::kRecentSystemCap);
    // "sys-0" was evicted when "sys-16" entered, so repeating "sys-0" within 2.5s succeeds
    CHECK(cs.push("sys-0", 0, 0xFF, 100.5, MessageType::System));

    // Max-50 ring cap
    cs.reset();
    for (int i = 0; i < 75; i++)
        CHECK(cs.push("msg-" + std::to_string(i), 0, 1, 200.0 + i, MessageType::Player));
    CHECK(cs.size() == ChatState::kMaxMessages);
    CHECK(cs.messages.front().text == "msg-25");
    CHECK(cs.messages.back().text == "msg-74");

    // ChatWrapCache revision-keyed caching
    ChatWrapCache cache;
    auto wrap_fn = [](const std::string& s) { return std::vector<std::string>{s}; };
    const auto& l1 = cache.sync(cs.revision, false, cs.messages, 0x112233u, wrap_fn);
    CHECK(cache.rebuilds == 1 && l1.size() == 50 && l1[0].color == 0x112233u);
    cache.sync(cs.revision, false, cs.messages, 0x112233u, wrap_fn);
    CHECK(cache.rebuilds == 1); // cached hit
    cache.sync(cs.revision, true, cs.messages, 0x112233u, wrap_fn);
    CHECK(cache.rebuilds == 2); // layout_fix toggled -> rebuild
    cs.push("new", 0xAABBCCu, 2, 300.0, MessageType::Player);
    const auto& l2 = cache.sync(cs.revision, true, cs.messages, 0x112233u, wrap_fn);
    CHECK(cache.rebuilds == 3 && l2.back().color == 0xAABBCCu && l2.back().text == "new");
}

// ---------------- 9. RoleLogic & LobbyState invariants ----------------

void test_role_logic_and_lobby_state()
{
    using namespace role_logic;

    // 9a. RoleTracker: clamping [0..3], cycle grace, 120s cooldown, slot isolation on disconnect/rejoin
    RoleTracker rt;
    rt.on_join(1, "key-alice");
    CHECK(rt.role_of(1) == 0);

    // Role clamping [0..3]: out-of-range roles rejected, req_seq still acked
    int rem = -1;
    CHECK(!rt.try_change(1, "key-alice", 4, 100.0, 11, &rem));
    CHECK(rt.role_of(1) == 0 && rt.last_ack_of(1) == 11);
    CHECK(!rt.try_change(1, "key-alice", 255, 100.0, 12, &rem));
    CHECK(rt.role_of(1) == 0 && rt.last_ack_of(1) == 12);
    rt.set_role_raw(1, 4);
    CHECK(rt.role_of(1) == 0);
    rt.set_role_raw(1, 3);
    CHECK(rt.role_of(1) == 3);
    rt.set_role_raw(1, 0);

    // First selection + 4s grace cycle
    CHECK(rt.try_change(1, "key-alice", 1, 100.0, 13, &rem));
    CHECK(rt.role_of(1) == 1 && rem == 0);
    CHECK(rt.try_change(1, "key-alice", 2, 103.5, 14, &rem)); // within 4s cycle grace
    CHECK(rt.role_of(1) == 2);

    // After 4s grace, blocked for remainder of 120s cooldown
    CHECK(!rt.try_change(1, "key-alice", 3, 105.0, 15, &rem));
    CHECK(rt.role_of(1) == 2 && rem == 115 && rt.last_ack_of(1) == 15);
    CHECK(rt.cooldown_left(1, 105.0) == 115);

    // Disconnect & slot reuse isolation: Alice leaves slot 1, Bob joins slot 1 -> clean slate for Bob!
    rt.on_leave(1);
    CHECK(rt.held(1) == 0);
    rt.on_join(1, "key-bob");
    CHECK(rt.role_of(1) == 0 && rt.cooldown_left(1, 110.0) == 0);
    CHECK(rt.try_change(1, "key-bob", 3, 110.0, 20, &rem));
    CHECK(rt.role_of(1) == 3);

    // Alice rejoins on slot 2 with same stable player_key -> cooldown persists (no bypass!)
    rt.on_join(2, "key-alice");
    CHECK(rt.role_of(2) == 0);
    CHECK(rt.cooldown_left(2, 112.0) == 108);
    CHECK(!rt.try_change(2, "key-alice", 3, 112.0, 21, &rem)); // cannot switch to a different role
    CHECK(rem == 108);
    CHECK(rt.try_change(2, "key-alice", 2, 112.0, 22, &rem)); // CAN resume own pre-disconnect role 2
    CHECK(rt.role_of(2) == 2);
    CHECK(!rt.try_change(2, "key-alice", 1, 219.0, 23, &rem)); // still 1s left
    CHECK(rem == 1);
    CHECK(rt.try_change(2, "key-alice", 1, 220.0, 24, &rem)); // cooldown expired at t=220
    CHECK(rt.role_of(2) == 1);

    // 9b. ClientRoleSync double-click cooldown protection & ack reconciliation
    ClientRoleSync sync;
    uint8_t out_role = 0;
    CHECK(sync.on_host_lobby(1, 0, true, 10.0, out_role) == ClientSyncOutcome::Synced);
    CHECK(out_role == 1);

    RoleCooldownRecord cd_orig{true, 1, 50.0};
    RoleCooldownRecord cd_after_click1{true, 2, 60.0};
    uint16_t seq1 = sync.begin_request(1, 2, cd_orig, 60.0);
    uint16_t seq2 = sync.begin_request(2, 3, cd_after_click1, 60.1); // double-click before host ack
    CHECK(seq1 != 0 && seq2 != 0 && seq2 != seq1);
    CHECK(sync.is_pending() && sync.pending_role() == 3);
    // Must preserve original pre-click cooldown snapshot, not overwritten by second rapid click
    CHECK(sync.prev_cooldown().last_role == 1 && sync.prev_cooldown().window_start == 50.0);

    // Stale host ack for seq1 must KeepPending while within timeout
    CHECK(sync.on_host_lobby(2, seq1, true, 60.5, out_role) == ClientSyncOutcome::KeepPending);
    CHECK(out_role == 3 && sync.is_pending());

    // Host rejects seq2 (reports role 1 with ack == seq2)
    CHECK(sync.on_host_lobby(1, seq2, true, 60.6, out_role) == ClientSyncOutcome::Rejected);
    CHECK(out_role == 1 && !sync.is_pending());

    // Confirmed path
    uint16_t seq3 = sync.begin_request(1, 2, cd_orig, 70.0);
    CHECK(sync.on_host_lobby(2, seq3, true, 70.2, out_role) == ClientSyncOutcome::Confirmed);
    CHECK(out_role == 2 && !sync.is_pending());

    // Timeout fallback with modern host (has_acks=true)
    uint16_t seq4 = sync.begin_request(2, 3, cd_orig, 80.0);
    CHECK(seq4 != 0);
    CHECK(sync.on_host_lobby(2, 0, true, 81.9, out_role) == ClientSyncOutcome::KeepPending);
    CHECK(sync.on_host_lobby(2, 0, true, 82.1, out_role) == ClientSyncOutcome::Rejected);
    CHECK(out_role == 2 && !sync.is_pending());

    // Legacy host without acks (has_acks=false, 1.5s timeout)
    (void)sync.begin_request(2, 3, cd_orig, 90.0);
    CHECK(sync.on_host_lobby(2, 0, false, 91.0, out_role) == ClientSyncOutcome::KeepPending);
    CHECK(sync.on_host_lobby(2, 0, false, 91.6, out_role) == ClientSyncOutcome::Rejected);
    CHECK(out_role == 2);

    // 9c. LobbyState slot isolation and selective cleanup
    coop_core::LobbyState lob;
    lob.set_ready(1, true);
    lob.set_rtt(1, 42);
    lob.set_role(1, 2);
    lob.set_ready(2, true);
    lob.set_rtt(2, 85);
    lob.dirty = true;
    lob.last_sent = 12.5;

    CHECK(lob.is_ready(1) && lob.rtt_of(1) == 42 && lob.role_of(1) == 2);
    CHECK(lob.erase_ready_and_rtt(1)); // player 1 has role=2 so entry stays with ready=false, rtt=-1
    CHECK(!lob.is_ready(1) && lob.rtt_of(1) == -1 && lob.role_of(1) == 2);
    CHECK(lob.players.count(1) == 1);

    CHECK(lob.erase_ready_and_rtt(2)); // player 2 has role=0 so entry is erased
    CHECK(lob.players.count(2) == 0);

    lob.clear_roles();
    CHECK(lob.players.empty());

    lob.set_ready(3, true);
    lob.set_role(3, 1);
    lob.reset(false); // preserves roles, clears ready/rtt/dirty/last_sent
    CHECK(!lob.dirty && lob.last_sent == 0.0 && !lob.is_ready(3) && lob.role_of(3) == 1);
    lob.reset(true);
    CHECK(lob.players.empty());
}

// ---------------- 10. diag_perf MsHistogram & PhaseTracker invariants ----------------

void test_diag_perf()
{
    using namespace diag_perf;

    MsHistogram h;
    CHECK(h.empty() && h.count() == 0);
    Summary empty_s = h.summarize();
    CHECK(empty_s.count == 0 && empty_s.max_ms == 0.0);

    // Invalid inputs ignored
    h.record(std::numeric_limits<double>::quiet_NaN());
    h.record(std::numeric_limits<double>::infinity());
    h.record(-0.1);
    h.record(3600001.0);
    CHECK(h.empty());

    // Percentile clamping against abs_max_ms on tiny sample
    h.record(0.01);
    Summary tiny = h.summarize();
    CHECK(tiny.count == 1 && tiny.max_ms == 0.01 && tiny.p50_ms <= tiny.max_ms && tiny.p99_ms <= tiny.max_ms);
    h.reset();

    // Multi-band percentile accuracy + overflow >60000ms bucket + exact absolute max
    // 1000 samples:
    //   800 @ 4.0ms (Band 0)
    //   150 @ 16.0ms (Band 1)
    //    40 @ 80.0ms (Band 2, >50)
    //     9 @ 500.0ms (Band 3, >50 and >200)
    //     1 @ 75000.0ms (Overflow >= 60000ms, >50 and >200)
    for (int i = 0; i < 800; i++)
        h.record(4.0);
    for (int i = 0; i < 150; i++)
        h.record(16.0);
    for (int i = 0; i < 40; i++)
        h.record(80.0);
    for (int i = 0; i < 9; i++)
        h.record(500.0);
    h.record(75000.0);

    Summary s = h.summarize();
    CHECK(s.count == 1000);
    CHECK(s.over50 == 50);
    CHECK(s.over200 == 10);
    CHECK(s.max_ms == 75000.0);
    CHECK(std::fabs(s.p50_ms - 4.0) < 0.1);   // rank 500 -> Band 0 @ 4.0ms
    CHECK(std::fabs(s.p95_ms - 16.0) < 0.5);  // rank 950 -> Band 1 @ 16.0ms
    CHECK(std::fabs(s.p99_ms - 80.0) < 2.0);  // rank 990 -> Band 2 @ 80.0ms
    CHECK(s.p50_ms <= s.p95_ms && s.p95_ms <= s.p99_ms && s.p99_ms <= s.max_ms);

    // Pure overflow samples (>= 60000ms): bucket value is 60000ms, abs_max_ms is exact 92500ms
    h.reset();
    h.record(65000.0);
    h.record(92500.0);
    Summary ov = h.summarize();
    CHECK(ov.count == 2 && ov.p50_ms == 60000.0 && ov.p99_ms == 60000.0 && ov.max_ms == 92500.0);

    // PhaseTracker: multi-scope per-frame aggregation + nested child subtraction
    PhaseTracker pt;
    CHECK(!pt.any());

    // Frame 1: World [1.000, 1.010] (10ms total) encloses NPC [1.001, 1.003] (2ms),
    // Tribe [1.004, 1.006] (2ms), and a second NPC span [1.007, 1.008] (1ms).
    // Expected per-frame committed self-times: World=5ms (n=1), NPC=3ms (n=1), Tribe=2ms (n=1).
    pt.begin_frame();
    pt.enter_phase(Phase::World, 1.000);
    pt.enter_phase(Phase::NPC, 1.001);
    pt.leave_phase(Phase::NPC, 1.003);
    pt.enter_phase(Phase::Tribe, 1.004);
    pt.leave_phase(Phase::Tribe, 1.006);
    pt.enter_phase(Phase::NPC, 1.007);
    pt.leave_phase(Phase::NPC, 1.008);
    pt.leave_phase(Phase::World, 1.010);
    pt.commit_frame();

    // Frame 2: Networking 1.5ms + second World/NPC sample
    pt.begin_frame();
    pt.enter_phase(Phase::Networking, 2.000);
    pt.leave_phase(Phase::Networking, 2.0015);
    pt.enter_phase(Phase::World, 2.002);
    pt.enter_phase(Phase::NPC, 2.003);
    pt.leave_phase(Phase::NPC, 2.004);
    pt.leave_phase(Phase::World, 2.006);
    pt.commit_frame();

    CHECK(pt.any());
    Summary sw = pt.summary(Phase::World);
    Summary sn = pt.summary(Phase::NPC);
    Summary st = pt.summary(Phase::Tribe);
    Summary snet = pt.summary(Phase::Networking);
    CHECK(sw.count == 2 && std::fabs(sw.avg_ms - 4.0) < 0.05 && std::fabs(sw.max_ms - 5.0) < 0.05);
    CHECK(sn.count == 2 && std::fabs(sn.avg_ms - 2.0) < 0.05 && std::fabs(sn.max_ms - 3.0) < 0.05);
    CHECK(st.count == 1 && std::fabs(st.avg_ms - 2.0) < 0.05);
    CHECK(snet.count == 1 && std::fabs(snet.avg_ms - 1.5) < 0.05);

    std::string log_line = pt.format_log_line();
    std::string table = pt.format_table();
    CHECK(log_line.find("net ") != std::string::npos);
    CHECK(log_line.find("npc ") != std::string::npos);
    CHECK(log_line.find("world ") != std::string::npos);
    CHECK(table.find("World") != std::string::npos && table.find("(n=2)") != std::string::npos);

    pt.reset();
    CHECK(!pt.any());
}

// ---------------- 11. host_world & own_world invariants ----------------

// Test harness backing own_world.h declarations with coop.cpp's exact host_world delegation.
struct OwnWorldEnv {
    bool connected_guest = false;
    uint32_t my_mode = 0;
    uint32_t my_world = 0;
    uint32_t my_space_save = 0;
    bool has_host_state = false;
    uint32_t host_mode = 0;
    uint32_t host_world_id = 0;
    uint32_t welcome_world = 0;
    uint32_t host_save_known = 0;
    double now = 0.0;
    double host_left_since = -1.0;
    std::map<uint8_t, std::pair<uint32_t, uint32_t>> peers; // id -> (mode, world)
} g_ow;

} // namespace

namespace own_world {

bool elsewhere()
{
    return host_world::classify(g_ow.connected_guest, g_ow.my_mode, g_ow.my_world, g_ow.has_host_state, g_ow.host_mode,
                                g_ow.host_world_id, g_ow.welcome_world) == host_world::HostWorld::Other;
}

bool space_other()
{
    return host_world::space_other(g_ow.connected_guest, g_ow.my_mode, g_ow.my_space_save, g_ow.has_host_state,
                                   g_ow.host_mode, g_ow.host_save_known);
}

bool host_left()
{
    bool now_left = host_world::host_in_other_stage(g_ow.connected_guest, g_ow.my_mode, g_ow.has_host_state, g_ow.host_mode);
    if (!now_left) {
        g_ow.host_left_since = -1.0;
        return false;
    }
    if (g_ow.host_left_since < 0.0)
        g_ow.host_left_since = g_ow.now;
    return g_ow.now - g_ow.host_left_since >= 2.0;
}

bool peer_here(uint8_t id)
{
    auto it = g_ow.peers.find(id);
    return host_world::peer_here(it != g_ow.peers.end(), it != g_ow.peers.end() ? it->second.first : 0u,
                                 it != g_ow.peers.end() ? it->second.second : 0u, g_ow.my_mode, g_ow.my_world);
}

bool peer_elsewhere(uint8_t id)
{
    auto it = g_ow.peers.find(id);
    return host_world::peer_elsewhere(it != g_ow.peers.end(), it != g_ow.peers.end() ? it->second.first : 0u,
                                      it != g_ow.peers.end() ? it->second.second : 0u, g_ow.my_mode, g_ow.my_world);
}

} // namespace own_world

namespace {

void test_host_world_and_own_world()
{
    using namespace host_world;

    // 11a. gated()
    CHECK(gated(kCell) && gated(kCreature) && gated(kTribe) && gated(kCiv));
    CHECK(!gated(kSpace) && !gated(0u) && !gated(0xDEADBEEFu));

    // 11b. classify() full decision matrix
    CHECK(classify(false, kCreature, 0x1111, true, kCreature, 0x2222, 0x2222) == HostWorld::NotGated);
    CHECK(classify(true, kSpace, 0x1111, true, kSpace, 0x2222, 0x2222) == HostWorld::NotGated);
    CHECK(classify(true, kCell, 0x1111, true, kCreature, 0x2222, 0x1111) == HostWorld::NotGated);
    CHECK(classify(true, kCreature, 0x1111, true, kCreature, 0x1111, 0x2222) == HostWorld::Same);
    CHECK(classify(true, kCreature, 0x1111, true, kCreature, 0x2222, 0x1111) == HostWorld::Other);
    CHECK(classify(true, kCreature, 0x1111, false, 0, 0, 0x1111) == HostWorld::Same);
    CHECK(classify(true, kCreature, 0x1111, false, 0, 0, 0x2222) == HostWorld::Other);
    CHECK(classify(true, kCreature, 0x0, true, kCreature, 0x0, 0x0) == HostWorld::Other);

    // 11c. welcome_world(), space_other(), host_save_now(), announce_world()
    CHECK(welcome_world(kTribe, 0xAAAA, 0xBBBB) == 0xAAAA);
    CHECK(welcome_world(kSpace, 0xAAAA, 0xBBBB) == 0xBBBB);
    CHECK(welcome_world(0u, 0xAAAA, 0xBBBB) == 0u);

    CHECK(!space_other(false, kSpace, 0x11, true, kSpace, 0x22));
    CHECK(!space_other(true, kCreature, 0x11, true, kSpace, 0x22));
    CHECK(!space_other(true, kSpace, 0x11, true, kCiv, 0x22));
    CHECK(!space_other(true, kSpace, 0x11, true, kSpace, 0x11));
    CHECK(!space_other(true, kSpace, 0x0, true, kSpace, 0x22));
    CHECK(!space_other(true, kSpace, 0x11, true, kSpace, 0x0));
    CHECK(space_other(true, kSpace, 0x11, true, kSpace, 0x22));

    CHECK(host_save_now(0x11, true, kCiv, 0x22) == 0x22);
    CHECK(host_save_now(0x11, true, kCiv, 0x0) == 0x11);
    CHECK(host_save_now(0x11, true, kSpace, 0x22) == 0x11);
    CHECK(host_save_now(0x11, false, kCiv, 0x22) == 0x11);

    CHECK(!announce_world(0, 0));
    CHECK(!announce_world(0x11, 0x11));
    CHECK(announce_world(0x22, 0x11));

    // 11d. peer_elsewhere(), peer_here(), host_in_other_stage()
    CHECK(!peer_elsewhere(false, kCiv, 0x11, kCiv, 0x22));
    CHECK(peer_elsewhere(true, kCiv, 0x11, kCiv, 0x22));
    CHECK(!peer_elsewhere(true, kCiv, 0x11, kCiv, 0x11));
    CHECK(!peer_here(false, kCiv, 0x11, kCiv, 0x11));
    CHECK(peer_here(true, kCiv, 0x11, kCiv, 0x11));
    CHECK(!peer_here(true, kCiv, 0x11, kCiv, 0x22));
    CHECK(!peer_here(true, kCiv, 0x0, kCiv, 0x0));

    CHECK(host_in_other_stage(true, kCell, true, kCreature));
    CHECK(host_in_other_stage(true, kCell, true, kSpace));
    CHECK(!host_in_other_stage(true, kCell, true, kCell));
    CHECK(!host_in_other_stage(true, kCell, true, 0u)); // menu / editor / load is not another stage
    CHECK(!host_in_other_stage(true, kSpace, true, kCreature));

    // 11e. msg_class() and world_state_msg() (including default-deny on unknown types)
    CHECK(msg_class(net::MSG_CHAT) == MsgClass::Session);
    CHECK(msg_class(net::MSG_DNA) == MsgClass::HostWorld);
    CHECK(msg_class(net::MSG_CIV_STATE) == MsgClass::HostWorld);
    CHECK(msg_class(net::MSG_NPC_STATE) == MsgClass::Module);
    CHECK(msg_class(55) == MsgClass::Unknown);
    CHECK(msg_class(250) == MsgClass::Unknown);

    CHECK(!world_state_msg(net::MSG_CHAT, true, true));
    CHECK(world_state_msg(net::MSG_DNA, true, true));
    CHECK(world_state_msg(net::MSG_CIV_STATE, true, true));
    CHECK(!world_state_msg(net::MSG_CIV_STATE, true, false)); // civ_rows off
    CHECK(!world_state_msg(net::MSG_NPC_STATE, true, true));
    CHECK(world_state_msg(250, true, true));   // default-deny unknown when classes=true
    CHECK(!world_state_msg(250, false, true)); // legacy allow when classes=false

    // 11f. own_world.h facade decisions (elsewhere, space_other, host_left 2s hold, peer_here, peer_elsewhere)
    g_ow = OwnWorldEnv{};
    g_ow.connected_guest = true;
    g_ow.my_mode = kCreature;
    g_ow.my_world = 0x1234;
    g_ow.has_host_state = true;
    g_ow.host_mode = kCreature;
    g_ow.host_world_id = 0x5678;
    CHECK(own_world::elsewhere());
    g_ow.host_world_id = 0x1234;
    CHECK(!own_world::elsewhere());

    g_ow.my_mode = kSpace;
    g_ow.my_space_save = 0xAAA1;
    g_ow.host_mode = kSpace;
    g_ow.host_save_known = 0xBBB2;
    CHECK(own_world::space_other());
    g_ow.host_save_known = 0xAAA1;
    CHECK(!own_world::space_other());

    g_ow.my_mode = kCell;
    g_ow.host_mode = kCreature;
    g_ow.now = 10.0;
    CHECK(!own_world::host_left()); // starts 2s timer
    g_ow.now = 11.9;
    CHECK(!own_world::host_left());
    g_ow.now = 12.0;
    CHECK(own_world::host_left());
    g_ow.host_mode = kCell;
    g_ow.now = 12.1;
    CHECK(!own_world::host_left()); // resets timer

    g_ow.my_mode = kTribe;
    g_ow.my_world = 0x7777;
    g_ow.peers[1] = {kTribe, 0x7777};
    g_ow.peers[2] = {kTribe, 0x8888};
    CHECK(own_world::peer_here(1) && !own_world::peer_elsewhere(1));
    CHECK(!own_world::peer_here(2) && own_world::peer_elsewhere(2));
    CHECK(!own_world::peer_here(3) && !own_world::peer_elsewhere(3));
}

} // namespace

int main()
{
    test_sha256_nist_and_incremental();
    test_crc32_ieee_and_sreport_equiv();
    test_sreport_zip_and_round();
    test_utf8_invariants();
    test_lifecycle_and_player_life();
    test_call_guard();
    test_swap_ledger();
    test_chat_state();
    test_role_logic_and_lobby_state();
    test_diag_perf();
    test_host_world_and_own_world();

    if (g_failed) {
        std::fprintf(stderr, "infra_crypto_equivalence_tests: %d FAILED (%d checks)\n", g_failed, g_checks);
        return 1;
    }
    std::printf("infra_crypto_equivalence_tests: ALL OK (%d checks)\n", g_checks);
    return 0;
}
