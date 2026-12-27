// Unified portable crypto and checksum primitives (SHA-256, PE code/data hash, IEEE 802.3 CRC-32).
// Header-only and platform-independent so Windows targets and Linux host unit tests share one implementation.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace sc {

// NIST FIPS 180-4 incremental SHA-256.
struct Sha256 {
    uint32_t h[8];
    uint64_t len = 0;
    uint8_t buf[64]{};
    size_t n = 0;

    Sha256()
    {
        static constexpr uint32_t kInit[8] = {
            0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
            0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u,
        };
        for (int i = 0; i < 8; i++)
            h[i] = kInit[i];
    }

    static uint32_t ror(uint32_t x, int r) { return (x >> r) | (x << (32 - r)); }

    void block(const uint8_t* p)
    {
        static constexpr uint32_t k[64] = {
            0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
            0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
            0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
            0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
            0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
            0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
            0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
            0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
        };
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

    void final(uint8_t out[32])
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
        for (int i = 0; i < 8; i++) {
            out[i * 4] = (uint8_t)(h[i] >> 24);
            out[i * 4 + 1] = (uint8_t)(h[i] >> 16);
            out[i * 4 + 2] = (uint8_t)(h[i] >> 8);
            out[i * 4 + 3] = (uint8_t)h[i];
        }
    }

    std::string final_hex()
    {
        static constexpr char kHex[] = "0123456789abcdef";
        uint8_t d[32];
        final(d);
        std::string hex(64, '\0');
        for (int i = 0; i < 32; i++) {
            hex[i * 2] = kHex[d[i] >> 4];
            hex[i * 2 + 1] = kHex[d[i] & 0x0Fu];
        }
        return hex;
    }
};

inline std::string sha256_hex(const uint8_t* p, size_t n)
{
    Sha256 s;
    s.update(p, n);
    return s.final_hex();
}

inline std::string sha256_hex(const std::vector<uint8_t>& v)
{
    return sha256_hex(v.data(), v.size());
}

// PE32 build identity hash:
//   data_only == false: ImageBase (u32 LE), AddressOfEntryPoint (u32 LE), then every section except ".rsrc"
//                       (8-byte Name, VirtualAddress, VirtualSize, raw bytes [PointerToRawData, +min(VSize, RSize))).
//   data_only == true:  ImageBase (u32 LE), then every section except ".rsrc", ".text", ".bind" (packed Steam exes).
// BUG-1766: subtraction-based bounds checks prevent 32-bit size_t wraparound on malformed PEs; streams directly
// into Sha256 without copying sections into an intermediate buffer.
inline std::string pe_code_sha256(const uint8_t* d, size_t len, bool data_only = false)
{
    if (!d || len < 0x40)
        return {};
    auto u16 = [&](size_t o) -> uint32_t {
        return o <= len && len - o >= 2 ? (uint32_t)d[o] | ((uint32_t)d[o + 1] << 8) : 0;
    };
    auto u32 = [&](size_t o) -> uint32_t {
        return o <= len && len - o >= 4 ? u16(o) | (u16(o + 2) << 16) : 0;
    };
    if (u16(0) != 0x5A4Du)
        return {};
    size_t pe = u32(0x3C);
    if (pe > len || len - pe < 24 + 32)
        return {};
    if (u32(pe) != 0x00004550u || u16(pe + 24) != 0x10Bu) // "PE\0\0", PE32
        return {};
    size_t nsec = u16(pe + 6), opt = pe + 24, opt_sz = u16(pe + 20);
    if (opt_sz > len - opt)
        return {};
    size_t sec = opt + opt_sz;

    Sha256 s;
    auto put32 = [&](uint32_t v) {
        uint8_t b[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)};
        s.update(b, 4);
    };
    put32(u32(opt + 28)); // ImageBase
    if (!data_only)
        put32(u32(opt + 16)); // AddressOfEntryPoint
    for (size_t i = 0; i < nsec; i++) {
        if (i > (len - sec) / 40)
            return {};
        size_t o = sec + i * 40;
        if (o > len || len - o < 40)
            return {};
        if (std::memcmp(d + o, ".rsrc\0\0\0", 8) == 0)
            continue;
        if (data_only && (std::memcmp(d + o, ".text\0\0\0", 8) == 0 || std::memcmp(d + o, ".bind\0\0\0", 8) == 0))
            continue;
        uint32_t vsize = u32(o + 8), va = u32(o + 12), rsize = u32(o + 16), raw = u32(o + 20);
        uint32_t n = vsize < rsize ? vsize : rsize;
        if (raw > len || n > len - raw)
            return {};
        s.update(d + o, 8);
        put32(va);
        put32(vsize);
        s.update(d + raw, n);
    }
    return s.final_hex();
}

// IEEE 802.3 CRC-32 (constexpr table: zero init cost, inherently thread-safe).
inline constexpr std::array<uint32_t, 256> make_crc32_table()
{
    std::array<uint32_t, 256> t{};
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t c = i;
        for (int k = 0; k < 8; k++)
            c = (c & 1u) ? 0xEDB88320u ^ (c >> 1) : (c >> 1);
        t[i] = c;
    }
    return t;
}

inline uint32_t crc32_update(uint32_t crc, const uint8_t* p, size_t n)
{
    static constexpr std::array<uint32_t, 256> kTable = make_crc32_table();
    crc ^= 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++)
        crc = kTable[(crc ^ p[i]) & 0xFFu] ^ (crc >> 8);
    return crc ^ 0xFFFFFFFFu;
}

inline uint32_t crc32(const uint8_t* p, size_t n, uint32_t init = 0)
{
    return crc32_update(init, p, n);
}

} // namespace sc
