// Host-owned world state (docs/plan-0.7.7.md W1, class BUG-0419; docs/sync-architecture-plan.md#sync-wsync).
//
// Scalars and small tables of the world that are not objects: the time of day, the day's length, how
// every village feels about the player tribe, the stages done, the current goal. Before, each was either
// not shared (each game kept its own: BUG-0565, BUG-0577) or one ad-hoc message applied once
// (MSG_WORLD_TIME: lost when the guest's game changed its sky after a transition, BUG-0579).
//
// One table of rows. A row says in which stages it is in play, how the host's game is read (a small table
// of {u32 key, up to 6 u32 values}) and how a guest's game is brought to the host's values through the
// game's own setters (so the HUD, the AI and the visuals follow). The engine is stage-free:
//   * the host reads every row of its stage and sends the whole table every second and at once when a
//     row changed (MSG_WSTATE, unreliable: the next send repairs a lost one);
//   * a guest keeps the newest table per row and, every half second while it plays the host's world
//     (the message gate drops it while elsewhere, coop.cpp world_state_msg) and the host's stage, compares
//     its own game's values with it and applies the rows that differ. This is the re-alignment after
//     every transition: a load, a rejoin, a death, the editor, the host's game over and reload all leave
//     the guest's game with other values, the next check applies the host's again.
//
// Wire (MSG_WSTATE = 62, host -> guest): u8 kind 0, u32 host mode, u8 rows, rows x {u8 row id, u8 nv,
// u8 n, n x {u32 key, nv x u32}}, followed by an optional backward-compatible trailer (u16 magic 0x5753,
// u8 version 1, u8 flags; flag 1: u32 world_gen, u32 rev; flag 2: u32 page_gen, u16 page_index, u16 page_count).
// Continuation pages of tribe_marker (page_index >= 1) use row id 20 (ignored by <= 0.8.15 guests so page 0 is
// never overwritten). Older SporeCoop ignores trailing bytes past the n rows.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "net/buffer.h"
#ifndef WSYNC_PORTABLE_ONLY
#include "net/session.h"
#include "sporekit.h"
#endif

namespace wsync {

constexpr int kMaxV = 6;
constexpr int kMaxN = 48;
constexpr size_t kMaxWstateBytes = 1150;
constexpr size_t kMaxUnrelWstateBytes = 1165;
constexpr size_t kMarkerRows = 12;
constexpr size_t kMaxMarkerTotal = 256;
constexpr size_t kMaxMergedRows = 512;

constexpr uint8_t kRowHerdEvo = 14;
constexpr uint8_t kRowMarker = 15;
constexpr uint8_t kRowMarkerPage = 20; // continuation pages (page_index >= 1); ignored by <= 0.8.15 guests

// Optional backward-compatible WSTATE trailer (BUG-2230 / BUG-2231): appended strictly after the legacy `n` rows so
// <= 0.8.15 guests stop after the last row and ignore it, while >= 0.8.15+ guests enforce per-world, per-row freshness
// and complete multi-page marker assembly.
constexpr uint16_t kTrailerMagic = 0x5753u; // 'WS'
constexpr uint8_t kTrailerVersion = 1;
constexpr uint8_t kTrailerHasRev = 1;
constexpr uint8_t kTrailerHasMarkerPage = 2;
constexpr size_t kMaxTrailerBytes = 20; // 4-byte header + 8-byte rev + 8-byte marker page metadata

inline bool seq_newer(uint32_t incoming, uint32_t current)
{
    const uint32_t diff = incoming - current;
    return diff != 0u && diff < 0x80000000u;
}

struct Entry {
    uint32_t key = 0;
    uint32_t v[kMaxV] = {};
};
using Table = std::vector<Entry>;

inline bool same(const Table& a, const Table& b, int nv)
{
    if (a.size() != b.size())
        return false;
    for (size_t i = 0; i < a.size(); i++) {
        if (a[i].key != b[i].key)
            return false;
        for (int j = 0; j < nv; j++)
            if (a[i].v[j] != b[i].v[j])
                return false;
    }
    return true;
}

struct PacketRow {
    uint8_t id = 0;
    uint8_t nv = 0;
    Table entries;
};

struct MarkerPageMeta {
    uint32_t page_gen = 0;
    uint16_t page_index = 0;
    uint16_t page_count = 0;
};

struct Packet {
    uint8_t kind = 0;
    uint32_t mode = 0;
    std::vector<PacketRow> rows;
    bool has_rev = false;
    uint32_t world_gen = 0;
    uint32_t rev = 0;
    bool has_marker_page = false;
    MarkerPageMeta marker_page{};

