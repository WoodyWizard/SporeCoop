// Portable Space Rivals logic (WP-R6 of 0.8.0, BUG-1550, docs/11-rivals.md sections 11.3.5, 11.4, 11.7, 11.9).
// No Windows or SporeKit dependencies so native Linux ASan+UBSan unit tests cover every decision.
#pragma once

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include "host_world.h"
#include "rivals_logic.h"

namespace spacerivals {

// Chronicle Galaxy Core finale bonus (matches rivals::kPtsGalaxyCore in rivals_logic.h).
constexpr int32_t kPtsCoreFinale = ::rivals::kPtsGalaxyCore;

// Spore Space tool instance IDs (group 0x30608F0B, verified against Spore_Game.package and GOG 2024 SporeApp.exe).
constexpr uint32_t kToolPlanetBuster = 0x05475298u;    // Planet Buster (0x0BA5C1BF!0xDCF0CDB9)
constexpr uint32_t kToolFanaticalFrenzy = 0x1CC65FA3u; // Fanatical Frenzy (0x0BA5C1BF!0x06089937)
constexpr uint32_t kToolGravitationWave = 0xA43B6F38u; // Gravitation Wave (0x0BA5C1BF!0x06036020)

constexpr uint16_t kMinEmigCities = 1;
constexpr uint16_t kMaxEmigCities = 10;
constexpr uint16_t kDefaultEmigCities = 3;

constexpr int32_t kInfMissionGain = 15;
constexpr int32_t kInfTradeGain = 10;
constexpr int32_t kInfGiftGain = 10;
constexpr int32_t kInfAllyTrickle = 2;
constexpr double kInfAllyTrickleSecs = 60.0;
constexpr double kInfTradeGiftCooldownSecs = 60.0;   // GD-23: per-NPC trade/gift Influence earn cooldown
constexpr int32_t kSpaceMoneyPerInfluenceUnit = 1000; // GD-23: 50 base -> 50,000, 100 -> 100,000, 150 -> 150,000 Sporebucks
constexpr int32_t kSpaceDraftPayoutScale = 100;      // Civ->Space draft pick: 100 -> 10,000, 150 -> 15,000, 200 -> 20,000
constexpr float kSpaceNpcAllyRel = 70.0f;
constexpr float kSpaceNpcHostileRel = -25.0f;
constexpr float kSpaceNpcMaxRel = 95.0f;
constexpr size_t kMaxSpaceNpcUiEntries = 16;
constexpr uint32_t kSpiceRed = 0x1CA01562u; // Red Spice (default homeworld spice for emigration parity, GD-48)

// MSG_RIVALS_FACTION (Stage::Space) subkind payload ops.
enum EmigKind : uint8_t {
    EMIG_ASSIGN = 1, // host -> all: guest homeworld emigration assignment
    EMIG_ACK = 2,    // guest -> host: guest applied its emigrated homeworld
    EMIG_REQ = 3,    // guest -> host: guest requests its emigration assignment
};

enum NpcRelOp : uint8_t {
    NPCREL_TURN_AGAINST = 1,   // host -> target guest: apply hostile shift from rival influence
    NPCREL_SMOOTH_OVER = 2,    // host -> actor guest: apply friendly shift from own influence
    NPCREL_EARN_INF = 3,       // guest -> host: report earned influence from mission/trade/gift
    NPCREL_ALLY_CHRONICLE = 4, // guest -> host: report newly allied NPC empire for Chronicle scoring (GD-43)
};

enum CustomOp : uint8_t {
    OP_CHARGE_MONEY = 1,    // host -> guest: charge own Space sporebucks for influence purchase
    OP_FINALE_SUMMARY = 2,  // host -> all: Chronicle Galaxy Core finale summary + winner
    OP_HOMES_SYNC = 3,      // host -> all: sync all players' protected homeworlds (R7)
    OP_CORE_ENTERED = 4,    // guest -> host: report entering the galactic core
    OP_GRANT_MONEY = 5,     // host -> guest: grant Space sporebucks (Civ->Space draft payout)
    OP_GRANT_MONEY_ACK = 6, // guest -> host: confirm Civ->Space draft payout applied locally
    OP_COLONY_CAPTURED = 7, // winner -> host -> loser: War capture of rival non-homeworld colony (GD-22 / GD-43)
    OP_INF_DEBT = 8,        // guest -> host: report remaining unpaid Space Influence debt (GD-23)
};

// ---------------- R5: Emigration planet similarity & selection ----------------
struct HomeRef {
    uint32_t star_id = 0;
    uint32_t planet_id = 0;
    int32_t type = 5; // cPlanetRecord +0x28: 2=T0, 3=T1, 4=T2, 5=T3
    bool is_moon = false;
    float atmo = 0.5f;
    float temp = 0.5f;
    float water = 0.5f;
    uint16_t cities = kDefaultEmigCities;
    uint32_t spice_id = 0;    // GD-48: host homeworld spice instance ID (default Red 0x1CA01562)
    float dist_to_core = 0.0f; // GD-48: host homeworld radial distance to Galactic Core (0 = unspecified)
};

struct CandidatePlanet {
    uint32_t star_id = 0;
    uint32_t planet_id = 0;
    int32_t star_type = 3;   // cStarRecord +0x48: 1=GalacticCore, 2..6=normal stars
    int32_t planet_type = 2; // cPlanetRecord +0x28: 0=Asteroid, 1=GasGiant, 2..6=T0..T3
    int32_t tech_level = 0;  // cPlanetRecord +0x194: >=4 is civ/space empire
    bool is_moon = false;    // cPlanetRecord +0x2C bit 2 (0x4)
    bool star_owned = false; // cStarRecord +0x54 != 0xFFFFFFFF
    bool star_is_home = false;
    float dist_from_host = 0.0f;
    float atmo = 0.0f;
    float temp = 0.0f;
    float water = 0.0f;
    uint32_t spice_id = 0;     // GD-48: cPlanetRecord +0x198 spice instance ID
    float dist_to_core = 0.0f; // GD-48: radial distance from this star to Galactic Core
    std::string star_name;
    std::string planet_name;
};

inline int planet_tscore(int32_t planet_type)
{
    if (planet_type <= 2)
        return 0;
    if (planet_type == 3)
        return 1;
    if (planet_type == 4)
        return 2;
    return 3;
}

inline uint16_t clamp_emig_cities(int n)
{
    if (n < (int)kMinEmigCities)
        return kMinEmigCities;
    if (n > (int)kMaxEmigCities)
        return kMaxEmigCities;
    return (uint16_t)n;
}

inline float preferred_emigration_distance(::rivals::BaseDistance d)
{
    switch (d) {
    case ::rivals::BaseDistance::Near: return 12.0f;
    case ::rivals::BaseDistance::Far: return 55.0f;
    default: return 28.0f;
    }
}

inline bool is_suitable_emigration_planet(const CandidatePlanet& c, uint32_t host_home_star,
                                          const std::set<uint32_t>& reserved_stars)
{
    if (c.star_id == 0 || c.planet_id == 0 || c.star_id == host_home_star)
        return false;
    if (reserved_stars.count(c.star_id))
        return false;
    if (c.star_owned || c.star_is_home)
        return false;
    // BUG-1788 (SPACE-11): StarType 4..16 are real stars (incl. binary stars 7..12); reject core (1), black hole (2), proto-disk (3).
    if (c.star_type < 4 || c.star_type > 16)
        return false;
    if (c.planet_type < 2) // reject asteroid belts (0) and gas giants (1)
        return false;
    if (c.tech_level >= 4) // reject existing civilizations, empires, and scripted colony ruins
        return false;
    if (!std::isfinite(c.dist_from_host) || c.dist_from_host <= 0.01f)
        return false;
    return true;
}

// Lower score = better match for a guest's emigrated homeworld.
inline float score_emigration_planet(const CandidatePlanet& c, const HomeRef& ref, ::rivals::BaseDistance dist_pref)
{
    float score = 0.0f;
    // Match planet size class (full planet vs moon).
    if (c.is_moon != ref.is_moon)
        score += 400.0f;
    // Match terraforming tier closely, preferring higher T-scores when tied.
    int ct = planet_tscore(c.planet_type);
    int rt = planet_tscore(ref.type);
    score += std::fabs((float)(ct - rt)) * 60.0f;
    score -= (float)ct * 10.0f;
    // Climate similarity (atmosphere, temperature, water).
    float da = (std::isfinite(c.atmo) && std::isfinite(ref.atmo)) ? std::fabs(c.atmo - ref.atmo) : 1.0f;
    float dt = (std::isfinite(c.temp) && std::isfinite(ref.temp)) ? std::fabs(c.temp - ref.temp) : 1.0f;
    float dw = (std::isfinite(c.water) && std::isfinite(ref.water)) ? std::fabs(c.water - ref.water) : 1.0f;
    score += (da + dt + 0.5f * dw) * 30.0f;
    // Distance relative to the lobby's BaseDistance setting (Near / Middle / Far).
    float target_d = preferred_emigration_distance(dist_pref);
    score += std::fabs(c.dist_from_host - target_d) * 1.5f;
    // GD-48: Prefer matching Red spice (matching Host's homeworld) so guests do not get high-value Purple/Pink free.
    if (c.spice_id != 0u) {
        uint32_t want_spice = ref.spice_id != 0u ? ref.spice_id : kSpiceRed;
        if (c.spice_id != want_spice)
            score += 120.0f;
    }
    // GD-48: Match radial distance to the Galactic Core within tight tolerance (~5 pc) for fair Core race parity.
    if (std::isfinite(ref.dist_to_core) && std::isfinite(c.dist_to_core) &&
        ref.dist_to_core > 0.01f && c.dist_to_core > 0.01f) {
        float dcore = std::fabs(c.dist_to_core - ref.dist_to_core);
        if (dcore <= 5.0f)
            score += dcore * 4.0f;
        else
            score += 20.0f + (dcore - 5.0f) * 25.0f;
    }
    return score;
}

// Returns the index of the best suitable candidate planet, or -1 if none qualifies.
inline int pick_emigration_planet(const std::vector<CandidatePlanet>& cands, const HomeRef& ref,
                                  ::rivals::BaseDistance dist_pref, const std::set<uint32_t>& reserved_stars)
{
    int best = -1;
    float best_score = 1e30f;
    for (size_t i = 0; i < cands.size(); i++) {
        const auto& c = cands[i];
        if (!is_suitable_emigration_planet(c, ref.star_id, reserved_stars))
            continue;
        float sc = score_emigration_planet(c, ref, dist_pref);
        if (best < 0 || sc < best_score - 1e-4f ||
            (std::fabs(sc - best_score) <= 1e-4f && c.planet_id < cands[(size_t)best].planet_id)) {
            best = (int)i;
            best_score = sc;
        }
    }
    return best;
}

inline std::string format_emigration_notice(const std::string& old_planet, const std::string& new_planet, bool ru)
{
    std::string old_n = old_planet.empty() ? (ru ? "старую планету" : "your old homeworld") : old_planet;
    std::string new_n = new_planet.empty() ? (ru ? "новую планету" : "a new homeworld") : new_planet;
    if (ru)
        return "Ваш народ покинул " + old_n + " ради " + new_n;
    return "Your people left " + old_n + " for " + new_n;
}

// ---------------- R5: Persistent Emigration Assignment Table ----------------
// Periodic home broadcasts and direct guest requests share the same planet picker.
struct HostEmigrationSync {
    using Task = void (*)(void*);
    double next_at = 0;
    bool broadcast = false;
    bool pending = false;
    uint32_t epoch = 0;

    template <class Post>
    void request(double now, bool periodic, uint32_t world, Task run, Post post)
    {
        if (periodic) {
            if (now < next_at)
                return;
            next_at = now + 2.5;
        }
        broadcast |= periodic;
        if (!pending) {
            pending = true;
            epoch = world;
            post(run, this);
        }
    }

    bool take(uint32_t world, bool& send_homes)
    {
        const bool ready = pending && epoch == world;
        send_homes = ready && broadcast;
        pending = broadcast = false;
        return ready;
    }
};

struct EmigrationRecord {
    uint8_t player_id = 0;
    uint32_t orig_home_star = 0;
    uint32_t orig_home_planet = 0;
    uint32_t new_home_star = 0;
    uint32_t new_home_planet = 0;
    uint16_t target_cities = kDefaultEmigCities;
    std::string old_planet_name;
    std::string new_planet_name;
    bool applied = false;
    bool colony_pack_granted = false; // GD-48: persisted so rejoins/reloads never re-grant $150k Colony Packs

