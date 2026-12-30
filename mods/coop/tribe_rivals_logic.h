// Portable Tribe Rivals logic (WP-R4 of 0.8.0, BUG-1548, docs/11-rivals.md 11.3.3, 11.4-11.9).
// No Windows or SporeKit dependencies so native Linux ASan/UBSan unit tests cover all rules and wire payloads.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "i18n.h"
#include "net/buffer.h"
#include "player_store.h"
#include "rivals_logic.h"

namespace tribe_rivals {

constexpr uint8_t kNoOwner = 0xFE;
constexpr int32_t kInfluenceMusicGain = 15;
constexpr int32_t kInfluenceGiftGain = 10;
constexpr int32_t kDefaultRaidFoodSteal = 15;
constexpr float kMainHutFloorRatio = 0.10f;
constexpr float kMainHutMinHp = 1.0f;
constexpr int kMinToolKind = 1;
constexpr int kMaxToolKind = 9;
constexpr uint8_t kMaxWireTribes = 32;

// ---------------- R2: Base distance site picker & BUG-1580 persisted assignment ----------------
struct TribeSite {
    uint32_t pol = 0;
    float x = 0.0f, y = 0.0f, z = 0.0f;
    bool is_host = false;
    bool conquered = false;
    bool taken = false;
    bool has_live_hut = true;
    float hut_hp = 100.0f;
    int population = 0;
};

inline bool is_eligible_rival_tribe(const TribeSite& s)
{
    return !s.is_host && !s.conquered && !s.taken && s.has_live_hut && std::isfinite(s.hut_hp) && s.hut_hp > 0.0f;
}

inline float dist3(float ax, float ay, float az, float bx, float by, float bz)
{
    float dx = ax - bx, dy = ay - by, dz = az - bz;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

// Matches a persisted guest tribe assignment by political ID first, then by nearest eligible site within max_dist.
// Strictly rejects conquered, dead-hut, host, or already-taken tribes (BUG-1580).
inline int match_persisted_tribe(const std::vector<TribeSite>& sites, uint32_t stored_pol, float x, float y, float z,
                                 float max_dist = 45.0f)
{
    if (stored_pol != 0) {
        for (int i = 0; i < (int)sites.size(); i++) {
            if (sites[i].pol == stored_pol && is_eligible_rival_tribe(sites[i]))
                return i;
        }
    }
    int best = -1;
    float bd = max_dist;
    for (int i = 0; i < (int)sites.size(); i++) {
        if (!is_eligible_rival_tribe(sites[i]))
            continue;
        float d = dist3(sites[i].x, sites[i].y, sites[i].z, x, y, z);
        if (d < bd) {
            bd = d;
            best = i;
        }
    }
    return best;
}

// Strict weak ordering distance key (quantized to integer millimeters so nearly-equal candidates
// never form an intransitive comparator cycle in std::sort across input permutations).
inline int64_t dist_key_mm(float d)
{
    if (!std::isfinite(d))
        return 0x7FFFFFFFFFFFFFFFLL;
    double c = std::clamp<double>((double)d, -1e12, 1e12);
    return (int64_t)std::llround(c * 1000.0);
}

inline int tribe_pop_cap(uint32_t hut_tier);

// Picks an available NPC cTribe site at the requested base distance from the host's village.
// Returns index into `sites`, or -1 if no eligible NPC tribe exists.
inline int pick_rival_tribe(const std::vector<TribeSite>& sites, float host_x, float host_y, float host_z,
                            rivals::BaseDistance dist)
{
    struct Cand {
        int idx;
        int64_t dq;
        uint32_t pol;
    };
    std::vector<Cand> cands;
    cands.reserve(sites.size());
    for (int i = 0; i < (int)sites.size(); i++) {
        const auto& s = sites[i];
        if (!is_eligible_rival_tribe(s))
            continue;
        cands.push_back({i, dist_key_mm(dist3(s.x, s.y, s.z, host_x, host_y, host_z)), s.pol});
    }
    if (cands.empty())
        return -1;
    // Only fresh assignments reset the hut. Preserve distance ordering among villages
    // that fit the new cap, and keep the old fallback if no such village exists.
    auto fits = [&](const Cand& c) {
        int pop = sites[c.idx].population;
        return pop > 0 && pop <= tribe_pop_cap(0);
    };
    if (std::any_of(cands.begin(), cands.end(), fits))
        std::erase_if(cands, [&](const Cand& c) { return !fits(c); });
    std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) {
        if (a.dq != b.dq)
            return a.dq < b.dq;
        return a.pol < b.pol;
    });
    if (dist == rivals::BaseDistance::Near)
        return cands.front().idx;
    if (dist == rivals::BaseDistance::Far)
        return cands.back().idx;
    return cands[cands.size() / 2].idx;
}

// RTS-03: Persisted player_key -> tribe reservation so a newcomer reusing a freed player_id
// cannot steal an offline player's tribe and disconnected tribes stay excluded from NPC lists.
struct StoredTribeClaim {
    std::string key;
    uint32_t pol = 0;
    float x = 0.0f, y = 0.0f, z = 0.0f;
};

inline bool stored_claim_matches_tribe(const StoredTribeClaim& sa, uint32_t pol, float x, float y, float z,
                                       float max_dist = 45.0f)
{
    if (sa.pol != 0 && pol != 0 && sa.pol == pol)
        return true;
    if (std::isfinite(sa.x) && std::isfinite(sa.y) && std::isfinite(sa.z) &&
        std::isfinite(x) && std::isfinite(y) && std::isfinite(z) &&
        (sa.x != 0.0f || sa.y != 0.0f || sa.z != 0.0f) &&
        dist3(sa.x, sa.y, sa.z, x, y, z) < max_dist)
        return true;
    return false;
}

inline bool is_tribe_reserved_for_other(const TribeSite& s, const std::vector<StoredTribeClaim>& claims,
                                        const std::string& requester_key, float max_dist = 45.0f)
{
    for (const auto& sa : claims) {
        if (sa.key.empty() || sa.key == requester_key)
            continue;
        if (stored_claim_matches_tribe(sa, s.pol, s.x, s.y, s.z, max_dist))
            return true;
    }
    return false;
}

inline bool is_tribe_reserved_any(uint32_t pol, float x, float y, float z,
                                  const std::vector<StoredTribeClaim>& claims, float max_dist = 45.0f)
{
    for (const auto& sa : claims) {
        if (sa.key.empty())
            continue;
        if (stored_claim_matches_tribe(sa, pol, x, y, z, max_dist))
            return true;
    }
    return false;
}

struct VillagePickResult {
    int site_index = -1;
    bool reclaimed = false;
    bool waiting = false;
    bool reserved_blocked = false;
};

// BUG-2173: Resolve a guest's village assignment while keeping offline reservations effective even after
// the automatic formation budget runs out. Reclaims the requester's persisted village first; otherwise picks
// strictly from unreserved eligible sites and reports waiting=true when no free village remains.
inline VillagePickResult select_guest_tribe_site(const std::vector<TribeSite>& sites,
                                                 const std::vector<StoredTribeClaim>& claims,
                                                 const std::string& pkey, float host_x, float host_y, float host_z,
                                                 rivals::BaseDistance dist)
{
    VillagePickResult res;
    if (!pkey.empty()) {
        for (const auto& sa : claims) {
            if (sa.key == pkey) {
                int midx = match_persisted_tribe(sites, sa.pol, sa.x, sa.y, sa.z);
                if (midx >= 0 && midx < (int)sites.size()) {
                    res.site_index = midx;
                    res.reclaimed = true;
                    return res;
                }
            }
        }
    }
    std::vector<TribeSite> unreserved = sites;
    for (auto& s : unreserved) {
        if (is_eligible_rival_tribe(s) && is_tribe_reserved_for_other(s, claims, pkey)) {
            s.taken = true;
            res.reserved_blocked = true;
        }
    }
    int idx = pick_rival_tribe(unreserved, host_x, host_y, host_z, dist);
    if (idx >= 0 && idx < (int)sites.size()) {
        res.site_index = idx;
        return res;
    }
    res.waiting = true;
    return res;
}

// BUG-2168: Check whether `pkey` currently has a persisted claim matching an eligible site in `sites`.
inline int find_eligible_persisted_tribe(const std::vector<TribeSite>& sites,
                                         const std::vector<StoredTribeClaim>& claims, const std::string& pkey)
{
    if (pkey.empty())
        return -1;
    for (const auto& sa : claims) {
        if (sa.key == pkey) {
            int midx = match_persisted_tribe(sites, sa.pol, sa.x, sa.y, sa.z);
            if (midx >= 0 && midx < (int)sites.size())
                return midx;
        }
    }
    return -1;
}

// BUG-2168: Resolve Tribe Rivals village claim adoption in a single canonical pass regardless of row order.
// When `from` has a claim, `from`'s village takes precedence over any provisional claim of `to`, leaving
// exactly one claim for `to` (and removing all claims for `from`). When `from` has no village claim,
// `to`'s existing claim is left untouched. Returns true iff a claim for `from` was transferred to `to`.
inline bool adopt_stored_tribe_claims(std::vector<StoredTribeClaim>& claims, const std::string& from,
                                      const std::string& to, StoredTribeClaim* adopted_out = nullptr)
{
    if (from.empty() || to.empty() || from == to)
        return false;
    bool found_src = false;
    StoredTribeClaim src_claim{};
    for (const auto& sa : claims) {
        if (sa.key == from) {
            src_claim = sa;
            src_claim.key = to;
            found_src = true;
            break;
        }
    }
    if (!found_src)
        return false;
    std::vector<StoredTribeClaim> next;
    next.reserve(claims.size());
    bool inserted = false;
    for (const auto& sa : claims) {
        if (sa.key == from || sa.key == to) {
            if (!inserted) {
                next.push_back(src_claim);
                inserted = true;
            }
            continue;
        }
        next.push_back(sa);
    }
    if (!inserted)
        next.push_back(src_claim);
    claims = std::move(next);
    if (adopted_out)
        *adopted_out = src_claim;
    return true;
}

inline void decode_stored_tribe_claims(const pstore::Record& rec, std::vector<StoredTribeClaim>& out)
{
    out.clear();
    if (rec.ver != 1 && rec.ver != 2)
        return;
    pstore::In in(rec.data);
    uint8_t n = in.u8();
    for (uint8_t i = 0; i < n && in.ok; i++) {
        StoredTribeClaim sa;
        sa.key = in.str();
        sa.pol = (rec.ver >= 2) ? in.u32() : 0u;
        sa.x = in.f32();
        sa.y = in.f32();
        sa.z = in.f32();
        if (in.ok && !sa.key.empty())
            out.push_back(std::move(sa));
    }
}

inline std::vector<uint8_t> encode_stored_tribe_claims(const std::vector<StoredTribeClaim>& claims,
                                                       std::vector<std::string>* owners_out = nullptr)
{
    if (owners_out)
        owners_out->clear();
    pstore::Out o;
    uint8_t n = (uint8_t)std::min<size_t>(claims.size(), 32);
    o.u8(n);
    for (uint8_t i = 0; i < n; i++) {
        const auto& sa = claims[i];
        o.str(sa.key);
        o.u32(sa.pol);
        o.f32(sa.x);
        o.f32(sa.y);
        o.f32(sa.z);
        if (owners_out)
            owners_out->push_back(sa.key);
    }
    return o.d;
}

// ---------------- R4: Per-player NPC tribe relations ----------------
enum class NpcRel : uint8_t {
    Hostile = 0,
    Annoyed = 1,
    Neutral = 2,
    Friendly = 3,
    Allied = 4,
    Conquered = 5,
};

inline const char* npc_rel_name(NpcRel r)
{
    switch (r) {
    case NpcRel::Hostile: return "Hostile";
    case NpcRel::Annoyed: return "Annoyed";
    case NpcRel::Neutral: return "Neutral";
    case NpcRel::Friendly: return "Friendly";
    case NpcRel::Allied: return "Allied";
    case NpcRel::Conquered: return "Conquered";
    default: return "Neutral";
    }
}

inline bool is_subjugated(NpcRel r) { return r == NpcRel::Allied || r == NpcRel::Conquered; }

// Maps discrete NpcRel (0..4) to a representative game relationship float using the live
// cRelationshipManager thresholds (mgr+0x10..+0x1C: t0 <= hostile, t1 <= annoyed, t2 <= neutral, t3 <= friendly).
inline float rel_target_float(NpcRel r, float t0, float t1, float t2, float t3)
{
    float span = std::max(0.5f, (t3 - t0) * 0.25f);
    switch (r) {
    case NpcRel::Hostile: return t0 - span;
    case NpcRel::Annoyed: return (t0 + t1) * 0.5f;
    case NpcRel::Neutral: return (t1 + t2) * 0.5f;
    case NpcRel::Friendly: return (t2 + t3) * 0.5f;
    case NpcRel::Allied: return t3 + span;
    case NpcRel::Conquered: return t0 - span;
    default: return (t1 + t2) * 0.5f;
    }
}

inline NpcRel rel_from_game_level(int level, bool conquered)
{
    if (conquered)
        return NpcRel::Conquered;
    if (level <= 0)
        return NpcRel::Hostile;
    if (level == 1)
        return NpcRel::Annoyed;
    if (level == 2)
        return NpcRel::Neutral;
    if (level == 3)
        return NpcRel::Friendly;
    return NpcRel::Allied;
}

struct NpcRelations {
    // player_id (0..3) -> (npc_pol -> NpcRel)
    std::map<uint32_t, NpcRel> per_player[rivals::kMaxPlayers];
    // H2-3: stashed per-player relations keyed by stable player key while disconnected
    std::map<std::string, std::map<uint32_t, NpcRel>> offline_by_key;
    // BUG-2152: pre-existing conquered ruins whose conqueror is unknown (e.g. legacy saves);
    // never credited to any player or awarded Chronicle points, yet excluded from living/free NPCs.
    std::set<uint32_t> unowned_conquered;

    void clear()
    {
        for (int i = 0; i < rivals::kMaxPlayers; i++)
            per_player[i].clear();
        offline_by_key.clear();
        unowned_conquered.clear();
    }

    void forget_npc(uint32_t npc_pol)
    {
        for (int i = 0; i < rivals::kMaxPlayers; i++)
            per_player[i].erase(npc_pol);
        for (auto& [k, m] : offline_by_key) {
            (void)k;
            m.erase(npc_pol);
        }
        unowned_conquered.erase(npc_pol);
    }