    void write(net::Writer& w) const
    {
        w.u8(kind);
        w.u32(mode);
        w.u8((uint8_t)rows.size());
        for (const auto& row : rows) {
            w.u8(row.id);
            w.u8(row.nv);
            w.u8((uint8_t)row.entries.size());
            for (const auto& e : row.entries) {
                w.u32(e.key);
                for (int j = 0; j < row.nv; j++)
                    w.u32(e.v[j]);
            }
        }
        if (has_rev || has_marker_page) {
            const uint8_t flags = (uint8_t)((has_rev ? kTrailerHasRev : 0u) |
                                            (has_marker_page ? kTrailerHasMarkerPage : 0u));
            w.u16(kTrailerMagic);
            w.u8(kTrailerVersion);
            w.u8(flags);
            if (has_rev) {
                w.u32(world_gen);
                w.u32(rev);
            }
            if (has_marker_page) {
                w.u32(marker_page.page_gen);
                w.u16(marker_page.page_index);
                w.u16(marker_page.page_count);
            }
        }
    }

    bool read(net::Reader& rd)
    {
        *this = Packet{};
        kind = rd.u8();
        if (!rd.ok() || kind != 0)
            return false;
        mode = rd.u32();
        const int n = rd.u8();
        if (!rd.ok())
            return false;
        for (int k = 0; k < n && rd.ok(); k++) {
            uint8_t id = rd.u8();
            int nv = rd.u8();
            int ne = rd.u8();
            if (!rd.ok() || nv > kMaxV || ne > kMaxN)
                return false;
            Table t;
            t.reserve((size_t)ne);
            for (int e = 0; e < ne; e++) {
                Entry x;
                x.key = rd.u32();
                for (int j = 0; j < nv; j++)
                    x.v[j] = rd.u32();
                t.push_back(x);
            }
            if (!rd.ok())
                return false;
            rows.push_back({id, (uint8_t)nv, std::move(t)});
        }
        if (!rd.ok())
            return false;
        if (rd.left() > 0) {
            if (rd.left() < 4)
                return false;
            const uint16_t magic = rd.u16();
            const uint8_t ver = rd.u8();
            const uint8_t flags = rd.u8();
            if (!rd.ok() || magic != kTrailerMagic || ver == 0)
                return false;
            if (ver == kTrailerVersion) {
                if (flags & kTrailerHasRev) {
                    if (rd.left() < 8)
                        return false;
                    world_gen = rd.u32();
                    rev = rd.u32();
                    has_rev = true;
                }
                if (flags & kTrailerHasMarkerPage) {
                    if (rd.left() < 8)
                        return false;
                    marker_page.page_gen = rd.u32();
                    marker_page.page_index = rd.u16();
                    marker_page.page_count = rd.u16();
                    if (!rd.ok() || marker_page.page_count == 0 || marker_page.page_index >= marker_page.page_count)
                        return false;
                    has_marker_page = true;
                }
            }
        }
        return rd.ok();
    }
};

struct HostSnapshotRow {
    uint8_t id = 0;
    uint8_t nv = 0;
    size_t row_index = 0;
    const Table* table = nullptr;
};

struct BuiltBatch {
    Packet pkt;
    std::vector<size_t> row_indices;
};

struct HostSeq {
    uint32_t world_gen = 1;
    uint32_t rev = 0;
    uint32_t marker_gen = 0;
    bool marker_gen_valid = false;
    Table marker_last;