    bool valid() const { return new_home_star != 0 && new_home_planet != 0 && new_home_planet != orig_home_planet; }

    bool same_assignment(const EmigrationRecord& other) const
    {
        // The persistent record has no session player id.
        return valid() && orig_home_star == other.orig_home_star && orig_home_planet == other.orig_home_planet &&
               new_home_star == other.new_home_star && new_home_planet == other.new_home_planet;
    }

    // Only the host's save and the assigned copy are recognizable without runtime history.
    bool matches_home(uint32_t home) const
    {
        return valid() && home && home != 0xFFFFFFFFu && (home == orig_home_planet || home == new_home_planet);
    }
};

struct EmigrationStore {
    std::map<std::string, EmigrationRecord> by_key;

    static std::string sanitize(const std::string& s, size_t max_len = 64)
    {
        std::string out;
        out.reserve(std::min(s.size(), max_len));
        for (char c : s) {
            if (out.size() >= max_len)
                break;
            if (c == '\n' || c == '\r' || c == '\t' || c == '|')
                out.push_back(' ');
            else
                out.push_back(c);
        }
        return out;
    }

    std::vector<uint8_t> encode() const
    {
        std::string out;
        char buf[160];
        for (const auto& [k, r] : by_key) {
            if (k.empty() || !r.valid())
                continue;
            snprintf(buf, sizeof buf, "emig %s %u %u %u %u %u|", sanitize(k, 40).c_str(), (unsigned)r.orig_home_star,
                     (unsigned)r.orig_home_planet, (unsigned)r.new_home_star, (unsigned)r.new_home_planet,
                     (unsigned)r.target_cities);
            out += buf;
            out += sanitize(r.old_planet_name, 48);
            out += "|";
            out += sanitize(r.new_planet_name, 48);
            out += "|";
            out += r.colony_pack_granted ? "1" : "0";
            out += "\n";
        }
        return std::vector<uint8_t>(out.begin(), out.end());
    }

    bool decode(const std::vector<uint8_t>& blob)
    {
        by_key.clear();
        std::string text(blob.begin(), blob.end());
        size_t pos = 0;
        bool any = false;
        while (pos < text.size()) {
            size_t nl = text.find('\n', pos);
            std::string line = nl == std::string::npos ? text.substr(pos) : text.substr(pos, nl - pos);
            pos = nl == std::string::npos ? text.size() : nl + 1;
            if (line.rfind("emig ", 0) != 0)
                continue;
            size_t p1 = line.find('|');
            if (p1 == std::string::npos)
                continue;
            size_t p2 = line.find('|', p1 + 1);
            if (p2 == std::string::npos)
                continue;
            std::string head = line.substr(0, p1);
            char key[64] = {};
            unsigned os = 0, op = 0, ns = 0, np = 0, tc = kDefaultEmigCities;
            if (sscanf(head.c_str(), "emig %63s %u %u %u %u %u", key, &os, &op, &ns, &np, &tc) == 6 && ns != 0 &&
                np != 0 && np != op) {
                EmigrationRecord r;
                r.orig_home_star = os;
                r.orig_home_planet = op;
                r.new_home_star = ns;
                r.new_home_planet = np;
                r.target_cities = clamp_emig_cities((int)tc);
                r.old_planet_name = line.substr(p1 + 1, p2 - p1 - 1);
                size_t p3 = line.find('|', p2 + 1);
                if (p3 != std::string::npos) {
                    r.new_planet_name = line.substr(p2 + 1, p3 - p2 - 1);
                    r.colony_pack_granted = (atoi(line.substr(p3 + 1).c_str()) != 0);
                } else {
                    r.new_planet_name = line.substr(p2 + 1);
                    r.colony_pack_granted = false;
                }
                by_key[key] = std::move(r);
                any = true;
            }
        }
        return any;
    }

    // Only the live assignment is marked applied. The pack receipt also survives reload.
    bool acknowledge(EmigrationRecord* current, const std::string& key, const EmigrationRecord& ack)
    {
        if (!current || current->player_id != ack.player_id || !current->same_assignment(ack))
            return false;
        current->applied = true;
        if (ack.colony_pack_granted) {
            current->colony_pack_granted = true;
            auto it = by_key.find(key);
            if (!key.empty() && it != by_key.end() && it->second.same_assignment(ack))
                it->second.colony_pack_granted = true;
        }
        return true;
    }

    void adopt_key(const std::string& from, const std::string& to)
    {
        if (from.empty() || to.empty() || from == to)
            return;
        if (auto it = by_key.find(from); it != by_key.end()) {
            by_key[to] = std::move(it->second);
            by_key.erase(it);
        }
    }
};

// ---------------- R5: Guest Emigration Liftoff State Machine (BUG-1555) ----------------
// Distinguishes home creation, relinquishing the host's original homeworld, and traveling/teleporting
// away from the host's star so natural Civ -> Space entry (starting landed on host's planet with ctx==0)
// never strands the guest at the host's star after liftoff.
enum class EmigStep : uint8_t {
    None = 0,           // done or waiting for liftoff
    CreateHome = 1,     // claim/populate new homeworld + SetHomePlanet
    RelinquishHost = 2, // remove host homeworld from guest empire & SpacePlayerData
    TeleportHome = 3,   // jump away from host star to new home star (teleport_in_galaxy or travel_to_star)
};

struct GuestEmigMachine {
    uint32_t applied_epoch = 0;
    uint32_t applied_planet = 0;
    uint32_t origin_star = 0;
    uint32_t origin_planet = 0;
    bool home_created = false;
    bool host_relinquished = false;
    bool teleported = false;

    void reset() { *this = {}; }

    bool known_campaign(uint32_t epoch) const
    {
        return home_created && epoch && epoch == applied_epoch && origin_star && origin_planet;
    }

    bool accepts_campaign(uint32_t epoch, const EmigrationRecord& rec) const
    {
        return !known_campaign(epoch) || (origin_star == rec.orig_home_star && origin_planet == rec.orig_home_planet);
    }

    // A second assignment still names the host's origin A while our empire now lives on B.
    // Trust B only for the same campaign in the world where SetHomePlanet succeeded.
    bool matches_home(uint32_t epoch, const EmigrationRecord& rec, uint32_t home) const
    {
        return accepts_campaign(epoch, rec) &&
               (rec.matches_home(home) || (rec.valid() && known_campaign(epoch) && home == applied_planet));
    }

    bool needs_reapply(uint32_t epoch, uint32_t new_home_planet, uint32_t cur_empire_home_planet) const
    {
        if (!new_home_planet)
            return false;
        if (!home_created || applied_epoch != epoch || applied_planet != new_home_planet)
            return true;
        if (cur_empire_home_planet && cur_empire_home_planet != 0xFFFFFFFFu && cur_empire_home_planet != new_home_planet)
            return true;
        return false;
    }

    void mark_home_created(uint32_t epoch, uint32_t new_home_planet)
    {
        reset();
        applied_epoch = epoch;
        applied_planet = new_home_planet;
        home_created = true;
    }

    bool confirm_home(uint32_t epoch, const EmigrationRecord& rec, uint32_t home)
    {
        if (home != rec.new_home_planet || !matches_home(epoch, rec, home))
            return false;
        // Moving again in this campaign must not strip colonies earned since the first move.
        const bool already_relinquished = known_campaign(epoch) && host_relinquished;
        mark_home_created(epoch, home);
        host_relinquished = already_relinquished;
        origin_star = rec.orig_home_star;
        origin_planet = rec.orig_home_planet;
        return true;
    }

    bool can_relinquish_star(uint32_t star, uint32_t new_home_star, uint32_t owner, uint32_t me, bool mirror) const
    {
        return home_created && !host_relinquished && star != new_home_star && owner == me && !mirror;
    }

    bool can_unlock(uint32_t epoch, const EmigrationRecord& rec, uint32_t home) const
    {
        return home_created && applied_epoch == epoch && applied_planet == rec.new_home_planet &&
               home == applied_planet && matches_home(epoch, rec, home);
    }

    // Returns true when tick() should schedule apply_guest_emigration_task().
    // Pass 2 (#320 #8b): Pass `on_other_host_colony_surface` (true when ctx == 0 on any owned star
    // in emp+0x88 != new_home_star) so late Guests landed on a non-home Host colony do not spin at 60 Hz.
    bool needs_task(uint32_t epoch, const EmigrationRecord& rec, uint32_t cur_empire_home_planet, int ctx,
                    uint32_t active_planet, uint32_t active_star,
                    bool on_other_host_colony_surface = false) const
    {
        if (!matches_home(epoch, rec, cur_empire_home_planet))
            return false;
        if (needs_reapply(epoch, rec.new_home_planet, cur_empire_home_planet))
            return true;
        if (!host_relinquished) {
            bool on_host_surface =
                (ctx == 0 && (active_planet == rec.orig_home_planet || on_other_host_colony_surface));
            return !on_host_surface;
        }
        if (!teleported) {
            if (active_star == rec.orig_home_star)
                return ctx != 0; // wait until liftoff before jumping to new homeworld
            return active_star != 0;
        }
        return false;
    }

    // Returns the next pending phase to execute inside apply_guest_emigration_task().
    EmigStep next_step(uint32_t epoch, const EmigrationRecord& rec, uint32_t cur_empire_home_planet, int ctx,
                       uint32_t active_planet, uint32_t active_star,
                       bool on_other_host_colony_surface = false) const
    {
        if (!matches_home(epoch, rec, cur_empire_home_planet))
            return EmigStep::None;
        if (needs_reapply(epoch, rec.new_home_planet, cur_empire_home_planet))
            return EmigStep::CreateHome;
        if (!host_relinquished) {
            if (ctx == 0 && (active_planet == rec.orig_home_planet || on_other_host_colony_surface))
                return EmigStep::None; // deferred while landed on host's planet or colony
            return EmigStep::RelinquishHost;
        }
        if (!teleported && active_star == rec.orig_home_star && ctx != 0)
            return EmigStep::TeleportHome;
        return EmigStep::None;
    }
};

// ---------------- R5: Clean Relinquish & Null-Empire Invariants (BUG-1567) ----------------
// When a Space Rivals guest relinquishes the host's original home star (mEmpireID = 0xFFFFFFFF),
// leaving star/planet tech level at 5 violates Spore's invariant (tech 5 => non-null GetEmpire):
// Galaxy-view hover/click faults at 0x0106CA9F / 0x00FDC5FD ([NULL+0x84]), and EnterSolarSystem
// calls GetEmpireForStar -> AddStarOwnership -> UpdateAndGetColor with mHomeStarID == 0xFFFFFFFF,
// crashing at 0x00BB0F22 (FindStars reading NULL+0x3C).
constexpr uint32_t kRelinquishedTechLevel = 1u;      // TechLevel::Creature (non-empire)
constexpr uint32_t kEmpirePaletteBase = 0x53DBCF3u;  // Spore's 12 empire palette IDs
constexpr uint32_t kEmpirePaletteCount = 12u;

struct RelinquishedStarState {
    uint32_t empire_id = 0xFFFFFFFFu;
    uint32_t star_tech = 0;
    uint32_t star_flags = 0;
    std::vector<uint32_t> planet_techs;
};

inline bool is_orphaned_tech5_star(uint32_t empire_id, uint32_t star_tech)
{
    return empire_id == 0xFFFFFFFFu && star_tech == 5u;
}

inline void apply_clean_relinquish(RelinquishedStarState& st, bool clean_fix)
{
    st.empire_id = 0xFFFFFFFFu;
    st.star_flags &= ~0x7u;
    if (!clean_fix)
        return;
    for (uint32_t& pt : st.planet_techs)
        if (pt == 5u)
            pt = kRelinquishedTechLevel;
    if (st.star_tech == 5u)
        st.star_tech = kRelinquishedTechLevel;
}

inline uint32_t pick_color_fallback_home_star(uint32_t cur_home_star_id, bool cur_home_valid,
                                              const std::vector<uint32_t>& owned_star_ids)
{
    if (cur_home_valid && cur_home_star_id != 0 && cur_home_star_id != 0xFFFFFFFFu)
        return cur_home_star_id;
    for (uint32_t sid : owned_star_ids)
        if (sid != 0 && sid != 0xFFFFFFFFu)
            return sid;
    return 0xFFFFFFFFu;
}

inline uint32_t fallback_empire_palette_id(uint32_t pol_id)
{
    return kEmpirePaletteBase + (pol_id % kEmpirePaletteCount);
}

// ---------------- R7: Homeworld Inviolability Table ----------------
constexpr size_t kMaxOfflineProtectedHomes = 32;

struct ProtectedHome {
    uint8_t player_id = 0; // 0..3 active slot, 255 = offline persisted homeworld
    uint32_t star_id = 0;
    uint32_t planet_id = 0;
};

struct HomeProtectionTable {
    std::map<uint8_t, ProtectedHome> homes;          // active player_id -> homeworld
    std::map<uint32_t, ProtectedHome> offline_homes; // persisted/offline planet_id -> homeworld (survives slot reuse)