    void stash_player(uint8_t pid, const std::string& pkey)
    {
        if (!rivals::valid_player(pid))
            return;
        if (!pkey.empty() && !per_player[pid].empty())
            offline_by_key[pkey] = per_player[pid];
        per_player[pid].clear();
    }

    bool restore_player(uint8_t pid, const std::string& pkey)
    {
        if (!rivals::valid_player(pid) || pkey.empty())
            return false;
        auto it = offline_by_key.find(pkey);
        if (it == offline_by_key.end())
            return false;
        if (per_player[pid].empty()) {
            per_player[pid] = std::move(it->second);
        } else {
            for (const auto& [npc_pol, rel] : it->second) {
                auto cur = per_player[pid].find(npc_pol);
                if (cur == per_player[pid].end() || rel == NpcRel::Conquered || cur->second != NpcRel::Conquered)
                    per_player[pid][npc_pol] = rel;
            }
        }
        offline_by_key.erase(it);
        return true;
    }

    void adopt_key(const std::string& from, const std::string& to)
    {
        if (from.empty() || to.empty() || from == to)
            return;
        auto it = offline_by_key.find(from);
        if (it == offline_by_key.end())
            return;
        auto& dst = offline_by_key[to];
        if (dst.empty()) {
            dst = std::move(it->second);
        } else {
            for (const auto& [npc_pol, rel] : it->second) {
                auto cur = dst.find(npc_pol);
                if (cur == dst.end() || rel == NpcRel::Conquered || cur->second != NpcRel::Conquered)
                    dst[npc_pol] = rel;
            }
        }
        offline_by_key.erase(it);
    }

    bool is_offline_conquered(uint32_t npc_pol) const
    {
        if (npc_pol == 0)
            return false;
        for (const auto& [k, m] : offline_by_key) {
            (void)k;
            auto it = m.find(npc_pol);
            if (it != m.end() && it->second == NpcRel::Conquered)
                return true;
        }
        return false;
    }

    bool is_conquered_by_any(uint32_t npc_pol) const
    {
        if (npc_pol == 0)
            return false;
        if (unowned_conquered.count(npc_pol) != 0)
            return true;
        for (int p = 0; p < rivals::kMaxPlayers; p++)
            if (get((uint8_t)p, npc_pol) == NpcRel::Conquered)
                return true;
        return is_offline_conquered(npc_pol);
    }

    NpcRel get(uint8_t pid, uint32_t npc_pol) const
    {
        if (!rivals::valid_player(pid))
            return NpcRel::Neutral;
        auto it = per_player[pid].find(npc_pol);
        return it == per_player[pid].end() ? NpcRel::Neutral : it->second;
    }

    void set(uint8_t pid, uint32_t npc_pol, NpcRel r)
    {
        if (!rivals::valid_player(pid) || npc_pol == 0)
            return;
        per_player[pid][npc_pol] = r;
    }

    // Influence: TurnAgainst -> moves rival's relation 1 step toward Hostile.
    // Returns false if already Hostile or Conquered (refund influence).
    bool step_down(uint8_t rival_pid, uint32_t npc_pol)
    {
        if (!rivals::valid_player(rival_pid) || npc_pol == 0)
            return false;
        NpcRel cur = get(rival_pid, npc_pol);
        if (cur == NpcRel::Hostile || cur == NpcRel::Conquered)
            return false;
        set(rival_pid, npc_pol, (NpcRel)((uint8_t)cur - 1));
        return true;
    }

    // Influence: SmoothOver -> moves actor's relation 1 step toward Allied.
    // Returns false if already Allied or Conquered (refund influence).
    bool step_up(uint8_t actor_pid, uint32_t npc_pol)
    {
        if (!rivals::valid_player(actor_pid) || npc_pol == 0)
            return false;
        NpcRel cur = get(actor_pid, npc_pol);
        if (cur == NpcRel::Allied || cur == NpcRel::Conquered)
            return false;
        set(actor_pid, npc_pol, (NpcRel)((uint8_t)cur + 1));
        return true;
    }

    void mark_conquered(uint8_t conqueror_pid, uint32_t npc_pol)
    {
        if (!rivals::valid_player(conqueror_pid) || npc_pol == 0)
            return;
        // BUG-1776 (TRIBE-04): Clear all non-conqueror players' (online and offline) relations for this dead NPC
        // so an allied rival cannot double-count a conquered NPC toward the win threshold or see it in F9 Influence.
        for (int p = 0; p < rivals::kMaxPlayers; p++) {
            if ((uint8_t)p != conqueror_pid)
                per_player[p].erase(npc_pol);
        }
        for (auto& [k, m] : offline_by_key) {
            (void)k;
            m.erase(npc_pol);
        }
        unowned_conquered.erase(npc_pol);
        set(conqueror_pid, npc_pol, NpcRel::Conquered);
    }

    void mark_offline_conquered(const std::string& pkey, uint32_t npc_pol)
    {
        if (pkey.empty() || npc_pol == 0)
            return;
        for (int p = 0; p < rivals::kMaxPlayers; p++)
            per_player[p].erase(npc_pol);
        for (auto& [k, m] : offline_by_key) {
            if (k != pkey)
                m.erase(npc_pol);
        }
        unowned_conquered.erase(npc_pol);
        offline_by_key[pkey][npc_pol] = NpcRel::Conquered;
    }

    void mark_unowned_conquered(uint32_t npc_pol)
    {
        if (npc_pol == 0 || is_conquered_by_any(npc_pol))
            return;
        for (int p = 0; p < rivals::kMaxPlayers; p++)
            per_player[p].erase(npc_pol);
        for (auto& [k, m] : offline_by_key) {
            (void)k;
            m.erase(npc_pol);
        }
        unowned_conquered.insert(npc_pol);
    }
};

// BUG-2152: Persisted Tribe Rivals conquest ownership and claimed Chronicle NPC award identity
// ("tribe.rivals.progress" v1), plus conservative initial-scan classification for legacy unowned ruins.
constexpr const char* kTribeProgressRecord = "tribe.rivals.progress";
constexpr uint16_t kTribeProgressVer = 1;
constexpr size_t kMaxPersistedConquests = 128;
constexpr size_t kMaxPersistedNpcAwards = 512;

struct StoredNpcConquest {
    std::string key;
    uint32_t npc_pol = 0;
};

struct StoredNpcAward {
    std::string key;
    uint32_t npc_pol = 0;
};

struct StoredTribeProgress {
    std::vector<StoredNpcConquest> conquests;
    std::vector<StoredNpcAward> awards;

    bool empty() const { return conquests.empty() && awards.empty(); }
};

inline bool is_persistable_tribe_owner_key(const std::string& k)
{
    return !k.empty() && !k.starts_with("slot:");
}

inline std::vector<uint8_t> encode_stored_tribe_progress(const StoredTribeProgress& prog,
                                                         std::vector<std::string>* owners_out = nullptr)
{
    std::map<uint32_t, std::string> conq_map;
    for (const auto& c : prog.conquests) {
        if (is_persistable_tribe_owner_key(c.key) && c.npc_pol != 0 && conq_map.size() < kMaxPersistedConquests)
            conq_map.try_emplace(c.npc_pol, c.key);
    }
    std::set<std::pair<std::string, uint32_t>> award_set;
    for (const auto& a : prog.awards) {
        if (is_persistable_tribe_owner_key(a.key) && a.npc_pol != 0 && award_set.size() < kMaxPersistedNpcAwards)
            award_set.insert({a.key, a.npc_pol});
    }
    pstore::Out o;
    o.u16((uint16_t)conq_map.size());
    for (const auto& [pol, key] : conq_map) {
        o.str(key);
        o.u32(pol);
        if (owners_out && key != "host")
            owners_out->push_back(key);
    }
    o.u16((uint16_t)award_set.size());
    for (const auto& [key, pol] : award_set) {
        o.str(key);
        o.u32(pol);
        if (owners_out && key != "host")
            owners_out->push_back(key);
    }
    return o.d;
}

inline bool decode_stored_tribe_progress(const pstore::Record& rec, StoredTribeProgress& out)
{
    out = {};
    if (rec.ver != kTribeProgressVer)
        return false;
    pstore::In in(rec.data);
    uint16_t nc = in.u16();
    if (!in.ok || nc > kMaxPersistedConquests)
        return false;
    std::set<uint32_t> seen_conq;
    out.conquests.reserve(nc);
    for (uint16_t i = 0; i < nc; i++) {
        std::string key = in.str();
        uint32_t pol = in.u32();
        if (!in.ok) {
            out = {};
            return false;
        }
        if (is_persistable_tribe_owner_key(key) && pol != 0 && seen_conq.insert(pol).second)
            out.conquests.push_back({std::move(key), pol});
    }
    uint16_t na = in.u16();
    if (!in.ok || na > kMaxPersistedNpcAwards) {
        out = {};
        return false;
    }
    std::set<std::pair<std::string, uint32_t>> seen_awards;
    out.awards.reserve(na);
    for (uint16_t i = 0; i < na; i++) {
        std::string key = in.str();
        uint32_t pol = in.u32();
        if (!in.ok) {
            out = {};
            return false;
        }
        if (is_persistable_tribe_owner_key(key) && pol != 0 && seen_awards.insert({key, pol}).second)
            out.awards.push_back({std::move(key), pol});
    }
    if (!in.end()) {
        out = {};
        return false;
    }
    return true;
}

inline bool adopt_stored_tribe_progress(StoredTribeProgress& prog, const std::string& from, const std::string& to)
{
    if (from.empty() || to.empty() || from == to)
        return false;
    bool changed = false;
    for (auto& c : prog.conquests) {
        if (c.key == from) {
            c.key = to;
            changed = true;
        }
    }
    std::vector<StoredNpcAward> next_awards;
    next_awards.reserve(prog.awards.size());
    std::set<std::pair<std::string, uint32_t>> seen;
    for (auto a : prog.awards) {
        if (a.key == from) {
            a.key = to;
            changed = true;
        }
        if (seen.insert({a.key, a.npc_pol}).second)
            next_awards.push_back(std::move(a));
    }
    if (changed)
        prog.awards = std::move(next_awards);
    return changed;
}

inline StoredTribeProgress collect_stored_tribe_progress(const NpcRelations& rels,
                                                         const std::string (&slot_keys)[rivals::kMaxPlayers],
                                                         const bool (&withhold_live)[rivals::kMaxPlayers],
                                                         const std::set<std::pair<std::string, uint32_t>>& awarded)
{
    StoredTribeProgress prog;
    std::map<uint32_t, std::string> by_pol;
    const std::string host_key = is_persistable_tribe_owner_key(slot_keys[0]) ? slot_keys[0] : std::string("host");
    for (const auto& [np, rel] : rels.per_player[0]) {
        if (np != 0 && rel == NpcRel::Conquered)
            by_pol[np] = host_key;
    }
    for (int p = 1; p < rivals::kMaxPlayers; p++) {
        if (withhold_live[p] || !is_persistable_tribe_owner_key(slot_keys[p]))
            continue;
        for (const auto& [np, rel] : rels.per_player[p]) {
            if (np != 0 && rel == NpcRel::Conquered)
                by_pol[np] = slot_keys[p];
        }
    }
    for (const auto& [okey, rmap] : rels.offline_by_key) {
        if (!is_persistable_tribe_owner_key(okey))
            continue;
        for (const auto& [np, rel] : rmap) {
            if (np != 0 && rel == NpcRel::Conquered)
                by_pol.try_emplace(np, okey);
        }
    }
    prog.conquests.reserve(by_pol.size());
    for (const auto& [np, key] : by_pol)
        prog.conquests.push_back({key, np});
    prog.awards.reserve(awarded.size());
    for (const auto& [key, np] : awarded) {
        if (is_persistable_tribe_owner_key(key) && np != 0)
            prog.awards.push_back({key, np});
    }
    return prog;
}

inline void restore_stored_tribe_progress(const StoredTribeProgress& prog, NpcRelations& rels,
                                          const std::string (&slot_keys)[rivals::kMaxPlayers],
                                          const bool (&withhold_live)[rivals::kMaxPlayers],
                                          std::set<std::pair<std::string, uint32_t>>& awarded,
                                          std::set<uint32_t>* restored_conquests_out = nullptr)
{
    const std::string host_key = is_persistable_tribe_owner_key(slot_keys[0]) ? slot_keys[0] : std::string("host");
    for (const auto& c : prog.conquests) {
        if (!is_persistable_tribe_owner_key(c.key) || c.npc_pol == 0)
            continue;
        if (c.key == "host" || c.key == host_key) {
            rels.mark_conquered(0, c.npc_pol);
        } else {
            int live_slot = -1;
            for (int p = 1; p < rivals::kMaxPlayers; p++) {
                if (!withhold_live[p] && !slot_keys[p].empty() && slot_keys[p] == c.key) {
                    live_slot = p;
                    break;
                }
            }
            if (live_slot >= 1)
                rels.mark_conquered((uint8_t)live_slot, c.npc_pol);
            else
                rels.mark_offline_conquered(c.key, c.npc_pol);
        }
        if (restored_conquests_out)
            restored_conquests_out->insert(c.npc_pol);
    }
    for (const auto& a : prog.awards) {
        if (is_persistable_tribe_owner_key(a.key) && a.npc_pol != 0)
            awarded.insert({a.key, a.npc_pol});
    }
}

enum class ConqueredScanAction : uint8_t {
    AlreadyTracked = 0, // already owned (online or offline) or marked unowned ruin
    CreditHost = 1,     // previously observed alive in this session; fallback credit to host 0
    MarkUnownedRuin = 2 // already conquered on initial scan with no persisted owner (legacy save)
};

inline ConqueredScanAction classify_conquered_npc_scan(uint32_t npc_pol, const NpcRelations& rels,
                                                       bool was_known_living)
{
    if (npc_pol == 0 || rels.is_conquered_by_any(npc_pol))
        return ConqueredScanAction::AlreadyTracked;
    return was_known_living ? ConqueredScanAction::CreditHost : ConqueredScanAction::MarkUnownedRuin;
}

