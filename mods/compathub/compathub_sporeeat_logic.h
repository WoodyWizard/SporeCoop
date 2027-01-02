// SporeCoop CompatHub - Portable SporeEat Logic (World-File Transport, DDS Provenance, State Codec)
//
// Pure C++20 portable header: NO Win32 headers, NO coop_state.h.
// Shared by mods/compathub/compathub_shim_sporeeat.cpp (32-bit Windows DLL) and
// tests/compathub_tests.cpp (Linux host ASan+UBSan+LSan unit tests).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

#include "sporecoop_mod_sdk.h"

namespace compathub::sporeeat_logic {

inline constexpr const char* kWfilesSyncKvKey           = "se_wfiles";
inline constexpr size_t      kMaxWorldFiles             = 16u;
inline constexpr uint64_t    kMaxWorldFilesSessionBytes = 32ull * 1024ull * 1024ull;

inline constexpr uint8_t kSewoMagic[4]          = {'S', 'E', 'W', 'O'};
inline constexpr size_t  kSewoRemoveSize        = 16u;
inline constexpr size_t  kSewoUpsertHeaderSize  = 74u;

enum SeStateSubop : uint8_t {
    SE_STATE_REFRESH_WFILES = 0u,
    SE_STATE_WOBJ_UPSERT    = 1u,
    SE_STATE_WOBJ_REMOVE    = 2u,
};

// -------------------------------------------------------------------------
// Little-Endian & ASCII Helpers
// -------------------------------------------------------------------------

inline uint16_t read_u16_le(const uint8_t* p) noexcept
{
    return static_cast<uint16_t>(p[0]) |
           static_cast<uint16_t>(static_cast<uint16_t>(p[1]) << 8);
}

inline uint32_t read_u32_le(const uint8_t* p) noexcept
{
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

inline uint64_t read_u64_le(const uint8_t* p) noexcept
{
    return static_cast<uint64_t>(read_u32_le(p)) |
           (static_cast<uint64_t>(read_u32_le(p + 4u)) << 32);
}

inline float read_f32_le(const uint8_t* p) noexcept
{
    const uint32_t bits = read_u32_le(p);
    float out = 0.0f;
    std::memcpy(&out, &bits, sizeof(out));
    return out;
}

inline void write_u16_le(uint8_t* p, uint16_t v) noexcept
{
    p[0] = static_cast<uint8_t>(v & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
}

inline void write_u32_le(uint8_t* p, uint32_t v) noexcept
{
    p[0] = static_cast<uint8_t>(v & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    p[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    p[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
}

inline void write_u64_le(uint8_t* p, uint64_t v) noexcept
{
    write_u32_le(p, static_cast<uint32_t>(v & 0xFFFFFFFFull));
    write_u32_le(p + 4u, static_cast<uint32_t>((v >> 32) & 0xFFFFFFFFull));
}

inline void write_f32_le(uint8_t* p, float v) noexcept
{
    uint32_t bits = 0u;
    std::memcpy(&bits, &v, sizeof(bits));
    write_u32_le(p, bits);
}

inline std::string ascii_lower(std::string_view sv)
{
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) {
        if (c >= 'A' && c <= 'Z')
            out.push_back(static_cast<char>(c - 'A' + 'a'));
        else
            out.push_back(c);
    }
    return out;
}

// -------------------------------------------------------------------------
// Allowlisted Per-World File Key Validation
// -------------------------------------------------------------------------

inline bool is_windows_reserved_stem(std::string_view name_lower)
{
    const size_t dot = name_lower.find('.');
    const std::string_view stem = (dot == std::string_view::npos) ? name_lower : name_lower.substr(0u, dot);
    if (stem == "con" || stem == "prn" || stem == "aux" || stem == "nul")
        return true;
    if (stem.size() == 4u && (stem.substr(0u, 3u) == "com" || stem.substr(0u, 3u) == "lpt") &&
        stem[3] >= '1' && stem[3] <= '9') {
        return true;
    }
    return false;
}

inline bool is_allowlisted_world_filename(std::string_view filename)
{
    if (filename.empty() || filename.size() > 48u)
        return false;
    for (size_t i = 0u; i < filename.size(); ++i) {
        const char c = filename[i];
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
        if (!ok)
            return false;
        if (c == '.' && i + 1u < filename.size() && filename[i + 1u] == '.')
            return false;
    }
    if (filename.front() == '.' || filename.back() == '.')
        return false;

    const std::string lo = ascii_lower(filename);
    if (is_windows_reserved_stem(lo))
        return false;

    static constexpr const char* kAllowedPrefixes[] = {
        "game_", "foods_", "creatures_", "world_", "props_", "fauna_", "species_", "env_", "spainter_"
    };
    bool prefix_ok = false;
    for (const char* p : kAllowedPrefixes) {
        const size_t plen = std::strlen(p);
        if (lo.size() > plen && lo.compare(0u, plen, p) == 0) {
            prefix_ok = true;
            break;
        }
    }
    if (!prefix_ok)
        return false;

    static constexpr const char* kAllowedExts[] = {".txt", ".dat", ".bin", ".json", ".cfg"};
    for (const char* ext : kAllowedExts) {
        const size_t elen = std::strlen(ext);
        if (lo.size() > elen && lo.compare(lo.size() - elen, elen, ext) == 0)
            return true;
    }
    return false;
}

inline bool make_world_file_key(bool in_saves_subdir, std::string_view filename, std::string& out_key)
{
    if (!is_allowlisted_world_filename(filename))
        return false;
    out_key = in_saves_subdir ? "se_save_" : "se_root_";
    out_key.append(filename.data(), filename.size());
    return out_key.size() <= 64u;
}

inline bool parse_world_file_key(std::string_view key, bool& out_in_saves, std::string& out_filename)
{
    if (key.size() > 64u)
        return false;
    if (key.size() > 8u && key.substr(0u, 8u) == "se_save_") {
        out_in_saves = true;
        out_filename.assign(key.substr(8u));
    } else if (key.size() > 8u && key.substr(0u, 8u) == "se_root_") {
        out_in_saves = false;
        out_filename.assign(key.substr(8u));
    } else {
        return false;
    }
    return is_allowlisted_world_filename(out_filename);
}

// -------------------------------------------------------------------------
// P1-19: World-File Sync Manifest Codec ("key1:<hex16>:size;key2:<hex16>:size")
// -------------------------------------------------------------------------

struct WfileManifestEntry {
    std::string key;
    uint64_t    blob_hash64 = 0ull;
    uint32_t    size_bytes  = 0u;

    bool operator==(const WfileManifestEntry&) const = default;
};

inline bool parse_hex64_exact16(std::string_view sv, uint64_t& out) noexcept
{
    if (sv.size() != 16u)
        return false;
    uint64_t v = 0ull;
    for (char c : sv) {
        uint64_t nib = 0ull;
        if (c >= '0' && c <= '9')
            nib = static_cast<uint64_t>(c - '0');
        else if (c >= 'a' && c <= 'f')
            nib = static_cast<uint64_t>(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F')
            nib = static_cast<uint64_t>(c - 'A' + 10);
        else
            return false;
        v = (v << 4) | nib;
    }
    out = v;
    return true;
}

inline bool parse_u32_decimal_bounded(std::string_view sv, uint32_t max_val, uint32_t& out) noexcept
{
    if (sv.empty() || sv.size() > 10u)
        return false;
    uint64_t v = 0ull;
    for (char c : sv) {
        if (c < '0' || c > '9')
            return false;
        v = v * 10ull + static_cast<uint64_t>(c - '0');
        if (v > static_cast<uint64_t>(max_val))
            return false;
    }
    out = static_cast<uint32_t>(v);
    return true;
}

inline std::string encode_wfiles_manifest(const std::vector<WfileManifestEntry>& entries)
{
    std::string out;
    std::unordered_set<std::string> seen;
    size_t count = 0u;
    uint64_t total_bytes = 0ull;

    for (const auto& e : entries) {
        if (count >= kMaxWorldFiles)
            break;
        bool in_saves = false;
        std::string fname;
        if (!parse_world_file_key(e.key, in_saves, fname))
            continue;
        if (e.size_bytes > SC_WORLD_FILE_MAX_BYTES)
            continue;
        if ((e.size_bytes == 0u) != (e.blob_hash64 == 0ull))
            continue;
        if (total_bytes + static_cast<uint64_t>(e.size_bytes) > kMaxWorldFilesSessionBytes)
            continue;
        if (!seen.insert(ascii_lower(e.key)).second)
            continue;

        char tail[40] = {};
        std::snprintf(tail, sizeof(tail), ":%016llX:%u",
                      static_cast<unsigned long long>(e.blob_hash64),
                      static_cast<unsigned>(e.size_bytes));
        if (!out.empty())
            out.push_back(';');
        out += e.key;
        out += tail;
        total_bytes += static_cast<uint64_t>(e.size_bytes);
        ++count;
    }
    return out;
}

inline void parse_wfiles_manifest(std::string_view raw,
                                  std::vector<WfileManifestEntry>& out,
                                  size_t* out_rejected = nullptr)
{
    out.clear();
    size_t rejected = 0u;
    std::unordered_set<std::string> seen;
    uint64_t total_bytes = 0ull;

    size_t pos = 0u;
    while (pos < raw.size()) {
        size_t sep = raw.find(';', pos);
        const std::string_view item =
            (sep == std::string_view::npos) ? raw.substr(pos) : raw.substr(pos, sep - pos);
        pos = (sep == std::string_view::npos) ? raw.size() : (sep + 1u);
        if (item.empty())
            continue;

        const size_t c1 = item.find(':');
        const size_t c2 = (c1 == std::string_view::npos) ? std::string_view::npos : item.find(':', c1 + 1u);
        const size_t c3 = (c2 == std::string_view::npos) ? std::string_view::npos : item.find(':', c2 + 1u);
        if (c1 == std::string_view::npos || c2 == std::string_view::npos || c3 != std::string_view::npos) {
            ++rejected;
            continue;
        }

        const std::string_view key_sv = item.substr(0u, c1);
        const std::string_view hash_sv = item.substr(c1 + 1u, c2 - (c1 + 1u));
        const std::string_view size_sv = item.substr(c2 + 1u);

        bool in_saves = false;
        std::string fname;
        uint64_t hash64 = 0ull;
        uint32_t sz = 0u;
        if (!parse_world_file_key(key_sv, in_saves, fname) ||
            !parse_hex64_exact16(hash_sv, hash64) ||
            !parse_u32_decimal_bounded(size_sv, SC_WORLD_FILE_MAX_BYTES, sz) ||
            ((sz == 0u) != (hash64 == 0ull))) {
            ++rejected;
            continue;
        }

        if (out.size() >= kMaxWorldFiles ||
            total_bytes + static_cast<uint64_t>(sz) > kMaxWorldFilesSessionBytes ||
            !seen.insert(ascii_lower(key_sv)).second) {
            ++rejected;
            continue;
        }

        out.push_back(WfileManifestEntry{std::string(key_sv), hash64, sz});
        total_bytes += static_cast<uint64_t>(sz);
    }

    if (out_rejected)
        *out_rejected = rejected;
}

// -------------------------------------------------------------------------
// P1-21: Spainter DDS Sheet Local Provenance & Session Publication Generation
// -------------------------------------------------------------------------

struct DdsSheetRecord {
    uint64_t blob_hash64           = 0ull;
    uint64_t last_write64          = 0ull;
    uint32_t size_bytes            = 0u;
    uint32_t owner_peer            = SC_PEER_INVALID;
    uint32_t published_session_gen = 0u;
    bool     published             = false;
    bool     rejected              = false;
    bool     local_authored        = false;
};

inline uint32_t dds_advance_session_gen(uint32_t cur_gen) noexcept
{
    const uint32_t next = cur_gen + 1u;
    return (next == 0u) ? 1u : next;
}

// Resets per-session remote ownership without destroying local_authored provenance.
inline void dds_reset_session_provenance(DdsSheetRecord& ks, bool clear_session_pub) noexcept
{
    ks.owner_peer = SC_PEER_INVALID;
    if (clear_session_pub)
        ks.published_session_gen = 0u;
}

// Returns true iff a sheet on disk needs to be (re-)published now.
// Unchanged locally authored sheets automatically republish once per new session join
// (published_session_gen != current_session_gen), while unchanged remote sheets from
// a previous session are NOT falsely claimed or republished as local.
inline bool dds_sheet_needs_publish(const DdsSheetRecord& ks,
                                    uint64_t disk_mtime64,
                                    uint32_t disk_size,
                                    bool in_session,
                                    uint32_t current_session_gen) noexcept
{
    if (ks.last_write64 != disk_mtime64 || ks.size_bytes != disk_size)
        return true;
    if (ks.rejected)
        return false;
    if (ks.local_authored) {
        if (in_session && current_session_gen != 0u && ks.published_session_gen != current_session_gen)
            return true;
        return !ks.published;
    }
    return !ks.published;
}

inline bool dds_sheet_eligible_for_peer_announce(const DdsSheetRecord& ks,
                                                 uint32_t current_session_gen) noexcept
{
    return ks.published &&
           ks.blob_hash64 != 0ull &&
           current_session_gen != 0u &&
           ks.published_session_gen == current_session_gen;
}

// -------------------------------------------------------------------------
// P1-20: OP_SPOREEAT_STATE "SEWO" World-Object Relay Codec
// -------------------------------------------------------------------------

struct SewoPacket {
    uint8_t              subop = SE_STATE_WOBJ_UPSERT;
    ScWorldObjectState   state{};
    std::vector<uint8_t> custom;
};

inline bool is_valid_world_obj_state(const ScWorldObjectState& st, size_t custom_len) noexcept
{
    if (st.obj_id == 0ull || custom_len > SC_WOBJ_MAX_CUSTOM_BYTES)
        return false;
    for (int i = 0; i < 3; ++i) {
        if (!std::isfinite(st.pos[i]))
            return false;
    }
    for (int i = 0; i < 4; ++i) {
        if (!std::isfinite(st.quat[i]))
            return false;
    }
    if (!std::isfinite(st.scale) || st.scale < 0.0f)
        return false;
    return true;
}

inline bool encode_sewo_upsert(const ScWorldObjectState& st,
                               const uint8_t* custom_data,
                               uint32_t custom_len,
                               std::vector<uint8_t>& out)
{
    out.clear();
    if (!is_valid_world_obj_state(st, custom_len) || (custom_len > 0u && !custom_data))
        return false;
    out.resize(kSewoUpsertHeaderSize + static_cast<size_t>(custom_len), 0u);
    std::memcpy(out.data(), kSewoMagic, 4u);
    out[4] = SE_STATE_WOBJ_UPSERT;
    write_u64_le(out.data() + 8u, st.obj_id);
    write_u32_le(out.data() + 16u, st.type_id);
    write_u32_le(out.data() + 20u, st.model_instance);
    write_u32_le(out.data() + 24u, st.model_group);
    write_u32_le(out.data() + 28u, st.flags);
    for (int i = 0; i < 3; ++i)
        write_f32_le(out.data() + 32u + static_cast<size_t>(i) * 4u, st.pos[i]);
    for (int i = 0; i < 4; ++i)
        write_f32_le(out.data() + 44u + static_cast<size_t>(i) * 4u, st.quat[i]);
    write_f32_le(out.data() + 60u, st.scale);
    write_u32_le(out.data() + 64u, st.planet_id);
    write_u32_le(out.data() + 68u, st.stage_mode);
    write_u16_le(out.data() + 72u, static_cast<uint16_t>(custom_len));
    if (custom_len > 0u)
        std::memcpy(out.data() + kSewoUpsertHeaderSize, custom_data, custom_len);
    return true;
}

inline bool encode_sewo_remove(uint64_t obj_id, std::vector<uint8_t>& out)
{
    out.clear();
    if (obj_id == 0ull)
        return false;
    out.resize(kSewoRemoveSize, 0u);
    std::memcpy(out.data(), kSewoMagic, 4u);
    out[4] = SE_STATE_WOBJ_REMOVE;
    write_u64_le(out.data() + 8u, obj_id);
    return true;
}

inline bool decode_sewo_packet(const uint8_t* data, size_t len, SewoPacket& out)
{
    out = SewoPacket{};
    if (!data || len < kSewoRemoveSize)
        return false;
    if (std::memcmp(data, kSewoMagic, 4u) != 0)
        return false;

    const uint8_t subop = data[4];
    const uint64_t obj_id = read_u64_le(data + 8u);
    if (obj_id == 0ull)
        return false;

    if (subop == SE_STATE_WOBJ_REMOVE) {
        if (len != kSewoRemoveSize)
            return false;
        out.subop = SE_STATE_WOBJ_REMOVE;
        out.state.struct_size = static_cast<uint32_t>(sizeof(ScWorldObjectState));
        out.state.obj_id = obj_id;
        return true;
    }

    if (subop == SE_STATE_WOBJ_UPSERT) {
        if (len < kSewoUpsertHeaderSize)
            return false;
        const uint16_t clen = read_u16_le(data + 72u);
        if (clen > SC_WOBJ_MAX_CUSTOM_BYTES || len != kSewoUpsertHeaderSize + static_cast<size_t>(clen))
            return false;
        ScWorldObjectState st{};
        st.struct_size = static_cast<uint32_t>(sizeof(ScWorldObjectState));
        st.obj_id = obj_id;
        st.type_id = read_u32_le(data + 16u);
        st.model_instance = read_u32_le(data + 20u);
        st.model_group = read_u32_le(data + 24u);
        st.flags = read_u32_le(data + 28u);
        for (int i = 0; i < 3; ++i)
            st.pos[i] = read_f32_le(data + 32u + static_cast<size_t>(i) * 4u);
        for (int i = 0; i < 4; ++i)
            st.quat[i] = read_f32_le(data + 44u + static_cast<size_t>(i) * 4u);
        st.scale = read_f32_le(data + 60u);
        st.planet_id = read_u32_le(data + 64u);
        st.stage_mode = read_u32_le(data + 68u);
        st.custom_len = clen;
        if (!is_valid_world_obj_state(st, clen))
            return false;
        out.subop = SE_STATE_WOBJ_UPSERT;
        out.state = st;
        if (clen > 0u)
            out.custom.assign(data + kSewoUpsertHeaderSize, data + kSewoUpsertHeaderSize + clen);
        return true;
    }

    return false;
}

} // namespace compathub::sporeeat_logic
