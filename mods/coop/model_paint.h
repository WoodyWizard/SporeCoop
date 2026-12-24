// Exact Spore .bem (0x1A99B06B) and CreatureData (0x0F43029A) RLE codec and paint/part helpers.
// Matches retail SporebinEP1/SporeApp.exe (WriteRLE 0x004BF5E0 / ReadRLE 0x004BF7E0 / ReadBEM 0x004BFF30 /
// WriteBEM 0x004C0060 / ReadCreatureData 0x004BF970; SporeBin 0x004BF0A0 / 0x004BF2A0 / 0x004BF9F0 / 0x004BFB20 /
// 0x004BF430). Portable (tests/validate_tests.cpp).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace model_paint {

constexpr size_t kEffects = 26;             // legacy flat offset (16 raw hdr + 2 chunk_len + 8 mPayload offset)
constexpr size_t kRleChunkMax = 2048;       // WriteRLE / ReadRLE 2048-byte chunk framing
constexpr uint32_t kBemMagic = 0x48657ED3u; // .bem raw header magic
constexpr size_t kBemHeaderBytes = 16;      // {magic, version, blockCount, unk}
constexpr size_t kBemPayloadV5 = 0x80;      // mPayload bytes for .bem version 5 (and CreatureData v9..v10)
constexpr size_t kBemPayloadOld = 0x80 - 0x3C; // 0x44 bytes for .bem versions 3..4
constexpr size_t kBemBlockBytes = 0x1D8;    // sizeof(EditorBlock)
constexpr uint32_t kBemMaxBlocks = 0x400;   // ReadBEM max blockCount
constexpr uint32_t kBemMaxUnk = 0x80;       // ReadBEM max unk
constexpr size_t kPayloadEffectsOff = 0x08; // ModelProperties::mSkinEffect[3] inside decoded mPayload

constexpr uint32_t kCreatureDataMagic = 0xABB455B7u;
constexpr uint32_t kCreatureDataMaxElements = 0x100;
constexpr uint32_t kCreatureDataMaxValues = 0x1000;
constexpr uint32_t kCreatureDataMaxFloats = 0x400;
constexpr size_t kCreatureDataElementBytes = 0x8C;
constexpr size_t kCreatureDataElementGroupOff = 0x84; // {group, part_id} inside uncompressed Element8c