// BUG-1776 (TRIBE-06): Decide whether a live cRelationshipManager level change should update tracked per-player
// NPC relations. Never overwrites Conquered; accepts direct ApplyRel updates and native drops/Allied promotions.
inline bool should_sync_npc_rel_level(NpcRel cur, NpcRel live, bool tribe_is_conquered, bool from_apply_rel)
{
    if (tribe_is_conquered || cur == NpcRel::Conquered || live == NpcRel::Conquered)
        return false;
    if (live == cur)
        return false;
    if (from_apply_rel)
        return true;
    return live == NpcRel::Allied || (uint8_t)live < (uint8_t)cur;
}

// ---------------- 11.3.3 & 11.5: Stage end (>50% NPC tribes) ----------------
struct StageTieMetrics {
    int32_t food[rivals::kMaxPlayers] = {};
    int32_t pop[rivals::kMaxPlayers] = {};
    // Earliest timestamp at which player reached their current subjugated count (smaller wins; >= 1e17 = none).
    double reached_at[rivals::kMaxPlayers] = {1e18, 1e18, 1e18, 1e18};
};

struct SubjugationEval {
    uint8_t subjugated[rivals::kMaxPlayers] = {};
    uint8_t allied[rivals::kMaxPlayers] = {};
    uint8_t conquered[rivals::kMaxPlayers] = {};
    int total_npc = 0;
    int free_npc = 0;
    int win_needed = 1;
    uint8_t winner = 255; // 255 = no winner yet
};

inline SubjugationEval evaluate_stage_end(const std::vector<uint32_t>& npc_pols,
                                          const bool present[rivals::kMaxPlayers], const NpcRelations& rels,
                                          const StageTieMetrics* tie = nullptr, int min_npcs = 2)
{
    SubjugationEval ev;
    ev.total_npc = (int)npc_pols.size();
    const int eff_min = std::max(1, min_npcs);
    const int eff_total = std::max(ev.total_npc, eff_min);
    ev.win_needed = eff_total / 2 + 1;
    if (ev.total_npc <= 0)
        return ev;
    ev.free_npc = 0;
    for (uint32_t npc : npc_pols) {
        // H12-C1, BUG-1776 (TRIBE-04) & BUG-1811 (GD-12): Dead ruins conquered by any player (online or offline)
        // can never be subjugated again and never count as Allied for another player.
        // Only permanently Conquered NPCs exhaust free_npc; reversible Allied NPCs remain contestable.
        bool conquered_by_any = rels.is_conquered_by_any(npc);
        for (int p = 0; p < rivals::kMaxPlayers; p++) {
            if (!present[p])
                continue;
            NpcRel r = rels.get((uint8_t)p, npc);
            if (r == NpcRel::Allied && !conquered_by_any) {
                ev.allied[p]++;
                ev.subjugated[p]++;
            } else if (r == NpcRel::Conquered) {
                ev.conquered[p]++;
                ev.subjugated[p]++;
            }
        }
        if (!conquered_by_any)
            ev.free_npc++;
    }
    // GD-12: Never declare a premature stage winner while fewer than min_npcs exist on the planet.
    if (ev.total_npc < eff_min)
        return ev;

    // Fair tie-break: Subjugated -> Conquests -> Food -> Population -> earliest timestamp (NEVER slot 0 by default).
    auto cmp_cand = [&](int a, int b) -> int {
        if (ev.subjugated[a] != ev.subjugated[b])
            return ev.subjugated[a] > ev.subjugated[b] ? 1 : -1;
        if (ev.conquered[a] != ev.conquered[b])
            return ev.conquered[a] > ev.conquered[b] ? 1 : -1;
        if (tie) {
            if (tie->food[a] != tie->food[b])
                return tie->food[a] > tie->food[b] ? 1 : -1;
            if (tie->pop[a] != tie->pop[b])
                return tie->pop[a] > tie->pop[b] ? 1 : -1;
            double ta = tie->reached_at[a], tb = tie->reached_at[b];
            if (std::isfinite(ta) && std::isfinite(tb) && std::fabs(ta - tb) > 1e-6)
                return ta < tb ? 1 : -1;
        }
        return 0;
    };
    auto pick_unique = [&](const std::vector<int>& cands) -> uint8_t {
        int best = -1;
        bool tied = false;
        for (int p : cands) {
            if (best < 0) {
                best = p;
                tied = false;
                continue;
            }
            int c = cmp_cand(p, best);
            if (c > 0) {
                best = p;
                tied = false;
            } else if (c == 0) {
                tied = true;
            }
        }
        return (best >= 0 && !tied) ? (uint8_t)best : 255u;
    };

    // First check strictly >50% subjugated
    std::vector<int> maj;
    for (int p = 0; p < rivals::kMaxPlayers; p++)
        if (present[p] && ev.subjugated[p] >= ev.win_needed)
            maj.push_back(p);
    if (!maj.empty()) {
        ev.winner = pick_unique(maj);
        return ev;
    }
    // Irreversible exhaustion: all NPC tribes permanently conquered -> fair tie-break among present players
    if (ev.free_npc == 0) {
        std::vector<int> all_p;
        for (int p = 0; p < rivals::kMaxPlayers; p++)
            if (present[p])
                all_p.push_back(p);
        if (!all_p.empty())
            ev.winner = pick_unique(all_p);
    }
    return ev;
}

// ---------------- R7: War PvP, Main Village Inviolability & BUG-1571 / BUG-1811 (GD-10) Wipe Recovery ----------------
constexpr double kDefaultWipeRespawnDelay = 15.0;      // s: respawn delay after full tribe wipe
constexpr double kDefaultWipeImmunityDuration = 300.0; // s: 5-minute PvP shield after wipe / respawn
constexpr double kDefaultWipeAssignGraceSec = 10.0;    // BUG-1684: post-assignment / editor-return grace window
constexpr double kWipePvpHitWindowSec = 30.0;          // GD-10: rival damage required within 30s to earn PvP wipe shield
constexpr double kWipeDiminishWindowSec = 900.0;       // GD-10: 15-min window for diminishing repeat wipe shields
constexpr int32_t kWipeRecoveryMinFood = 15;           // food floor on respawn so babies can be bought right away
constexpr int32_t kRaidFoodFloor = 10;                 // war raids leave >= 10 food so defender cannot softlock
constexpr int kWipeRespawnAdults = 2;                  // chieftain + 1 villager on wipe recovery

struct PlayerWipeState {
    bool wiping = false;
    double wipe_at = 0.0;
    double immune_until = 0.0;
    double grace_until = 0.0;          // BUG-1684: suppress false wipe detection right after assignment / editor return
    double last_pvp_hit_at = -1e9;     // GD-10: last rival player damage timestamp on this tribe/villagers
    double last_shield_wipe_at = -1e9; // GD-10: last PvP wipe timestamp for 15-min diminishing window
    uint32_t wipes_count = 0;
    uint32_t recent_pvp_wipes = 0;     // GD-10: PvP wipes within 15 min (1 -> 300s, 2 -> 120s, 3 -> 60s, 4+ -> 0s)
    bool wipe_was_pvp = false;         // GD-10: whether active wipe qualified for PvP shield & KO timer reset
    double active_shield_dur = 0.0;    // GD-10: diminished shield duration computed for active wipe
};

inline void note_pvp_hit_on(PlayerWipeState& st, double now)
{
    if (std::isfinite(now) && now > st.last_pvp_hit_at)
        st.last_pvp_hit_at = now;
}

inline bool has_recent_pvp_hit(const PlayerWipeState& st, double now, double window_sec = kWipePvpHitWindowSec)
{
    return std::isfinite(now) && std::isfinite(st.last_pvp_hit_at) &&
           now >= st.last_pvp_hit_at && (now - st.last_pvp_hit_at) <= window_sec;
}

// GD-10: Diminishing wipe shield duration on repeat PvP wipes within 15 min: 300s -> 120s -> 60s -> 0s.
inline double diminished_wipe_shield(uint32_t recent_pvp_wipes, double base_duration = kDefaultWipeImmunityDuration)
{
    if (!std::isfinite(base_duration) || base_duration <= 0.0)
        return 0.0;
    if (recent_pvp_wipes <= 1)
        return base_duration;
    if (recent_pvp_wipes == 2)
        return base_duration * (120.0 / 300.0);
    if (recent_pvp_wipes == 3)
        return base_duration * (60.0 / 300.0);
    return 0.0;
}

// BUG-1684: Arm post-assignment / post-editor wipe grace window without shrinking an existing longer grace window.
inline void arm_wipe_grace(PlayerWipeState& st, double now, double grace_sec = kDefaultWipeAssignGraceSec)
{
    if (grace_sec <= 0.0)
        return;
    double until = now + grace_sec;
    if (until > st.grace_until)
        st.grace_until = until;
}

// BUG-1684: Keep Tribe Rivals runtime state alive while Host/Guest visits Tribal Outfitter or loads back into Tribe.
inline bool should_reset_runtime_on_inactive(bool active_now, bool was_active, bool in_editor_or_load,
                                             bool stage_is_rivals)
{
    if (active_now || !was_active)
        return false;
    if (in_editor_or_load && stage_is_rivals)
        return false;
    return true;
}

// BUG-1684: On kWorldChange caused by entering/exiting Tribal Outfitter on the same planet, preserve assignments,
// NPC relations, wipe state, and slot keys while clearing only stale live object pointers.
inline bool should_preserve_editor_world_change(bool was_active, bool in_editor_or_load, bool stage_is_rivals,
                                                uint32_t cur_world, uint32_t rivals_world)
{
    if (!was_active || !stage_is_rivals || !in_editor_or_load)
        return false;
    if (cur_world && rivals_world && cur_world != rivals_world)
        return false;
    return true;
}

struct WipeRecoveryDecision {
    bool started_wipe = false;
    bool do_respawn = false;
    bool cancelled_wipe = false;
    bool immunity_changed = false;
    bool immune_now = false;
    bool pvp_wipe = false;       // GD-10: true only when rival dealt PvP damage within last 30s
    bool reset_chief_ko = false; // GD-10: reset kTribeChiefKoTimerOff on respawn ONLY for PvP wipes
    double immune_remaining = 0.0;
};

inline bool is_player_immune(const PlayerWipeState& st, double now)
{
    return st.immune_until > 0.0 && now < st.immune_until;
}

inline double player_immune_remaining(const PlayerWipeState& st, double now)
{
    return is_player_immune(st, now) ? (st.immune_until - now) : 0.0;
}

// Clear a player's own PvP shield early if they intentionally attack a rival player or conquer an NPC while shielded.
inline bool break_immunity_on_attack(PlayerWipeState& st, double now)
{
    if (!is_player_immune(st, now))
        return false;
    st.immune_until = 0.0;
    return true;
}

// Pure host tick decision for a single player's tribe wipe recovery & PvP-only diminishing shield (BUG-1571 / GD-10).
inline WipeRecoveryDecision step_wipe_recovery(PlayerWipeState& st, bool fix_on, bool rivals_active, bool tribe_assigned,
                                               int live_members, double now,
                                               double respawn_delay = kDefaultWipeRespawnDelay,
                                               double immune_duration = kDefaultWipeImmunityDuration)
{
    WipeRecoveryDecision d;
    if (!fix_on || !rivals_active || !tribe_assigned)
        return d;
    bool was_immune = is_player_immune(st, now);
    if (st.immune_until > 0.0 && !was_immune) {
        st.immune_until = 0.0;
        d.immunity_changed = true;
    }
    if (live_members <= 0) {
        if (st.grace_until > 0.0 && now < st.grace_until) { // BUG-1684: wait out post-assignment / editor grace
            d.immune_now = is_player_immune(st, now);
            d.immune_remaining = player_immune_remaining(st, now);
            return d;
        }
        if (!st.wiping) {
            st.wiping = true;
            st.wipe_at = now;
            st.wipes_count++;
            // GD-10: Only grant PvP wipe shield when a rival dealt damage within the last 30s,
            // with diminishing duration on repeat wipes within 15 min (300s -> 120s -> 60s -> 0s).
            bool pvp = has_recent_pvp_hit(st, now);
            st.wipe_was_pvp = pvp;
            if (pvp) {
                if (now - st.last_shield_wipe_at > kWipeDiminishWindowSec)
                    st.recent_pvp_wipes = 0;
                st.recent_pvp_wipes++;
                st.last_shield_wipe_at = now;
                st.active_shield_dur = diminished_wipe_shield(st.recent_pvp_wipes, immune_duration);
                if (st.active_shield_dur > 0.0) {
                    double want = now + st.active_shield_dur;
                    if (want > st.immune_until) {
                        st.immune_until = want;
                        d.immunity_changed = true;
                    }
                }
            } else {
                st.active_shield_dur = 0.0;
            }
            d.started_wipe = true;
            d.pvp_wipe = pvp;
        } else if (now - st.wipe_at >= std::max(0.0, respawn_delay)) {
            st.wiping = false;
            d.pvp_wipe = st.wipe_was_pvp;
            d.reset_chief_ko = st.wipe_was_pvp;
            if (st.wipe_was_pvp && st.active_shield_dur > 0.0) {
                double want = now + st.active_shield_dur;
                if (want > st.immune_until) {
                    st.immune_until = want;
                    d.immunity_changed = true;
                }
            }
            d.do_respawn = true;
        }
    } else {
        // BUG-1698: Tribe is confirmed populated; clear post-assignment / editor-return grace so a
        // subsequent live-combat wipe immediately evaluates PvP shield eligibility.
        st.grace_until = 0.0;
        if (st.wiping) {
            // Player recovered on their own (e.g., bought a baby or knocked-out chieftain stood up)
            st.wiping = false;
            d.cancelled_wipe = true;
        }
    }
    d.immune_now = is_player_immune(st, now);
    d.immune_remaining = player_immune_remaining(st, now);
    return d;
}

inline int32_t raid_steal_amount(int32_t avail_food, int32_t want_amount, bool vic_immune, bool wipe_fix)
{
    if (vic_immune || want_amount <= 0 || avail_food <= 0)
        return 0;
    int32_t stealable = wipe_fix ? std::max(0, avail_food - kRaidFoodFloor) : avail_food;
    return std::min(want_amount, stealable);
}

enum class DamageDecision : uint8_t {
    Passthrough = 0, // not rivals, or NPC target, or self
    Block = 1,       // player-vs-player while Neutral, Allied, or either player has wipe PvP immunity
    AllowPvp = 2,    // player-vs-player at War (member or extra tool hut)
    ClampMainHut = 3 // main village hut of any player tribe: clamp HP above floor, never conquer
};

