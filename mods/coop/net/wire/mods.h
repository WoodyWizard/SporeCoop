// Pure wire codecs for Family 11 (`mods`): MSG_MOD_MANIFEST (83), MSG_MOD_NET (84), MSG_MOD_SYNC (85), MSG_MOD_BLOB (86).
// Portable C++20 inside mods/coop/net/wire/ (zero non-net/ dependencies; preserves net_out_edges == 0).
// Every decoder strictly bounds-checks lengths and counts before allocation and returns false on invalid input.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "../buffer.h"

namespace wire::mods {

constexpr uint8_t kFamily = 11;
constexpr uint16_t kModProtoVersion = 1;

// Hard wire bounds (strictly below kMaxReliable = 1 MiB and kMaxSingle = 1163 bytes).
constexpr size_t kMaxManifestEntries = 256;
constexpr size_t kMaxManifestPages = 16;
constexpr size_t kMaxManifestTotalEntries = kMaxManifestEntries * kMaxManifestPages; // 4,096 entries per peer
constexpr size_t kMaxChannelsPerEntry = 16;
constexpr size_t kMaxIdLen = 64;
constexpr size_t kMaxVersionLen = 32;
constexpr size_t kMaxChannelNameLen = 32;
constexpr size_t kMaxStatusTextLen = 255;

constexpr size_t kMaxReliablePayload = 65535;
constexpr size_t kMaxUnreliablePayload = 1140; // 13 B ModNetPacket hdr + 1140 B = 1153 B <= kMaxSingle (1163 B)

constexpr size_t kMaxSyncKeyLen = 128;
constexpr size_t kMaxSyncValueLen = 65535;
constexpr size_t kMaxPuppetExtBytes = 64;
constexpr size_t kMaxPuppetCustomBytes = 42; // 22 B fixed PuppetExtPayload header + 42 B = 64 B
constexpr size_t kMaxObjectOpBytes = 1024;
constexpr size_t kMaxWorldObjectCustomBytes = 512;
constexpr size_t kMaxCreationSidecarBytes = 8320;
constexpr size_t kMaxCreationSidecarMetaBytes = 8192;
constexpr size_t kMaxSidecarTagLen = 32;

// MSG_MOD_BLOB (86) bounds: 256 chunks * 32 KiB = 8 MiB max per content-addressed blob.
constexpr size_t kMaxBlobChunkBytes = 32768;
constexpr uint16_t kMaxBlobChunks = 256;
constexpr uint32_t kMaxBlobBytes = 8u * 1024u * 1024u;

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
    SYNC_PUPPET_EXT = 4,
    SYNC_OBJECT_OP = 5,
    SYNC_CREATION_SIDECAR = 6,
    SYNC_MAX = 6,
};

enum WorldObjectOp : uint8_t {
    OBJ_OP_SPAWN = 0,
    OBJ_OP_UPDATE = 1,
    OBJ_OP_REMOVE = 2,
    OBJ_OP_SNAPSHOT_END = 3,
    OBJ_OP_MAX = 3,
};

enum SidecarFlags : uint8_t {
    SIDECAR_FLAG_NONE = 0,
    SIDECAR_FLAG_REMOVE = 1u << 0,
    SIDECAR_FLAG_HAS_BLOB = 1u << 1,
    SIDECAR_FLAG_VALID_MASK = SIDECAR_FLAG_REMOVE | SIDECAR_FLAG_HAS_BLOB,
};

enum BlobSubkind : uint8_t {
    BLOB_ANNOUNCE = 0,
    BLOB_REQUEST = 1,
    BLOB_CHUNK = 2,
    BLOB_NOT_FOUND = 3,
    BLOB_MAX = 3,
};

enum BlobFlags : uint8_t {
    BF_NONE = 0,
    BF_COMPRESSED = 1u << 0,
    BF_BROADCAST = 1u << 1,
    BF_VALID_MASK = BF_COMPRESSED | BF_BROADCAST,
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

// MSG_MOD_MANIFEST (83): full peer mod inventory + handshake digest + mismatch policy + optional diff/ack status
// + optional trailing v1.1 pagination metadata (up to 16 pages / 4,096 entries per peer).
struct ModManifestMsg {
    static constexpr size_t kPaginationTrailerBytes = 12; // u16 page_index, u16 page_count, u32 total_entries, u32 manifest_seq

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
    uint16_t page_index = 0;
    uint16_t page_count = 1;
    uint32_t total_entries = 0;
    uint32_t manifest_seq = 0;