    void clear()
    {
        homes.clear();
        offline_homes.clear();
    }

    // BUG-1732: Full-table rebuild from Host OP_HOMES_SYNC so stale homeworlds from prior saves/emigrations
    // are pruned instead of staying R7-protected forever.
    void rebuild(const std::vector<ProtectedHome>& active_list,
                 const std::vector<std::pair<uint32_t, uint32_t>>& offline_list)
    {
        homes.clear();
        offline_homes.clear();
        for (const auto& h : active_list)
            set(h.player_id, h.star_id, h.planet_id);
        for (const auto& [sid, plid] : offline_list)
            add_offline(sid, plid);
    }

    void add_offline(uint32_t star_id, uint32_t planet_id)
    {
        if (star_id == 0 || planet_id == 0)
            return;
        for (const auto& [pid, h] : homes)
            if (h.planet_id == planet_id)
                return;
        if (offline_homes.count(planet_id) || offline_homes.size() < kMaxOfflineProtectedHomes)
            offline_homes[planet_id] = {255, star_id, planet_id};
    }

    void set(uint8_t player_id, uint32_t star_id, uint32_t planet_id)
    {
        if (!::rivals::valid_player(player_id) || star_id == 0 || planet_id == 0)
            return;
        if (auto it = homes.find(player_id); it != homes.end() && it->second.planet_id != planet_id) {
            // Preserve the displaced homeworld when a slot ID is reused by another player.
            bool held_elsewhere = false;
            for (const auto& [opid, oh] : homes) {
                if (opid != player_id && oh.planet_id == it->second.planet_id) {
                    held_elsewhere = true;
                    break;
                }
            }
            if (!held_elsewhere && (offline_homes.count(it->second.planet_id) ||
                                    offline_homes.size() < kMaxOfflineProtectedHomes))
                offline_homes[it->second.planet_id] = {255, it->second.star_id, it->second.planet_id};
        }
        offline_homes.erase(planet_id);
        homes[player_id] = {player_id, star_id, planet_id};
    }

    void mark_offline(uint8_t player_id)
    {
        auto it = homes.find(player_id);
        if (it == homes.end())
            return;
        ProtectedHome h = it->second;
        homes.erase(it);
        add_offline(h.star_id, h.planet_id);
    }

    void sync_from_store(const EmigrationStore& store)
    {
        for (const auto& [k, r] : store.by_key) {
            if (r.valid())
                add_offline(r.new_home_star, r.new_home_planet);
            if (r.orig_home_star && r.orig_home_planet)
                add_offline(r.orig_home_star, r.orig_home_planet);
        }
    }

    void erase(uint8_t player_id) { homes.erase(player_id); }

    size_t total_count() const { return homes.size() + offline_homes.size(); }

    bool is_protected_planet(uint32_t planet_id, uint8_t* owner_out = nullptr) const
    {
        if (planet_id == 0)
            return false;
        for (const auto& [pid, h] : homes) {
            if (h.planet_id == planet_id) {
                if (owner_out)
                    *owner_out = pid;
                return true;
            }
        }
        if (auto it = offline_homes.find(planet_id); it != offline_homes.end()) {
            if (owner_out)
                *owner_out = it->second.player_id;
            return true;
        }
        return false;
    }

    bool is_protected_star(uint32_t star_id, uint8_t* owner_out = nullptr) const
    {
        if (star_id == 0)
            return false;
        for (const auto& [pid, h] : homes) {
            if (h.star_id == star_id) {
                if (owner_out)
                    *owner_out = pid;
                return true;
            }
        }
        for (const auto& [plid, h] : offline_homes) {
            if (h.star_id == star_id) {
                if (owner_out)
                    *owner_out = h.player_id;
                return true;
            }
        }
        return false;
    }

    static bool is_banned_homeworld_tool(uint32_t tool_inst)
    {
        return tool_inst == kToolPlanetBuster || tool_inst == kToolFanaticalFrenzy ||
               tool_inst == kToolGravitationWave;
    }

    bool should_block_tool(uint32_t tool_inst, uint32_t active_planet, uint8_t* owner_out = nullptr) const
    {
        if (!is_banned_homeworld_tool(tool_inst))
            return false;
        return is_protected_planet(active_planet, owner_out);
    }

    bool should_block_capture(uint32_t target_star, uint32_t target_planet, bool emigrating_guard,
                              uint8_t* owner_out = nullptr) const
    {
        if (emigrating_guard)
            return false;
        if (target_planet && is_protected_planet(target_planet, owner_out))
            return true;
        if (target_star && is_protected_star(target_star, owner_out))
            return true;
        return false;
    }
};

inline std::string format_protection_notice(uint32_t tool_inst, bool is_capture, bool ru)
{
    if (tool_inst == kToolPlanetBuster) {
        return ru ? "Нельзя применить Планетодробитель против родной планеты игрока!"
                  : "Cannot use Planet Buster on a player's homeworld!";
    }
    if (is_capture || tool_inst == kToolFanaticalFrenzy) {
        return ru ? "Родную планету игрока нельзя захватить!"
                  : "A player's homeworld cannot be captured!";
    }
    return ru ? "Родная планета игрока защищена от уничтожения!"
              : "A player's homeworld cannot be destroyed!";
}

// ---------------- BUG-1582: R7 HP Floor, Cinematic Guards, Surface Orientation & Civ Cleanup ----------------
constexpr float kR7CityHpFloorMin = 100.0f;
constexpr float kR7CityHpFloorFrac = 0.20f;
constexpr uint32_t kToolPlaceColony = 0x733B280Cu; // placecolony (Colony Incredi-Pak)

// Safe HP floor restored on a protected homeworld city's hall/buildings when h_DestroyCity blocks destruction,
// so Spore stops re-invoking DestroyCity every simulation tick (fixes 67x infinite R7 spam).
inline float r7_city_hp_floor(float max_hp)
{
    if (!std::isfinite(max_hp) || max_hp <= 0.0f)
        return kR7CityHpFloorMin;
    float frac = max_hp * kR7CityHpFloorFrac;
    float base = std::min(max_hp, kR7CityHpFloorMin);
    return std::max(base, frac);
}

// Decide whether h_CaptureSystem / h_TransferStar should block a star transfer on a protected homeworld.
// Allows idempotent ownership refreshes (cur_owner_pol == new_pol), Space intro cinematic setup,
// and PvE Grox/NPC empire/pirate attackers (GD-21: immunity scoped strictly to rival player attackers).
inline bool r7_should_block_star_transfer(bool protected_star, bool emigrating_guard, bool cinematic_playing,
                                          uint32_t cur_owner_pol, uint32_t new_pol, bool is_rival_attacker = true)
{
    if (!protected_star || emigrating_guard || cinematic_playing || !is_rival_attacker)
        return false;
    if (new_pol != 0xFFFFFFFFu && cur_owner_pol == new_pol)
        return false;
    return true;
}

// Decide whether h_SetCaptureProgress should block city capture progress on a protected homeworld.
// Ignores intro cinematic transitions, self-pol updates, and PvE non-rival attackers (GD-21).
inline bool r7_should_block_city_capture(bool protected_planet, bool cinematic_playing, uint32_t city_pol,
                                         uint32_t attacker_pol, float pct, bool is_rival_attacker = true)
{
    if (!protected_planet || cinematic_playing || pct <= 0.0f || attacker_pol == 0xFFFFFFFFu || !is_rival_attacker)
        return false;
    if (city_pol != 0 && city_pol != 0xFFFFFFFFu && attacker_pol == city_pol)
        return false;
    return true;
}

// GD-21 (BUG-1815): Scope h_DestroyCity homeworld immunity strictly to rival player attackers so PvE Grox/NPCs/pirates work.
inline constexpr bool r7_should_block_destroy_city(bool protected_planet, bool is_rival_attacker)
{
    return protected_planet && is_rival_attacker;
}

// GD-21: Identify whether an attacker on a protected homeworld is a rival player (vs PvE Grox / NPC empire / pirate).
// - On another player's homeworld (home_owner != my_id): local player (attacker_pol == my_pol), any rival mirror,
//   or a relayed remote action counts as a rival attacker; NPC/Grox/pirate pols do not.
// - On our own homeworld (home_owner == my_id): only a rival mirror pol or relayed remote action counts as rival.
inline constexpr bool is_rival_homeworld_attacker(uint8_t home_owner, uint8_t my_id, uint32_t attacker_pol,
                                                  uint32_t my_pol, bool attacker_is_mirror, bool remote_action)
{
    if (remote_action || attacker_is_mirror)
        return true;
    if (home_owner != my_id && my_pol != 0u && my_pol != 0xFFFFFFFFu && attacker_pol == my_pol)
        return true;
    return false;
}

// GD-16 (BUG-1815): Hide and reject legacy Space rivalry mode switches whenever unified Rivals manages Space
// or Space stage mode is locked mid-session.
inline constexpr bool legacy_rivalry_mode_switch_blocked(bool rivals_enabled, bool space_is_rivals,
                                                         bool stage_locked_mid_session)
{
    return rivals_enabled && (space_is_rivals || stage_locked_mid_session);
}

// GD-21 (BUG-1815): Gate hostile Space world packets in Rivals mode:
// - Protected homeworld planets block ALL non-owner mutations (even at War).
// - Rival-owned non-homeworld planets require War between owner/receiver and origin.
// - Unowned planets and sender's own planets are allowed.
inline constexpr bool allow_rivals_world_packet(bool rivals_mode, bool protected_homeworld, bool sender_owns_planet,
                                                bool target_owned_by_rival, bool at_war_with_sender)
{
    if (!rivals_mode)
        return true;
    if (protected_homeworld && !sender_owns_planet)
        return false;
    if (target_owned_by_rival && !sender_owns_planet && !at_war_with_sender)
        return false;
    return true;
}

inline constexpr bool should_block_non_owner_homeworld_action(bool rivals_active, bool protected_homeworld,
                                                              bool local_owns_planet)
{
    return rivals_active && protected_homeworld && !local_owns_planet;
}

// GD-22 (BUG-1815): Relay War capture of a rival's non-homeworld colony so the loser loses the colony too.
inline constexpr bool should_relay_war_colony_capture(bool rivals_active, bool is_protected_home, bool at_war,
                                                      bool captured_by_me, uint8_t loser_id, uint8_t winner_id)
{
    return rivals_active && !is_protected_home && at_war && captured_by_me &&
           ::rivals::valid_player(loser_id) && ::rivals::valid_player(winner_id) && loser_id != winner_id;
}

// Suppress R7 protection notices during Space intro cinematics or self-inflicted/non-rival events.
inline bool r7_should_emit_notice(bool cinematic_playing, bool has_rival_attacker = true)
{
    return !cinematic_playing && has_rival_attacker;
}

// Pass 2 (#320 #8a): Determine whether a blocked DestroyCity on a protected homeworld has a real
// rival attacker (fixing the inverted `attacker_pol != my_pol()` check that suppressed the notice
// for the attacking player).
inline constexpr bool r7_destroy_has_attacker(uint32_t attacker_pol, uint32_t my_pol,
                                              bool attacker_is_mirror, bool remote_action)
{
    if (remote_action || attacker_is_mirror)
        return true;
    return attacker_pol != 0u && attacker_pol != 0xFFFFFFFFu && attacker_pol == my_pol;
}

// Pass 2 (#302 #8): In Space Rivals, native PlaceUberTurret (EP1 0x0102B790; GetPlayerEmpire at
// 0x0102B870) and PlaceBldg Embassy (EP1 0x00FF85D6 -> AddEmbassy) attribute placements to
// receiver's GetPlayerEmpire(). Decide how a remote PO_UBER_TURRET / PO_BUILDING is applied.
enum class RivalPlaceObjAction : uint8_t {
    ApplyNative = 0,       // Non-rivals or non-owner-bound building
    SkipRivalEmbassy = 1,  // Never grant receiver a free Embassy from a rival's placement
    RestampUberTurret = 2, // Spawn / persist Uber Turret attributed to rival's mirror pol (not receiver)
};

inline constexpr RivalPlaceObjAction classify_rival_place_object(bool rivals_mode, bool from_self,
                                                                 bool is_uber_turret, bool is_embassy)
{
    if (!rivals_mode || from_self)
        return RivalPlaceObjAction::ApplyNative;
    if (is_embassy)
        return RivalPlaceObjAction::SkipRivalEmbassy;
    if (is_uber_turret)
        return RivalPlaceObjAction::RestampUberTurret;
    return RivalPlaceObjAction::ApplyNative;
}

// Pass 2 (#302 #8): Decide how h_PlaceUber handles a call from Planet_Enter (EP1 0x00FF9DD6,
// return VA 0x00FF9DDB) versus direct tool placement (0x0105BCBA). Planet_Enter must never be
// blocked by homeworld protection and must never broadcast K_PLACE_OBJECT; in Space Rivals, if
// the active planet's star empire differs from my_pol and is valid, re-stamp the spawned Uber
// Turret UFO to planet_owner_pol so leaving & re-entering preserves rival ownership.
enum class PlaceUberHookAction : uint8_t {
    NormalTool = 0,
    PlanetEnterNative = 1,
    PlanetEnterRestamp = 2,
};

inline constexpr PlaceUberHookAction classify_place_uber_hook(bool from_planet_enter, bool rivals_mode,
                                                              uint32_t planet_owner_pol, uint32_t my_pol)
{
    if (!from_planet_enter)
        return PlaceUberHookAction::NormalTool;
    if (rivals_mode && planet_owner_pol != 0u && planet_owner_pol != 0xFFFFFFFFu &&
        planet_owner_pol != my_pol)
        return PlaceUberHookAction::PlanetEnterRestamp;
    return PlaceUberHookAction::PlanetEnterNative;
}

inline constexpr bool persist_offplanet_uber_only(RivalPlaceObjAction act)
{
    return act == RivalPlaceObjAction::ApplyNative || act == RivalPlaceObjAction::RestampUberTurret;
}

// Build a unit quaternion (x, y, z, w) that aligns a city's local +Z axis to the outward radial surface normal
// at planet position (x, y, z). Prevents cities from lying tilted on their sides at non-polar latitudes.
inline void city_surface_quat(float x, float y, float z, float q_out[4])
{
    float len2 = x * x + y * y + z * z;
    if (!std::isfinite(len2) || len2 < 1e-6f) {
        q_out[0] = 0.0f;
        q_out[1] = 0.0f;
        q_out[2] = 0.0f;
        q_out[3] = 1.0f;
        return;
    }
    float inv = 1.0f / std::sqrt(len2);
    float ux = x * inv, uy = y * inv, uz = z * inv;
    if (uz < -0.9999f) {
        // 180 deg rotation around +X aligns +Z to -Z.
        q_out[0] = 1.0f;
        q_out[1] = 0.0f;
        q_out[2] = 0.0f;
        q_out[3] = 0.0f;
        return;
    }
    float s = std::sqrt((1.0f + uz) * 2.0f);
    float qx = -uy / s;
    float qy = ux / s;
    float qz = 0.0f;
    float qw = 0.5f * s;
    float qlen = std::sqrt(qx * qx + qy * qy + qz * qz + qw * qw);
    if (qlen > 1e-6f) {
        qx /= qlen;
        qy /= qlen;
        qz /= qlen;
        qw /= qlen;
    }
    q_out[0] = qx;
    q_out[1] = qy;
    q_out[2] = qz;
    q_out[3] = qw;
}

// Returns true when quaternion (qx, qy, qz, qw) is valid and its rotated +Z axis points radially outward at (x, y, z).
inline bool city_quat_upright(float x, float y, float z, float qx, float qy, float qz, float qw)
{
    float len2 = x * x + y * y + z * z;
    float qn2 = qx * qx + qy * qy + qz * qz + qw * qw;
    if (!std::isfinite(len2) || len2 < 1e-6f || !std::isfinite(qn2) || qn2 < 0.01f)
        return false;
    float inv_q = 1.0f / std::sqrt(qn2);
    qx *= inv_q;
    qy *= inv_q;
    qz *= inv_q;
    qw *= inv_q;
    // Rotated +Z column of unit quaternion.
    float rx = 2.0f * (qx * qz + qw * qy);
    float ry = 2.0f * (qy * qz - qw * qx);
    float rz = 1.0f - 2.0f * (qx * qx + qy * qy);
    float inv_p = 1.0f / std::sqrt(len2);
    float dot = rx * (x * inv_p) + ry * (y * inv_p) + rz * (z * inv_p);
    return std::isfinite(dot) && dot >= 0.70f;
}

// Civ -> Space homeworld cleanup predicates: identify leftover foreign Civ-stage vehicles and rival cities.
inline bool should_cleanup_civ_vehicle(uint32_t veh_pol, uint32_t my_pol)
{
    if (my_pol == 0 || my_pol == 0xFFFFFFFFu)
        return false;
    return veh_pol != my_pol;
}

inline bool should_unify_civ_city(uint32_t city_pol, uint32_t my_pol)
{
    if (my_pol == 0 || my_pol == 0xFFFFFFFFu)
        return false;
    if (city_pol == 0 || city_pol == 0xFFFFFFFFu)
        return false;
    return city_pol != my_pol;
}

// Space Rivals emigrated guest starter unlock plan: unlocks Space tutorial travel gates (Story201 / Flight School)
// so an emigrated guest is never trapped in its new home star system or locked out of Colony Packs.
struct EmigUnlockPlan {
    bool set_first_comm = false;
    bool set_flight_school = false;
    bool set_mission201 = false;
    bool grant_interplanetary = false;
    bool grant_interstellar = false;
    bool grant_scan = false;
    bool grant_laser = false;
    bool grant_abduct = false;
    bool grant_drop_cargo = false;
    bool grant_health = false;
    bool grant_energy = false;
    bool grant_place_colony = false;