inline DamageDecision decide_damage(bool rivals_active, uint8_t att_owner, uint8_t vic_owner, bool at_war,
                                    bool is_main_hut, bool vic_immune = false, bool att_immune = false)
{
    if (!rivals_active)
        return DamageDecision::Passthrough;
    if (!rivals::valid_player(vic_owner))
        return DamageDecision::Passthrough;
    if (rivals::valid_player(att_owner)) {
        if (att_owner == vic_owner)
            return DamageDecision::Passthrough;
        // Explicit orders already ended the attacker's shield. A damage callback alone
        // can be an automatic counterattack or a delayed hit from before the wipe.
        if (!at_war || vic_immune || att_immune)
            return DamageDecision::Block;
        return is_main_hut ? DamageDecision::ClampMainHut : DamageDecision::AllowPvp;
    }
    // Non-player attacker (NPC tribe / wild animal) hitting a player's main hut in Rivals:
    // still inviolable so nobody is knocked out of the game.
    return is_main_hut ? DamageDecision::ClampMainHut : DamageDecision::Passthrough;
}

inline float clamp_main_hut_damage(float dmg, float cur_hp, float max_hp, float floor_ratio = kMainHutFloorRatio)
{
    if (!std::isfinite(dmg) || !std::isfinite(cur_hp) || dmg <= 0.0f)
        return 0.0f;
    float floor_hp = std::max(kMainHutMinHp,
                              (std::isfinite(max_hp) && max_hp > 0.0f && std::isfinite(floor_ratio))
                                  ? max_hp * floor_ratio
                                  : kMainHutMinHp);
    if (cur_hp <= floor_hp)
        return 0.0f;
    if (cur_hp - dmg < floor_hp)
        return cur_hp - floor_hp;
    return dmg;
}

inline bool can_conquer_tribe(bool rivals_active, uint8_t tribe_owner)
{
    if (rivals_active && rivals::valid_player(tribe_owner))
        return false; // R7: a player's main village cannot be conquered
    return true;
}

// BUG-1585: TribeGame_GoalListener (0x00CD81F0) receives 0x058BADDD (kMsgHutDestroyed) for EVERY tribe whose main hut
// reaches 0 HP (data+0x08 = victim cTribe*), calling cTribe_SetConquered(victim, true) first and only playing
// TRG_PRE_HutDestroyed Game Over when victim->IsPlayerOwned() is true. Blocking 0x058BADDD for NPC tribes prevented
// conquering any NPC village, adding totem pieces, spawning waves, or advancing Tribe stage!
constexpr uint32_t kTribeMsgPopDestroyed = 0x05C80207u;
constexpr uint32_t kTribeMsgHutDestroyed = 0x058BADDDu;

inline bool should_block_tribe_goal_msg(bool wipe_recovery_on, uint32_t msg_id, bool victim_is_player,
                                        bool npc_conquest_fix)
{
    if (!wipe_recovery_on)
        return false;
    if (msg_id == kTribeMsgPopDestroyed)
        return true;
    if (msg_id == kTribeMsgHutDestroyed)
        return npc_conquest_fix ? victim_is_player : true;
    return false;
}

// ---------------- BUG-1554 & BUG-1571: Host order routing (War PvP, Immunity vs Together friendly fire) ----------------
enum class OrderDecision : uint8_t {
    AllowNative = 0,     // pass through to cCreatureCitizen::DoAction
    RunFriendlyFire = 1, // Together mode: delegate to ff_try_order for same-tribe cross-player hits
    BlockHostile = 2,    // Tribe Rivals: hostile order against a rival player while not at War or victim is immune
};

// BUG-1573: Clamp a freshly taken-over NPC tribe's starting food to match the host's food
// (vanilla NPC villages spawn with 100-150 food, giving guests an unfair 130+ food head start).
inline int32_t starting_rival_food(int32_t npc_food, int32_t host_food, bool fix_on)
{
    if (!fix_on)
        return npc_food < 25 ? 25 : npc_food;
    int32_t want = host_food > 0 ? std::max<int32_t>(15, host_food) : 25;
    return want;
}

inline bool is_hostile_citizen_action(int action)
{
    // CitizenAction 7 = attack citizen/creature, 8 = steal/raid food (0x21), 15 = raid hut/tool/village
    return action == 7 || action == 8 || action == 15;
}

inline OrderDecision decide_host_order(bool rivals_active, int action, uint8_t sender_pid, uint8_t target_owner_pid,
                                       bool at_war, bool vic_immune = false)
{
    if (!rivals_active)
        return OrderDecision::RunFriendlyFire;
    if (is_hostile_citizen_action(action) && rivals::valid_player(sender_pid) &&
        rivals::valid_player(target_owner_pid) && sender_pid != target_owner_pid) {
        return (at_war && !vic_immune) ? OrderDecision::AllowNative : OrderDecision::BlockHostile;
    }
    return OrderDecision::AllowNative;
}

// ---------------- BUG-1554 & BUG-1777 (TRIBE-08): Guest tool/hut purchase routing & food cost ----------------
// Stock pairs from docs/re/tribe.md#tribe-planner-starter-pairs. Never infer a starter
// from a map with multiple complete pairs. Also accept an isolated Spears + Didgeridoos loadout.
inline uint8_t planner_starter_pair(uint16_t planner)
{
    constexpr uint8_t spears_horns = (1u << 2) | (1u << 3);
    constexpr uint8_t axes_didgeridoos = (1u << 1) | (1u << 5);
    constexpr uint8_t torches_maracas = (1u << 0) | (1u << 4);
    constexpr uint8_t spears_didgeridoos = (1u << 2) | (1u << 5);
    if ((planner & 0x3Fu) == spears_didgeridoos)
        return spears_didgeridoos;
    if ((planner & 0x3Fu) == (spears_didgeridoos | torches_maracas))
        return 0;
    uint8_t pair = 0;
    for (auto candidate : {spears_horns, axes_didgeridoos, torches_maracas}) {
        if ((planner & candidate) != candidate)
            continue;
        if (pair)
            return 0;
        pair = candidate;
    }
    return pair;
}

// The first pair belongs to the campaign. Later host rewards never change it.
struct StarterTools {
    static constexpr const char* record = "tribe.rivals.starter";
    uint8_t pair = 0;
    std::string world;

    void observe(uint16_t planner)
    {
        if (!pair)
            pair = planner_starter_pair(planner);
    }

    void load(const pstore::Store& st)
    {
        // The host can receive the starter before the first save gives the world its slot.
        if (!world.empty() && world != st.world)
            pair = 0;
        world = st.world;
        const auto* r = st.get_world(record);
        if (r && r->ver == 1 && r->data.size() == 1 && r->data[0] && planner_starter_pair(r->data[0]) == r->data[0])
            pair = r->data[0];
    }

    void save(pstore::Store& st) const
    {
        const auto* r = st.get_world(record);
        if (pair && world == st.world && (!r || r->ver == 1))
            st.put_world(record, 1, {pair});
    }
};

inline bool rival_tool_unlocked(int type, uint32_t tier, uint16_t planner)
{
    if (type < kMinToolKind || type > kMaxToolKind)
        return false;
    if (tier >= 1u || type == 1 || type == 2 || type == 4 || type == 5 || type == 7 || type == 8)
        return true;
    return (planner_starter_pair(planner) & (1u << (type - 1))) != 0;
}

// Verified stock Spore costs: weapons (1..3) and instruments (4..6) cost 25 food; gathering/fishing/healing (7..9) cost 20 food.
inline int32_t tool_buy_cost(int tool_type, bool replacing)
{
    if (replacing)
        return 0; // moving an existing tool hut is free
    switch (tool_type) {
    case 1: return 25; // Flaming Torches
    case 2: return 25; // Stone Axes
    case 3: return 25; // Throwing Spears
    case 4: return 25; // Wooden Horns
    case 5: return 25; // Maracas
    case 6: return 25; // Didgeridoos
    case 7: return 20; // Gathering Canes
    case 8: return 20; // Fishing Spears
    case 9: return 20; // Healing Rods
    case 10: return 0; // Fire Pit
    default: return -1;
    }
}

struct ToolBuyPlan {
    bool ok = false;
    uint8_t target_owner = 0;
    int32_t food_cost = 0;
    const char* err = "";
};

inline ToolBuyPlan plan_tool_buy(bool rivals_active, uint8_t from_pid, int tool_type, float dist_from_target_hut,
                                 bool replacing, int32_t target_tribe_food, bool target_tribe_found,
                                 bool tool_unlocked = true, bool charge_together_food = false)
{
    if (tool_type < kMinToolKind || tool_type > 10)
        return {false, 0, 0, "invalid tool type"};
    if (!target_tribe_found)
        return {false, 0, 0, "target tribe not found"};
    if (!std::isfinite(dist_from_target_hut) || dist_from_target_hut > 150.0f)
        return {false, 0, 0, "tool too far from target tribe"};
    if (!replacing && tool_type != 10 && !tool_unlocked)
        return {false, rivals_active ? from_pid : (uint8_t)0, 0, "tool not unlocked"};
    if (!rivals_active) {
        if (!charge_together_food || from_pid == 0)
            return {true, 0, 0, ""}; // Together mode: host player_tribe(), food synced via shared ledger
        int32_t cost = tool_buy_cost(tool_type, replacing);
        if (cost < 0)
            return {false, 0, 0, "invalid tool cost"};
        if (cost > 0 && target_tribe_food < cost)
            return {false, 0, cost, "not enough food"};
        return {true, 0, cost, ""};
    }
    if (!rivals::valid_player(from_pid))
        return {false, 0, 0, "invalid sender"};
    int32_t cost = (from_pid == 0) ? 0 : tool_buy_cost(tool_type, replacing);
    if (cost < 0)
        return {false, from_pid, 0, "invalid tool cost"};
    if (cost > 0 && target_tribe_food < cost)
        return {false, from_pid, cost, "not enough food"};
    return {true, from_pid, cost, ""};
}

// ---------------- BUG-1554: wsync isolation policy ----------------
struct WsyncPolicy {
    bool apply_tribe_level = true;
    bool apply_tribe_goal = true;
    bool push_guest_goal_target = true;
    bool include_host_tribe_food = false;
    bool apply_creature_nest = true;
};

inline WsyncPolicy wsync_policy(bool tribe_rivals_active, bool creature_rivals_active)
{
    WsyncPolicy p;
    p.apply_tribe_level = !tribe_rivals_active;
    p.apply_tribe_goal = !tribe_rivals_active;
    p.push_guest_goal_target = !tribe_rivals_active;
    p.include_host_tribe_food = tribe_rivals_active;
    p.apply_creature_nest = !creature_rivals_active;
    return p;
}

inline bool should_sync_tribe_food(bool tribe_rivals_active, bool is_local_player_tribe,
                                   bool is_guest_own_rivals_tribe)
{
    if (!tribe_rivals_active)
        return !is_local_player_tribe;
    return !is_guest_own_rivals_tribe;
}

// ---------------- BUG-1554 & BUG-1580: PvP native diplomacy & Creature -> Tribe draft payout ----------------
// BUG-1580: Map PvP Ally to NpcRel::Friendly (level 3), NEVER NpcRel::Allied (level 4):
// TribeToTribeMission_Update (0xC2F750) completes an NPC ally mission as soon as GetRelationshipLevel == 4,
// which granted a totem piece and ended Tribe stage early when two players allied!
inline NpcRel pvp_npc_rel_for(rivals::Relation r)
{
    if (r == rivals::Relation::War)
        return NpcRel::Hostile;
    if (r == rivals::Relation::Ally)
        return NpcRel::Friendly;
    return NpcRel::Neutral;
}

inline bool should_block_rival_mission(bool rivals_active, uint8_t tribe_owner)
{
    return rivals_active && rivals::valid_player(tribe_owner);
}

// ---------------- BUG-1580: Pop cap, o_Form growth, species sync, buy influence, sell tool, KO state ----------------
constexpr int kMaxTribePopHardCap = 12;

// Vanilla Tribe hut population cap by upgrade tier (cTribe +0x38): 0 -> 6, 1 -> 9, >=2 -> 12 (hard-capped at 12).
inline int tribe_pop_cap(uint32_t hut_tier)
{
    if (hut_tier == 0)
        return 6;
    if (hut_tier == 1)
        return 9;
    return kMaxTribePopHardCap;
}

struct BabySpawnCheck {
    bool allowed = false;
    int pop_cap = 6;
    const char* reason = "";
};

inline BabySpawnCheck can_spawn_tribe_baby(int cur_members, uint32_t hut_tier, int32_t food, int32_t cost = 10)
{
    int cap = tribe_pop_cap(hut_tier);
    if (cur_members >= cap)
        return {false, cap, "pop_cap"};
    if (cost > 0 && food < cost)
        return {false, cap, "no_food"};
    return {true, cap, ""};
}

// ---------------- BUG-1620: Guest Tribe Rivals pop cap, hut tier progression, and baby forward ----------------
// Maps a player's subjugated (allied or conquered) NPC tribe count to Tribe hut tier (cTribe +0x38):
//   0 -> tier 0 (pop cap 6)
//   1 -> tier 1 (pop cap 9)
// >=2 -> tier 2 (pop cap 12)
inline uint32_t tribe_hut_tier_for_progress(int subjugated)
{
    if (subjugated <= 0)
        return 0u;
    if (subjugated == 1)
        return 1u;
    return 2u;
}

// EXP-02: Normalize hut tier (+0x38) for a player-owned tribe; when `allow_downgrade` is true
// (e.g. fresh !reclaimed NPC takeover or authoritative NPC rels sync), lowers higher-tier NPC huts too.
inline uint32_t normalize_tribe_hut_tier(uint32_t cur_tier, int subjugated, bool allow_downgrade)
{
    uint32_t want = tribe_hut_tier_for_progress(subjugated);
    if (allow_downgrade)
        return want;
    return want > cur_tier ? want : cur_tier;
}

// cTribe::MaxPopulation (0x00C8EC70) checks cTribe+0x550 (mTribeArchetype 1..31) BEFORE IsPlayerOwned,
// returning the NPC archetype's smaller cap (e.g. 4) on taken-over guest tribes. In Tribe Rivals,
// override MaxPopulation for every player-owned tribe to its hut-tier 6/9/12 cap.
inline int override_tribe_max_population(bool fix_on, bool rivals_active, bool player_owned, uint32_t hut_tier,
                                         int native_cap)
{
    if (fix_on && rivals_active && player_owned)
        return tribe_pop_cap(hut_tier);
    return native_cap;
}