    bool operator==(const ModManifestMsg&) const = default;

    bool has_pagination_trailer() const
    {
        uint32_t ne = (uint32_t)std::min(entries.size(), kMaxManifestEntries);
        return page_index != 0 || page_count != 1 || manifest_seq != 0 ||
               (total_entries != 0 && total_entries != ne);
    }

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
        if (has_pagination_trailer()) {
            uint32_t wire_total = (total_entries == 0 && page_count == 1) ? (uint32_t)ne : total_entries;
            w.u16(page_index);
            w.u16(page_count);
            w.u32(wire_total);
            w.u32(manifest_seq);
        }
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
        if (r.left() == 0) {
            // Legacy v1.0 single-page packet ends cleanly right after entries.
            page_index = 0;
            page_count = 1;
            total_entries = (uint32_t)entries.size();
            manifest_seq = 0;
            return true;
        }
        if (r.left() < kPaginationTrailerBytes) {
            *this = ModManifestMsg{};
            return false;
        }
        page_index = r.u16();
        page_count = r.u16();
        total_entries = r.u32();
        manifest_seq = r.u32();
        if (!r.ok() || page_count == 0 || page_count > kMaxManifestPages || page_index >= page_count ||
            total_entries > kMaxManifestTotalEntries || total_entries < entries.size() ||
            total_entries > (uint32_t)page_count * (uint32_t)kMaxManifestEntries ||
            (page_count == 1 && total_entries != entries.size()) || (page_count > 1 && total_entries == 0)) {
            *this = ModManifestMsg{};
            return false;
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

// MSG_MOD_SYNC (85): synchronized mod options, entity ext-state, limit guards, world store deltas,
// puppet pose extensions, custom world objects, and creation sidecars.
struct ModSyncMsg {
    uint8_t subkind = SYNC_OPTION;
    uint32_t mod_id_hash = 0;
    uint32_t target_net_id = 0;
    std::string key;
    std::vector<uint8_t> value;
    uint32_t seq = 0;

    bool operator==(const ModSyncMsg&) const = default;

    static size_t max_value_for_subkind(uint8_t sk)
    {
        switch (sk) {
        case SYNC_PUPPET_EXT: return kMaxPuppetExtBytes;
        case SYNC_OBJECT_OP: return kMaxObjectOpBytes;
        case SYNC_CREATION_SIDECAR: return kMaxCreationSidecarBytes;
        default: return kMaxSyncValueLen;
        }
    }

    bool valid_for_send() const
    {
        return subkind <= SYNC_MAX && mod_id_hash != 0 && !key.empty() && key.size() <= kMaxSyncKeyLen &&
               value.size() <= max_value_for_subkind(subkind);
    }

    void write(net::Writer& w) const
    {
        w.u8(subkind);
        w.u32(mod_id_hash);
        w.u32(target_net_id);
        w.u32(seq);
        put_bounded_str8(w, key, kMaxSyncKeyLen);
        uint16_t n = (uint16_t)std::min(value.size(), max_value_for_subkind(subkind));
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
            n > max_value_for_subkind(subkind) || r.left() < n) {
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

// Binary payload for MSG_MOD_SYNC subkind SYNC_PUPPET_EXT (4): 20 Hz custom puppet pose flags + 3 floats (<= 64 B).
struct PuppetExtPayload {
    uint8_t player_id = 0;
    uint32_t pose_flags = 0;
    float extra[3] = {0.f, 0.f, 0.f};
    uint32_t state_id = 0;
    std::vector<uint8_t> custom;

    bool operator==(const PuppetExtPayload&) const = default;

    bool valid_for_send() const
    {
        return std::isfinite(extra[0]) && std::isfinite(extra[1]) && std::isfinite(extra[2]) &&
               custom.size() <= kMaxPuppetCustomBytes;
    }

    void write(net::Writer& w) const
    {
        w.u8(player_id);
        w.u32(pose_flags);
        w.f32(extra[0]);
        w.f32(extra[1]);
        w.f32(extra[2]);
        w.u32(state_id);
        uint8_t n = (uint8_t)std::min(custom.size(), kMaxPuppetCustomBytes);
        w.u8(n);
        if (n)
            w.raw(custom.data(), n);
    }
    bool read(net::Reader& r)
    {
        *this = PuppetExtPayload{};
        player_id = r.u8();
        pose_flags = r.u32();
        extra[0] = r.f32();
        extra[1] = r.f32();
        extra[2] = r.f32();
        state_id = r.u32();
        uint8_t n = r.u8();
        if (!r.ok() || !std::isfinite(extra[0]) || !std::isfinite(extra[1]) || !std::isfinite(extra[2]) ||
            n > kMaxPuppetCustomBytes || r.left() < n) {
            *this = PuppetExtPayload{};
            return false;
        }
        custom.resize(n);
        if (n && !r.raw(custom.data(), n)) {
            *this = PuppetExtPayload{};
            return false;
        }
        return true;
    }

    std::vector<uint8_t> encode() const
    {
        net::Writer w;
        write(w);
        return std::move(w.data);
    }
    bool decode(const uint8_t* data, size_t len)
    {
        net::Reader r(data, len);
        return read(r) && r.left() == 0;
    }
    bool decode(const std::vector<uint8_t>& buf) { return decode(buf.data(), buf.size()); }
};

// Binary payload for MSG_MOD_SYNC subkind SYNC_OBJECT_OP (5): replicated custom world object op (<= 1024 B).
struct WorldObjectPayload {
    uint8_t op = OBJ_OP_SPAWN;
    uint8_t owner_peer = 0;
    uint32_t flags = 0;
    uint64_t object_id = 0;
    uint32_t planet_id = 0;
    uint32_t type_id = 0;
    uint32_t model_instance = 0;
    uint32_t model_type = 0;
    uint32_t model_group = 0;
    float pos[3] = {0.f, 0.f, 0.f};
    float rot[4] = {0.f, 0.f, 0.f, 1.f};
    float scale = 1.f;
    uint32_t revision = 0;
    std::vector<uint8_t> custom_data;

    bool operator==(const WorldObjectPayload&) const = default;

    bool valid_for_send() const
    {
        if (op > OBJ_OP_MAX)
            return false;
        if (op != OBJ_OP_SNAPSHOT_END && object_id == 0)
            return false;
        for (int i = 0; i < 3; i++)
            if (!std::isfinite(pos[i]))
                return false;
        for (int i = 0; i < 4; i++)
            if (!std::isfinite(rot[i]))
                return false;
        if (!std::isfinite(scale) || scale < 0.f)
            return false;
        if (op == OBJ_OP_REMOVE || op == OBJ_OP_SNAPSHOT_END)
            return custom_data.empty();
        return custom_data.size() <= kMaxWorldObjectCustomBytes;
    }

    void write(net::Writer& w) const
    {
        w.u8(op);
        w.u8(owner_peer);
        w.u32(flags);
        put_u64(w, object_id);
        w.u32(planet_id);
        w.u32(type_id);
        w.u32(model_instance);
        w.u32(model_type);
        w.u32(model_group);
        for (int i = 0; i < 3; i++)
            w.f32(pos[i]);
        for (int i = 0; i < 4; i++)
            w.f32(rot[i]);
        w.f32(scale);
        w.u32(revision);
        uint16_t n = (op == OBJ_OP_REMOVE || op == OBJ_OP_SNAPSHOT_END)
                         ? 0u
                         : (uint16_t)std::min(custom_data.size(), kMaxWorldObjectCustomBytes);
        w.u16(n);
        if (n)
            w.raw(custom_data.data(), n);
    }
    bool read(net::Reader& r)
    {
        *this = WorldObjectPayload{};
        op = r.u8();
        owner_peer = r.u8();
        flags = r.u32();
        object_id = get_u64(r);
        planet_id = r.u32();
        type_id = r.u32();
        model_instance = r.u32();
        model_type = r.u32();
        model_group = r.u32();
        for (int i = 0; i < 3; i++)
            pos[i] = r.f32();
        for (int i = 0; i < 4; i++)
            rot[i] = r.f32();
        scale = r.f32();
        revision = r.u32();
        uint16_t n = r.u16();
        if (!r.ok() || op > OBJ_OP_MAX || (op != OBJ_OP_SNAPSHOT_END && object_id == 0) ||
            !std::isfinite(scale) || scale < 0.f || n > kMaxWorldObjectCustomBytes ||
            ((op == OBJ_OP_REMOVE || op == OBJ_OP_SNAPSHOT_END) && n != 0) || r.left() < n) {
            *this = WorldObjectPayload{};
            return false;
        }
        for (int i = 0; i < 3; i++) {
            if (!std::isfinite(pos[i])) {
                *this = WorldObjectPayload{};
                return false;
            }
        }
        for (int i = 0; i < 4; i++) {
            if (!std::isfinite(rot[i])) {
                *this = WorldObjectPayload{};
                return false;
            }
        }
        custom_data.resize(n);
        if (n && !r.raw(custom_data.data(), n)) {
            *this = WorldObjectPayload{};
            return false;
        }
        return true;
    }

    std::vector<uint8_t> encode() const
    {
        net::Writer w;
        write(w);
        return std::move(w.data);
    }
    bool decode(const uint8_t* data, size_t len)
    {
        net::Reader r(data, len);
        return read(r) && r.left() == 0;
    }
    bool decode(const std::vector<uint8_t>& buf) { return decode(buf.data(), buf.size()); }
};

// Binary payload for MSG_MOD_SYNC subkind SYNC_CREATION_SIDECAR (6): per-creation ResourceKey + blob hash + <= 8192 B metadata (<= 8320 B).
struct CreationSidecarPayload {
    uint32_t creation_instance = 0;
    uint32_t creation_type = 0;
    uint32_t creation_group = 0;
    uint64_t blob_hash64 = 0;
    uint32_t blob_size = 0;
    uint32_t revision = 0;
    uint8_t flags = SIDECAR_FLAG_NONE;
    std::string mime_or_tag;
    std::vector<uint8_t> metadata;

    bool operator==(const CreationSidecarPayload&) const = default;

    bool valid_for_send() const
    {
        if (creation_instance == 0 || (flags & ~SIDECAR_FLAG_VALID_MASK) != 0)
            return false;
        if (blob_size > kMaxBlobBytes || mime_or_tag.size() > kMaxSidecarTagLen)
            return false;
        if ((flags & SIDECAR_FLAG_HAS_BLOB) != 0 && blob_hash64 == 0)
            return false;
        if ((flags & SIDECAR_FLAG_REMOVE) != 0 && !metadata.empty())
            return false;
        return metadata.size() <= kMaxCreationSidecarMetaBytes;
    }

    void write(net::Writer& w) const
    {
        w.u32(creation_instance);
        w.u32(creation_type);
        w.u32(creation_group);
        put_u64(w, blob_hash64);
        w.u32(blob_size);
        w.u32(revision);
        w.u8(flags);
        put_bounded_str8(w, mime_or_tag, kMaxSidecarTagLen);
        uint16_t n = (flags & SIDECAR_FLAG_REMOVE)
                         ? 0u
                         : (uint16_t)std::min(metadata.size(), kMaxCreationSidecarMetaBytes);
        w.u16(n);
        if (n)
            w.raw(metadata.data(), n);
    }
    bool read(net::Reader& r)
    {
        *this = CreationSidecarPayload{};
        creation_instance = r.u32();
        creation_type = r.u32();
        creation_group = r.u32();
        blob_hash64 = get_u64(r);
        blob_size = r.u32();
        revision = r.u32();
        flags = r.u8();
        mime_or_tag = r.str8();
        uint16_t n = r.u16();
        if (!r.ok() || creation_instance == 0 || (flags & ~SIDECAR_FLAG_VALID_MASK) != 0 ||
            blob_size > kMaxBlobBytes || ((flags & SIDECAR_FLAG_HAS_BLOB) != 0 && blob_hash64 == 0) ||
            mime_or_tag.size() > kMaxSidecarTagLen || n > kMaxCreationSidecarMetaBytes ||
            ((flags & SIDECAR_FLAG_REMOVE) != 0 && n != 0) || r.left() < n) {
            *this = CreationSidecarPayload{};
            return false;
        }
        metadata.resize(n);
        if (n && !r.raw(metadata.data(), n)) {
            *this = CreationSidecarPayload{};
            return false;
        }
        return true;
    }

    std::vector<uint8_t> encode() const
    {
        net::Writer w;
        write(w);
        return std::move(w.data);
    }
    bool decode(const uint8_t* data, size_t len)
    {
        net::Reader r(data, len);
        return read(r) && r.left() == 0;
    }
    bool decode(const std::vector<uint8_t>& buf) { return decode(buf.data(), buf.size()); }
};

// MSG_MOD_BLOB (86): content-addressed binary blob transfer (announce, request, 32 KiB chunks up to 8 MiB, not-found).
struct ModBlobMsg {
    uint8_t subkind = BLOB_ANNOUNCE;
    uint8_t flags = BF_NONE;
    uint8_t sender_peer = 0;
    uint8_t target_peer = 0;
    uint32_t mod_id_hash = 0;
    uint64_t blob_hash64 = 0;
    uint32_t total_size = 0;
    uint16_t chunk_index = 0;
    uint16_t chunk_count = 0;
    std::vector<uint8_t> payload;

    bool operator==(const ModBlobMsg&) const = default;

    bool valid_for_send() const
    {
        if (subkind > BLOB_MAX || (flags & ~BF_VALID_MASK) != 0 || mod_id_hash == 0 || blob_hash64 == 0 ||
            total_size > kMaxBlobBytes || chunk_count > kMaxBlobChunks) {
            return false;
        }
        if (subkind == BLOB_CHUNK) {
            if (total_size == 0 || chunk_count == 0 || chunk_index >= chunk_count)
                return false;
            if (payload.empty() || payload.size() > kMaxBlobChunkBytes || payload.size() > total_size)
                return false;
            if (total_size > (uint32_t)chunk_count * (uint32_t)kMaxBlobChunkBytes)
                return false;
            if (chunk_count == 1 && payload.size() != total_size)
                return false;
            return true;
        }
        if (!payload.empty())
            return false;
        if (chunk_count == 0)
            return chunk_index == 0;
        return chunk_index < chunk_count && total_size <= (uint32_t)chunk_count * (uint32_t)kMaxBlobChunkBytes;
    }

    void write(net::Writer& w) const
    {
        w.u8(subkind);
        w.u8(flags);
        w.u8(sender_peer);
        w.u8(target_peer);
        w.u32(mod_id_hash);
        put_u64(w, blob_hash64);
        w.u32(total_size);
        w.u16(chunk_index);
        w.u16(chunk_count);
        uint16_t n = (subkind == BLOB_CHUNK) ? (uint16_t)std::min(payload.size(), kMaxBlobChunkBytes) : 0u;
        w.u16(n);
        if (n)
            w.raw(payload.data(), n);
    }
    bool read(net::Reader& r)
    {
        *this = ModBlobMsg{};
        subkind = r.u8();
        flags = r.u8();
        sender_peer = r.u8();
        target_peer = r.u8();
        mod_id_hash = r.u32();
        blob_hash64 = get_u64(r);
        total_size = r.u32();
        chunk_index = r.u16();
        chunk_count = r.u16();
        uint16_t n = r.u16();
        if (!r.ok() || subkind > BLOB_MAX || (flags & ~BF_VALID_MASK) != 0 || mod_id_hash == 0 ||
            blob_hash64 == 0 || total_size > kMaxBlobBytes || chunk_count > kMaxBlobChunks ||
            n > kMaxBlobChunkBytes || r.left() < n) {
            *this = ModBlobMsg{};
            return false;
        }
        if (subkind == BLOB_CHUNK) {
            if (total_size == 0 || chunk_count == 0 || chunk_index >= chunk_count || n == 0 || n > total_size ||
                total_size > (uint32_t)chunk_count * (uint32_t)kMaxBlobChunkBytes ||
                (chunk_count == 1 && n != total_size)) {
                *this = ModBlobMsg{};
                return false;
            }
        } else {
            if (n != 0 || (chunk_count == 0 ? chunk_index != 0
                                            : (chunk_index >= chunk_count ||
                                               total_size > (uint32_t)chunk_count * (uint32_t)kMaxBlobChunkBytes))) {
                *this = ModBlobMsg{};
                return false;
            }
        }
        payload.resize(n);
        if (n && !r.raw(payload.data(), n)) {
            *this = ModBlobMsg{};
            return false;
        }
        return true;
    }
};

} // namespace wire::mods