    bool any_flag() const { return set_first_comm || set_flight_school || set_mission201; }
    bool any_tool() const
    {
        return grant_interplanetary || grant_interstellar || grant_scan || grant_laser || grant_abduct ||
               grant_drop_cargo || grant_health || grant_energy || grant_place_colony;
    }
    bool any() const { return any_flag() || any_tool(); }
};

inline EmigUnlockPlan emigration_unlock_plan(bool fix, bool active, bool is_host, bool home_created, bool hold_grants,
                                             bool has_mm, bool has_inv, bool first_comm, bool flight_school,
                                             bool mission201, bool has_interplanetary, bool has_interstellar,
                                             bool has_scan, bool has_laser, bool has_abduct, bool has_drop_cargo,
                                             bool has_health, bool has_energy, bool has_place_colony,
                                             bool colony_pack_already_granted)
{
    EmigUnlockPlan p;
    if (!fix || !active || is_host || !home_created)
        return p;
    if (has_mm) {
        p.set_first_comm = !first_comm;
        p.set_flight_school = !flight_school;
        p.set_mission201 = !mission201;
    }
    if (has_inv && !hold_grants) {
        p.grant_interplanetary = !has_interplanetary;
        p.grant_interstellar = !has_interstellar;
        p.grant_scan = !has_scan;
        p.grant_laser = !has_laser;
        p.grant_abduct = !has_abduct;
        p.grant_drop_cargo = !has_drop_cargo;
        p.grant_health = !has_health;
        p.grant_energy = !has_energy;
        p.grant_place_colony = !has_place_colony && !colony_pack_already_granted;
    }
    return p;
}

// Defer emigrated guest jump while intro cinematics play, cargo restore holds grants,
// or the Interstellar Drive has not yet been confirmed in inventory (SP-08).
inline bool should_defer_emig_teleport(bool verify_fix, bool cinematic_playing, bool hold_grants,
                                       bool has_interstellar_drive)
{
    return verify_fix && (cinematic_playing || hold_grants || !has_interstellar_drive);
}

// Basic validity check for a Space NPC political ID (high bit set, not 0xFFFFFFFF) when the host
// has not yet visited a guest's emigrated region (SP-05).
inline bool is_valid_space_npc_pol_id(uint32_t pol)
{
    return (pol & 0x80000000u) != 0 && pol != 0xFFFFFFFFu;
}

// Unified Space Rivals jump/fly/ally permission check (SP-04, SP-12).
// space_rel_val matches spaceext::Relation (0=Ally, 1=Neutral, 2=War).
inline bool can_jump_to_partner_rel(bool space_rivals_on, bool unified_rivals_on, ::rivals::Relation unified_rel,
                                    uint8_t space_rel_val)
{
    if (!space_rivals_on && !unified_rivals_on)
        return true;
    if (unified_rivals_on)
        return unified_rel == ::rivals::Relation::Ally;
    return space_rel_val == 0;
}

// E4 (SP-10): Select active F9 Space proposals from typed rivals::Proposal entries when unified
// Space Rivals is active (ignoring stale legacy proposals), or fall back to legacy proposals when off.
struct SpaceProposal {
    uint8_t from = 0;
    uint8_t to = 0;
    bool peace = false;
};

inline std::vector<SpaceProposal> select_space_proposals(bool unified_active,
                                                         const std::vector<::rivals::Proposal>& unified_props,
                                                         const std::vector<SpaceProposal>& legacy_props)
{
    std::vector<SpaceProposal> out;
    if (unified_active) {
        out.reserve(unified_props.size());
        for (const auto& rp : unified_props) {
            if (!::rivals::valid_player(rp.from) || !::rivals::valid_player(rp.to) || rp.from == rp.to)
                continue;
            out.push_back({rp.from, rp.to, rp.kind == ::rivals::ProposalKind::Peace});
        }
        return out;
    }
    out.reserve(legacy_props.size());
    for (const auto& lp : legacy_props) {
        if (!::rivals::valid_player(lp.from) || !::rivals::valid_player(lp.to) || lp.from == lp.to)
            continue;
        out.push_back(lp);
    }
    return out;
}

// ---------------- Space NPC Empire Influence Helpers ----------------
inline int32_t influence_gain_for_event(uint32_t ev_id, std::string* reason_out = nullptr)
{
    auto set_r = [&](const char* r) {
        if (reason_out)
            *reason_out = r;
    };
    switch (ev_id) {
    case 0x0526E519u: // mission completed
        set_r("mission");
        return kInfMissionGain;
    case 0x0526E527u:
    case 0x0667AF08u:
    case 0x0526E4EEu: // trade
        set_r("trade");
        return kInfTradeGain;
    case 0x0526E51Fu:
    case 0x0526E4F2u: // gift
        set_r("gift");
        return kInfGiftGain;
    default:
        return 0;
    }
}

// Rotating Spore diplomacy event IDs so repeated TurnAgainst / SmoothOver actions stack cleanly.
inline uint32_t hostile_influence_event(uint32_t seq)
{
    static constexpr uint32_t kHostile[4] = {0x0526E4FEu, 0x0526E50Eu, 0x05F62736u, 0x0594AFFFu};
    return kHostile[seq % 4];
}

inline uint32_t friendly_influence_event(uint32_t seq)
{
    static constexpr uint32_t kFriendly[4] = {0x0526E51Fu, 0x0526E4E5u, 0x0526E4F2u, 0x05B6CF09u};
    return kFriendly[seq % 4];
}

// Space-scaled influence purchase cost and Civ->Space draft payout (BUG-1555).
inline int32_t influence_buy_space_cost(int32_t base_price)
{
    if (base_price <= 0)
        return 0;
    int64_t scaled = (int64_t)base_price * kSpaceMoneyPerInfluenceUnit;
    if (scaled > 99999999LL)
        scaled = 99999999LL;
    return (int32_t)scaled;
}

inline int32_t space_draft_payout_money(int32_t raw_payout)
{
    if (raw_payout <= 0)
        return 0;
    int64_t scaled = (int64_t)raw_payout * kSpaceDraftPayoutScale;
    if (scaled > 99999999LL)
        scaled = 99999999LL;
    return (int32_t)scaled;
}

// ---------------- F9 Influence UI: discovered Space NPC empires (BUG-1555) ----------------
struct SpaceNpcSnapshot {
    uint32_t pol_id = 0;
    std::string name;
    float rel = 0.0f;
    bool flag_ally = false;
    bool flag_war = false;
};

struct SpaceNpcUiItem {
    uint32_t npc_id = 0;
    std::string label;
    bool allied = false;
    bool hostile = false;
    bool can_turn = false;
    bool can_protect = false;
    bool can_smooth = false;
};

inline std::string format_space_npc_label(const SpaceNpcSnapshot& s, int ordinal)
{
    auto is_missing_name = [](const std::string& v) {
        size_t a = 0, b = v.size();
        while (a < b && (unsigned char)v[a] <= ' ')
            a++;
        while (b > a && (unsigned char)v[b - 1] <= ' ')
            b--;
        if (a == b)
            return true;
        std::string lo;
        lo.reserve(b - a);
        for (size_t i = a; i < b; i++)
            lo.push_back((char)std::tolower((unsigned char)v[i]));
        return lo == "unknown" || lo == "(unknown)";
    };
    // BUG-1601: replace empty or literal "unknown" empire placeholder strings with a clean "Empire #N" label.
    std::string nm = is_missing_name(s.name) ? ("Empire #" + std::to_string(ordinal)) : s.name;
    float r = std::isfinite(s.rel) ? s.rel : 0.0f;
    // Pass 3 (SGA-18): Gate allied status strictly on flag_ally (flags & 2), matching allied_npc_pols().
    bool ally = s.flag_ally;
    bool war = s.flag_war || (!ally && r <= kSpaceNpcHostileRel);
    char tail[64];
    if (ally)
        snprintf(tail, sizeof tail, " (Ally, %+.0f)", r);
    else if (war)
        snprintf(tail, sizeof tail, " (War, %+.0f)", r);
    else
        snprintf(tail, sizeof tail, " (%+.0f)", r);
    return nm + tail;
}

inline std::vector<SpaceNpcUiItem> build_space_npc_list_capped(std::vector<SpaceNpcSnapshot> snaps, bool has_rival,
                                                               size_t max_entries)
{
    // Pass 3 (SGA-18): Prioritize Allied (0) and Hostile/War (1) ahead of Neutral (2) so Hostile NPCs
    // are never evicted by neutral discoveries from either the F9 UI list or guest_sync_npc_rels.
    auto rank_of = [](const SpaceNpcSnapshot& s) -> int {
        float r = std::isfinite(s.rel) ? s.rel : 0.0f;
        if (s.flag_ally)
            return 0; // allied first
        if (s.flag_war || r <= kSpaceNpcHostileRel)
            return 1; // hostile second (ahead of neutral)
        return 2;     // neutral last
    };
    std::sort(snaps.begin(), snaps.end(), [&](const SpaceNpcSnapshot& a, const SpaceNpcSnapshot& b) {
        int ra = rank_of(a), rb = rank_of(b);
        if (ra != rb)
            return ra < rb;
        if (a.name != b.name)
            return a.name < b.name;
        return a.pol_id < b.pol_id;
    });
    std::vector<SpaceNpcUiItem> out;
    int ord = 1;
    for (const auto& s : snaps) {
        if (!s.pol_id)
            continue;
        if (out.size() >= max_entries)
            break;
        float r = std::isfinite(s.rel) ? s.rel : 0.0f;
        SpaceNpcUiItem item;
        item.npc_id = s.pol_id;
        item.label = format_space_npc_label(s, ord++);
        item.allied = s.flag_ally; // Pass 3 (SGA-18): strictly flags & 2
        item.hostile = s.flag_war || (!item.allied && r <= kSpaceNpcHostileRel);
        item.can_turn = has_rival;
        item.can_protect = item.allied;
        item.can_smooth = r < kSpaceNpcMaxRel;
        out.push_back(std::move(item));
    }
    return out;
}

inline std::vector<SpaceNpcUiItem> build_space_npc_ui_list(std::vector<SpaceNpcSnapshot> snaps, bool has_rival)
{
    return build_space_npc_list_capped(std::move(snaps), has_rival, kMaxSpaceNpcUiEntries);
}

// ---------------- Space Race Progress & Chronicle Galaxy Core Finale ----------------
constexpr int32_t kMaxSpaceMoney = 99999999;
constexpr float kMaxDistToCore = 1e6f;
constexpr double kPeerInfEarnCooldownSecs = 60.0; // GD-23: 60s per-(peer, npc) trade/gift Influence cooldown

// GD-23 (BUG-1815): Deduct Influence purchase charge and carry any unpaid shortfall into debt_inout
// so Guests cannot buy Influence on credit and have the unpaid balance silently forgiven.
inline int32_t apply_money_charge_with_debt(int32_t cur_money, int32_t charge, int32_t& debt_inout)
{
    int64_t owed = (int64_t)std::max(0, debt_inout) + (int64_t)std::max(0, charge);
    if (owed > kMaxSpaceMoney)
        owed = kMaxSpaceMoney;
    int32_t avail = std::max(0, cur_money);
    int32_t deduct = (int32_t)std::min<int64_t>(avail, owed);
    debt_inout = (int32_t)(owed - deduct);
    return deduct;
}

inline constexpr bool can_buy_influence_with_debt(int32_t cur_money, int32_t cost, int32_t debt)
{
    return debt <= 0 && cur_money >= cost;
}

// GD-43 (BUG-1815): Deduplicated, capped Space Chronicle point tracker (Host authoritative).
struct SpaceChronicleTracker {
    static constexpr size_t kMaxColonyAwardsPerPlayer = 10; // 10 * 10 = 100 pts max
    static constexpr size_t kMaxAllyAwardsPerPlayer = 16;   // 16 * 20 = 320 pts max
    static constexpr size_t kMaxWarAwardsPerPlayer = 16;    // 16 * 40 = 640 pts max