inline uint16_t read_u16_le(const uint8_t* p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

inline uint32_t read_u32_le(const uint8_t* p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

inline void write_u16_le(std::vector<uint8_t>& out, uint16_t v)
{
    out.push_back((uint8_t)(v & 0xFFu));
    out.push_back((uint8_t)((v >> 8) & 0xFFu));
}

inline void write_u32_le(std::vector<uint8_t>& out, uint32_t v)
{
    out.push_back((uint8_t)(v & 0xFFu));
    out.push_back((uint8_t)((v >> 8) & 0xFFu));
    out.push_back((uint8_t)((v >> 16) & 0xFFu));
    out.push_back((uint8_t)((v >> 24) & 0xFFu));
}

inline void put_u32_le(uint8_t* p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

// Exact match of Spore's ReadRLE (EP1 0x004BF7E0 / SporeBin 0x004BF2A0):
// 2048-byte chunks each prefixed by raw LE uint16_t len (1..2048), persistent `fill` initialized to 0.
// Advances `pos` past the consumed chunks; returns false on truncated input, invalid chunk_len, or run overflow.
inline bool read_rle(const uint8_t* src, size_t src_len, size_t& pos, uint8_t* dst, size_t dst_len)
{
    size_t out_i = 0;
    size_t in_i = 0;
    size_t chunk_end = 0;
    uint8_t fill = 0;
    while (out_i < dst_len) {
        if (in_i == chunk_end) {
            if (pos + 2 > src_len)
                return false;
            uint16_t len = read_u16_le(src + pos);
            pos += 2;
            if (len < 1 || len > kRleChunkMax || pos + len > src_len)
                return false;
            in_i = pos;
            chunk_end = pos + len;
            pos = chunk_end;
        }
        uint8_t b = src[in_i++];
        if (b == 0xFE) {
            if (in_i >= chunk_end)
                return false;
            uint8_t n = src[in_i++];
            if (n != 0) {
                if (n > dst_len - out_i)
                    return false;
                std::memset(dst + out_i, fill, n);
                out_i += n;
            } else {
                dst[out_i++] = 0xFE;
                fill = 0xFE;
            }
        } else {
            dst[out_i++] = b;
            fill = b;
        }
    }
    return true;
}

// Exact match of Spore's WriteRLE (EP1 0x004BF5E0 / SporeBin 0x004BF0A0):
// flushes compressed chunks whenever `dst + 2 > 2048`, keeps `lastByte` persistent across chunks (init 0).
inline bool write_rle(const uint8_t* src, size_t src_len, std::vector<uint8_t>& out)
{
    uint8_t buf[kRleChunkMax];
    size_t dst = 0;
    size_t p = 0;
    uint8_t last_byte = 0;
    while (p < src_len) {
        if (dst + 2 > kRleChunkMax) {
            write_u16_le(out, (uint16_t)dst);
            out.insert(out.end(), buf, buf + dst);
            dst = 0;
        }
        size_t rem = src_len - p;
        size_t max_run = rem < 0xFFu ? rem : 0xFFu;
        size_t repeat = 0;
        while (repeat < max_run && src[p + repeat] == last_byte)
            repeat++;
        if (repeat > 2) {
            buf[dst++] = 0xFE;
            buf[dst++] = (uint8_t)repeat;
            p += repeat;
        } else {
            uint8_t b = src[p++];
            buf[dst++] = b;
            last_byte = b;
            if (last_byte == 0xFE)
                buf[dst++] = 0;
        }
    }
    if (dst > 0) {
        write_u16_le(out, (uint16_t)dst);
        out.insert(out.end(), buf, buf + dst);
    }
    return true;
}

inline bool is_bem_header(const std::vector<uint8_t>& m)
{
    if (m.size() < kBemHeaderBytes)
        return false;
    uint32_t magic = read_u32_le(m.data());
    uint32_t ver = read_u32_le(m.data() + 4);
    uint32_t cnt = read_u32_le(m.data() + 8);
    uint32_t unk = read_u32_le(m.data() + 12);
    return magic == kBemMagic && ver >= 3 && ver <= 5 && cnt <= kBemMaxBlocks && unk <= kBemMaxUnk;
}

struct BemModel {
    uint32_t version = 5;
    uint32_t block_count = 0;
    uint32_t unk = 0;
    std::array<uint8_t, kBemPayloadV5> payload{}; // zero-padded to 0x80 (v3..v4 reads 0x44 bytes)
    std::vector<uint8_t> blocks;                  // block_count * 0x1D8 bytes
    std::vector<uint8_t> tail;                    // trailing bytes after mBlocks, if any
};

inline bool decode_bem(const std::vector<uint8_t>& m, BemModel& out)
{
    if (!is_bem_header(m))
        return false;
    out.version = read_u32_le(m.data() + 4);
    out.block_count = read_u32_le(m.data() + 8);
    out.unk = read_u32_le(m.data() + 12);
    out.payload.fill(0);
    size_t pos = kBemHeaderBytes;
    size_t pay_len = out.version < 5 ? kBemPayloadOld : kBemPayloadV5;
    if (!read_rle(m.data(), m.size(), pos, out.payload.data(), pay_len))
        return false;
    out.blocks.assign((size_t)out.block_count * kBemBlockBytes, 0);
    if (out.block_count > 0 && !read_rle(m.data(), m.size(), pos, out.blocks.data(), out.blocks.size()))
        return false;
    if (pos < m.size())
        out.tail.assign(m.begin() + (ptrdiff_t)pos, m.end());
    else
        out.tail.clear();
    return true;
}

inline bool encode_bem(const BemModel& in, std::vector<uint8_t>& out)
{
    if (in.version < 3 || in.version > 5 || in.block_count > kBemMaxBlocks || in.unk > kBemMaxUnk)
        return false;
    if (in.blocks.size() != (size_t)in.block_count * kBemBlockBytes)
        return false;
    std::vector<uint8_t> tmp;
    tmp.reserve(kBemHeaderBytes + 64 + in.blocks.size() / 2 + in.tail.size());
    write_u32_le(tmp, kBemMagic);
    write_u32_le(tmp, in.version);
    write_u32_le(tmp, in.block_count);
    write_u32_le(tmp, in.unk);
    size_t pay_len = in.version < 5 ? kBemPayloadOld : kBemPayloadV5;
    write_rle(in.payload.data(), pay_len, tmp);
    if (in.block_count > 0)
        write_rle(in.blocks.data(), in.blocks.size(), tmp);
    if (!in.tail.empty())
        tmp.insert(tmp.end(), in.tail.begin(), in.tail.end());
    out = std::move(tmp);
    return true;
}

inline void bem_effects(const BemModel& bem, uint32_t eff[3])
{
    for (int k = 0; k < 3; k++)
        eff[k] = read_u32_le(bem.payload.data() + kPayloadEffectsOff + (size_t)k * 4);
}

inline void bem_set_effects(BemModel& bem, const uint32_t eff[3])
{
    for (int k = 0; k < 3; k++)
        put_u32_le(bem.payload.data() + kPayloadEffectsOff + (size_t)k * 4, eff[k]);
}

struct BemPart {
    uint32_t group = 0;
    uint32_t id = 0;
    uint32_t block_idx = 0;
};

inline std::vector<BemPart> bem_parts(const BemModel& bem, uint32_t group)
{
    std::vector<BemPart> out;
    for (uint32_t i = 0; i < bem.block_count; i++) {
        size_t off = (size_t)i * kBemBlockBytes;
        if (off + 8 > bem.blocks.size())
            break;
        uint32_t bg = read_u32_le(bem.blocks.data() + off);
        uint32_t bid = read_u32_le(bem.blocks.data() + off + 4);
        if (bg == group && bid != 0)
            out.push_back({bg, bid, i});
    }
    return out;
}

// CreatureData (0x0F43029A): raw header + counts + ReadRLE(mPayload, 0x80) + raw uncompressed mElements/arrays.
struct CreatureDataDoc {
    uint32_t version = 10;
    uint32_t num_elements = 0;
    uint32_t num_values = 0;
    uint32_t num_floats = 0;
    uint32_t num_bones = 0;
    std::array<uint8_t, kBemPayloadV5> payload{};
    size_t prefix_len = 0; // bytes before RLE mPayload (20 for v9, 24 for v10)
    size_t tail_off = 0;   // byte offset where uncompressed mElements begins
};

inline bool decode_creature_data(const std::vector<uint8_t>& d, CreatureDataDoc& out)
{
    if (d.size() < 20)
        return false;
    uint32_t magic = read_u32_le(d.data());
    uint32_t ver = read_u32_le(d.data() + 4);
    if (magic != kCreatureDataMagic || ver < 9 || ver > 10)
        return false;
    size_t counts_len = ver >= 10 ? 0x10u : 0x0Cu;
    size_t prefix_len = 8 + counts_len;
    if (d.size() < prefix_len)
        return false;
    uint32_t n_el = read_u32_le(d.data() + 8);
    uint32_t n_val = read_u32_le(d.data() + 12);
    uint32_t n_flt = read_u32_le(d.data() + 16);
    uint32_t n_bon = ver >= 10 ? read_u32_le(d.data() + 20) : 0u;
    if (n_el > kCreatureDataMaxElements || n_val > kCreatureDataMaxValues || n_flt > kCreatureDataMaxFloats)
        return false;
    out.version = ver;
    out.num_elements = n_el;
    out.num_values = n_val;
    out.num_floats = n_flt;
    out.num_bones = n_bon;
    out.payload.fill(0);
    out.prefix_len = prefix_len;
    size_t pos = prefix_len;
    if (!read_rle(d.data(), d.size(), pos, out.payload.data(), kBemPayloadV5))
        return false;
    out.tail_off = pos;
    return true;
}

inline void creature_data_effects(const CreatureDataDoc& cd, uint32_t eff[3])
{
    for (int k = 0; k < 3; k++)
        eff[k] = read_u32_le(cd.payload.data() + kPayloadEffectsOff + (size_t)k * 4);
}

inline void creature_data_set_effects(CreatureDataDoc& cd, const uint32_t eff[3])
{
    for (int k = 0; k < 3; k++)
        put_u32_le(cd.payload.data() + kPayloadEffectsOff + (size_t)k * 4, eff[k]);
}

inline bool encode_creature_data(const CreatureDataDoc& cd, const std::vector<uint8_t>& orig, std::vector<uint8_t>& out)
{
    if (cd.prefix_len > orig.size() || cd.tail_off > orig.size() || cd.tail_off < cd.prefix_len)
        return false;
    std::vector<uint8_t> tmp;
    tmp.reserve(orig.size() + 16);
    tmp.insert(tmp.end(), orig.begin(), orig.begin() + (ptrdiff_t)cd.prefix_len);
    write_rle(cd.payload.data(), kBemPayloadV5, tmp);
    tmp.insert(tmp.end(), orig.begin() + (ptrdiff_t)cd.tail_off, orig.end());
    out = std::move(tmp);
    return true;
}

// Internal helper: read mSkinEffect[3] from a real .bem starting RLE at byte 18 (after 16-byte raw header and
// 2-byte raw chunk_len) with 2048-byte chunk framing and persistent fill initialized to 0 (P1-50).
inline bool effects_bem_impl(const std::vector<uint8_t>& m, uint32_t eff[3], size_t at[3], size_t len[3],
                             bool patch[3], bool allow_runs, bool run_guard)
{
    if (!is_bem_header(m))
        return false;
    size_t pos = kBemHeaderBytes;
    size_t in_i = 0, chunk_end = 0;
    size_t dec = 0;
    size_t first[12] = {}, last[12] = {};
    size_t chunk_id[12] = {};
    uint8_t val[12] = {};
    bool lit[12] = {};
    uint8_t prev = 0;
    size_t cur_chunk = 0;
    auto next_chunk = [&]() -> bool {
        if (pos + 2 > m.size())
            return false;
        uint16_t clen = read_u16_le(m.data() + pos);
        pos += 2;
        if (clen < 1 || clen > kRleChunkMax || pos + clen > m.size())
            return false;
        in_i = pos;
        chunk_end = pos + clen;
        pos = chunk_end;
        cur_chunk++;
        return true;
    };
    while (dec < kPayloadEffectsOff + 12) {
        if (in_i == chunk_end && !next_chunk())
            return false;
        size_t start = in_i;
        uint8_t b = m[in_i++];
        if (b == 0xFE) {
            if (in_i >= chunk_end)
                return false;
            uint8_t n = m[in_i++];
            if (n != 0) {
                if (!allow_runs && dec + n > kPayloadEffectsOff && dec < kPayloadEffectsOff + 12)
                    return false;
                for (size_t r = 0; r < n && dec < kPayloadEffectsOff + 12; r++, dec++) {
                    if (dec >= kPayloadEffectsOff) {
                        size_t idx = dec - kPayloadEffectsOff;
                        first[idx] = start;
                        last[idx] = start + 2;
                        chunk_id[idx] = cur_chunk;
                        val[idx] = prev;
                        lit[idx] = false;
                    }
                }
                continue;
            }
            if (dec >= kPayloadEffectsOff) {
                size_t idx = dec - kPayloadEffectsOff;
                first[idx] = start;
                last[idx] = in_i;
                chunk_id[idx] = cur_chunk;
                val[idx] = 0xFE;
                lit[idx] = true;
            }
            prev = 0xFE;
            dec++;
            continue;
        }
        if (dec >= kPayloadEffectsOff) {
            size_t idx = dec - kPayloadEffectsOff;
            first[idx] = start;
            last[idx] = in_i;
            chunk_id[idx] = cur_chunk;
            val[idx] = b;
            lit[idx] = true;
        }
        prev = b;
        dec++;
    }
    for (int k = 0; k < 3; k++) {
        eff[k] = val[4 * k] | ((uint32_t)val[4 * k + 1] << 8) | ((uint32_t)val[4 * k + 2] << 16) |
                 ((uint32_t)val[4 * k + 3] << 24);
        bool same_chunk = chunk_id[4 * k] == chunk_id[4 * k + 1] && chunk_id[4 * k] == chunk_id[4 * k + 2] &&
                          chunk_id[4 * k] == chunk_id[4 * k + 3];
        patch[k] = same_chunk && lit[4 * k] && lit[4 * k + 1] && lit[4 * k + 2] && lit[4 * k + 3];
        at[k] = first[4 * k];
        len[k] = last[4 * k + 3] - first[4 * k];
        size_t nx = last[4 * k + 3];
        if (run_guard && patch[k]) {
            // Check next RLE token (either inside current chunk or first token of the following chunk).
            if (nx == chunk_end && nx + 4 <= m.size()) {
                uint16_t nlen = read_u16_le(m.data() + nx);
                if (nlen >= 2 && nlen <= kRleChunkMax && nx + 2 + nlen <= m.size() &&
                    m[nx + 2] == 0xFE && m[nx + 3] != 0)
                    patch[k] = false;
            } else if (nx + 1 < chunk_end && m[nx] == 0xFE && m[nx + 1] != 0) {
                patch[k] = false;
            }
        }
    }
    return true;
}

// before BUG-0852: false when a run touches the 12 effect bytes ("an id is not written byte by byte")
inline bool effects_strict(const std::vector<uint8_t>& m, uint32_t eff[3], size_t at[3], size_t len[3])
{
    if (is_bem_header(m)) {
        bool p3[3] = {};
        return effects_bem_impl(m, eff, at, len, p3, false, false);
    }
    size_t dec = 0, p = 0;
    size_t first[12] = {}, last[12] = {};
    uint8_t val[12] = {};
    while (p < m.size() && dec < kEffects + 12) {
        size_t start = p;
        uint8_t b = m[p];
        if (b == 0xFE) {
            if (p + 1 >= m.size())
                return false;
            if (m[p + 1] != 0) { // a run: n more of the byte before
                size_t n = m[p + 1];
                if (dec + n > kEffects && dec < kEffects + 12)
                    return false;
                dec += n;
                p += 2;
                continue;
            }
            p += 2;
        } else
            p++;
        if (dec >= kEffects) {
            first[dec - kEffects] = start;
            last[dec - kEffects] = p;
            val[dec - kEffects] = b;
        }
        dec++;
    }
    if (dec < kEffects + 12)
        return false;
    for (int k = 0; k < 3; k++) {
        eff[k] = val[4 * k] | ((uint32_t)val[4 * k + 1] << 8) | ((uint32_t)val[4 * k + 2] << 16) |
                 ((uint32_t)val[4 * k + 3] << 24);
        at[k] = first[4 * k];
        len[k] = last[4 * k + 3] - first[4 * k];
    }
    return true;
}

// BUG-0852 / P1-50: for real .bem buffers (magic 0x48657ED3), skips the 16-byte raw header and 2-byte raw
// chunk_len and decodes RLE from byte 18 with chunk framing; preserves legacy p=0 behavior for synthetic test inputs.
inline bool effects_read(const std::vector<uint8_t>& m, uint32_t eff[3], size_t at[3], size_t len[3], bool patch[3],
                         bool run_guard = true)
{
    if (is_bem_header(m))
        return effects_bem_impl(m, eff, at, len, patch, true, run_guard);
    size_t dec = 0, p = 0;
    size_t first[12] = {}, last[12] = {};
    uint8_t val[12] = {};
    bool lit[12] = {};
    bool have_prev = false;
    uint8_t prev = 0;
    while (p < m.size() && dec < kEffects + 12) {
        size_t start = p;
        uint8_t b = m[p];
        if (b == 0xFE) {
            if (p + 1 >= m.size())
                return false;
            if (m[p + 1] != 0) { // a run: n more of the byte before
                if (!have_prev)
                    return false;
                size_t n = m[p + 1];
                for (size_t r = 0; r < n && dec < kEffects + 12; r++, dec++)
                    if (dec >= kEffects) {
                        first[dec - kEffects] = start;
                        last[dec - kEffects] = start + 2;
                        val[dec - kEffects] = prev;
                        lit[dec - kEffects] = false;
                    }
                p += 2;
                continue;
            }
            p += 2;
        } else
            p++;
        if (dec >= kEffects) {
            first[dec - kEffects] = start;
            last[dec - kEffects] = p;
            val[dec - kEffects] = b;
            lit[dec - kEffects] = true;
        }
        prev = b;
        have_prev = true;
        dec++;
    }
    if (dec < kEffects + 12)
        return false;
    for (int k = 0; k < 3; k++) {
        eff[k] = val[4 * k] | ((uint32_t)val[4 * k + 1] << 8) | ((uint32_t)val[4 * k + 2] << 16) |
                 ((uint32_t)val[4 * k + 3] << 24);
        patch[k] = lit[4 * k] && lit[4 * k + 1] && lit[4 * k + 2] && lit[4 * k + 3];
        at[k] = first[4 * k];
        len[k] = last[4 * k + 3] - first[4 * k];
        size_t nx = last[4 * k + 3];
        if (run_guard && patch[k] && nx + 1 < m.size() && m[nx] == 0xFE && m[nx + 1] != 0)
            patch[k] = false; // BUG-1504: the next token repeats this layer's last byte
    }
    return true;
}

// the reader the mod uses: with runs_fix the decoded one, else the strict one (every layer patchable)
inline bool effects(const std::vector<uint8_t>& m, uint32_t eff[3], size_t at[3], size_t len[3], bool patch[3],
                    bool runs_fix, bool run_guard = true)
{
    if (runs_fix)
        return effects_read(m, eff, at, len, patch, run_guard);
    patch[0] = patch[1] = patch[2] = true;
    return effects_strict(m, eff, at, len);
}

} // namespace model_paint