// Guest-side check inside h_BabyBorn (which fires 5-8s AFTER Spore's Add Baby click at 0x00CDC871 already
// deducted 10 food locally): gate ONLY on pop cap, never re-check food >= 10 on the post-deduction guest
// balance (the host authoritatively verifies & deducts food in handle_guest_baby).
inline BabySpawnCheck can_guest_forward_baby(int cur_members, uint32_t hut_tier)
{
    int cap = tribe_pop_cap(hut_tier);
    if (cur_members >= cap)
        return {false, cap, "pop_cap"};
    return {true, cap, ""};
}

// Count living citizens (adults + babies) plus a recovering knocked-out chieftain; exclude dead non-chieftain corpses.
inline bool count_pop_member(bool dead, float hp, bool is_chieftain)
{
    if (is_chieftain)
        return true;
    return !dead && hp > 0.0f;
}

// tribe::o_Form returns bool in AL (upper EAX bits may be stale non-zero garbage): confirm real tribe-list growth.
inline bool npc_tribe_formed(size_t tribes_before, size_t tribes_after)
{
    return tribes_after > tribes_before;
}

inline bool should_auto_form_npc(bool has_guests, uint32_t auto_count, double now, double last_at, bool need_guest,
                                 int free_npcs, bool stage_won, bool race_ended)
{
    if (!has_guests || auto_count >= 6 || (now - last_at) < 2.0)
        return false;
    if (need_guest)
        return true;
    return !stage_won && !race_ended && free_npcs < 2;
}

struct SpeciesSyncPlan {
    bool swap_slot = false;
    bool swap_members = false;
    bool mark_members_done = false;
};

// Decides per-tribe species slot + adult member swap (Host and Guest, BUG-1580):
// - Re-swaps whenever `want_key` changes (rejoin/outfitter).
// - Keeps retrying member swap until `!cinematic_playing` AND all live adult members match `want_key`.
inline SpeciesSyncPlan decide_species_swap(uint32_t want_key, uint32_t cur_slot_key, bool members_swapped,
                                           bool cinematic_playing, bool all_adults_match)
{
    SpeciesSyncPlan p;
    if (!want_key)
        return p;
    bool key_changed = (cur_slot_key != want_key);
    if (key_changed) {
        p.swap_slot = true;
        members_swapped = false;
    }
    if (!members_swapped || !all_adults_match) {
        if (!cinematic_playing) {
            p.swap_members = !all_adults_match || key_changed;
            p.mark_members_done = true;
        }
    }
    return p;
}

// Host influence purchase validation: must return false when Tribe Rivals is inactive or caller is not host (BUG-1580).
inline bool can_buy_influence(bool rivals_active, bool is_host_role, bool has_tribe, int32_t food, int32_t price)
{
    return rivals_active && is_host_role && has_tribe && price >= 0 && food >= price;
}

// BUG-1586: CommunityEditor_Sell (0x00D09D70) receives a cSpatialObject* whose Cast(typeId) is at vtable +0xB8
// (not +0x0C, which is on Object/cGameData; calling +0x0C on cSpatialObject corrupted/freed the cTribeTool and
// crashed Guest in CommunityEditor_Drop / cTribe::GetToolByType).
constexpr size_t kSpatialCastVtableSlot = 0xB8 / 4;
constexpr uint32_t kTribeToolTypeId = 0x0116D858u;
constexpr uint32_t kSpatialObjectTypeId = 0x01186577u;

inline size_t community_sell_cast_slot(bool fix_on)
{
    return fix_on ? kSpatialCastVtableSlot : (0x0C / 4);
}

// Pass 2 #302 P1 #30: Match retail cCommunityEditor refund formula (EP1 0x00D0AD7B..0x00D0AE28):
// max(0, (cost - tool->GetRefundMoney()) * 0.75f), where GetRefundMoney() returns damage repair deduction.
constexpr float kToolSellRefundScale = 0.75f;

inline int32_t tool_sell_refund(int tool_type, int32_t repair_cost = 0, float refund_scale = kToolSellRefundScale)
{
    if (tool_type < kMinToolKind || tool_type > kMaxToolKind)
        return 0;
    int32_t c = tool_buy_cost(tool_type, false);
    if (c <= 0 || !std::isfinite(refund_scale) || refund_scale <= 0.0f)
        return 0;
    int32_t rc = repair_cost > 0 ? repair_cost : 0;
    float net = (float)c - (float)rc;
    if (net <= 0.0f)
        return 0;
    return (int32_t)(net * refund_scale);
}

// A knocked-out chieftain has +0xB58 bit 0x800 set and/or BT node 0x05CA7FA7 even while HP > 0 (0.3f floor).
inline bool is_citizen_knocked_out(bool is_dead, float hp, uint32_t flags_b58, uint32_t bt_node)
{
    return is_dead || hp <= 0.0f || (flags_b58 & 0x800u) != 0 || bt_node == 0x05CA7FA7u;
}

constexpr int32_t kMaxDraftFoodPayout = 2000;

inline int32_t creature_draft_payout_food(int32_t raw_payout)
{
    if (raw_payout <= 0)
        return 0;
    return std::min(raw_payout, kMaxDraftFoodPayout);
}

inline int32_t deliver_creature_payout_for(rivals::Draft& draft, bool rivals_active, bool tribe_assigned, uint8_t pid)
{
    if (!rivals_active || draft.active || !tribe_assigned || !rivals::valid_player(pid))
        return 0;
    int32_t raw = draft.take_pending_payout_for(rivals::Stage::Creature, pid);
    return creature_draft_payout_food(raw);
}

// ---------------- BUG-1554: F9 Influence UI NPC tribe list ----------------
struct NpcUiSource {
    uint32_t npc_pol = 0;
    NpcRel rel = NpcRel::Neutral;
    bool conquered = false;
    std::string name;
};

struct NpcUiSpec {
    uint32_t npc_id = 0;
    std::string label;
    bool allied = false;
    bool hostile = false;
    bool can_turn = false;
    bool can_protect = false;
    bool can_smooth = false;
};

inline std::vector<NpcUiSpec> build_npc_ui_list(const std::vector<NpcUiSource>& npcs)
{
    std::vector<NpcUiSpec> out;
    out.reserve(npcs.size());
    int idx = 0;
    for (const auto& src : npcs) {
        if (src.npc_pol == 0 || src.conquered || src.rel == NpcRel::Conquered)
            continue;
        idx++;
        NpcUiSpec e;
        e.npc_id = src.npc_pol;
        e.allied = (src.rel == NpcRel::Allied);
        e.hostile = (src.rel == NpcRel::Hostile || src.rel == NpcRel::Annoyed);
        e.can_turn = true;
        e.can_protect = e.allied;
        e.can_smooth = e.hostile;
        char buf[128];
        if (!src.name.empty()) {
            snprintf(buf, sizeof buf, "%s (%s)", src.name.c_str(), npc_rel_name(src.rel));
        } else {
            snprintf(buf, sizeof buf, "NPC Tribe #%d (%s)", idx, npc_rel_name(src.rel));
        }
        e.label = buf;
        out.push_back(std::move(e));
    }
    return out;
}

// ---------------- 11.3.3: Alliance food / tool gifts ----------------
enum class GiftKind : uint8_t {
    Food = 1,
    Tool = 2,
};

struct GiftCheck {
    bool ok = false;
    const char* err = "";
};

inline GiftCheck validate_gift(bool rivals_active, bool allied, uint8_t from_pid, uint8_t to_pid, GiftKind kind,
                               int32_t value, int32_t sender_food, uint32_t sender_tools_mask)
{
    if (!rivals_active)
        return {false, "tribe rivals is not active"};
    if (!rivals::valid_player(from_pid) || !rivals::valid_player(to_pid) || from_pid == to_pid)
        return {false, "invalid player"};
    if (!allied)
        return {false, "players must be allied to send gifts"};
    if (kind == GiftKind::Food) {
        if (value <= 0 || value > 10000)
            return {false, "invalid food amount"};
        if (sender_food < value)
            return {false, "not enough food"};
        return {true, ""};
    }
    if (kind == GiftKind::Tool) {
        if (value < kMinToolKind || value > kMaxToolKind)
            return {false, "invalid tool type"};
        if ((sender_tools_mask & (1u << value)) == 0)
            return {false, "sender does not own that tool"};
        return {true, ""};
    }
    return {false, "unknown gift kind"};
}

// ---------------- 11.6 & R6 & BUG-1777 (TRIBE-08): Tribe Draft items ----------------
inline const char* tribe_tool_name(int kind)
{
    switch (kind) {
    case 1: return "Flaming Torches";
    case 2: return "Stone Axes";
    case 3: return "Throwing Spears";
    case 4: return "Wooden Horns";
    case 5: return "Maracas";
    case 6: return "Didgeridoos";
    case 7: return "Gathering Canes";
    case 8: return "Fishing Spears";
    case 9: return "Healing Rods";
    default: return "Tribe Tool";
    }
}

inline std::string gift_notice(const std::string& from, const std::string& to, GiftKind kind, int value)
{
    std::string item = kind == GiftKind::Food ? std::to_string(value) + " " + i18n::tr("food")
                                              : i18n::tr(tribe_tool_name(value));
    char msg[256];
    std::snprintf(msg, sizeof msg, i18n::tr("%s gifted %s to %s"), from.c_str(), item.c_str(), to.c_str());
    return msg;
}

inline std::string wipe_notice(const std::string& name, int delay, const std::string& shield)
{
    return name + i18n::tr("'s tribe was wiped out! Respawning in ") +
           std::to_string(delay) + i18n::tr("s") + (shield.empty() ? "." : " (" + shield + ").");
}

inline std::vector<rivals::Draft::Item> build_tribe_draft_items(uint32_t winner_tools_mask)
{
    // Always include at least the base starting tools (2=Stone Axes, 5=Maracas; BUG-1870) if mask is empty.
    uint32_t mask = winner_tools_mask & 0x3FEu; // bits 1..9
    if (mask == 0)
        mask = (1u << 2) | (1u << 5);
    std::vector<rivals::Draft::Item> out;
    for (int k = kMinToolKind; k <= kMaxToolKind; k++) {
        if (mask & (1u << k))
            out.push_back({(uint32_t)k, (uint8_t)k, tribe_tool_name(k)});
    }
    return out;
}

// BUG-1867: Track Tribe Rivals post-cinematic settle window. Holding `stage_entered_at = now` while
// `cinematic_playing` is true ensures a full `settle_sec` (2.0 s) wait AFTER the intro cinematic ends.
inline bool update_tribe_stage_settle(double now, bool cinematic_playing, uint32_t ep, uint32_t& stage_epoch,
                                      double& stage_entered_at, double settle_sec = 2.0)
{
    if (ep != stage_epoch || stage_entered_at < 0.0) {
        stage_epoch = ep;
        stage_entered_at = now;
    }
    if (cinematic_playing) {
        stage_entered_at = now;
        return false;
    }
    return (now - stage_entered_at) >= settle_sec;
}

// ---------------- Wire payloads (MSG_RIVALS_FACTION = 81, Stage::Tribe) ----------------
struct AssignEntry {
    uint8_t player_id = 0;
    uint32_t tribe_pol = 0;
    float x = 0.0f, y = 0.0f, z = 0.0f;
    uint32_t sp_inst = 0, sp_type = 0, sp_group = 0;
};

inline void write_assign(net::Writer& w, uint32_t rev, const std::vector<AssignEntry>& list)
{
    w.u32(rev);
    uint8_t n = (uint8_t)std::min<size_t>(list.size(), rivals::kMaxPlayers);
    w.u8(n);
    for (uint8_t i = 0; i < n; i++) {
        const auto& e = list[i];
        w.u8(e.player_id);
        w.u32(e.tribe_pol);
        w.f32(e.x);
        w.f32(e.y);
        w.f32(e.z);
        w.u32(e.sp_inst);
        w.u32(e.sp_type);
        w.u32(e.sp_group);
    }
}

inline bool read_assign(net::Reader& r, uint32_t& rev_out, std::vector<AssignEntry>& out)
{
    out.clear();
    rev_out = r.u32();
    uint8_t n = r.u8();
    if (!r.ok() || n > rivals::kMaxPlayers)
        return false;
    out.reserve(n);
    for (uint8_t i = 0; i < n; i++) {
        AssignEntry e;
        e.player_id = r.u8();
        e.tribe_pol = r.u32();
        e.x = r.f32();
        e.y = r.f32();
        e.z = r.f32();
        e.sp_inst = r.u32();
        e.sp_type = r.u32();
        e.sp_group = r.u32();
        if (!r.ok() || !rivals::valid_player(e.player_id) ||
            !std::isfinite(e.x) || !std::isfinite(e.y) || !std::isfinite(e.z))
            return false;
        out.push_back(e);
    }
    return true;
}

// EXP-01: Check whether an NPC relation entry refers to a player-assigned tribe (by host pol OR village position,
// since locally spawned guest mirror tribes can receive a different local political ID than the host's).
inline bool is_assigned_tribe_match(uint32_t pol, float x, float y, float z,
                                    const std::vector<AssignEntry>& assigns, float pos_radius = 45.0f)
{
    bool has_pos = std::isfinite(x) && std::isfinite(y) && std::isfinite(z) &&
                   (x != 0.0f || y != 0.0f || z != 0.0f);
    for (const auto& a : assigns) {
        if (pol != 0 && a.tribe_pol == pol)
            return true;
        if (has_pos && std::isfinite(a.x) && std::isfinite(a.y) && std::isfinite(a.z) &&
            (a.x != 0.0f || a.y != 0.0f || a.z != 0.0f) && dist3(x, y, z, a.x, a.y, a.z) < pos_radius)
            return true;
    }
    return false;
}

struct NpcRelEntry {
    uint32_t npc_pol = 0;
    float x = 0.0f, y = 0.0f, z = 0.0f;
    NpcRel rel = NpcRel::Neutral;
    bool is_protected = false;
};