    std::set<uint32_t> colonies[::rivals::kMaxPlayers];
    std::set<uint32_t> baseline_colonies[::rivals::kMaxPlayers];
    bool baseline_set[::rivals::kMaxPlayers] = {};
    std::set<uint32_t> allies[::rivals::kMaxPlayers];
    std::set<uint32_t> baseline_allies[::rivals::kMaxPlayers];
    bool ally_baseline_set[::rivals::kMaxPlayers] = {};
    std::set<uint32_t> wars_won[::rivals::kMaxPlayers];

    void reset()
    {
        for (int i = 0; i < ::rivals::kMaxPlayers; i++) {
            colonies[i].clear();
            baseline_colonies[i].clear();
            baseline_set[i] = false;
            allies[i].clear();
            baseline_allies[i].clear();
            ally_baseline_set[i] = false;
            wars_won[i].clear();
        }
    }

    // Pass 4 (SGA-08): Clear only ephemeral per-session scan baselines while preserving persisted
    // colonies/allies/wars_won dedup sets across on_session_end() for post-disconnect disk_save().
    void clear_baselines()
    {
        for (int i = 0; i < ::rivals::kMaxPlayers; i++) {
            baseline_colonies[i].clear();
            baseline_set[i] = false;
            baseline_allies[i].clear();
            ally_baseline_set[i] = false;
        }
    }

    void seed_colonies(uint8_t pid, const std::vector<uint32_t>& initial_planets)
    {
        if (!::rivals::valid_player(pid) || baseline_set[pid])
            return;
        baseline_set[pid] = true;
        for (uint32_t pl : initial_planets)
            if (pl)
                baseline_colonies[pid].insert(pl);
    }

    int32_t note_colony(uint8_t pid, uint32_t planet_id, bool is_homeworld)
    {
        if (!::rivals::valid_player(pid) || !planet_id || is_homeworld)
            return 0;
        if (baseline_colonies[pid].count(planet_id))
            return 0;
        if (colonies[pid].size() >= kMaxColonyAwardsPerPlayer)
            return 0;
        if (!colonies[pid].insert(planet_id).second)
            return 0;
        return ::rivals::kPtsSpaceColony;
    }

    void seed_allies(uint8_t pid, const std::vector<uint32_t>& initial_npcs)
    {
        if (!::rivals::valid_player(pid) || ally_baseline_set[pid])
            return;
        ally_baseline_set[pid] = true;
        for (uint32_t npc : initial_npcs)
            if (npc)
                baseline_allies[pid].insert(npc);
    }

    int32_t note_ally(uint8_t pid, uint32_t npc_pol)
    {
        if (!::rivals::valid_player(pid) || !npc_pol)
            return 0;
        if (baseline_allies[pid].count(npc_pol))
            return 0;
        if (allies[pid].size() >= kMaxAllyAwardsPerPlayer)
            return 0;
        if (!allies[pid].insert(npc_pol).second)
            return 0;
        return ::rivals::kPtsSpaceAlly;
    }

    int32_t note_war_capture(uint8_t winner_id, uint32_t star_id, bool is_homeworld)
    {
        if (!::rivals::valid_player(winner_id) || !star_id || is_homeworld)
            return 0;
        if (wars_won[winner_id].size() >= kMaxWarAwardsPerPlayer)
            return 0;
        if (!wars_won[winner_id].insert(star_id).second)
            return 0;
        return ::rivals::kPtsWarWon;
    }

    bool has_any() const
    {
        for (int i = 0; i < ::rivals::kMaxPlayers; i++)
            if (!colonies[i].empty() || !allies[i].empty() || !wars_won[i].empty())
                return true;
        return false;
    }
};

// Pass 3 (SGA-03): Gate tick() colony-loss task scheduling on at least one queued star_id != landed star.
inline bool has_drainable_colony_loss(const std::vector<uint32_t>& pending_star_ids, uint32_t landed_star_id)
{
    for (uint32_t sid : pending_star_ids)
        if (sid != 0u && (landed_star_id == 0u || sid != landed_star_id))
            return true;
    return false;
}

// Pass 3 (SGA-33): Track recent per-player owned colony stars on Host with a bounded grace window so
// OP_COLONY_CAPTURED rejects spoofed star IDs while tolerating concurrent roster drops during capture.
struct RecentStarOwnership {
    static constexpr double kGraceSecs = 15.0;
    static constexpr size_t kMaxStarsPerPlayer = 128;

    std::map<uint32_t, double> by_player[::rivals::kMaxPlayers];

    void clear()
    {
        for (int i = 0; i < ::rivals::kMaxPlayers; i++)
            by_player[i].clear();
    }

    void on_leave(uint8_t pid)
    {
        if (::rivals::valid_player(pid))
            by_player[pid].clear();
    }

    size_t count_for(uint8_t pid) const
    {
        return ::rivals::valid_player(pid) ? by_player[pid].size() : 0u;
    }

    void note(uint8_t pid, uint32_t star_id, double now)
    {
        if (!::rivals::valid_player(pid) || !star_id || star_id == 0xFFFFFFFFu)
            return;
        auto& m = by_player[pid];
        if (!m.count(star_id) && m.size() >= kMaxStarsPerPlayer) {
            for (auto it = m.begin(); it != m.end();)
                it = (now - it->second > kGraceSecs) ? m.erase(it) : std::next(it);
            if (m.size() >= kMaxStarsPerPlayer)
                return;
        }
        m[star_id] = now;
    }

