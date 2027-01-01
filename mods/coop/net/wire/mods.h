// Pure wire codecs for Family 11 (`mods`): MSG_MOD_MANIFEST (83), MSG_MOD_NET (84), MSG_MOD_SYNC (85).
// Portable C++20 inside mods/coop/net/wire/ (zero non-net/ dependencies; preserves net_out_edges == 0).
// Every decoder strictly bounds-checks lengths and counts before allocation and returns false on invalid input.
#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

#include "../buffer.h"

namespace wire::mods {

constexpr uint8_t kFamily = 11;
constexpr uint16_t kModProtoVersion = 1;

// Hard wire bounds (strictly below kMaxReliable = 1 MiB and kMaxSingle = 1163 bytes).
constexpr size_t kMaxManifestEntries = 256;
constexpr size_t kMaxChannelsPerEntry = 16;
constexpr size_t kMaxIdLen = 64;
constexpr size_t kMaxVersionLen = 32;
constexpr size_t kMaxChannelNameLen = 32;
constexpr size_t kMaxStatusTextLen = 255;

constexpr size_t kMaxReliablePayload = 65535;
constexpr size_t kMaxUnreliablePayload = 1140; // 13 B ModNetPacket hdr + 1140 B = 1153 B <= kMaxSingle (1163 B)

constexpr size_t kMaxSyncKeyLen = 128;
constexpr size_t kMaxSyncValueLen = 65535;

// Matches ScModKind in sdk/include/sporecoop_mod_sdk.h
constexpr uint8_t kMaxModKind = 5;
// Matches ScModTier (0=ClientOnly, 1=AssetCompat, 2=GameplaySync)
constexpr uint8_t kMaxModTier = 2;
// Matches ScMismatchPolicy (0=Warn, 1=Strict, 2=Allow)
constexpr uint8_t kMaxMismatchPolicy = 2;
// Matches OverallMatchStatus (0=Matched, 1=ClientOnlyDiffs, 2=OptionalDiffs, 3=Mismatch)
constexpr uint8_t kMaxDiffStatus = 3;

enum EntryFlags : uint8_t {
    EF_NONE = 0,
    EF_ENABLED = 1u << 0,
    EF_LOADED = 1u << 1,
    EF_MISMATCH = 1u << 2,
    EF_VALID_MASK = EF_ENABLED | EF_LOADED | EF_MISMATCH,
};

enum ManifestFlags : uint8_t {
    MF_NONE = 0,
    MF_IS_ACK = 1u << 0,
    MF_HAS_DIFF = 1u << 1,
    MF_COMPAT_OK = 1u << 2,
    MF_MISMATCH = 1u << 3,
    MF_VALID_MASK = MF_IS_ACK | MF_HAS_DIFF | MF_COMPAT_OK | MF_MISMATCH,
};

enum NetFlags : uint8_t {
    NF_TO_HOST = 1u << 0,
    NF_BROADCAST = 1u << 1,
    NF_TO_PEER = 1u << 2,
    NF_RELIABLE = 1u << 3,
    NF_ROUTE_MASK = NF_TO_HOST | NF_BROADCAST | NF_TO_PEER,
    NF_VALID_MASK = NF_ROUTE_MASK | NF_RELIABLE,
};

enum SyncSubkind : uint8_t {
    SYNC_OPTION = 0,
    SYNC_ENTITY_EXT = 1,
    SYNC_LIMIT_GUARD = 2,
    SYNC_WORLD_STORE = 3,
    SYNC_MAX = 3,
};

inline void put_u64(net::Writer& w, uint64_t v)
{
    w.u32((uint32_t)(v & 0xFFFFFFFFull));
    w.u32((uint32_t)(v >> 32));
}

inline uint64_t get_u64(net::Reader& r)
{
    uint32_t lo = r.u32();
    uint32_t hi = r.u32();
    return (uint64_t)lo | ((uint64_t)hi << 32);
}

inline void put_bounded_str8(net::Writer& w, const std::string& s, size_t max_bytes)
{
    size_t n = utf8::g_cut_fix ? utf8::cut_bytes(s, max_bytes) : std::min(s.size(), max_bytes);
    w.u8((uint8_t)n);
    w.raw(s.data(), n);
}

struct ModChannelDesc {
    uint16_t channel_id = 0;
    std::string name;

    bool operator==(const ModChannelDesc&) const = default;