inline void write_npc_rels(net::Writer& w, uint8_t target_pid, const std::vector<NpcRelEntry>& list)
{
    w.u8(target_pid);
    uint8_t n = (uint8_t)std::min<size_t>(list.size(), kMaxWireTribes);
    w.u8(n);
    for (uint8_t i = 0; i < n; i++) {
        const auto& e = list[i];
        w.u32(e.npc_pol);
        w.f32(e.x);
        w.f32(e.y);
        w.f32(e.z);
        w.u8((uint8_t)e.rel);
        w.u8(e.is_protected ? 1 : 0);
    }
}

inline bool read_npc_rels(net::Reader& r, uint8_t& target_pid_out, std::vector<NpcRelEntry>& out)
{
    out.clear();
    target_pid_out = r.u8();
    uint8_t n = r.u8();
    if (!r.ok() || !rivals::valid_player(target_pid_out) || n > kMaxWireTribes)
        return false;
    out.reserve(n);
    for (uint8_t i = 0; i < n; i++) {
        NpcRelEntry e;
        e.npc_pol = r.u32();
        e.x = r.f32();
        e.y = r.f32();
        e.z = r.f32();
        uint8_t rv = r.u8();
        uint8_t pr = r.u8();
        if (!r.ok() || rv > (uint8_t)NpcRel::Conquered ||
            !std::isfinite(e.x) || !std::isfinite(e.y) || !std::isfinite(e.z))
            return false;
        e.rel = (NpcRel)rv;
        e.is_protected = pr != 0;
        out.push_back(e);
    }
    return true;
}

struct GiftMsg {
    uint8_t from_pid = 0;
    uint8_t to_pid = 0;
    GiftKind kind = GiftKind::Food;
    int32_t value = 0;
};

inline void write_gift(net::Writer& w, const GiftMsg& m)
{
    w.u8(m.from_pid);
    w.u8(m.to_pid);
    w.u8((uint8_t)m.kind);
    w.u32((uint32_t)m.value);
}

inline bool read_gift(net::Reader& r, GiftMsg& out)
{
    out.from_pid = r.u8();
    out.to_pid = r.u8();
    uint8_t k = r.u8();
    out.value = (int32_t)r.u32();
    if (!r.ok() || !rivals::valid_player(out.from_pid) || !rivals::valid_player(out.to_pid))
        return false;
    if (k != (uint8_t)GiftKind::Food && k != (uint8_t)GiftKind::Tool)
        return false;
    out.kind = (GiftKind)k;
    return true;
}

enum class PvpHitKind : uint8_t {
    Member = 1,
    MainHut = 2,
    ToolHut = 3,
    RaidFood = 4,
};

struct PvpHitMsg {
    uint8_t attacker_pid = 0;
    uint8_t victim_pid = 0;
    PvpHitKind kind = PvpHitKind::Member;
    uint16_t target_id = 0;
    float amount = 0.0f;
};

inline void write_pvp_hit(net::Writer& w, const PvpHitMsg& m)
{
    w.u8(m.attacker_pid);
    w.u8(m.victim_pid);
    w.u8((uint8_t)m.kind);
    w.u16(m.target_id);
    w.f32(m.amount);
}

inline bool read_pvp_hit(net::Reader& r, PvpHitMsg& out)
{
    out.attacker_pid = r.u8();
    out.victim_pid = r.u8();
    uint8_t k = r.u8();
    out.target_id = r.u16();
    out.amount = r.f32();
    if (!r.ok() || !rivals::valid_player(out.attacker_pid) || !rivals::valid_player(out.victim_pid))
        return false;
    if (k < (uint8_t)PvpHitKind::Member || k > (uint8_t)PvpHitKind::RaidFood)
        return false;
    if (!std::isfinite(out.amount) || out.amount <= 0.0f || out.amount > 1000.0f)
        return false;
    if (k == (uint8_t)PvpHitKind::RaidFood && out.amount > 25.0f)
        return false;
    out.kind = (PvpHitKind)k;
    return true;
}

enum class DraftApplyKind : uint8_t {
    ToolUnlock = 1,
    Payout = 2,
};

struct DraftApplyMsg {
    uint8_t target_pid = 0;
    DraftApplyKind kind = DraftApplyKind::ToolUnlock;
    uint32_t value = 0;
};

inline void write_draft_apply(net::Writer& w, const DraftApplyMsg& m)
{
    w.u8(m.target_pid);
    w.u8((uint8_t)m.kind);
    w.u32(m.value);
}

inline bool read_draft_apply(net::Reader& r, DraftApplyMsg& out)
{
    out.target_pid = r.u8();
    uint8_t k = r.u8();
    out.value = r.u32();
    if (!r.ok() || !rivals::valid_player(out.target_pid))
        return false;
    if (k != (uint8_t)DraftApplyKind::ToolUnlock && k != (uint8_t)DraftApplyKind::Payout)
        return false;
    out.kind = (DraftApplyKind)k;
    return true;
}

// SK_STAGE_CUSTOM (16): own-tribe food sync, guest food/tool operations, immunity & chieftain respawn sync
enum class CustomOp : uint8_t {
    FoodTotal = 1,    // host -> guest: authoritative own tribe food total
    FoodDelta = 2,    // guest -> host: own tribe food spend/earn delta
    BuyMember = 3,    // guest -> host: buy baby in own tribe from own food
    BuyTool = 4,      // guest -> host: unlock/build tool in own tribe from own food
    Immunity = 5,     // host -> all (BUG-1571): player_id, value = remaining shield seconds (0 = none), tools_mask bit 0 = wiping
    SellTool = 6,     // guest -> host (BUG-1580): sell tool hut `value` (1..9) from own tribe and refund food
    ChiefRespawn = 7, // host -> guest (BUG-1580): player_id, value = remaining KO seconds (0 = recovered), tools_mask bit 0 = ko
    LocalHint = 8,    // host -> guest (BUG-1644): per-player hint notice (1 = Rivals diplomacy, 2 = main hut protected)
};

// BUG-1644: Verified Spore Tribe relationship event IDs (Ghidra 2026-12-09 GOG 2024):
//   0x0530CF07 = Social performance / Fireworks
//   0x0530CF06 = GiftFood (food gift basket delivered or picked up in BT_GiftFood / BT_BundleNodeTick)
//   0x0530CF02 = RaidFood (food stolen from food mat in BT_BundleNodeTick 0x00DBCEFC)
constexpr uint32_t kRelEventIdSocial = 0x0530CF07u;
constexpr uint32_t kRelEventIdGift = 0x0530CF06u;
constexpr uint32_t kRelEventIdRaidFood = 0x0530CF02u;

inline bool is_tribe_gift_or_social_event(uint32_t event_id)
{
    return event_id == kRelEventIdSocial || event_id == kRelEventIdGift;
}

inline bool is_tribe_raid_food_event(uint32_t event_id) { return event_id == kRelEventIdRaidFood; }

struct FoodSyncMsg {
    CustomOp op = CustomOp::FoodTotal;
    uint8_t player_id = 0;
    int32_t value = 0;
    uint32_t tools_mask = 0;
};

inline void write_food_sync(net::Writer& w, const FoodSyncMsg& m)
{
    w.u8((uint8_t)m.op);
    w.u8(m.player_id);
    w.u32((uint32_t)m.value);
    w.u32(m.tools_mask);
}

inline bool read_food_sync(net::Reader& r, FoodSyncMsg& out)
{
    uint8_t op = r.u8();
    out.player_id = r.u8();
    out.value = (int32_t)r.u32();
    out.tools_mask = r.u32();
    if (!r.ok() || !rivals::valid_player(out.player_id))
        return false;
    if (op < (uint8_t)CustomOp::FoodTotal || op > (uint8_t)CustomOp::LocalHint)
        return false;
    out.op = (CustomOp)op;
    return true;
}

// ---------------- BUG-1564: Creature -> Tribe pack pet handoff ----------------
constexpr size_t kMaxPackPets = 3;

// Deduplicates species instance IDs (DomesticateAnimal enforces max 1 pet per species per tribe),
// drops zero IDs, preserves order, and clamps to max_pets (3).
inline std::vector<uint32_t> normalize_pack_pet_species(const std::vector<uint32_t>& raw,
                                                        size_t max_pets = kMaxPackPets)
{
    std::vector<uint32_t> out;
    out.reserve(std::min(raw.size(), max_pets));
    for (uint32_t sp : raw) {
        if (sp == 0)
            continue;
        if (std::find(out.begin(), out.end(), sp) != out.end())
            continue;
        out.push_back(sp);
        if (out.size() >= max_pets)
            break;
    }
    return out;
}

struct SavedPackPets {
    std::vector<uint32_t> species;
    bool spawned = false;
};

struct PackPetPlan {
    std::vector<uint32_t> species[rivals::kMaxPlayers];
    bool spawned[rivals::kMaxPlayers] = {};
    // H2-3: stashed per-player pack pets keyed by stable player key while disconnected
    std::map<std::string, SavedPackPets> offline_by_key;

    void clear_all()
    {
        for (int p = 0; p < rivals::kMaxPlayers; p++) {
            species[p].clear();
            spawned[p] = false;
        }
        offline_by_key.clear();
    }

    void reset_spawned()
    {
        for (int p = 0; p < rivals::kMaxPlayers; p++)
            spawned[p] = false;
        for (auto& [k, sv] : offline_by_key) {
            (void)k;
            sv.spawned = false;
        }
    }

    void stash_player(uint8_t pid, const std::string& pkey)
    {
        if (!rivals::valid_player(pid))
            return;
        if (!pkey.empty() && (!species[pid].empty() || spawned[pid]))
            offline_by_key[pkey] = {species[pid], spawned[pid]};
        species[pid].clear();
        spawned[pid] = false;
    }

    bool restore_player(uint8_t pid, const std::string& pkey)
    {
        if (!rivals::valid_player(pid) || pkey.empty())
            return false;
        auto it = offline_by_key.find(pkey);
        if (it == offline_by_key.end())
            return false;
        species[pid] = std::move(it->second.species);
        spawned[pid] = it->second.spawned;
        offline_by_key.erase(it);
        return true;
    }

    void adopt_key(const std::string& from, const std::string& to)
    {
        if (from.empty() || to.empty() || from == to)
            return;
        auto it = offline_by_key.find(from);
        if (it == offline_by_key.end())
            return;
        offline_by_key[to] = std::move(it->second);
        offline_by_key.erase(it);
    }
};

// ---------------- H5-1: Guest away baby-buy food accounting across 5-8 s incubation ----------------
constexpr int32_t kTribeBabyFoodCost = 10;

struct GuestAwayFoodState {
    bool was_away = false;
    int32_t base = 0;
    int32_t offset = 0;
    int32_t away_buy_food = 0;
    int32_t pending_baby_food = 0;
    std::vector<double> pending_baby_at;

    void reset()
    {
        was_away = false;
        base = 0;
        offset = 0;
        away_buy_food = 0;
        pending_baby_food = 0;
        pending_baby_at.clear();
    }

    void prune_pending(double now, double max_age = 15.0)
    {
        pending_baby_at.erase(
            std::remove_if(pending_baby_at.begin(), pending_baby_at.end(),
                           [&](double t) { return now - t > max_age; }),
            pending_baby_at.end());
        pending_baby_food = (int32_t)pending_baby_at.size() * kTribeBabyFoodCost;
    }

    void on_baby_click(double now)
    {
        prune_pending(now);
        if (pending_baby_at.size() < 16)
            pending_baby_at.push_back(now);
        pending_baby_food = (int32_t)pending_baby_at.size() * kTribeBabyFoodCost;
    }

    bool consume_baby_born(double now)
    {
        prune_pending(now);
        if (!pending_baby_at.empty()) {
            pending_baby_at.erase(pending_baby_at.begin());
            pending_baby_food = (int32_t)pending_baby_at.size() * kTribeBabyFoodCost;
            return true;
        }
        pending_baby_food = 0;
        return false;
    }

    void on_enter_away(int32_t local_food, double now)
    {
        prune_pending(now);
        was_away = true;
        base = local_food + pending_baby_food;
        offset = 0;
        away_buy_food = 0;
    }

    int32_t on_away_baby_born(int32_t local_food, double now)
    {
        prune_pending(now);
        int32_t eff_before = local_food + std::max<int32_t>(kTribeBabyFoodCost, pending_baby_food);
        consume_baby_born(now);
        if (!was_away) {
            was_away = true;
            base = eff_before;
            offset = 0;
            away_buy_food = 0;
        }
        int32_t pre_delta = eff_before - base - offset + away_buy_food;
        int32_t flush = 0;
        if (pre_delta > 0) {
            flush = std::min<int32_t>(500, pre_delta);
            offset += flush;
        }
        away_buy_food += kTribeBabyFoodCost;
        return flush;
    }

    int32_t on_leave_away(int32_t local_food, double now, bool* had_away_buy_out = nullptr)
    {
        prune_pending(now);
        was_away = false;
        int32_t net_delta = (local_food + pending_baby_food) - base - offset + away_buy_food;
        if (had_away_buy_out)
            *had_away_buy_out = (away_buy_food != 0);
        offset = 0;
        away_buy_food = 0;
        return std::max<int32_t>(-500, std::min<int32_t>(500, net_delta));
    }
};

inline void record_pack_pets(PackPetPlan& plan, uint8_t pid, const std::vector<uint32_t>& raw)
{
    if (!rivals::valid_player(pid))
        return;
    plan.species[pid] = normalize_pack_pet_species(raw, kMaxPackPets);
}

// Returns the species instance IDs to spawn as domesticated pets for player `pid` in Tribe Rivals.
// Idempotent: marks `plan.spawned[pid] = true` once evaluated on a ready tribe and skips any species
// already domesticated at that tribe, clamping total pets to kMaxPackPets (3).
inline std::vector<uint32_t> take_pack_pets_to_spawn(PackPetPlan& plan, bool fix_on, bool rivals_active, uint8_t pid,
                                                     bool tribe_ready,
                                                     const std::vector<uint32_t>& existing_pet_species)
{
    std::vector<uint32_t> out;
    if (!fix_on || !rivals_active || !rivals::valid_player(pid) || !tribe_ready || plan.spawned[pid])
        return out;
    plan.spawned[pid] = true;
    size_t have = existing_pet_species.size();
    if (have >= kMaxPackPets)
        return out;
    size_t room = kMaxPackPets - have;
    for (uint32_t sp : plan.species[pid]) {
        if (sp == 0)
            continue;
        if (std::find(existing_pet_species.begin(), existing_pet_species.end(), sp) != existing_pet_species.end())
            continue;
        if (std::find(out.begin(), out.end(), sp) != out.end())
            continue;
        out.push_back(sp);
        if (out.size() >= room)
            break;
    }
    return out;
}