    bool owned_recently(uint8_t pid, uint32_t star_id, double now) const
    {
        if (!::rivals::valid_player(pid) || !star_id)
            return false;
        const auto& m = by_player[pid];
        auto it = m.find(star_id);
        return it != m.end() && now - it->second <= kGraceSecs;
    }
};

struct SpaceRaceStats {
    int32_t money = 0;
    uint16_t colonies = 0;
    uint16_t stars = 0;
    uint16_t allied_npcs = 0;
    float dist_to_core = 0.0f;
};

// Validate and clamp a guest-reported SK_PROGRESS payload before storing it on Host.
// Rejects non-finite or out-of-range dist_to_core; clamps money to [0, 99999999].
inline bool sanitize_race_stats(SpaceRaceStats& s)
{
    if (!std::isfinite(s.dist_to_core) || s.dist_to_core < 0.0f || s.dist_to_core > kMaxDistToCore)
        return false;
    if (s.money < 0)
        s.money = 0;
    else if (s.money > kMaxSpaceMoney)
        s.money = kMaxSpaceMoney;
    return true;
}

// ---------------- Civ -> Space Draft Payout Delivery & ACK Rules ----------------
constexpr double kDraftPayoutRetrySecs = 5.0;

inline bool host_can_deliver_civ_draft_payout(bool in_space, bool space_rivals_wanted, bool space_rivals_active)
{
    if (!in_space)
        return false;
    return !space_rivals_wanted || space_rivals_active;
}

inline bool guest_ready_for_civ_draft_payout(bool space_rivals_wanted, bool emig_applied, bool has_roster)
{
    return space_rivals_wanted ? emig_applied : has_roster;
}

inline bool guest_can_apply_civ_draft_payout(bool in_space, bool space_other, bool space_rivals_wanted,
                                             bool space_rivals_active, bool budget_known, bool emig_valid,
                                             bool emig_home_created)
{
    if (!in_space || space_other)
        return false;
    if (!space_rivals_wanted)
        return true;
    return space_rivals_active && budget_known && (!emig_valid || emig_home_created);
}

struct DraftPayoutInflight {
    uint32_t seq = 0;
    int32_t amount = 0;
    double last_sent = 0.0;
};

struct DraftPayoutTracker {
    uint32_t next_seq = 1;
    std::map<uint8_t, DraftPayoutInflight> inflight;

    void clear()
    {
        inflight.clear();
        next_seq = 1;
    }

    void on_leave(uint8_t player_id) { inflight.erase(player_id); }

    bool prepare_send(uint8_t player_id, int32_t amount, double now, uint32_t& seq_out)
    {
        if (!::rivals::valid_player(player_id) || player_id == 0 || amount <= 0)
            return false;
        auto it = inflight.find(player_id);
        if (it == inflight.end() || it->second.amount != amount) {
            uint32_t s = next_seq++;
            if (s == 0)
                s = next_seq++;
            inflight[player_id] = {s, amount, now};
            seq_out = s;
            return true;
        }
        if (now - it->second.last_sent >= kDraftPayoutRetrySecs) {
            it->second.last_sent = now;
            seq_out = it->second.seq;
            return true;
        }
        return false;
    }

    bool on_ack(uint8_t player_id, uint32_t seq)
    {
        auto it = inflight.find(player_id);
        if (it == inflight.end() || it->second.seq == 0 || it->second.seq != seq)
            return false;
        inflight.erase(it);
        return true;
    }
};

inline ::rivals::PlayerProgress build_player_progress(uint8_t player_id, const SpaceRaceStats& s)
{
    ::rivals::PlayerProgress p;
    p.player_id = player_id;
    p.present = true;
    p.primary = (float)s.colonies;
    p.secondary = (float)s.money;
    p.stat_a = s.stars;
    p.stat_b = s.allied_npcs;
    p.extra = std::isfinite(s.dist_to_core) && s.dist_to_core >= 0.0f ? s.dist_to_core : 0.0f;
    return p;
}

struct FinaleState {
    bool awarded = false;
    uint8_t first_player = 255;
    uint8_t winner = 255;
    int32_t bonus = kPtsCoreFinale;
    int32_t totals[::rivals::kMaxPlayers] = {};

    void reset()
    {
        awarded = false;
        first_player = 255;
        winner = 255;
        bonus = kPtsCoreFinale;
        for (int i = 0; i < ::rivals::kMaxPlayers; i++)
            totals[i] = 0;
    }

    // Returns true only for the first valid player to enter the galaxy core.
    bool claim_first(uint8_t player_id)
    {
        if (awarded || !::rivals::valid_player(player_id))
            return false;
        awarded = true;
        first_player = player_id;
        return true;
    }

    void snapshot_chronicle(const ::rivals::Chronicle& chr)
    {
        for (int i = 0; i < ::rivals::kMaxPlayers; i++)
            totals[i] = chr.totals[i];
        uint8_t ldr = chr.leader();
        winner = ::rivals::valid_player(ldr) ? ldr : first_player;
    }

    std::string format_summary(const std::string names[::rivals::kMaxPlayers],
                               const bool present[::rivals::kMaxPlayers], bool ru) const
    {
        if (!awarded)
            return "";
        std::string first_n = ::rivals::valid_player(first_player) && !names[first_player].empty()
                                  ? names[first_player]
                                  : ("P" + std::to_string(first_player));
        std::string win_n = ::rivals::valid_player(winner) && !names[winner].empty()
                                ? names[winner]
                                : ("P" + std::to_string(winner));
        char head[220];
        if (ru) {
            snprintf(head, sizeof head,
                     "Финал Хроники (ядро галактики): %s первым(ой) вошёл(ла) в ядро (+%d). Победитель: %s! Очки:",
                     first_n.c_str(), (int)bonus, win_n.c_str());
        } else {
            snprintf(head, sizeof head,
                     "Chronicle Finale (Galaxy Core): %s reached the core first (+%d). Winner: %s! Totals:",
                     first_n.c_str(), (int)bonus, win_n.c_str());
        }
        std::string out = head;
        for (int i = 0; i < ::rivals::kMaxPlayers; i++) {
            if (!present[i] && totals[i] == 0)
                continue;
            std::string nm = names[i].empty() ? ("P" + std::to_string(i)) : names[i];
            char item[96];
            snprintf(item, sizeof item, " %s=%d", nm.c_str(), (int)totals[i]);
            out += item;
        }
        out += ru ? ". Игра продолжается." : ". The game continues.";
        return out;
    }
};

struct PendingHostMoney {
    uint32_t epoch = 0;
    int delta = 0;
};

// Partition Host split/merge budget deltas inside apply_pending_money_task():
// - Drop all items if !connected || !is_host.
// - Drop stale-epoch items (epoch != cur_epoch).
// - Apply matching-epoch deltas if in_space && has_money_ptr; otherwise retain them so
//   rivalry::tick() re-schedules once Host returns to Space.
inline void partition_pending_host_money(const std::vector<PendingHostMoney>& items, bool connected, bool is_host,
                                         bool in_space, bool has_money_ptr, uint32_t cur_epoch,
                                         std::vector<int>& apply_deltas, std::vector<PendingHostMoney>& remaining_out)
{
    apply_deltas.clear();
    remaining_out.clear();
    if (!connected || !is_host)
        return;
    for (const auto& item : items) {
        if (item.epoch != cur_epoch)
            continue;
        if (in_space && has_money_ptr)
            apply_deltas.push_back(item.delta);
        else
            remaining_out.push_back(item);
    }
}

// Preserve accepted Rivals->Allies K_MERGE_FIX deltas while the host is temporarily outside Space
// (e.g. in an Editor), applying them once back in the same Space world and discarding on disconnect,
// Rivals re-enable, or world epoch change.
inline void partition_pending_merge_fixes(const std::vector<PendingHostMoney>& items, bool connected, bool is_host,
                                          bool rivals_on, bool in_space, bool has_money_ptr, uint32_t cur_epoch,
                                          std::vector<int>& apply_deltas, std::vector<PendingHostMoney>& remaining_out)
{
    std::vector<PendingHostMoney> kept;
    apply_deltas.clear();
    if (connected && is_host && !rivals_on) {
        for (const auto& item : items) {
            if (cur_epoch != 0 && item.epoch != cur_epoch)
                continue;
            if (in_space && has_money_ptr)
                apply_deltas.push_back(item.delta);
            else
                kept.push_back(item);
        }
    }
    remaining_out = std::move(kept);
}

// Pass 3 (SGA-20): Space Rivals persistent store v2 (backward-compatible with v1 emig-only blobs).
// Persists EmigrationStore, FinaleState (+150 Core award), and SpaceChronicleTracker dedup sets.
inline std::vector<uint8_t> encode_space_rivals_store_v2(const EmigrationStore& emig, const FinaleState& finale,
                                                         const SpaceChronicleTracker& chr)
{
    std::vector<uint8_t> base = emig.encode();
    std::string out(base.begin(), base.end());
    char buf[192];
    if (finale.awarded) {
        snprintf(buf, sizeof buf, "finale 1 %u %u %d %d %d %d %d\n", (unsigned)finale.first_player,
                 (unsigned)finale.winner, (int)finale.bonus, (int)finale.totals[0], (int)finale.totals[1],
                 (int)finale.totals[2], (int)finale.totals[3]);
        out += buf;
    }
    for (int p = 0; p < ::rivals::kMaxPlayers; p++) {
        for (uint32_t pl : chr.colonies[p]) {
            snprintf(buf, sizeof buf, "chr_col %d %u\n", p, (unsigned)pl);
            out += buf;
        }
        for (uint32_t npc : chr.allies[p]) {
            snprintf(buf, sizeof buf, "chr_ally %d %u\n", p, (unsigned)npc);
            out += buf;
        }
        for (uint32_t st : chr.wars_won[p]) {
            snprintf(buf, sizeof buf, "chr_war %d %u\n", p, (unsigned)st);
            out += buf;
        }
    }
    return std::vector<uint8_t>(out.begin(), out.end());
}

inline bool decode_space_rivals_store(uint32_t ver, const std::vector<uint8_t>& blob, EmigrationStore& emig_out,
                                      FinaleState& finale_out, SpaceChronicleTracker& chr_out)
{
    emig_out.by_key.clear();
    finale_out.reset();
    chr_out.reset();
    if (ver != 1u && ver != 2u)
        return false;
    bool any = emig_out.decode(blob);
    if (ver == 1u)
        return any;
    std::string text(blob.begin(), blob.end());
    size_t pos = 0;
    while (pos < text.size()) {
        size_t nl = text.find('\n', pos);
        std::string line = nl == std::string::npos ? text.substr(pos) : text.substr(pos, nl - pos);
        pos = nl == std::string::npos ? text.size() : nl + 1;
        if (line.rfind("finale ", 0) == 0) {
            unsigned aw = 0, fp = 255, win = 255;
            int bonus = kPtsCoreFinale, t0 = 0, t1 = 0, t2 = 0, t3 = 0;
            if (sscanf(line.c_str(), "finale %u %u %u %d %d %d %d %d", &aw, &fp, &win, &bonus, &t0, &t1, &t2, &t3) == 8 &&
                aw != 0 && ::rivals::valid_player((uint8_t)fp)) {
                finale_out.awarded = true;
                finale_out.first_player = (uint8_t)fp;
                finale_out.winner = ::rivals::valid_player((uint8_t)win) ? (uint8_t)win : (uint8_t)fp;
                finale_out.bonus = bonus;
                finale_out.totals[0] = t0;
                finale_out.totals[1] = t1;
                finale_out.totals[2] = t2;
                finale_out.totals[3] = t3;
                any = true;
            }
        } else if (line.rfind("chr_col ", 0) == 0) {
            unsigned p = 0, pl = 0;
            if (sscanf(line.c_str(), "chr_col %u %u", &p, &pl) == 2 && ::rivals::valid_player((uint8_t)p) && pl != 0 &&
                chr_out.colonies[p].size() < SpaceChronicleTracker::kMaxColonyAwardsPerPlayer) {
                chr_out.colonies[p].insert(pl);
                any = true;
            }
        } else if (line.rfind("chr_ally ", 0) == 0) {
            unsigned p = 0, npc = 0;
            if (sscanf(line.c_str(), "chr_ally %u %u", &p, &npc) == 2 && ::rivals::valid_player((uint8_t)p) &&
                npc != 0 && chr_out.allies[p].size() < SpaceChronicleTracker::kMaxAllyAwardsPerPlayer) {
                chr_out.allies[p].insert(npc);
                any = true;
            }
        } else if (line.rfind("chr_war ", 0) == 0) {
            unsigned p = 0, st = 0;
            if (sscanf(line.c_str(), "chr_war %u %u", &p, &st) == 2 && ::rivals::valid_player((uint8_t)p) && st != 0 &&
                chr_out.wars_won[p].size() < SpaceChronicleTracker::kMaxWarAwardsPerPlayer) {
                chr_out.wars_won[p].insert(st);
                any = true;
            }
        }
    }
    return any;
}

// Pass 4 (SGA-03): Preserve Space stage tracking across Galactic Adventures (modes::kScenario)
// so entering GA during Space Rivals never clears spaceext::rivals() or re-splits treasuries on return.
constexpr uint32_t kModeEdit = 0x1654C06u;
constexpr uint32_t kModeLoad = 0x1654C08u;
constexpr uint32_t kModeScenario = 0x1654C10u;
constexpr uint32_t kModeEditor = 0x00DBDBA1u;

inline constexpr bool mode_preserves_rivals_stage(uint32_t mode, ::rivals::Stage last_active, bool space_open)
{
    if (mode == kModeEditor || mode == kModeEdit || mode == kModeLoad)
        return true;
    if (mode == kModeScenario && (last_active == ::rivals::Stage::Space || space_open))
        return true;
    return false;
}

inline ::rivals::Stage resolve_rivals_stage(uint32_t mode, ::rivals::Stage& last_active, bool space_open)
{
    ::rivals::Stage s = ::rivals::stage_from_mode(mode);
    if (::rivals::valid_stage(s)) {
        last_active = s;
        return s;
    }
    if (mode == kModeScenario && (last_active == ::rivals::Stage::Space || space_open)) {
        last_active = ::rivals::Stage::Space;
        return last_active;
    }
    if (mode == kModeEditor || mode == kModeEdit || mode == kModeLoad)
        return last_active;
    last_active = ::rivals::Stage::None;
    return ::rivals::Stage::None;
}

// BUG-2121: Guest Space Rivals wallet gate over host_world::SpaceWorld.
// Requires current positive Same evidence at request (K_ASK), response (K_SET), reporting (K_MONEY),
// and deferred execution (apply_pending_money_task / apply_pending_money). Discards stale queued
// budget responses on Other or Unresolved and schedules an immediate fresh K_ASK once Same returns.
struct GuestWalletWorldPolicy {
    bool reask_when_same = false;