    void on_world_reset()
    {
        ++world_gen;
        rev = 0;
        marker_gen = 0;
        marker_gen_valid = false;
        marker_last.clear();
    }
};

inline std::vector<BuiltBatch> build_batches(uint32_t mode, const std::vector<HostSnapshotRow>& rows, HostSeq& seq)
{
    std::vector<BuiltBatch> out;
    bool any = false;
    for (const auto& r : rows)
        if (r.table) {
            any = true;
            break;
        }
    if (!any)
        return out;
    const uint32_t snap_rev = ++seq.rev;
    BuiltBatch cur;
    size_t bytes = 6;
    auto reset_cur = [&] {
        cur = BuiltBatch{};
        cur.pkt.kind = 0;
        cur.pkt.mode = mode;
        cur.pkt.has_rev = true;
        cur.pkt.world_gen = seq.world_gen;
        cur.pkt.rev = snap_rev;
        bytes = 6;
    };
    auto flush_cur = [&] {
        if (!cur.row_indices.empty()) {
            out.push_back(std::move(cur));
            reset_cur();
        }
    };
    reset_cur();
    for (const auto& r : rows) {
        if (!r.table)
            continue;
        if (r.id == kRowMarker) {
            if (!seq.marker_gen_valid || !same(*r.table, seq.marker_last, r.nv)) {
                ++seq.marker_gen;
                seq.marker_gen_valid = true;
                seq.marker_last = *r.table;
            }
            const size_t total = std::min(r.table->size(), kMaxMarkerTotal);
            const uint16_t page_count =
                total == 0 ? 1u : (uint16_t)((total + kMarkerRows - 1) / kMarkerRows);
            for (uint16_t p = 0; p < page_count; ++p) {
                const size_t begin = (size_t)p * kMarkerRows;
                const size_t end = std::min(total, begin + kMarkerRows);
                Table slice;
                if (begin < end)
                    slice.assign(r.table->begin() + (ptrdiff_t)begin, r.table->begin() + (ptrdiff_t)end);
                const uint8_t wire_id = p == 0 ? kRowMarker : kRowMarkerPage;
                const size_t row_bytes = 3 + slice.size() * (4 + 4 * (size_t)r.nv);
                if (!cur.row_indices.empty() &&
                    (cur.pkt.has_marker_page || bytes + row_bytes + kMaxTrailerBytes > kMaxWstateBytes)) {
                    flush_cur();
                }
                cur.pkt.rows.push_back({wire_id, r.nv, std::move(slice)});
                cur.pkt.has_marker_page = true;
                cur.pkt.marker_page = {seq.marker_gen, p, page_count};
                cur.row_indices.push_back(r.row_index);
                bytes += row_bytes;
                if (page_count > 1)
                    flush_cur();
            }
            continue;
        }
        const size_t row_bytes = 3 + r.table->size() * (4 + 4 * (size_t)r.nv);
        if (!cur.row_indices.empty() && bytes + row_bytes + kMaxTrailerBytes > kMaxWstateBytes)
            flush_cur();
        cur.pkt.rows.push_back({r.id, r.nv, *r.table});
        cur.row_indices.push_back(r.row_index);
        bytes += row_bytes;
    }
    flush_cur();
    return out;
}

struct MarkerAssembly {
    bool has_gen = false;
    uint32_t page_gen = 0;
    uint16_t page_count = 0;
    bool complete = false;
    std::map<uint16_t, Table> pages;
};

struct GuestRowState {
    Table want;
    std::vector<uint32_t> entry_revs;
    uint32_t mode = 0;
    double t = -1.0; // received
    uint32_t received = 0, applied = 0, reapplied = 0, checks = 0;
    int differ = 0;       // at the last check
    bool matched = false; // the last check found no difference (an apply after it is a re-alignment)
    bool has_rev = false;
    uint32_t world_gen = 0;
    uint32_t rev = 0;
    MarkerAssembly marker;
};

struct SpotRecordInput {
    uint32_t key = 0;
    bool has_marker = false;
    uint32_t pos_bits[3] = {};
    uint32_t asked_bits[3] = {};
    bool has_asked = false;
};

// BUG-2231: collect all eligible tracked Tribe markers sorted by stable cell key (deduplicated, bounded by kMaxMarkerTotal).
inline void collect_eligible_markers(const std::vector<SpotRecordInput>& spots, Table& out)
{
    out.clear();
    out.reserve(spots.size());
    for (const auto& s : spots) {
        if (!s.has_marker || !s.has_asked)
            continue;
        Entry e;
        e.key = s.key;
        e.v[0] = s.pos_bits[0];
        e.v[1] = s.pos_bits[1];
        e.v[2] = s.pos_bits[2];
        e.v[3] = s.asked_bits[0];
        e.v[4] = s.asked_bits[1];
        e.v[5] = s.asked_bits[2];
        out.push_back(e);
    }
    std::sort(out.begin(), out.end(), [](const Entry& a, const Entry& b) { return a.key < b.key; });
    out.erase(std::unique(out.begin(), out.end(), [](const Entry& a, const Entry& b) { return a.key == b.key; }),
              out.end());
    if (out.size() > kMaxMarkerTotal)
        out.resize(kMaxMarkerTotal);
}

inline std::vector<uint32_t> markers_to_release(const Table& want, bool complete,
                                                const std::map<uint32_t, bool>& mine_placed)
{
    std::vector<uint32_t> out;
    if (!complete)
        return out;
    for (const auto& [key, placed] : mine_placed) {
        if (!placed)
            continue;
        bool wanted = false;
        for (const auto& w : want)
            if (w.key == key) {
                wanted = true;
                break;
            }
        if (!wanted)
            out.push_back(key);
    }
    return out;
}

inline bool accept_replace_row(GuestRowState& g, uint32_t mode, double now, Table&& incoming,
                               bool has_rev, uint32_t world_gen, uint32_t rev)
{
    if (!has_rev) {
        // Legacy 0.8.15 host: accept only when this row is not bound to a revisioned host in this world.
        if (g.has_rev)
            return false;
        g.want = std::move(incoming);
        g.entry_revs.clear();
        if (g.mode != mode)
            g.matched = false;
        g.mode = mode;
        g.t = now;
        g.received++;
        return true;
    }
    if (g.has_rev) {
        if (world_gen != g.world_gen) {
            if (!seq_newer(world_gen, g.world_gen))
                return false;
            g.matched = false;
        } else if (!seq_newer(rev, g.rev)) {
            return false;
        }
    }
    g.want = std::move(incoming);
    g.entry_revs.clear();
    if (g.mode != mode)
        g.matched = false;
    g.mode = mode;
    g.t = now;
    g.received++;
    g.has_rev = true;
    g.world_gen = world_gen;
    g.rev = rev;
    return true;
}

inline bool accept_merged_herd_evo(GuestRowState& g, uint32_t mode, double now, Table&& incoming,
                                   bool has_rev, uint32_t world_gen, uint32_t rev)
{
    if (!has_rev) {
        if (g.has_rev)
            return false;
        if (g.mode == mode && g.t >= 0) {
            // BUG-0668: a window of the nests: merged by home into what the guest holds
            Table& w = g.want;
            for (auto& x : incoming) {
                auto it = std::find_if(w.begin(), w.end(), [&](const Entry& y) {
                    return y.v[0] == x.v[0] && y.v[1] == x.v[1] && y.v[2] == x.v[2];
                });
                if (it != w.end())
                    *it = x;
                else if (w.size() < kMaxMergedRows)
                    w.push_back(x);
            }
        } else {
            g.want = std::move(incoming);
            g.matched = false;
        }
        g.entry_revs.clear();
        g.mode = mode;
        g.t = now;
        g.received++;
        return true;
    }

    bool reset_table = !g.has_rev;
    if (g.has_rev) {
        if (world_gen != g.world_gen) {
            if (!seq_newer(world_gen, g.world_gen))
                return false;
            reset_table = true;
        } else if (g.mode != mode) {
            if (!seq_newer(rev, g.rev))
                return false;
            reset_table = true;
        }
    }
    if (reset_table) {
        g.want = std::move(incoming);
        if (g.want.size() > kMaxMergedRows)
            g.want.resize(kMaxMergedRows);
        g.entry_revs.assign(g.want.size(), rev);
        g.mode = mode;
        g.t = now;
        g.received++;
        g.matched = false;
        g.has_rev = true;
        g.world_gen = world_gen;
        g.rev = rev;
        return true;
    }

    const bool newer_row = seq_newer(rev, g.rev);
    if (g.entry_revs.size() != g.want.size())
        g.entry_revs.assign(g.want.size(), g.rev);
    bool any_change = false;
    for (auto& x : incoming) {
        size_t found = g.want.size();
        for (size_t idx = 0; idx < g.want.size(); ++idx) {
            if (g.want[idx].v[0] == x.v[0] && g.want[idx].v[1] == x.v[1] && g.want[idx].v[2] == x.v[2]) {
                found = idx;
                break;
            }
        }
        if (found < g.want.size()) {
            if (seq_newer(rev, g.entry_revs[found])) {
                g.want[found] = x;
                g.entry_revs[found] = rev;
                any_change = true;
            }
        } else if (g.want.size() < kMaxMergedRows) {
            g.want.push_back(x);
            g.entry_revs.push_back(rev);
            any_change = true;
        }
    }
    if (newer_row)
        g.rev = rev;
    if (newer_row || any_change) {
        g.t = now;
        g.received++;
        return true;
    }
    return false;
}

inline bool accept_marker_row(GuestRowState& g, uint32_t mode, double now, uint8_t wire_row_id, Table&& incoming,
                              bool has_rev, uint32_t world_gen, uint32_t rev,
                              bool has_page, const MarkerPageMeta& page)
{
    if (!has_page) {
        // Legacy 0.8.15 host without marker paging: accept only row 15 and keep legacy partial-row rule.
        if (wire_row_id != kRowMarker)
            return false;
        if (!accept_replace_row(g, mode, now, std::move(incoming), has_rev, world_gen, rev))
            return false;
        g.marker = MarkerAssembly{};
        g.marker.complete = g.want.size() < kMarkerRows;
        return true;
    }

    if (page.page_count == 0 || page.page_index >= page.page_count)
        return false;
    if (wire_row_id == kRowMarker && page.page_index != 0)
        return false;
    if (wire_row_id == kRowMarkerPage && page.page_index == 0)
        return false;
    if (wire_row_id != kRowMarker && wire_row_id != kRowMarkerPage)
        return false;

    bool world_switched = false;
    if (has_rev && g.has_rev) {
        if (world_gen != g.world_gen) {
            if (!seq_newer(world_gen, g.world_gen))
                return false;
            world_switched = true;
        } else if (g.mode != mode) {
            if (!seq_newer(rev, g.rev))
                return false;
            world_switched = true;
        }
    }
    if (world_switched) {
        g.want.clear();
        g.marker = MarkerAssembly{};
        g.matched = false;
    }

    if (g.marker.has_gen) {
        if (page.page_gen != g.marker.page_gen) {
            if (!seq_newer(page.page_gen, g.marker.page_gen))
                return false;
            // Advance to newer generation without erasing existing g.want entries until complete.
            g.marker.page_gen = page.page_gen;
            g.marker.page_count = page.page_count;
            g.marker.pages.clear();
            g.marker.complete = false;
        } else if (page.page_count != g.marker.page_count) {
            return false;
        }
    } else {
        g.marker.has_gen = true;
        g.marker.page_gen = page.page_gen;
        g.marker.page_count = page.page_count;
        g.marker.pages.clear();
        g.marker.complete = false;
    }

    const bool new_page = g.marker.pages.find(page.page_index) == g.marker.pages.end();
    const bool newer_rev = has_rev && (!g.has_rev || world_switched || seq_newer(rev, g.rev));
    if (new_page) {
        g.marker.pages[page.page_index] = std::move(incoming);
        if (g.marker.pages.size() == (size_t)g.marker.page_count) {
            Table full;
            for (const auto& [idx, pg] : g.marker.pages) {
                (void)idx;
                for (const auto& e : pg)
                    full.push_back(e);
            }
            std::sort(full.begin(), full.end(), [](const Entry& a, const Entry& b) { return a.key < b.key; });
            full.erase(
                std::unique(full.begin(), full.end(), [](const Entry& a, const Entry& b) { return a.key == b.key; }),
                full.end());
            if (full.size() > kMaxMarkerTotal)
                full.resize(kMaxMarkerTotal);
            g.want = std::move(full);
            g.marker.complete = true;
        } else {
            // Partial set: merge received keys additively without removing markers from unreceived pages.
            const Table& pg = g.marker.pages[page.page_index];
            for (const auto& e : pg) {
                auto it = std::find_if(g.want.begin(), g.want.end(),
                                       [&](const Entry& x) { return x.key == e.key; });
                if (it != g.want.end())
                    *it = e;
                else if (g.want.size() < kMaxMarkerTotal)
                    g.want.push_back(e);
            }
            std::sort(g.want.begin(), g.want.end(), [](const Entry& a, const Entry& b) { return a.key < b.key; });
            g.marker.complete = false;
        }
    } else if (!newer_rev) {
        return false;
    }

    g.mode = mode;
    g.t = now;
    g.received++;
    if (has_rev && (!g.has_rev || world_switched || seq_newer(rev, g.rev))) {
        g.has_rev = true;
        g.world_gen = world_gen;
        g.rev = rev;
    }
    return true;
}

#ifndef WSYNC_PORTABLE_ONLY
struct Ctx {
    net::Session* sess = nullptr;
    std::function<bool()> playing; // the local player has its entity in the world (not loading, not an editor)
    // BUG-0712: Space, the sky row is in play: host on a planet; guest on a planet and the host's latest state at the
    // same place (that planet)
    std::function<bool()> space_sky;
};

void init(const SkHost* host, SkMod* mod, const Ctx& ctx);
void tick(double now); // every frame
void on_message(uint8_t type, uint8_t from, net::Reader& r);
void on_session_end();
void on_player_join(); // host: the newcomer gets every row at once
// a guest with the time-of-day row on takes the host's sky from MSG_WSTATE, not MSG_WORLD_TIME
bool owns_time_of_day();
std::string status();
// BUG-0942: a guest is about to destroy this village (tribe::remove_village): its goal card goes with it
void village_gone(void* tribe);
// BUG-1068: host: a guest's raid or gift order on this NPC village makes its goal mission (and moves the goal card
// there) as the host's own click does: SetTargetTribe outside the frame. False when it was already the target.
bool goal_target(void* tribe);
#endif // WSYNC_PORTABLE_ONLY

} // namespace wsync
