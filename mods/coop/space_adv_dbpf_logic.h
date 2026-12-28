// Portable validation, pacing, routing, and retry logic for Space .adventure DBPF transfers
// (SGA-13, SGA-14). Header-only and platform-independent so host unit tests exercise the exact
// production rules.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <vector>

#include "net/dbpf.h"

namespace spaceadv {

// Mount peer .adventure DBPFs below EditorSaves (1000) and kPrioWorld (2000), matching
// creations.cpp kPrioSlotCache = 500, so peer assets never shadow local creations or world saves.
constexpr int kMountPrio = 500;
constexpr size_t kMaxEntries = 256u;
constexpr size_t kMaxBytes = 1536u * 1024u;
constexpr size_t kChunkBytes = 900u;
constexpr uint8_t kSubAsk = 1u;
constexpr uint8_t kSubChunk = 2u;
constexpr uint8_t kKindAdvMission = 95u;
constexpr size_t kMaxChunksPerTick = 8u;
constexpr size_t kPendingWindow = 256u;
constexpr size_t kMaxQueuedTransfers = 8u;
constexpr double kRetryIntervalSec = 5.0;
constexpr double kProgressGraceSec = 5.0;

// Allowed DBPF record types in transferred .adventure packages.
constexpr uint32_t kAdventureResourceType = 0x366A930Du;
constexpr uint32_t kBemType = 0x1A99B06Bu;
constexpr uint32_t kMetaType = 0x030BDEE3u;
constexpr uint32_t kCreatureDataType = 0x0F43029Au;
constexpr uint32_t kPngType = 0x2F7D0004u;
constexpr uint32_t kSummaryType = 0x02D5C9AFu;
constexpr uint32_t kCreatureType = 0x2B978C46u;
constexpr uint32_t kBuildingType = 0x2399BE55u;
constexpr uint32_t kVehicleType = 0x24682294u;
constexpr uint32_t kUfoType = 0x476A98C7u;
constexpr uint32_t kFloraType = 0x438F6347u;

inline constexpr bool is_allowed_dep_group(uint32_t g)
{
    return g == 0x40626200u || g == 0x40636200u || g == 0x40646200u || g == 0x40656200u ||
           (g >= 0x40666200u && g <= 0x40666205u);
}

inline constexpr bool is_allowed_entry(uint32_t scenario_id, uint32_t expected_group, uint32_t inst, uint32_t type,
                                       uint32_t group)
{
    if (!scenario_id || !expected_group || !inst)
        return false;
    if (group == expected_group) {
        if (inst != scenario_id)
            return false;
        return type == kAdventureResourceType || type == kMetaType || type == kPngType || type == kSummaryType;
    }
    if (!is_allowed_dep_group(group))
        return false;
    if (type == kBemType || type == kMetaType || type == kCreatureDataType || type == kPngType || type == kSummaryType)
        return true;
    switch (group) {
    case 0x40626200u:
        return type == kCreatureType;
    case 0x40636200u:
        return type == kBuildingType;
    case 0x40646200u:
        return type == kVehicleType;
    case 0x40656200u:
        return type == kUfoType;
    default:
        return (group >= 0x40666200u && group <= 0x40666205u) && type == kFloraType;
    }
}

// Overflow-safe check for 32-bit and 64-bit hosts: prevents total_payload + add_usize wrap.
inline constexpr bool can_add_payload(uint64_t total_payload, uint32_t add_usize, uint64_t limit)
{
    return total_payload <= limit && (uint64_t)add_usize <= (limit - total_payload);
}

inline bool validate_entries(uint32_t scenario_id, uint32_t expected_group, const std::vector<dbpf::Entry>& entries,
                             uint64_t max_pkg_bytes = kMaxBytes, uint64_t max_decoded_bytes = kMaxBytes)
{
    if (!scenario_id || !expected_group || entries.empty() || entries.size() > kMaxEntries)
        return false;
    uint64_t total_usize = 0;
    bool has_scenario = false;
    for (const auto& e : entries) {
        if (!is_allowed_entry(scenario_id, expected_group, e.key.instance, e.key.type, e.key.group))
            return false;
        if ((uint64_t)e.size > max_pkg_bytes || !can_add_payload(total_usize, e.usize, max_decoded_bytes))
            return false;
        total_usize += (uint64_t)e.usize;
        if (e.key.instance == scenario_id && e.key.type == kAdventureResourceType && e.key.group == expected_group &&
            e.usize > 0u) {
            has_scenario = true;
        }
    }
    return has_scenario;
}

// Suppress duplicate 5 s DBPF requests while chunks for scenario_id are actively arriving.
inline bool should_request_dbpf(double now, bool has_asked, double last_asked_at, bool has_active_asm,
                                double asm_updated_at, double retry_interval = kRetryIntervalSec,
                                double progress_grace = kProgressGraceSec)
{
    if (has_active_asm && (now - asm_updated_at) < progress_grace)
        return false;
    if (has_asked && (now - last_asked_at) < retry_interval)
        return false;
    return true;
}

// Detect targeted K_ADV_MISSION DBPF sub-protocol frames (mission_id == 0, sub Ask/Chunk, target != 0xFF)
// so Host relays them unicast instead of broadcasting to 3-4p bystanders.
inline bool unicast_relay_target(uint8_t kind, const uint8_t* body, size_t body_n, uint8_t& out_target)
{
    out_target = 0xFFu;
    if (kind != kKindAdvMission || !body || body_n < 8u)
        return false;
    uint32_t mission_id = 0u;
    std::memcpy(&mission_id, body + 2, 4u);
    if (mission_id != 0u)
        return false;
    uint8_t sub = body[6];
    uint8_t target = body[7];
    if ((sub != kSubAsk && sub != kSubChunk) || target == 0xFFu)
        return false;
    out_target = target;
    return true;
}

// Bounded per-tick paced chunk transmission queue with (peer, scenario_id) deduplication.
struct TxQueue {
    struct Transfer {
        uint8_t target_peer = 0;
        uint32_t scenario_id = 0;
        uint32_t group_id = 0;
        uint32_t hash = 0;
        uint32_t offset = 0;
        std::vector<uint8_t> pkg;
    };