    void reset() { reask_when_same = false; }

    static constexpr bool allows_budget_sync(bool own_save_fix, bool is_host, host_world::SpaceWorld world)
    {
        if (!own_save_fix || is_host)
            return true;
        return world == host_world::SpaceWorld::Same;
    }

    bool check_set_allowed(bool own_save_fix, bool is_host, host_world::SpaceWorld world, bool budget_known,
                           bool& count_own_save_skip_out)
    {
        count_own_save_skip_out = false;
        if (allows_budget_sync(own_save_fix, is_host, world))
            return true;
        if (world == host_world::SpaceWorld::Other)
            count_own_save_skip_out = true;
        if (!budget_known)
            reask_when_same = true;
        return false;
    }

    bool consume_reask(bool own_save_fix, bool is_host, host_world::SpaceWorld world)
    {
        if (!reask_when_same || !allows_budget_sync(own_save_fix, is_host, world))
            return false;
        reask_when_same = false;
        return true;
    }
};

// Pass 4 (SGA-01): While re-applying the landed mirror right after SaveGame, force the landed
// planet back into want + todo/own_todo even if it was dropped from m.wanted while landed.
inline constexpr bool should_force_reapply_landed_mirror(bool reapplying_landed, uint32_t reapply_planet,
                                                         bool already_wanted, bool in_mirror_planets)
{
    return reapplying_landed && reapply_planet != 0u && !already_wanted && in_mirror_planets;
}

// Pass 4 (SGA-02): Refuse to unapply a mirror in colonize() while landed on ANY planet of that mirror.
inline constexpr bool should_wait_colonize_mirror_unapply(int context, uint32_t active_planet,
                                                          bool active_on_same_mirror)
{
    return context == 0 && active_planet != 0u && active_on_same_mirror;
}

// Pass 4 (SGA-06): Determine whether a live save-strip noun carrying `pol` should be stripped.
// During a SaveGame landed on an own_star mirror (whose record was reverted to tech=0), live my_pol()
// colony nouns must also be stripped while NEVER stripping the player's own UFO (kUfoNoun).
inline constexpr bool should_strip_mirror_noun_pol(uint32_t noun, uint32_t pol, uint32_t my_pol, bool is_mirror_pol,
                                                   bool saving_own_mirror, uint32_t ufo_noun)
{
    if (pol == 0u || pol == 0xFFFFFFFFu)
        return false;
    if (my_pol != 0xFFFFFFFFu && pol == my_pol)
        return saving_own_mirror && noun != ufo_noun;
    return is_mirror_pol;
}

// Pass 4 (SGA-11): Keep a delegated Guest Armada raid alive on a mirrored Host colony while
// space_contracts is actively running that wave on the planet we are landed on.
inline constexpr bool should_keep_helper_raid_for_armada(uint32_t planet, uint32_t here, bool guest_armada_on_planet)
{
    return planet != 0u && planet == here && guest_armada_on_planet;
}

// Pass 4 (SGA-11): Map delegated Guest Armada wave raid state/timers to wire progress status:
// 0 = still running, 1 = wave won, 2 = wave failed (plundered), 3 = aborted/timeout (retry, never bogus win).
inline constexpr uint8_t classify_guest_armada_outcome(int raid_result, bool ships_seen, bool alive_empty,
                                                       double since_last_alive, double since_start)
{
    if (raid_result == 7)
        return 3u;
    if (raid_result == 5)
        return 1u;
    if (raid_result == 6)
        return 2u;
    if (!ships_seen && since_start > 30.0)
        return 3u;
    if (ships_seen && alive_empty && since_last_alive > 20.0)
        return 1u;
    return 0u;
}

// Pass 4 (SGA-08): Preserve persisted Host v2 Space Rivals store state (g_finale + g_chronicle_tracker)
// across on_session_end() whenever a Host store serial is active so post-disconnect disk_save() does not
// overwrite v2 state with zeros.
inline constexpr bool should_preserve_rivals_store_on_session_end(uint32_t store_serial)
{
    return store_serial != 0u;
}

// Pass 4 (SGA-10): Guard Guest Space Rivals remote mutations (money charges, NPC shifts, War colony loss)
// so a Guest playing a personal solo Space save (own_world::space_other()) is never mutated.
inline constexpr bool allow_rivals_world_mutation(bool is_host, bool space_other)
{
    return is_host || !space_other;
}

} // namespace spacerivals

// Portable Space shared-colony spice synchronization logic (BUG-0537, BUG-1039, BUG-1682, BUG-2128, E4).
namespace spaceplanets_logic {

constexpr size_t kMaxColonies = 48;
constexpr size_t kMaxCities = 16;
constexpr double kSendEvery = 10.0;
constexpr double kHostScanEvery = 0.1;
constexpr double kCheckEvery = 0.5;
constexpr double kPendingHold = 4.0;
constexpr float kEps = 0.01f;
constexpr float kPickupThreshold = 0.5f;

// Frame-local colony view with inline city pointer storage (zero per-colony heap allocations;
// never cached across frames).
struct ColonyView {
    uint32_t id = 0;                // PlanetID (record +0x184)
    uint8_t count = 0;              // number of valid entries in `cities` (<= kMaxCities)
    float* cities[kMaxCities] = {}; // stored spice pointers (this frame only)
};

// Flat value-only snapshot entry (sorted by PlanetID on host; arrival-ordered in guest batch staging).
struct ColonyValues {
    uint32_t id = 0;
    uint8_t count = 0;
    float vals[kMaxCities] = {};
};

struct TakenMsg {
    uint32_t pol = 0;
    uint32_t id = 0;
    uint8_t count = 0;
    float left[kMaxCities] = {};
    bool has_delta = false;
    float delta[kMaxCities] = {};
};

// Per-frame / per-batch index of stable PlanetIDs -> frame-local ColonyView.
// Built once per batch from a single scan of SpacePlayerData and cleared immediately afterwards so
// no engine pointer is ever cached across frames.
struct ColonyBatchIndex {
    std::vector<ColonyView> entries;

    void build_from(std::vector<ColonyView>& raw)
    {
        entries.swap(raw);
        raw.clear();
        std::sort(entries.begin(), entries.end(),
                  [](const ColonyView& a, const ColonyView& b) { return a.id < b.id; });
    }

    const ColonyView* find(uint32_t id) const
    {
        auto it = std::lower_bound(entries.begin(), entries.end(), id,
                                   [](const ColonyView& c, uint32_t target) { return c.id < target; });
        return (it != entries.end() && it->id == id) ? &(*it) : nullptr;
    }

    void clear() { entries.clear(); }
};

struct HostSpiceState {
    std::vector<ColonyValues> sent;        // sorted by PlanetID (matches legacy std::map wire order)
    std::vector<ColonyValues> scratch_now; // reusable scan buffer (zero steady-state allocs)
    std::vector<uint8_t> baseline_peers;   // small set (<= 3 guests) of Space guests that received baseline
    double last_send = -100.0;
    double last_scan = -100.0;
    bool dirty = true;
    uint32_t scan_epoch = 0;
    bool was_rivals = false;

    void reset()
    {
        sent.clear();
        scratch_now.clear();
        baseline_peers.clear();
        last_send = -100.0;
        last_scan = -100.0;
        dirty = true;
        scan_epoch = 0;
        was_rivals = false;
    }

    bool has_baseline_peer(uint8_t id) const
    {
        return std::find(baseline_peers.begin(), baseline_peers.end(), id) != baseline_peers.end();
    }

    void on_peer_leave(uint8_t id)
    {
        baseline_peers.erase(std::remove(baseline_peers.begin(), baseline_peers.end(), id), baseline_peers.end());
    }

    void note_rivals()
    {
        if (!was_rivals) {
            was_rivals = true;
            sent.clear();
            baseline_peers.clear();
            last_send = -100.0;
            dirty = true;
        }
    }