    void write(net::Writer& w) const
    {
        w.u16(channel_id);
        put_bounded_str8(w, name, kMaxChannelNameLen);
    }
    bool read(net::Reader& r)
    {
        channel_id = r.u16();
        name = r.str8();
        return r.ok() && name.size() <= kMaxChannelNameLen;
    }
};

// One mod or package entry inside MSG_MOD_MANIFEST (83).
struct ModManifestEntry {
    std::string id;
    std::string version;
    uint8_t kind = 0;
    uint8_t tier = 0;
    uint64_t content_hash64 = 0;
    uint8_t flags = EF_ENABLED;
    std::vector<ModChannelDesc> channels;

    bool operator==(const ModManifestEntry&) const = default;

    void write(net::Writer& w) const
    {
        put_bounded_str8(w, id, kMaxIdLen);
        put_bounded_str8(w, version, kMaxVersionLen);
        w.u8(kind);
        w.u8(tier);
        put_u64(w, content_hash64);
        w.u8(flags);
        uint8_t nc = (uint8_t)std::min(channels.size(), kMaxChannelsPerEntry);
        w.u8(nc);
        for (uint8_t i = 0; i < nc; i++)
            channels[i].write(w);
    }
    bool read(net::Reader& r)
    {
        *this = ModManifestEntry{};
        id = r.str8();
        version = r.str8();
        kind = r.u8();
        tier = r.u8();
        content_hash64 = get_u64(r);
        flags = r.u8();
        uint8_t nc = r.u8();
        if (!r.ok() || id.empty() || id.size() > kMaxIdLen || version.size() > kMaxVersionLen ||
            kind > kMaxModKind || tier > kMaxModTier || (flags & ~EF_VALID_MASK) != 0 ||
            nc > kMaxChannelsPerEntry) {
            *this = ModManifestEntry{};
            return false;
        }
        // Each ModChannelDesc needs at least 3 bytes (u16 id + u8 name_len) on the wire.
        if (r.left() < (size_t)nc * 3u) {
            *this = ModManifestEntry{};
            return false;
        }
        channels.reserve(nc);
        for (uint8_t i = 0; i < nc; i++) {
            ModChannelDesc ch;
            if (!ch.read(r)) {
                *this = ModManifestEntry{};
                return false;
            }
            channels.push_back(std::move(ch));
        }
        return true;
    }
};

// MSG_MOD_MANIFEST (83): full peer mod inventory + handshake digest + mismatch policy + optional diff/ack status.
struct ModManifestMsg {
    uint8_t msg_flags = MF_NONE;
    uint8_t sender_peer = 0;
    uint8_t mismatch_policy = 0;
    uint8_t diff_status = 0;
    uint16_t mod_proto_ver = kModProtoVersion;
    uint16_t required_count = 0;
    uint16_t optional_count = 0;
    uint64_t required_set_hash = 0;
    std::string status_text;
    std::vector<ModManifestEntry> entries;

    bool operator==(const ModManifestMsg&) const = default;

    void write(net::Writer& w) const
    {
        w.u8(msg_flags);
        w.u8(sender_peer);
        w.u8(mismatch_policy);
        w.u8(diff_status);
        w.u16(mod_proto_ver);
        w.u16(required_count);
        w.u16(optional_count);
        put_u64(w, required_set_hash);
        put_bounded_str8(w, status_text, kMaxStatusTextLen);
        uint16_t ne = (uint16_t)std::min(entries.size(), kMaxManifestEntries);
        w.u16(ne);
        for (uint16_t i = 0; i < ne; i++)
            entries[i].write(w);
    }
    bool read(net::Reader& r)
    {
        *this = ModManifestMsg{};
        msg_flags = r.u8();
        sender_peer = r.u8();
        mismatch_policy = r.u8();
        diff_status = r.u8();
        mod_proto_ver = r.u16();
        required_count = r.u16();
        optional_count = r.u16();
        required_set_hash = get_u64(r);
        status_text = r.str8();
        uint16_t ne = r.u16();
        if (!r.ok() || (msg_flags & ~MF_VALID_MASK) != 0 || mismatch_policy > kMaxMismatchPolicy ||
            diff_status > kMaxDiffStatus || mod_proto_ver == 0 || status_text.size() > kMaxStatusTextLen ||
            ne > kMaxManifestEntries) {
            *this = ModManifestMsg{};
            return false;
        }
        // Minimum wire size per ModManifestEntry: 1(id_len)+1(id)+1(ver_len)+1(kind)+1(tier)+8(hash)+1(flags)+1(ch)=15 B.
        if (r.left() < (size_t)ne * 15u) {
            *this = ModManifestMsg{};
            return false;
        }
        entries.reserve(ne);
        for (uint16_t i = 0; i < ne; i++) {
            ModManifestEntry e;
            if (!e.read(r)) {
                *this = ModManifestMsg{};
                return false;
            }
            entries.push_back(std::move(e));
        }
        return true;
    }
};

// MSG_MOD_NET (84): multiplexed custom mod packet (reliable <= 65535 B, unreliable <= 1140 B).
struct ModNetPacket {
    uint32_t mod_id_hash = 0;
    uint16_t channel_id = 0;
    uint16_t opcode = 0;
    uint8_t flags = NF_TO_HOST | NF_RELIABLE;
    uint8_t target_peer = 0;
    uint8_t sender_peer = 0;
    std::vector<uint8_t> payload;