// ---------------- BUG-1608: Local personal notices & Chieftain KO notice debounce ----------------
constexpr double kChiefKoNoticeCooldown = 15.0;

inline bool should_use_local_feed_for_personal_notice(bool fix_on)
{
    return fix_on;
}

enum class ChiefKoNoticeAction : uint8_t {
    None = 0,
    KnockedOut = 1,
    Recovered = 2,
};

struct ChiefKoNoticeState {
    bool ko_active = false;
    double ko_until = 0.0;
    double last_ko_notice_at = -1e9;
};

// Pure guest state machine for CustomOp::ChiefRespawn notices (BUG-1608):
// - Only notifies the owning player (is_me).
// - Never spams on periodic 2s sync updates while already KO.
// - Debounces repeated KO notices within kChiefKoNoticeCooldown seconds (e.g. reconnect/flicker).
inline ChiefKoNoticeAction decide_chief_ko_notice(ChiefKoNoticeState& st, bool fix_on, bool is_me, bool now_ko,
                                                  int32_t rem_s, double now)
{
    bool was_ko = st.ko_active;
    st.ko_active = now_ko;
    st.ko_until = (now_ko && rem_s > 0) ? (now + (double)rem_s) : 0.0;
    if (!is_me)
        return ChiefKoNoticeAction::None;
    if (!was_ko && now_ko) {
        if (!fix_on || (now - st.last_ko_notice_at >= kChiefKoNoticeCooldown)) {
            st.last_ko_notice_at = now;
            return ChiefKoNoticeAction::KnockedOut;
        }
        return ChiefKoNoticeAction::None;
    }
    if (was_ko && !now_ko)
        return ChiefKoNoticeAction::Recovered;
    return ChiefKoNoticeAction::None;
}

// Pure host decision for tracking a guest chieftain's KO state (BUG-1608):
// Keeps KO active while the chieftain object is still knocked out even if live_members briefly hits 0 during a wipe,
// preventing ko -> recovered -> ko oscillation.
inline bool host_chief_ko_state(bool has_chief, bool chief_ko, int live_members, bool prev_ko, bool fix_on)
{
    if (!fix_on)
        return live_members > 0 && has_chief && chief_ko;
    if (has_chief && chief_ko)
        return true;
    (void)prev_ko;
    return false;
}

// BUG-1717 (TRIBE-08): Food conservation when clamping victim food back up to kRaidFoodFloor after a native
// BT_BundleNodeTick RaidFood steal (0x0530CF02). Any food restored to the victim is deducted first from the
// raider's stolen bundle and any remainder from the raider's tribe food, so net food is never conjured.
struct RaidFloorConservation {
    int32_t victim_restore = 0;
    int32_t bundle_deduct = 0;
    int32_t raider_tribe_deduct = 0;
};
inline RaidFloorConservation conserve_raid_floor_food(int32_t victim_food_after, int32_t bundle_food,
                                                      int32_t raider_tribe_food, int32_t floor = kRaidFoodFloor)
{
    RaidFloorConservation r{};
    if (victim_food_after < 0 || victim_food_after >= floor)
        return r;
    // BUG-1897: The floor is a target. A raid cannot refund more than it can collect.
    const int32_t deficit = floor - victim_food_after;
    r.bundle_deduct = std::clamp(bundle_food, 0, deficit);
    r.raider_tribe_deduct = std::clamp(raider_tribe_food, 0, deficit - r.bundle_deduct);
    r.victim_restore = r.bundle_deduct + r.raider_tribe_deduct;
    return r;
}

// BUG-1717 (TRIBE-12): Per-player cumulative positive FoodDelta budget during Host Tribal Outfitter visits
// and the 5 s post-editor grace window. Prevents queuing 64 x +500 (+32,000) or flooding unlimited +500 packets.
constexpr int32_t kAwayFoodVisitCap = 150;
constexpr int32_t kAwayFoodGraceCap = 50;
constexpr double kAwayFoodWindowSec = 5.0;
struct AwayFoodBudget {
    int32_t visit_used[rivals::kMaxPlayers] = {};
    int32_t grace_used[rivals::kMaxPlayers] = {};
    double grace_win_start[rivals::kMaxPlayers] = {};
    bool in_visit = false;

    void clear()
    {
        for (size_t i = 0; i < rivals::kMaxPlayers; i++) {
            visit_used[i] = 0;
            grace_used[i] = 0;
            grace_win_start[i] = 0.0;
        }
        in_visit = false;
    }
    void clear_player(uint8_t pid)
    {
        if (pid < rivals::kMaxPlayers) {
            visit_used[pid] = 0;
            grace_used[pid] = 0;
            grace_win_start[pid] = 0.0;
        }
    }
    void begin_visit()
    {
        if (!in_visit) {
            clear();
            in_visit = true;
        }
    }
    void end_visit() { in_visit = false; }

    // Clamps a positive delta to the remaining budget (visit cap + optional 5 s grace window cap).
    // Negative deltas always pass through unchanged (spends are never capped here).
    int32_t consume(uint8_t pid, int32_t delta, double now, bool is_grace_window)
    {
        if (pid >= rivals::kMaxPlayers)
            return 0;
        if (delta <= 0)
            return delta;
        // BUG-1898: A short editor visit can receive its first food update in the grace period.
        begin_visit();
        int32_t rem_visit = std::max<int32_t>(0, kAwayFoodVisitCap - visit_used[pid]);
        int32_t allowed = std::min(delta, rem_visit);
        if (is_grace_window) {
            if (now - grace_win_start[pid] >= kAwayFoodWindowSec) {
                grace_win_start[pid] = now;
                grace_used[pid] = 0;
            }
            int32_t rem_grace = std::max<int32_t>(0, kAwayFoodGraceCap - grace_used[pid]);
            allowed = std::min(allowed, rem_grace);
            grace_used[pid] += allowed;
        }
        visit_used[pid] += allowed;
        return allowed;
    }
};

// ---------------- BUG-1811: Tribe Rivals Gameplay Design (GD-32, GD-33, GD-57) ----------------

// GD-32: Prevent infinite Influence farming on allied or repeatedly spammed NPC tribes.
// Grants social/gift Influence ONLY when prev != Allied/Conquered, with 60s per-(player, npc) cooldown
// and max 30 total Influence per NPC tribe per player (keyed by persistent player key).
constexpr double kNpcInfluenceCooldownSec = 60.0;
constexpr int32_t kNpcInfluenceMaxPerTribe = 30;

struct NpcInfluenceLimiter {
    struct Rec {
        double last_at = -1e9;
        int32_t total_earned = 0;
    };
    std::map<std::pair<std::string, uint32_t>, Rec> by_key_npc;

    void clear() { by_key_npc.clear(); }

    void forget_npc(uint32_t npc_pol)
    {
        for (auto it = by_key_npc.begin(); it != by_key_npc.end();)
            it = (it->first.second == npc_pol) ? by_key_npc.erase(it) : std::next(it);
    }

    void adopt_key(const std::string& from, const std::string& to)
    {
        if (from.empty() || to.empty() || from == to)
            return;
        std::vector<std::pair<uint32_t, Rec>> moved;
        for (auto it = by_key_npc.begin(); it != by_key_npc.end();) {
            if (it->first.first == from) {
                moved.push_back({it->first.second, it->second});
                it = by_key_npc.erase(it);
            } else {
                ++it;
            }
        }
        for (auto& [np, rec] : moved) {
            auto& dst = by_key_npc[{to, np}];
            dst.last_at = std::max(dst.last_at, rec.last_at);
            dst.total_earned = std::min(kNpcInfluenceMaxPerTribe, dst.total_earned + rec.total_earned);
        }
    }

    int32_t try_grant(const std::string& pkey, uint32_t npc_pol, NpcRel prev_rel, int32_t raw_gain, double now)
    {
        if (pkey.empty() || npc_pol == 0 || raw_gain <= 0 || !std::isfinite(now))
            return 0;
        if (prev_rel == NpcRel::Allied || prev_rel == NpcRel::Conquered)
            return 0;
        auto& rec = by_key_npc[{pkey, npc_pol}];
        if (rec.total_earned >= kNpcInfluenceMaxPerTribe)
            return 0;
        if (now - rec.last_at < kNpcInfluenceCooldownSec)
            return 0;
        int32_t grant = std::min(raw_gain, kNpcInfluenceMaxPerTribe - rec.total_earned);
        if (grant <= 0)
            return 0;
        rec.last_at = now;
        rec.total_earned += grant;
        return grant;
    }
};

struct RecentPvpTarget {
    void* c = nullptr;
    uint32_t serial = 0;
    uint8_t att = 0;
    uint8_t vic = 0;
    double at = 0.0;
};

// BUG-1927: An object disappearing from the list is not evidence of a kill.
// Only read the original villager after its noun and serial have been checked.
template <typename IsCurrent, typename IsDead>
inline void settle_pvp_targets(std::vector<RecentPvpTarget>& targets,
                               double (&kill_at)[rivals::kMaxPlayers][rivals::kMaxPlayers], double now,
                               IsCurrent current, IsDead dead)
{
    std::erase_if(targets, [&](const RecentPvpTarget& hit) {
        if (now - hit.at > 30.0 || !current(hit))
            return true;
        if (!dead(hit.c))
            return false;
        if (rivals::valid_player(hit.att) && rivals::valid_player(hit.vic))
            kill_at[hit.att][hit.vic] = now;
        return true;
    });
}

enum class AwayKind : uint8_t {
    Custom = 0,
    Gift = 1,
    RaidFood = 2,
    DraftPick = 3,
    StageRaceEnd = 4,
    NpcInfluenceSync = 5,
};
struct AwayOp {
    AwayKind kind = AwayKind::Custom;
    uint8_t from = 0;
    uint8_t to = 0;
    CustomOp op = CustomOp::FoodDelta;
    GiftKind gift_kind = GiftKind::Food;
    uint8_t inf_action = 0;
    int32_t value = 0;
    uint32_t u32_arg = 0;
    uint32_t world = 0;
    double at = 0.0;
};

// BUG-1928: A player can be the recipient of a deferred operation as well as the sender.
inline void drop_slot_targets(uint8_t pid, std::vector<AwayOp>& ops, std::vector<RecentPvpTarget>& targets)
{
    std::erase_if(ops, [pid](const AwayOp& op) {
        if (op.from == pid)
            return true;
        bool targets_player = op.kind == AwayKind::Gift || op.kind == AwayKind::RaidFood ||
                              (op.kind == AwayKind::NpcInfluenceSync &&
                               op.inf_action == (uint8_t)rivals::InfluenceAction::TurnAgainst);
        return targets_player && op.to == pid;
    });
    std::erase_if(targets, [pid](const RecentPvpTarget& hit) { return hit.att == pid || hit.vic == pid; });
}

// GD-33: War hut food raid cooldown (20s) + require >= 2 nearby live attackers OR a recent villager kill.
constexpr double kWarFoodRaidCooldownSec = 20.0;
constexpr int kWarFoodRaidMinAttackers = 2;
constexpr float kWarFoodRaidRange = 16.0f;

inline bool can_trigger_war_food_raid(double now, double last_raid_at, int nearby_attackers,
                                      bool has_recent_kill = false,
                                      double cooldown_sec = kWarFoodRaidCooldownSec,
                                      int min_attackers = kWarFoodRaidMinAttackers)
{
    if (!std::isfinite(now) || !std::isfinite(last_raid_at))
        return false;
    if (now - last_raid_at < cooldown_sec)
        return false;
    return nearby_attackers >= min_attackers || has_recent_kill;
}

// GD-57: Protected NPC tribe conquest defense: 50% rival damage reduction + throttled ally alert.
constexpr float kProtectedNpcDamageMult = 0.5f;
constexpr double kProtectedNpcAlertCooldownSec = 15.0;

inline float scale_protected_npc_damage(float dmg, bool protected_by_other)
{
    if (!protected_by_other || !std::isfinite(dmg) || dmg <= 0.0f)
        return dmg;
    return dmg * kProtectedNpcDamageMult;
}

inline bool should_alert_protected_npc_attack(double now, double last_alert_at,
                                              double cooldown_sec = kProtectedNpcAlertCooldownSec)
{
    if (!std::isfinite(now) || !std::isfinite(last_alert_at))
        return false;
    return (now - last_alert_at) >= cooldown_sec;
}

// P1-23: In Tribe Rivals, block cTribeToTribeMission completion and TribeStage_AddGoalProgress for all player-owned
// rival tribes AND for NPC tribes unless the local player's relation with that NPC is Allied or Conquered.
inline bool should_block_npc_mission_completion(bool rivals_active, uint8_t tribe_owner, NpcRel local_rel)
{
    if (!rivals_active)
        return false;
    if (rivals::valid_player(tribe_owner))
        return true;
    return local_rel != NpcRel::Allied && local_rel != NpcRel::Conquered;
}

// P1-29: Canonicalize cRelationshipManager::NormalizePair (EP1 0x00D00B60) on Host in Tribe Rivals so every
// (humanPol, npcPol) pair swaps to (npcPol, humanPol) and every (npcPol, humanPol) pair stays canonical.
enum class RelPairNorm : uint8_t { Passthrough = 0, Keep = 1, Swap = 2 };

inline RelPairNorm normalize_tribe_rel_pair(bool rivals_active, bool is_host, uint32_t pol_a, uint32_t pol_b,
                                            uint8_t owner_a, uint8_t owner_b)
{
    if (!rivals_active || !is_host || pol_a == 0 || pol_b == 0)
        return RelPairNorm::Passthrough;
    const bool a_player = rivals::valid_player(owner_a);
    const bool b_player = rivals::valid_player(owner_b);
    if (a_player && !b_player)
        return RelPairNorm::Swap;
    if (!a_player && b_player)
        return RelPairNorm::Keep;
    return RelPairNorm::Passthrough;
}