    // Emits parts via `emit_part(uint8_t target_peer, uint32_t pol, const ColonyValues* items, size_t count)`
    // where `target_peer == 0` means broadcast and `target_peer > 0` means unicast to that joining guest.
    // Preserves exact ascending PlanetID wire order and kMaxColonies=48 part chunking with zero per-colony
    // heap allocations on unchanged scans.
    template <typename EmitFn>
    void tick(double now, uint32_t wep, uint32_t pol, const std::vector<ColonyView>& cols,
              const std::vector<uint8_t>& active_guests, bool epoch_baseline_fix, EmitFn&& emit_part)
    {
        bool force_baseline = false;
        if (was_rivals) {
            was_rivals = false;
            dirty = true;
            if (epoch_baseline_fix) {
                sent.clear();
                baseline_peers.clear();
                last_send = -100.0;
                force_baseline = true;
            }
        }
        bool epoch_changed = (wep != scan_epoch);
        if (epoch_changed) {
            scan_epoch = wep;
            dirty = true;
            if (epoch_baseline_fix) {
                sent.clear();
                baseline_peers.clear();
                last_send = -100.0;
                force_baseline = true;
            }
        }
        uint8_t new_peers[16] = {};
        size_t new_peer_count = 0;
        if (epoch_baseline_fix) {
            for (size_t i = 0; i < baseline_peers.size();) {
                if (std::find(active_guests.begin(), active_guests.end(), baseline_peers[i]) == active_guests.end()) {
                    baseline_peers[i] = baseline_peers.back();
                    baseline_peers.pop_back();
                } else {
                    i++;
                }
            }
            for (uint8_t pid : active_guests) {
                if (pid != 0 && !has_baseline_peer(pid) && new_peer_count < 16)
                    new_peers[new_peer_count++] = pid;
            }
        }
        if (!dirty && new_peer_count == 0 && now - last_scan < kHostScanEvery && now - last_send < kSendEvery)
            return;
        last_scan = now;
        dirty = false;

        scratch_now.clear();
        if (scratch_now.capacity() < cols.size())
            scratch_now.reserve(cols.size());
        for (const auto& c : cols) {
            ColonyValues cv;
            cv.id = c.id;
            cv.count = c.count <= kMaxCities ? c.count : (uint8_t)kMaxCities;
            for (uint8_t i = 0; i < cv.count; i++) {
                float x = *c.cities[i];
                cv.vals[i] = std::isfinite(x) ? x : 0.f;
            }
            scratch_now.push_back(cv);
        }
        std::sort(scratch_now.begin(), scratch_now.end(),
                  [](const ColonyValues& a, const ColonyValues& b) { return a.id < b.id; });
        if (scratch_now.size() > 1) {
            size_t out_n = 0;
            for (size_t i = 0; i < scratch_now.size(); i++) {
                if (out_n > 0 && scratch_now[out_n - 1].id == scratch_now[i].id) {
                    auto& dst = scratch_now[out_n - 1];
                    for (uint8_t j = 0; j < scratch_now[i].count && dst.count < kMaxCities; j++)
                        dst.vals[dst.count++] = scratch_now[i].vals[j];
                } else {
                    if (out_n != i)
                        scratch_now[out_n] = scratch_now[i];
                    out_n++;
                }
            }
            scratch_now.resize(out_n);
        }

        // Single linear diff against sorted `sent` (O(N), zero allocations, zero tree lookups).
        bool changed = false;
        if (epoch_baseline_fix && scratch_now.size() != sent.size()) {
            changed = true;
        } else {
            size_t si = 0;
            for (const auto& cur : scratch_now) {
                while (si < sent.size() && sent[si].id < cur.id)
                    si++;
                if (si >= sent.size() || sent[si].id != cur.id || sent[si].count != cur.count) {
                    changed = true;
                    break;
                }
                for (uint8_t i = 0; i < cur.count; i++) {
                    if (std::fabs(cur.vals[i] - sent[si].vals[i]) > kEps) {
                        changed = true;
                        break;
                    }
                }
                if (changed)
                    break;
                si++;
            }
        }

        bool need_bcast = changed || (now - last_send >= kSendEvery) || force_baseline;
        if (!need_bcast && new_peer_count == 0)
            return;

        auto emit_all_parts = [&](uint8_t target_peer) {
            size_t off = 0;
            size_t total = scratch_now.size();
            do {
                size_t n = std::min<size_t>(kMaxColonies, total - off);
                emit_part(target_peer, pol, total ? &scratch_now[off] : nullptr, n);
                off += n;
            } while (off < total);
        };

        if (need_bcast) {
            last_send = now;
            emit_all_parts(0);
            sent.swap(scratch_now);
            if (epoch_baseline_fix) {
                baseline_peers.clear();
                for (uint8_t pid : active_guests)
                    if (pid != 0 && !has_baseline_peer(pid))
                        baseline_peers.push_back(pid);
            }
        } else {
            for (size_t i = 0; i < new_peer_count; i++) {
                emit_all_parts(new_peers[i]);
                baseline_peers.push_back(new_peers[i]);
            }
        }
    }
};

struct GuestColonyState {
    bool synced = false;              // true once a host baseline arrived for this colony in this epoch
    uint8_t count = 0;                // valid city count (<= kMaxCities)
    float last[kMaxCities] = {};      // last observed city values in THIS epoch
    float pre_taken[kMaxCities] = {}; // locally observed deductions before first host baseline
    double pending_until = 0.0;       // a collection was sent: only lower host values are written until then
};

struct GuestSpiceState {
    std::unordered_map<uint32_t, GuestColonyState> gc;
    // Per-frame staged host snapshot entries (value-only, zero engine pointers; cleared on flush or world change).
    std::vector<ColonyValues> staged;
    uint32_t staged_pol = 0;
    uint32_t staged_epoch = 0;
    uint32_t gc_epoch = 0;
    double last_check = -100.0;
    bool seeded_epoch = false;
    uint32_t gc_dropped = 0;
    uint32_t written = 0;

    void reset()
    {
        gc.clear();
        staged.clear();
        staged_pol = 0;
        staged_epoch = 0;
        gc_epoch = 0;
        last_check = -100.0;
        seeded_epoch = false;
    }

    // BUG-1039: drop prior-world / Rivals cached values and any staged batch so they never bleed across worlds.
    void fresh(uint32_t wep, bool rivals_mode, bool epoch_fix)
    {
        if (rivals_mode || wep != staged_epoch) {
            staged.clear();
            staged_pol = 0;
            staged_epoch = rivals_mode ? 0 : wep;
        }
        if (!epoch_fix)
            return;
        if (rivals_mode || wep != gc_epoch) {
            if (!gc.empty())
                gc_dropped++;
            gc.clear();
            gc_epoch = rivals_mode ? 0 : wep;
            seeded_epoch = false;
            last_check = -100.0;
        }
    }

    // Stage one incoming K_SPICE wire part (zero per-colony heap allocations).
    // Merges duplicate PlanetIDs within the same message (preserving wire semantics), while keeping separate
    // messages sequential in `staged` so repeated/newer parts apply in exact arrival order.
    bool stage_part(uint32_t expected_pol, uint32_t wep, const ColonyValues* items, size_t count)
    {
        if (staged_epoch != wep || (staged_pol != 0 && staged_pol != expected_pol)) {
            staged.clear();
            staged_pol = expected_pol;
            staged_epoch = wep;
        }
        staged_pol = expected_pol;
        staged_epoch = wep;
        if (count == 0)
            return true;
        constexpr size_t kMaxStagedEntries = 4096;
        if (staged.size() + count > kMaxStagedEntries)
            return false;
        size_t part_base = staged.size();
        for (size_t i = 0; i < count; i++) {
            const ColonyValues& src = items[i];
            size_t dup = staged.size();
            for (size_t j = part_base; j < staged.size(); j++) {
                if (staged[j].id == src.id) {
                    dup = j;
                    break;
                }
            }
            if (dup < staged.size()) {
                auto& dst = staged[dup];
                for (uint8_t k = 0; k < src.count && dst.count < kMaxCities; k++)
                    dst.vals[dst.count++] = src.vals[k];
            } else {
                staged.push_back(src);
            }
        }
        return true;
    }

    void check_index(uint32_t pol, const ColonyBatchIndex& idx, double now, bool delta_fix,
                     bool reconcile_pre_baseline, std::vector<TakenMsg>& out_taken)
    {
        seeded_epoch = true;
        for (const auto& c : idx.entries) {
            auto it = gc.find(c.id);
            if (it == gc.end()) {
                if (!reconcile_pre_baseline)
                    continue;
                GuestColonyState& g = gc[c.id];
                g.synced = false;
                g.count = c.count;
                for (uint8_t i = 0; i < c.count; i++) {
                    float cur = *c.cities[i];
                    g.last[i] = std::isfinite(cur) ? cur : 0.f;
                    g.pre_taken[i] = 0.f;
                }
                continue;
            }
            GuestColonyState& g = it->second;
            if (!g.synced) {
                if (!reconcile_pre_baseline)
                    continue;
                if (g.count != c.count) {
                    g.count = c.count;
                    for (uint8_t i = 0; i < c.count; i++) {
                        float cur = *c.cities[i];
                        g.last[i] = std::isfinite(cur) ? cur : 0.f;
                        g.pre_taken[i] = 0.f;
                    }
                    continue;
                }
                for (uint8_t i = 0; i < c.count; i++) {
                    float cur = *c.cities[i];
                    cur = std::isfinite(cur) ? cur : 0.f;
                    if (std::isfinite(g.last[i]) && cur < g.last[i] - kPickupThreshold)
                        g.pre_taken[i] += (g.last[i] - cur);
                    g.last[i] = cur;
                }
                continue;
            }
            if (g.count != c.count)
                continue;
            bool took = false;
            float v[kMaxCities] = {};
            float deltas[kMaxCities] = {};
            for (uint8_t i = 0; i < c.count; i++) {
                float cur = *c.cities[i];
                v[i] = cur;
                float d = (std::isfinite(cur) && std::isfinite(g.last[i]) && cur < g.last[i] - kPickupThreshold)
                              ? (g.last[i] - cur)
                              : 0.f;
                deltas[i] = d;
                if (d > 0.f)
                    took = true;
            }
            if (took) {
                TakenMsg m;
                m.pol = pol;
                m.id = c.id;
                m.count = c.count;
                for (uint8_t i = 0; i < c.count; i++)
                    m.left[i] = v[i];
                if (delta_fix) {
                    m.has_delta = true;
                    for (uint8_t i = 0; i < c.count; i++)
                        m.delta[i] = deltas[i];
                }
                out_taken.push_back(m);
                g.pending_until = now + kPendingHold;
            }
            for (uint8_t i = 0; i < c.count; i++)
                g.last[i] = v[i];
        }
    }

    // Flush all staged K_SPICE parts for this frame against ONE built ColonyBatchIndex:
    // - Runs check_index() once to capture local pickups before applying any host updates.
    // - Reconciles every staged entry via O(log N) lookup into `idx` in exact arrival order.
    // - Preserves all C1 reconciliation & BUG-1039 guarantees with zero per-colony heap allocations.
    void flush_staged(uint32_t pol, uint32_t wep, const ColonyBatchIndex& idx, double now, bool delta_fix,
                      bool reconcile_pre_baseline, std::vector<TakenMsg>& out_taken)
    {
        if (staged.empty())
            return;
        if (staged_pol != pol || staged_epoch != wep) {
            staged.clear();
            return;
        }
        last_check = now;
        check_index(pol, idx, now, delta_fix, reconcile_pre_baseline, out_taken);
        for (const auto& entry : staged) {
            const ColonyView* c = idx.find(entry.id);
            if (!c || c->count != entry.count)
                continue;
            GuestColonyState& g = gc[c->id];
            bool first_baseline = !g.synced;
            bool hold = now < g.pending_until;
            bool had_pre = first_baseline && reconcile_pre_baseline && g.count == c->count;
            g.count = c->count;

            bool took_reconcile = false;
            float rec_left[kMaxCities] = {};
            float rec_deltas[kMaxCities] = {};

            for (uint8_t i = 0; i < c->count; i++) {
                float hv = entry.vals[i];
                float cur = std::isfinite(*c->cities[i]) ? *c->cities[i] : 0.f;
                if (!std::isfinite(hv) || hv < 0.f || hv > 1e6f) {
                    g.last[i] = cur;
                    rec_left[i] = cur;
                    continue;
                }
                if (had_pre && g.pre_taken[i] > kEps) {
                    float gap = std::max(0.f, hv - cur);
                    float send_d = std::min(g.pre_taken[i], gap);
                    float target = std::max(0.f, hv - send_d);
                    if (std::fabs(cur - target) > kEps) {
                        *c->cities[i] = target;
                        written++;
                    }
                    g.last[i] = *c->cities[i];
                    rec_left[i] = *c->cities[i];
                    if (send_d > kEps) {
                        rec_deltas[i] = send_d;
                        took_reconcile = true;
                    }
                } else {
                    if (std::fabs(cur - hv) > kEps && (!hold || hv < cur)) {
                        *c->cities[i] = hv;
                        written++;
                    }
                    g.last[i] = *c->cities[i];
                    rec_left[i] = *c->cities[i];
                }
            }
            g.synced = true;
            for (uint8_t i = 0; i < kMaxCities; i++)
                g.pre_taken[i] = 0.f;
            if (took_reconcile) {
                TakenMsg m;
                m.pol = pol;
                m.id = c->id;
                m.count = c->count;
                for (uint8_t i = 0; i < c->count; i++)
                    m.left[i] = rec_left[i];
                if (delta_fix) {
                    m.has_delta = true;
                    for (uint8_t i = 0; i < c->count; i++)
                        m.delta[i] = rec_deltas[i];
                }
                out_taken.push_back(m);
                g.pending_until = now + kPendingHold;
            }
        }
        staged.clear();
    }

    // Update guest tracking after applying another guest's K_SPICE_TAKEN (BUG-1682).
    void note_remote_taken(uint32_t id, const ColonyView& c)
    {
        GuestColonyState& g = gc[id];
        if (!g.synced && g.count != c.count)
            for (uint8_t i = 0; i < kMaxCities; i++)
                g.pre_taken[i] = 0.f;
        g.count = c.count;
        for (uint8_t i = 0; i < c.count; i++)
            g.last[i] = std::isfinite(*c.cities[i]) ? *c.cities[i] : 0.f;
    }
};

} // namespace spaceplanets_logic