    bool operator==(const ModNetPacket&) const = default;

    static size_t max_payload_for_flags(uint8_t f)
    {
        return (f & NF_RELIABLE) ? kMaxReliablePayload : kMaxUnreliablePayload;
    }

    static bool route_flags_valid(uint8_t f)
    {
        if ((f & ~NF_VALID_MASK) != 0)
            return false;
        uint8_t route = f & NF_ROUTE_MASK;
        return route == NF_TO_HOST || route == NF_BROADCAST || route == NF_TO_PEER;
    }

    bool valid_for_send() const
    {
        return mod_id_hash != 0 && route_flags_valid(flags) && payload.size() <= max_payload_for_flags(flags);
    }

    void write(net::Writer& w) const
    {
        w.u32(mod_id_hash);
        w.u16(channel_id);
        w.u16(opcode);
        w.u8(flags);
        w.u8(target_peer);
        w.u8(sender_peer);
        size_t cap = max_payload_for_flags(flags);
        uint16_t n = (uint16_t)std::min(payload.size(), cap);
        w.u16(n);
        if (n)
            w.raw(payload.data(), n);
    }
    bool read(net::Reader& r)
    {
        *this = ModNetPacket{};
        mod_id_hash = r.u32();
        channel_id = r.u16();
        opcode = r.u16();
        flags = r.u8();
        target_peer = r.u8();
        sender_peer = r.u8();
        uint16_t n = r.u16();
        if (!r.ok() || mod_id_hash == 0 || !route_flags_valid(flags) || n > max_payload_for_flags(flags) ||
            r.left() < n) {
            *this = ModNetPacket{};
            return false;
        }
        payload.resize(n);
        if (n && !r.raw(payload.data(), n)) {
            *this = ModNetPacket{};
            return false;
        }
        return true;
    }
};

// MSG_MOD_SYNC (85): synchronized mod options, entity ext-state, limit guards, and world store deltas.
struct ModSyncMsg {
    uint8_t subkind = SYNC_OPTION;
    uint32_t mod_id_hash = 0;
    uint32_t target_net_id = 0;
    std::string key;
    std::vector<uint8_t> value;
    uint32_t seq = 0;

    bool operator==(const ModSyncMsg&) const = default;

    bool valid_for_send() const
    {
        return subkind <= SYNC_MAX && mod_id_hash != 0 && !key.empty() && key.size() <= kMaxSyncKeyLen &&
               value.size() <= kMaxSyncValueLen;
    }

    void write(net::Writer& w) const
    {
        w.u8(subkind);
        w.u32(mod_id_hash);
        w.u32(target_net_id);
        w.u32(seq);
        put_bounded_str8(w, key, kMaxSyncKeyLen);
        uint16_t n = (uint16_t)std::min(value.size(), kMaxSyncValueLen);
        w.u16(n);
        if (n)
            w.raw(value.data(), n);
    }
    bool read(net::Reader& r)
    {
        *this = ModSyncMsg{};
        subkind = r.u8();
        mod_id_hash = r.u32();
        target_net_id = r.u32();
        seq = r.u32();
        key = r.str8();
        uint16_t n = r.u16();
        if (!r.ok() || subkind > SYNC_MAX || mod_id_hash == 0 || key.empty() || key.size() > kMaxSyncKeyLen ||
            n > kMaxSyncValueLen || r.left() < n) {
            *this = ModSyncMsg{};
            return false;
        }
        value.resize(n);
        if (n && !r.raw(value.data(), n)) {
            *this = ModSyncMsg{};
            return false;
        }
        return true;
    }
};

} // namespace wire::mods