// Pass 2 #320 P1 #4: Determine whether CalculateRelationshipAbsolute (EP1 0x00D05BF5) should spoof GetPlayerTribe()
// to a Rival Guest tribe so cTribe::mInitialRelationship (+0x2C4) applies symmetrically to Guest-vs-NPC pairs.
// Never spoofs PvP pairs or Host-vs-NPC pairs (prevents Civ/Tribe mutual-spoof recursion).
inline uint8_t initial_rel_spoof_guest(bool rivals_active, bool is_host, uint8_t owner_a, uint8_t owner_b)
{
    if (!rivals_active || !is_host)
        return kNoOwner;
    const bool a_guest = rivals::valid_player(owner_a) && owner_a != 0;
    const bool b_guest = rivals::valid_player(owner_b) && owner_b != 0;
    const bool a_player = rivals::valid_player(owner_a);
    const bool b_player = rivals::valid_player(owner_b);
    if (a_guest && !b_player)
        return owner_a;
    if (b_guest && !a_player)
        return owner_b;
    return kNoOwner;
}

// Pass 2 #278 P1 #5 + #311 Guardrail B: Per-player Gift/Fireworks relationship decay timer table on Host so Guest
// gifts (BT_DeliverGift 0x00DBB7D0) and Fireworks (BT_FireworksReaction 0x00DAE910) decay strictly against the
// casting Guest instead of arming shared npc_tribe+0x2CC against Host.
struct GuestGiftDecayEntry {
    uint8_t pid = kNoOwner;
    uint32_t npc_pol = 0;
    float remaining = 0.0f;
};

struct GuestGiftDecayStep {
    bool apply_decay = false;
    float delta = 0.0f;
};

// Pass 2 #278 P1 #5 + #346 #4: Match retail cNpcTribeController::OnTick (EP1 0x00CC6E08..0x00CC6F17):
// stop immediately on Allied (lvl == 4), compute delta = floor - rel_abs for lvl 1..3, and re-arm iff
// after_lvl != 4 && after_lvl > init_lvl (where init_lvl = GetRelationshipLevel(npc->mInitialRelationship +0x2C4)).
inline GuestGiftDecayStep evaluate_guest_gift_decay_step(int cur_lvl, float rel_abs, float floor_l1, float floor_l2,
                                                         float floor_l3)
{
    GuestGiftDecayStep out{};
    if (cur_lvl == 4 || !std::isfinite(rel_abs))
        return out;
    float floor_val = 0.0f;
    if (cur_lvl == 1)
        floor_val = floor_l1;
    else if (cur_lvl == 2)
        floor_val = floor_l2;
    else if (cur_lvl == 3)
        floor_val = floor_l3;
    else
        return out;
    float d = floor_val - rel_abs;
    if (std::isfinite(d) && d < 0.0f) {
        out.apply_decay = true;
        out.delta = d;
    }
    return out;
}

inline bool should_rearm_guest_gift_decay(int after_lvl, int init_lvl)
{
    return after_lvl != 4 && after_lvl > init_lvl;
}

// Sentinel helper for isolating npc_tribe+0x2CC across Guest gift/Fireworks/SocialBand calls:
// caller writes -1.0f before the hooked call and restores saved_decay afterward; any positive value written
// during the call means the Guest armed the timer (even if Host already had the exact same duration).
inline float extract_armed_gift_decay_timer(float observed_after_sentinel)
{
    return (std::isfinite(observed_after_sentinel) && observed_after_sentinel > 0.0f) ? observed_after_sentinel : 0.0f;
}

// Pass 3 TC-07: Distinguish sentinel -1.0f remaining unchanged vs overwritten by exact finite 0.0f
// (EP1 0x00DA356B SocialBand winning performance cancels gift/Fireworks decay permanently) vs armed > 0.0f.
enum class GiftDecaySentinelAction : uint8_t { Unchanged = 0, Arm = 1, Clear = 2 };

struct GiftDecaySentinelResult {
    GiftDecaySentinelAction action = GiftDecaySentinelAction::Unchanged;
    float duration = 0.0f;
};

inline GiftDecaySentinelResult classify_gift_decay_sentinel(float observed_after_sentinel)
{
    if (!std::isfinite(observed_after_sentinel))
        return {};
    if (observed_after_sentinel > 0.0f)
        return {GiftDecaySentinelAction::Arm, observed_after_sentinel};
    if (observed_after_sentinel == 0.0f)
        return {GiftDecaySentinelAction::Clear, 0.0f};
    return {};
}

// Pass 2 #302 P1 #29 + #346 #5: Match retail BT_ChieftainKO_Start (EP1 0x00DB1B54) so mid-KO reloads with an
// existing remaining timer <= player_sec (e.g. 42s) are not reset back to 90s.
inline bool should_override_guest_ko_timer(float pre_ko_timer, float post_ko_timer, float player_sec)
{
    if (!std::isfinite(player_sec) || player_sec <= 0.0f)
        return false;
    if (!std::isfinite(pre_ko_timer) || pre_ko_timer <= 0.0f)
        return true;
    return !std::isfinite(post_ko_timer) || post_ko_timer > player_sec;
}

struct GuestGiftDecayTable {
    std::vector<GuestGiftDecayEntry> entries;

    void clear() { entries.clear(); }

    void arm(uint8_t pid, uint32_t npc_pol, float duration_sec)
    {
        if (!rivals::valid_player(pid) || pid == 0 || npc_pol == 0 || !std::isfinite(duration_sec) ||
            duration_sec <= 0.0f)
            return;
        for (auto& e : entries) {
            if (e.pid == pid && e.npc_pol == npc_pol) {
                e.remaining = duration_sec;
                return;
            }
        }
        if (entries.size() < 128)
            entries.push_back({pid, npc_pol, duration_sec});
    }

    void clear_pair(uint8_t pid, uint32_t npc_pol)
    {
        std::erase_if(entries, [&](const GuestGiftDecayEntry& e) { return e.pid == pid && e.npc_pol == npc_pol; });
    }

    void clear_player(uint8_t pid)
    {
        std::erase_if(entries, [&](const GuestGiftDecayEntry& e) { return e.pid == pid; });
    }

    void clear_npc(uint32_t npc_pol)
    {
        std::erase_if(entries, [&](const GuestGiftDecayEntry& e) { return e.npc_pol == npc_pol; });
    }

    std::vector<std::pair<uint8_t, uint32_t>> tick(float dt)
    {
        std::vector<std::pair<uint8_t, uint32_t>> expired;
        if (!std::isfinite(dt) || dt <= 0.0f)
            return expired;
        for (auto it = entries.begin(); it != entries.end();) {
            it->remaining -= dt;
            if (it->remaining <= 0.0f) {
                expired.push_back({it->pid, it->npc_pol});
                it = entries.erase(it);
            } else {
                ++it;
            }
        }
        return expired;
    }
};

// Pass 2 #320 P1 #5 + Rare Drama Event Parity: Per-player unattended timer for cTribeFoodRaidEvent (0x00D4EDD0 /
// 0x00D4F050 / 0x00D4F210), fair round-robin target selection for cNightPredatorEvent / cUFOAbductionEvent
// (0x00D4F8A0) + UFO_FOLLOW_AVATAR_Tick (0x00DC26B0), and symmetric Tribal vignette target selection (0x00DB60C0 /
// 0x00DB6530).
struct TribeDramaParityState {
    float food_raid_away_sec[rivals::kMaxPlayers] = {};
    uint8_t food_raid_rr = 0;
    uint8_t ufo_rr = 0;
    uint8_t vignette_rr = 0;

    void clear()
    {
        for (float& s : food_raid_away_sec)
            s = 0.0f;
        food_raid_rr = 0;
        ufo_rr = 0;
        vignette_rr = 0;
    }

    void clear_player(uint8_t pid)
    {
        if (rivals::valid_player(pid))
            food_raid_away_sec[pid] = 0.0f;
    }

    void tick_food_raid_player(uint8_t pid, bool live_village, bool has_defender_home, float dt)
    {
        if (!rivals::valid_player(pid) || !std::isfinite(dt) || dt < 0.0f)
            return;
        if (!live_village || has_defender_home)
            food_raid_away_sec[pid] = 0.0f;
        else
            food_raid_away_sec[pid] += dt;
    }

    // Pick the live unattended player tribe with the highest away_sec (breaking ties round-robin from food_raid_rr).
    uint8_t select_food_raid_candidate(uint8_t live_mask, uint8_t defended_mask) const
    {
        uint8_t best_pid = kNoOwner;
        float best_sec = -1.0f;
        for (int off = 0; off < rivals::kMaxPlayers; off++) {
            uint8_t pid = (uint8_t)((food_raid_rr + off) % rivals::kMaxPlayers);
            if ((live_mask & (1u << pid)) == 0u)
                continue;
            if ((defended_mask & (1u << pid)) != 0u)
                continue;
            float s = food_raid_away_sec[pid];
            if (s > best_sec + 1e-4f) {
                best_sec = s;
                best_pid = pid;
            }
        }
        return best_pid;
    }

    // Pass 2 #346 #1: Ordered evaluation list of strictly unattended + has-food candidates for h_FoodRaidShouldAct.
    // Never includes any player in defended_mask or missing from food_live_mask, preventing retail ShouldActivate
    // from wiping ev->mFloatMap[0] on a defended player.
    std::vector<uint8_t> build_food_raid_eval_order(uint8_t food_live_mask, uint8_t defended_mask) const
    {
        std::vector<uint8_t> out;
        uint8_t elig = (uint8_t)(food_live_mask & (uint8_t)~defended_mask);
        if (elig == 0u)
            return out;
        uint8_t pref = select_food_raid_candidate(food_live_mask, defended_mask);
        if (rivals::valid_player(pref) && (elig & (1u << pref)) != 0u)
            out.push_back(pref);
        for (int off = 0; off < rivals::kMaxPlayers; off++) {
            uint8_t pid = (uint8_t)((food_raid_rr + off) % rivals::kMaxPlayers);
            if ((elig & (1u << pid)) == 0u || pid == pref)
                continue;
            out.push_back(pid);
        }
        return out;
    }

    float max_unattended_food_raid_sec(uint8_t food_live_mask, uint8_t defended_mask) const
    {
        uint8_t elig = (uint8_t)(food_live_mask & (uint8_t)~defended_mask);
        float best = 0.0f;
        for (int p = 0; p < rivals::kMaxPlayers; p++) {
            if ((elig & (1u << p)) != 0u && food_raid_away_sec[p] > best)
                best = food_raid_away_sec[p];
        }
        return best;
    }

    void note_food_raid_triggered(uint8_t pid)
    {
        if (rivals::valid_player(pid)) {
            food_raid_away_sec[pid] = 0.0f;
            food_raid_rr = (uint8_t)((pid + 1) % rivals::kMaxPlayers);
        }
    }

    static uint8_t select_round_robin_player(uint8_t& rr_cursor, uint8_t live_mask)
    {
        if (live_mask == 0u)
            return kNoOwner;
        for (int off = 0; off < rivals::kMaxPlayers; off++) {
            uint8_t pid = (uint8_t)((rr_cursor + off) % rivals::kMaxPlayers);
            if ((live_mask & (1u << pid)) != 0u) {
                rr_cursor = (uint8_t)((pid + 1) % rivals::kMaxPlayers);
                return pid;
            }
        }
        return kNoOwner;
    }

    uint8_t next_ufo_target(uint8_t live_mask) { return select_round_robin_player(ufo_rr, live_mask); }

    // For Tribal vignettes (0x00DB60C0 / 0x00DB6530): player-owned villages spoof to themselves so Guest villages
    // evaluate rel = -1 (player-village vignettes) just like Host; NPC villages pick nearest active player tribe
    // (or round-robin fallback if no distance winner) so NPC relationship vignettes reflect Rival Guests too.
    uint8_t select_vignette_spoof_owner(uint8_t citizen_tribe_owner, uint8_t nearest_live_player,
                                        uint8_t live_mask)
    {
        if (rivals::valid_player(citizen_tribe_owner))
            return citizen_tribe_owner;
        if (rivals::valid_player(nearest_live_player) && (live_mask & (1u << nearest_live_player)) != 0u)
            return nearest_live_player;
        return select_round_robin_player(vignette_rr, live_mask);
    }
};

// BUG-2155: Preserve pending guest totem segments across temporary world::save_busy()/cinematic windows
// and validate owner, world/epoch, live NPC identity, and totem segment capacity before mutating the pole.
constexpr size_t kMaxGuestTotemSegments = 5;
constexpr size_t kMaxPendingGuestTotems = 32;

enum class TotemFlushAction : uint8_t {
    ClearAndAbort = 0, // inactive / not host / wrong stage -> drop pending queue
    DeferKeep = 1,     // temporary save_busy or cinematic -> keep pending items without recursive reposting
    Drain = 2,         // safe frame -> drain and validate each pending item
};

inline TotemFlushAction decide_guest_totem_flush(bool is_host_role, bool rivals_active, bool in_tribe_mode,
                                                 bool save_busy, bool cinematic_playing)
{
    if (!is_host_role || !rivals_active || !in_tribe_mode)
        return TotemFlushAction::ClearAndAbort;
    if (save_busy || cinematic_playing)
        return TotemFlushAction::DeferKeep;
    return TotemFlushAction::Drain;
}

struct GuestTotemValidation {
    bool valid = false;
    const char* reason = "";
};

inline GuestTotemValidation validate_pending_guest_totem(uint8_t pid, const std::string& expected_owner_key,
                                                         const std::string& current_owner_key,
                                                         bool guest_tribe_matches, uint32_t expected_world,
                                                         uint32_t current_world, uint32_t expected_epoch,
                                                         uint32_t current_epoch, bool npc_alive,
                                                         uint32_t expected_npc_pol, uint32_t current_npc_pol,
                                                         bool npc_is_player_or_reserved, size_t cur_segments,
                                                         size_t slot_capacity = kMaxGuestTotemSegments)
{
    if (!rivals::valid_player(pid) || pid == 0)
        return {false, "invalid_pid"};
    if (expected_epoch != current_epoch)
        return {false, "epoch_changed"};
    if (expected_world != 0 && current_world != expected_world)
        return {false, "world_changed"};
    if (!guest_tribe_matches)
        return {false, "tribe_changed"};
    if (!expected_owner_key.empty() && current_owner_key != expected_owner_key)
        return {false, "owner_changed"};
    if (!npc_alive || expected_npc_pol == 0 || current_npc_pol != expected_npc_pol || npc_is_player_or_reserved)
        return {false, "npc_invalid"};
    const size_t cap = std::min(slot_capacity, kMaxGuestTotemSegments);
    if (cur_segments >= cap)
        return {false, "cap_reached"};
    return {true, ""};
}

} // namespace tribe_rivals
