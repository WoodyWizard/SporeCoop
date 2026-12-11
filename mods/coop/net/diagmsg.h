// Support diagnostics over the network (MSG_DIAG, docs/REPORTING.md#reporting-support-answers): the session
// clock, bug marks and the sync self-check. Portable (tests/net_tests.cpp).
//
// MSG_DIAG payload: u8 kind, then
//   kClockReq  guest -> host (unreliable): u32 seq, f64 guest's local time
//   kClockAns  host -> guest (unreliable): u32 seq, f64 the echoed time, f64 the host's session time
//   kMark      any -> host -> all (reliable): u8 origin player, f64 session time, str8 name, str8 text
//   kDigestReq host -> guest (reliable): u32 seq
//   kDigest    guest -> host (reliable): the guest's Digest of the request
//   kResult    host -> guest (reliable): u32 seq, u8 state (Result), u16 objects compared, str16 text
// An older SporeCoop drops MSG_DIAG (an unknown type): a guest of an older host gets no clock answer
// and no check, an older guest never answers a digest request (the host stops asking after 3).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "buffer.h"

namespace net::diag {

enum Kind : uint8_t {
    kClockReq = 1,
    kClockAns = 2,
    kMark = 3,
    kDigestReq = 4,
    kDigest = 5,
    kResult = 6,
};

constexpr size_t kMarkTextMax = 200; // bytes of a mark's text (cut between characters)
constexpr size_t kDigestMax = 4000;  // entries of a digest (a Cell pool has ~200)

// ---------------- the session clock ----------------
struct ClockReq {
    uint32_t seq = 0;
    double t_local = 0;
    void write(Writer& w) const { w.u8(kClockReq); w.u32(seq); w.f64(t_local); }
    bool read(Reader& r) { seq = r.u32(); t_local = r.f64(); return r.ok() && std::isfinite(t_local); }
};

struct ClockAns {
    uint32_t seq = 0;
    double t_echo = 0, t_session = 0;
    void write(Writer& w) const { w.u8(kClockAns); w.u32(seq); w.f64(t_echo); w.f64(t_session); }
    bool read(Reader& r)
    {
        seq = r.u32();
        t_echo = r.f64();
        t_session = r.f64();
        return r.ok() && std::isfinite(t_echo) && std::isfinite(t_session);
    }
};

// The guest's estimate of the host's session clock: the sample with the shortest round trip of the
// last kKeep (its error is at most half its round trip; a long one was delayed on one way).
class ClockSync {
public:
    static constexpr size_t kKeep = 12;
    // sent at t_send, answered at t_recv (local seconds), the host's session time in the answer
    void add(double t_send, double t_recv, double host_t)
    {
        // BUG-1801 (CORE-14): reject non-finite inputs so NaN/Inf never poisons RTT/offset or breaks StrictWeakOrdering
        if (!std::isfinite(t_send) || !std::isfinite(t_recv) || !std::isfinite(host_t))
            return;
        double rtt = t_recv - t_send;
        double off = host_t - (t_send + t_recv) / 2;
        if (!std::isfinite(rtt) || !std::isfinite(off) || rtt < 0.0 || rtt > 5.0)
            return; // a stale or overflowing answer
        s_.push_back({rtt, off});
        if (s_.size() > kKeep)
            s_.pop_front();
    }
    bool valid() const { return !s_.empty(); }
    const auto& best() const
    {
        return *std::min_element(s_.begin(), s_.end(), [](const S& a, const S& b) { return a.rtt < b.rtt; });
    }
    double offset() const { return valid() ? best().off : 0; } // session = local + offset
    double rtt() const { return valid() ? best().rtt : -1; }
    size_t samples() const { return s_.size(); }
    void clear() { s_.clear(); }

private:
    struct S {
        double rtt, off;
    };
    std::deque<S> s_;
};

// ---------------- bug marks ----------------
struct Mark {
    uint8_t origin = 0;
    double t_session = -1; // -1: the marker had no session clock
    std::string name, text;
    void write(Writer& w) const
    {
        w.u8(kMark);
        w.u8(origin);
        w.f64(t_session);
        w.str8(name);
        std::string t = text.size() > kMarkTextMax ? text.substr(0, utf8::cut_bytes(text, kMarkTextMax)) : text;
        w.str8(t);
    }
    bool read(Reader& r)
    {
        origin = r.u8();
        t_session = r.f64();
        name = r.str8();
        text = r.str8();
        return r.ok();
    }
};

// ---------------- the sync self-check ----------------
// an object of the shared world: kind letter in the top byte (p player, n NPC creature, c NPC cell,
// t citizen, v vehicle, s ship), its number below (player id, host index / id)
// BUG-1216: an entry's height over its sender's terrain that is not known (not an NPC, no terrain, an older sender)
constexpr float kEntryNoAgl = -1e9f;
inline bool entry_agl_known(float agl) { return agl > -1e6f; }
struct Entry {
    uint32_t key = 0;
    float x = 0, y = 0, z = 0;
    float agl = kEntryNoAgl; // BUG-1216: NPC entries, the height over the sender's own terrain (the agl trailer)
};
inline uint32_t make_key(char kind, uint32_t n) { return ((uint32_t)(uint8_t)kind << 24) | (n & 0xFFFFFF); }
inline char key_kind(uint32_t k) { return (char)(k >> 24); }
inline uint32_t key_num(uint32_t k) { return k & 0xFFFFFF; }
// "c123" -> make_key('c', 123); 0 for anything else
inline uint32_t parse_key(const std::string& s)
{
    if (s.size() < 2 || s[0] < 'a' || s[0] > 'z')
        return 0;
    uint32_t n = 0;
    for (size_t i = 1; i < s.size(); i++) {
        if (s[i] < '0' || s[i] > '9')
            return 0;
        n = n * 10 + (uint32_t)(s[i] - '0');
    }
    return make_key(s[0], n);
}
inline std::string key_text(uint32_t k) { return std::string(1, key_kind(k)) + std::to_string(key_num(k)); }

// BUG-1310: kTotalBar (the evolution bar, cPlayer +0x10F0) is sent by every 0.7.16 game in Creature and compared by
// the host only for a guest with its own DNA (WP-D: the bar stays the party's); kTotalDnaOwn never goes on the wire:
// the host renames a guest's kTotalDna to it when it compares that guest with the host's record of its own wallet (an
// older peer's compare only looks at the ids both digests have)
enum Total : uint8_t { kTotalDna = 1, kTotalCellFood = 2, kTotalBar = 3, kTotalDnaOwn = 4 };
inline const char* total_name(uint8_t id)
{
    return id == kTotalDna ? "dna" : id == kTotalCellFood ? "cell food" : id == kTotalBar ? "bar" : id == kTotalDnaOwn ? "own dna" : "total";
}

struct Digest {
    uint32_t seq = 0;
    uint8_t self = 0;       // the sender's player id
    uint32_t mode = 0, world = 0;
    uint8_t vote = 0;       // an evolution vote is on
    uint32_t vote_editor = 0;
    std::vector<std::pair<uint8_t, float>> totals;
    std::vector<Entry> entries; // players and objects
    // players this game knows are out of the world (dead, respawning, no state for 5 s, not in a
    // world): their creatures are hidden on purpose and not compared
    std::vector<uint8_t> out;
    // BUG-0606: the sender's Cell world scale (G+0x514C) when it built the digest, 0 elsewhere; appended
    // (an older reader stops before it, an older sender's digest reads 0 = not converted)
    float scale = 0;
    // BUG-1339: appended after the agl trailer: 1 while the sender's own game time stands (busy.h kPaused: its pause
    // menu, a planner, a wait for the host): its world does not go on, the host does not compare it then (an older
    // reader stops before it, an older sender's digest reads 0)
    uint8_t stands = 0;
    // BUG-1216: appended after scale: u16 count, then (u16 entry index, i16 cm) for the NPC entries whose height over
    // the sender's terrain is known (an older reader stops before it, an older sender's entries read unknown)
    void write(Writer& w) const
    {
        w.u8(kDigest);
        w.u32(seq);
        w.u8(self);
        w.u32(mode);
        w.u32(world);
        w.u8(vote);
        w.u32(vote_editor);
        w.u8((uint8_t)std::min<size_t>(totals.size(), 255));
        for (size_t i = 0; i < totals.size() && i < 255; i++) {
            w.u8(totals[i].first);
            w.f32(totals[i].second);
        }
        size_t n = std::min(entries.size(), kDigestMax);
        w.u16((uint16_t)n);
        for (size_t i = 0; i < n; i++) {
            w.u32(entries[i].key);
            w.f32(entries[i].x); w.f32(entries[i].y); w.f32(entries[i].z);
        }
        w.u8((uint8_t)std::min<size_t>(out.size(), 255));
        for (size_t i = 0; i < out.size() && i < 255; i++)
            w.u8(out[i]);
        w.f32(scale);
        std::vector<std::pair<uint16_t, int16_t>> ag;
        for (size_t i = 0; i < n && i < 0xFFFF; i++)
            if (key_kind(entries[i].key) == 'n' && entry_agl_known(entries[i].agl) && std::fabs(entries[i].agl) < 320.f)
                ag.push_back({(uint16_t)i, (int16_t)std::lround(entries[i].agl * 100.f)});
        w.u16((uint16_t)ag.size());
        for (auto& [i, cm] : ag) {
            w.u16(i);
            w.u16((uint16_t)cm);
        }
        w.u8(stands); // BUG-1339
    }
    bool read(Reader& r)
    {
        seq = r.u32();
        self = r.u8();
        mode = r.u32();
        world = r.u32();
        vote = r.u8();
        vote_editor = r.u32();
        int nt = r.u8();
        totals.clear();
        for (int i = 0; i < nt && r.ok(); i++) {
            uint8_t id = r.u8();
            float v = r.f32();
            if (!std::isfinite(v))
                return false; // BUG-1801 (CORE-14): reject non-finite totals on the wire
            totals.push_back({id, v});
        }
        size_t n = r.u16();
        if (n > kDigestMax || r.left() < n * 16)
            return false;
        entries.resize(n);
        for (auto& e : entries) {
            e.key = r.u32();
            e.x = r.f32(); e.y = r.f32(); e.z = r.f32();
        }
        out.resize(r.u8());
        for (auto& id : out)
            id = r.u8();
        scale = 0;
        if (r.ok() && r.left() >= 4) {
            scale = r.f32();
            if (!std::isfinite(scale) || scale < 0)
                scale = 0;
        }
        if (r.ok() && r.left() >= 2) { // BUG-1216: the agl trailer (a malformed one is ignored, not the digest)
            size_t k = r.u16();
            if (r.ok() && r.left() >= k * 4)
                for (size_t j = 0; j < k; j++) {
                    uint16_t i = r.u16();
                    int16_t cm = (int16_t)r.u16();
                    if (i < entries.size())
                        entries[i].agl = cm / 100.f;
                }
        }
        stands = 0;
        if (r.ok() && r.left() >= 1) // BUG-1339
            stands = r.u8() ? 1 : 0;
        return r.ok() && std::all_of(entries.begin(), entries.end(), [](const Entry& e) {
                   return std::isfinite(e.x) && std::isfinite(e.y) && std::isfinite(e.z);
               });
    }
};

// what counts as "the same": position per kind (world units; the guest shows host objects ~0.15 s
// late and the two digests are taken half a round trip apart), totals, the NPC range
struct Limits {
    float player = 10, npc = 8, cell = 4, citizen = 8, vehicle = 25, ship = 150, other = 20;
    float total = 0.5f;   // dna / food: whole points
    float npc_near = 90;  // a host NPC this close to the guest must be on the guest (relevance 110 m)
    bool npc_missing = true; // false: RTS stages (NPCs are sent around the tribe, not the guest)
    // a host cell this close to the guest must be on the guest: the host sends each guest the cells
    // around its own cell (BUG-0174), at most the nearest 900 (BUG-0295), not the ones around the
    // other players (BUG-0298)
    float cell_near = 60;
    std::size_t cell_sent = 900; // the host sends a guest at most its nearest 900 cells (BUG-0295)
    // BUG-0378: no place on both games (world 0: Space's galaxy view, a load): no player is shown in
    // it (coop.cpp same_place needs a world) and no host ship mirrored, so players and ships are not
    // compared (each game had only its own ship: "p0 missing, p<guest> extra")
    bool no_place = false;
    // BUG-0378: extra metres per key: a moving player is drawn on the other game where it was a moment
    // before (interpolation delay + one way + snapshot interval) and the two digests are read half a
    // round trip apart: its speed times that time (Space ships fly 30-100+ m/s, the 10 m above is
    // walking scale)
    std::map<uint32_t, float> slack;
    float slack_of(uint32_t key) const
    {
        auto it = slack.find(key);
        return it == slack.end() ? 0.f : it->second;
    }
    // BUG-0379: the host picks those 900 around the guest's position as it last saw it (its view
    // centre, a state late), the compare around the guest's own position at its digest: in a crowded
    // pool (900 cells within 60 m, 4 players) the cells near rank 900 differ between the two and were
    // "missing" although the guest had all 900 it was sent. Only the nearest cell_sure part of
    // cell_sent must be there (0.8: a ring of ~6 m at that crowding). 1 = the old compare.
    float cell_sure = 0.8f;
    // BUG-1216: NPCs compared at their heights over each game's own terrain where both digests know them (agl): the
    // terrains of the host's live world and of a guest's copy can differ by metres (BUG-0329, BUG-0402's fourth kind:
    // a proxy on the guest's ground 10.5 m over the host's NPC on its ground was "n apart"). A proxy in the air, under
    // the ground or off to the side is as far apart as before. false: absolute positions (0.7.14)
    bool npc_agl = false;
    float pos(char kind) const
    {
        switch (kind) {
        case 'p': return player;
        case 'n': return npc;
        case 'c': return cell;
        case 't': return citizen;
        case 'v': return vehicle;
        case 's': return ship;
        default: return other;
        }
    }
};

// one difference; `id` is stable between two checks ("missing:c12"), so a recheck can tell a
// lasting difference from one that only happened to be there at the moment of a check
struct Issue {
    std::string id, cat, key; // cat: place, vote, total, missing, extra, pos
    float value = 0;          // pos: the distance
    std::string text;
};

struct Compared {
    bool other_place = false; // host and guest play different stages / worlds: nothing compared
    int objects = 0;          // objects compared by position
    std::vector<Issue> issues;
    // BUG-0430: what the BUG-0379 windows let through: totals that matched only a value the host had left more than a
    // moment before it asked (Late::fresh), cells missing between the sure part and the sent part of the guest's
    // nearest ones that were in that band at the check before too (Late::steady: not a cell of a set that is changing)
    int late_totals = 0, late_cells = 0, late_band = 0;
    std::set<uint32_t> band; // this check's band (the next check's Late::steady)
    bool late() const { return late_totals > 0 || (late_band > 0 && late_cells * 20 > late_band); } // > 5 % of the band
};

// BUG-0430: a guest that is late for good passes every single check through the windows of BUG-0379; `run` counts the
// checks in a row that needed them, true from the `limit`th on (one late check is a moment, three in a row ~9 s are not)
inline bool late_streak(int& run, const Compared& c, int limit = 3)
{
    run = c.late() ? run + 1 : 0;
    return run >= limit;
}

inline float dist(const Entry& a, const Entry& b)
{
    float dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

// BUG-1216: the guest's entry put at its own height over the ground (g.agl) over the host's ground under the host's
// entry (|h| - h.agl), in the guest's direction from the planet's centre: the distance along the ground and the
// difference of the two heights over each game's own ground. Unknown heights: the absolute distance.
inline float agl_dist(const Entry& h, const Entry& g)
{
    float rh = std::sqrt(h.x * h.x + h.y * h.y + h.z * h.z), rg = std::sqrt(g.x * g.x + g.y * g.y + g.z * g.z);
    if (!entry_agl_known(h.agl) || !entry_agl_known(g.agl) || rh < 1.f || rg < 1.f)
        return dist(h, g);
    float k = (rh - h.agl + g.agl) / rg;
    Entry m = g;
    m.x *= k;
    m.y *= k;
    m.z *= k;
    return dist(h, m);
}

// BUG-1537: absolute ground-radius divergence hidden by BUG-1216's agl comparison. For every matched NPC entry whose
// agl is known on both sides and whose horizontal/agl distance is within lim.pos('n'), ground radius is |pos| - agl.
struct TerrainDiff {
    int count = 0;
    float max_abs = 0.f;
    float signed_max = 0.f; // guest_ground - host_ground at the worst point
    float host_ground = 0.f, guest_ground = 0.f;
    uint32_t key = 0;
};
inline TerrainDiff terrain_diff(const Digest& host, const Digest& guest, const Limits& lim = {})
{
    TerrainDiff td;
    if (host.mode != guest.mode || host.world != guest.world)
        return td;
    std::map<uint32_t, const Entry*> g;
    for (auto& e : guest.entries)
        if (key_kind(e.key) == 'n' && entry_agl_known(e.agl))
            g[e.key] = &e;
    for (auto& he : host.entries) {
        if (key_kind(he.key) != 'n' || !entry_agl_known(he.agl))
            continue;
        auto it = g.find(he.key);
        if (it == g.end())
            continue;
        const Entry& ge = *it->second;
        float rh = std::sqrt(he.x * he.x + he.y * he.y + he.z * he.z);
        float rg = std::sqrt(ge.x * ge.x + ge.y * ge.y + ge.z * ge.z);
        if (rh < 1.f || rg < 1.f)
            continue;
        if (agl_dist(he, ge) > lim.pos('n'))
            continue;
        float hg = rh - he.agl, gg = rg - ge.agl;
        float d = gg - hg, ad = std::fabs(d);
        td.count++;
        if (ad > td.max_abs) {
            td.max_abs = ad;
            td.signed_max = d;
            td.host_ground = hg;
            td.guest_ground = gg;
            td.key = he.key;
        }
    }
    return td;
}

// BUG-0430: what tells a late guest from the normal lag of a changing value. fresh: the host's totals of the last
// moment before it asked (kLateAge, ~1 s: a guest one update behind a rising total matches one of them); a guest
// value matched only by an older recent one is late. steady: the band cells of the check before; a cell missing that
// was not in it came with the host's changing set. Null: nothing counts as late.
struct Late {
    const std::vector<std::pair<uint8_t, float>>* fresh = nullptr;
    const std::set<uint32_t>* steady = nullptr;
};

// BUG-1310 (host): a guest with its own wallet: the host's DNA in its digest becomes the wallet `own`, the guest's
// kTotalDna is that wallet's to compare (kTotalDnaOwn on both); without one the bar is not compared (the shared pool
// as before: an older guest's bar is not the party's)
inline void own_dna_view(Digest& host, Digest& guest, bool has_own, float own)
{
    for (size_t i = 0; i < host.totals.size();) {
        auto& t = host.totals[i];
        if (has_own && t.first == kTotalDna)
            t = {kTotalDnaOwn, own};
        if (!has_own && t.first == kTotalBar) {
            host.totals.erase(host.totals.begin() + (long)i);
            continue;
        }
        i++;
    }
    if (has_own)
        for (auto& t : guest.totals)
            if (t.first == kTotalDna)
                t.first = kTotalDnaOwn;
}

// host: its own digest against a guest's. `recent` (optional): totals the host had in the seconds
// before it asked (BUG-0379): a guest shows a shared total a moment after the host counted it (the
// host sends it, MSG_CELL_FOOD), and the host's digest is built a round trip after the guest's, so a
// guest value the host had a moment ago is no difference.
inline Compared compare(const Digest& host, const Digest& guest, const Limits& lim = {},
                        const std::vector<std::pair<uint8_t, float>>* recent = nullptr, const Late& late = {})
{
    auto had = [&](const std::vector<std::pair<uint8_t, float>>* v, uint8_t id, float gv) {
        return std::isfinite(gv) && v && std::any_of(v->begin(), v->end(), [&](const std::pair<uint8_t, float>& r) {
                   return r.first == id && std::isfinite(r.second) && std::fabs(r.second - gv) <= lim.total;
               });
    };
    Compared c;
    char b[160];
    if (host.mode != guest.mode || host.world != guest.world) {
        c.other_place = true;
        snprintf(b, sizeof b, "other place: host %08X/%08X, guest %08X/%08X", host.mode, host.world, guest.mode, guest.world);
        c.issues.push_back({"place", "place", "", 0, b});
        return c;
    }
    if (host.vote != guest.vote)
        c.issues.push_back({"vote", "vote", "", 0, std::string("vote: host ") + (host.vote ? "on" : "off") + ", guest " + (guest.vote ? "on" : "off")});
    else if (host.vote && host.vote_editor != guest.vote_editor) {
        snprintf(b, sizeof b, "vote editor: host %08X, guest %08X", host.vote_editor, guest.vote_editor);
        c.issues.push_back({"vote_editor", "vote", "", 0, b});
    }
    std::set<uint8_t> bad_total_ids;
    for (auto& [id, hv] : host.totals)
        for (auto& [gid, gv] : guest.totals)
            if (gid == id) {
                const bool bad_num = !std::isfinite(hv) || !std::isfinite(gv);
                if (!bad_num && std::fabs(hv - gv) <= lim.total)
                    continue;
                if (!bad_num && had(recent, id, gv)) {
                    if (late.fresh && !had(late.fresh, id, gv))
                        c.late_totals++; // the host left that value more than a moment ago: late (BUG-0430)
                    continue;
                }
                if (bad_num)
                    bad_total_ids.insert(id);
                snprintf(b, sizeof b, "%s: host %.1f, guest %.1f", total_name(id), hv, gv);
                c.issues.push_back({"total:" + std::to_string(id), "total", total_name(id),
                                    bad_num ? 0.f : std::fabs(hv - gv), b});
            }
    // BUG-1801 (CORE-14): never report OK when any total (even unmatched) is non-finite
    for (auto& [id, hv] : host.totals)
        if (!std::isfinite(hv) && bad_total_ids.insert(id).second) {
            snprintf(b, sizeof b, "%s: host %.1f (non-finite)", total_name(id), hv);
            c.issues.push_back({"total:" + std::to_string(id), "total", total_name(id), 0.f, b});
        }
    for (auto& [id, gv] : guest.totals)
        if (!std::isfinite(gv) && bad_total_ids.insert(id).second) {
            snprintf(b, sizeof b, "%s: guest %.1f (non-finite)", total_name(id), gv);
            c.issues.push_back({"total:" + std::to_string(id), "total", total_name(id), 0.f, b});
        }
    std::set<uint32_t> skip; // players out of the world on either side
    for (auto* d : {&host, &guest})
        for (uint8_t id : d->out)
            skip.insert(make_key('p', id));
    std::map<uint32_t, const Entry*> h, g;
    auto shown = [&](uint32_t k) {
        return !skip.count(k) && !(lim.no_place && (key_kind(k) == 'p' || key_kind(k) == 's'));
    };
    for (auto& e : host.entries)
        if (shown(e.key))
            h[e.key] = &e;
    for (auto& e : guest.entries)
        if (shown(e.key))
            g[e.key] = &e;
    const Entry* me = nullptr; // the guest's own creature (its own game)
    if (auto it = g.find(make_key('p', guest.self)); it != g.end())
        me = it->second;
    // the host cells a guest is sent at most: the nearest lim.cell_sent to it (BUG-0295)
    std::set<uint32_t> far_cells, band_cells; // band: past the sure part, within the sent part (BUG-0430)
    if (me) {
        std::vector<std::pair<float, uint32_t>> cd;
        for (auto& [k, he] : h)
            if (key_kind(k) == 'c')
                cd.push_back({dist(*he, *me), k});
        std::size_t sure = cd.size() > lim.cell_sent ? (std::size_t)((float)lim.cell_sent * std::min(1.f, std::max(0.f, lim.cell_sure)))
                                                     : cd.size();
        if (cd.size() > sure) {
            std::sort(cd.begin(), cd.end());
            std::size_t sent = std::min(cd.size(), (std::size_t)lim.cell_sent);
            for (std::size_t i = sure; i < cd.size(); i++) {
                far_cells.insert(cd[i].second);
                if (i < sent)
                    band_cells.insert(cd[i].second);
            }
            c.late_band = (int)band_cells.size();
            c.band = band_cells;
        }
    }
    for (auto& [k, he] : h) {
        auto it = g.find(k);
        char kind = key_kind(k);
        if (it == g.end()) {
            if (kind == 'n' && (!lim.npc_missing || !me || dist(*he, *me) > lim.npc_near))
                continue; // out of the guest's range: never sent to it
            if (kind == 'c' && me && (dist(*he, *me) > lim.cell_near || far_cells.count(k))) {
                if (dist(*he, *me) <= lim.cell_near && band_cells.count(k) && late.steady && late.steady->count(k))
                    c.late_cells++; // sent, missing, in the band since the check before (BUG-0430)
                continue; // around another player or past the nearest 900: not sent to this guest (BUG-0298)
            }
            c.issues.push_back({"missing:" + key_text(k), "missing", key_text(k), 0, ""});
            continue;
        }
        c.objects++;
        float d = lim.npc_agl && kind == 'n' ? agl_dist(*he, *it->second) : dist(*he, *it->second);
        if (d > lim.pos(kind) + lim.slack_of(k))
            c.issues.push_back({"pos:" + key_text(k), "pos", key_text(k), d, ""});
    }
    for (auto& [k, ge] : g)
        if (!h.count(k))
            c.issues.push_back({"extra:" + key_text(k), "extra", key_text(k), 0, ""});
    return c;
}

// the differences of `second` that were already there at `first` (a lasting difference)
inline std::vector<Issue> persistent(const std::vector<Issue>& first, const std::vector<Issue>& second)
{
    std::set<std::string> ids;
    for (auto& i : first)
        ids.insert(i.id);
    std::vector<Issue> out;
    for (auto& i : second)
        if (ids.count(i.id))
            out.push_back(i);
    return out;
}

// BUG-0547: a point of a body's own path (the host's ship, sampled every frame on the host)
struct PathPoint {
    double t;
    float x, y, z;
};
struct PathHit {
    float d = 1e30f; // the distance of the point from the path
    float lag = 0;   // how long ago (s) the path passed nearest to it
};
// how far `p` is from the polyline of `path` (oldest first) over its points newer than `since`, and
// when the path was nearest. A copy drawn on another game a moment late lies on this path (behind
// the newest point), whatever the body's speed did in that moment: a ship that slowed down or
// turned is far from where its speed at the read says, but near its path.
inline PathHit path_distance(const std::deque<PathPoint>& path, float px, float py, float pz, double since)
{
    PathHit h;
    if (path.empty())
        return h;
    double now = path.back().t;
    auto at = [&](const PathPoint& a, const PathPoint& b) {
        float vx = b.x - a.x, vy = b.y - a.y, vz = b.z - a.z;
        float wx = px - a.x, wy = py - a.y, wz = pz - a.z;
        float ll = vx * vx + vy * vy + vz * vz;
        float u = ll > 1e-9f ? std::max(0.f, std::min(1.f, (wx * vx + wy * vy + wz * vz) / ll)) : 0.f;
        float dx = wx - u * vx, dy = wy - u * vy, dz = wz - u * vz;
        float d = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (d < h.d) {
            h.d = d;
            h.lag = (float)(now - (a.t + u * (b.t - a.t)));
        }
    };
    size_t i = path.size();
    while (i > 0 && path[i - 1].t >= since)
        i--;
    if (i == path.size()) { // no point in the window: the newest one
        at(path.back(), path.back());
        return h;
    }
    if (i > 0)
        i--; // the segment into the window
    for (size_t k = i; k + 1 < path.size(); k++)
        at(path[k], path[k + 1]);
    if (path.size() - i == 1)
        at(path.back(), path.back());
    return h;
}

// one line: "c: 3 missing on the guest (c12 c40 c41), n: 1 extra on the guest (n7), p1 23.5 apart, dna: host 120.0, guest 95.0"
inline std::string describe(const std::vector<Issue>& v, size_t max_keys = 6)
{
    std::string s;
    auto add = [&](const std::string& t) { s += (s.empty() ? "" : ", ") + t; };
    for (auto& i : v)
        if (!i.text.empty())
            add(i.text);
    // grouped by category and kind
    for (const char* cat : {"missing", "extra", "pos"}) {
        std::map<char, std::vector<const Issue*>> by;
        for (auto& i : v)
            if (i.cat == cat)
                by[i.key.empty() ? '?' : i.key[0]].push_back(&i);
        for (auto& [kind, list] : by) {
            std::string t = std::string(1, kind) + ": " + std::to_string(list.size()) + " " +
                            (std::string(cat) == "missing" ? "missing on the guest" : std::string(cat) == "extra" ? "extra on the guest" : "apart") + " (";
            if (std::string(cat) == "pos")
                std::sort(list.begin(), list.end(), [](const Issue* a, const Issue* b) { return a->value > b->value; });
            for (size_t k = 0; k < list.size() && k < max_keys; k++) {
                t += (k ? " " : "") + list[k]->key;
                if (std::string(cat) == "pos") {
                    char b[24];
                    snprintf(b, sizeof b, " %.1f", list[k]->value);
                    t += b;
                }
            }
            if (list.size() > max_keys)
                t += " +" + std::to_string(list.size() - max_keys);
            add(t + ")");
        }
    }
    return s;
}

// "p 2, n 34, c 0" of a digest
inline std::string counts(const Digest& d)
{
    std::map<char, int> n;
    for (auto& e : d.entries)
        n[key_kind(e.key)]++;
    std::string s;
    for (auto& [k, c] : n)
        s += (s.empty() ? "" : " ") + std::string(1, k) + std::to_string(c);
    return s.empty() ? "nothing" : s;
}

enum Result : uint8_t { kResOk = 0, kResDiffers = 1, kResMismatch = 2, kResOtherPlace = 3 };

struct ResultMsg {
    uint32_t seq = 0;
    uint8_t state = kResOk;
    uint16_t objects = 0;
    std::string text;
    void write(Writer& w) const { w.u8(kResult); w.u32(seq); w.u8(state); w.u16(objects); w.str16(text); }
    bool read(Reader& r) { seq = r.u32(); state = r.u8(); objects = r.u16(); text = r.str16(); return r.ok(); }
};

} // namespace net::diag