    std::deque<Transfer> transfers;

    bool empty() const { return transfers.empty(); }
    size_t size() const { return transfers.size(); }

    bool has_transfer(uint8_t target_peer, uint32_t scenario_id) const
    {
        for (const auto& t : transfers)
            if (t.target_peer == target_peer && t.scenario_id == scenario_id)
                return true;
        return false;
    }

    bool enqueue(uint8_t target_peer, uint32_t scenario_id, uint32_t group_id, uint32_t hash,
                 std::vector<uint8_t> pkg)
    {
        if (!scenario_id || pkg.empty() || pkg.size() > kMaxBytes)
            return false;
        if (has_transfer(target_peer, scenario_id))
            return false;
        if (transfers.size() >= kMaxQueuedTransfers)
            return false;
        transfers.push_back({target_peer, scenario_id, group_id, hash, 0u, std::move(pkg)});
        return true;
    }

    template <class CanSendFn, class EmitChunkFn>
    size_t drain(CanSendFn&& can_send, EmitChunkFn&& emit_chunk, size_t max_chunks = kMaxChunksPerTick)
    {
        size_t sent = 0;
        for (auto it = transfers.begin(); it != transfers.end() && sent < max_chunks;) {
            auto& tr = *it;
            const uint32_t total = (uint32_t)tr.pkg.size();
            while (tr.offset < total && sent < max_chunks) {
                if (!can_send(tr.target_peer))
                    break;
                uint16_t len = (uint16_t)std::min<uint32_t>((uint32_t)kChunkBytes, total - tr.offset);
                emit_chunk(tr.target_peer, tr.scenario_id, tr.group_id, tr.hash, total, tr.offset,
                           tr.pkg.data() + tr.offset, len);
                tr.offset += len;
                sent++;
            }
            if (tr.offset >= total)
                it = transfers.erase(it);
            else
                ++it;
        }
        return sent;
    }

    void erase_peer(uint8_t peer)
    {
        for (auto it = transfers.begin(); it != transfers.end();)
            it = (it->target_peer == peer) ? transfers.erase(it) : std::next(it);
    }

    void clear() { transfers.clear(); }
};

} // namespace spaceadv
