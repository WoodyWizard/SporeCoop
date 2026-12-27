// Space feature "colonyspice" (MSG_SPACE kinds 80..84): a shared colony's stored spice is the host's
// (BUG-0537, docs/re/space.md#space-planet-life).
//
// Each city of a colony stores the spice it makes (cCityData +0x1C). The game shows it as a pickup next to
// the city (a cPlanetaryArtifact of item type 4, noun 0x2DD8C42, kept in step with the cities by
// SporeCoop::Colony_UpdateSpicePickups 0xC82B70, which the game runs for the active planet every ~6 s) and
// empties every city of the player's colonies into the cargo hold when the ship enters their star system.
// In co-op the colonies are the shared empire's, but every game kept its own cities' spice: a guest that
// came back to the home system took the colony's spice into its hold while the host's colony kept it (the
// same spice twice), and from then on the host's planet showed the pickups by every city, the guest's none
// (the detector's `Space:noun_only_host:planetary_artifact`).
//
// Now the host's cities are the colony's: the host sends the stored spice of each of its colonies' cities
// (on a change, else every 10 s); a guest writes it into its own cities (the game then puts or takes the
// pickups itself). When a guest's game takes spice out of a city (the system entry, a pickup), the guest
// tells the host, which takes the same out of its city, so the spice is collected once. Rivals mode (own
// empires) is left alone. `coop.fix space.colony_spice off`: each game keeps its own (0.7.5).
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iterator>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

#include "fixes.h"
#include "modes.h"
#include "own_world.h"
#include "space_ext.h"
#include "space_rivals.h"
#include "sporekit_game.hpp"
#include "wire/space_planets.h"

using skg::cdecl_call;

namespace spacecoop {
void on_star_species(uint8_t origin, uint32_t star, const uint32_t key[3]);
}

namespace spaceplanets {

enum Kind : uint8_t {
    K_SPICE = 80,        // host -> all: u32 empire pol, u8 n, n x {u32 PlanetID, u8 cities, cities x f32 stored spice}
    K_SPICE_TAKEN = 81,  // guest -> host: u32 empire pol, u32 PlanetID, u8 cities, cities x f32 what is left in this game
    K_STAR_GEN = 82,     // any -> all (BUG-1614): u32 StarID, u8 flags, 3 x u32 mission planet template
    K_STAR_SPECIES = 83, // host -> all: u32 StarID, Key3 authoritative species key for tech 2..5 star
    K_SOLAR_ORBITS = 84, // any -> all: u32 StarID, u8 n, n x {u32 PlanetID, f32 x, f32 y, f32 z}
};

static const SkHost* H;
static SkMod* M;
static uintptr_t a_Spd, a_PlayerEmpire, a_Context, a_PlayerUFOGet;
static bool g_fix = true;
COOP_FIX("space.colony_spice", "BUG-0537", g_fix,
         "space: a shared colony's stored spice is collected once (the host's colony cities, the same pickups on every planet)");
static bool g_orbits_fix = true;
COOP_FIX("space.solar_orbits", "BUG-1632", g_orbits_fix,
         "space: sync solar-system planet orbital positions between players in the same star system so ships stay aligned with planets");

template <typename T>
static T& F(void* p, uintptr_t off) { return *(T*)((uint8_t*)p + off); }

constexpr size_t kMaxColonies = 48, kMaxCities = 16;
static_assert(kMaxColonies == wire::space_planets::kMaxColonies && kMaxCities == wire::space_planets::kMaxCities);
// BUG-0834: kMaxColonies was a cap: the 49th and later colonies (and every colony above 256 in the list) were never
// sent, so each game kept its own spice there again (the BUG-0537 double collection). Now every colony of the list
// (up to kListMax) is synced, K_SPICE goes in parts of kMaxColonies. `coop.fix space.colony_spice_all off`: the cap
// (0.7.12); `coop.space colonyspice cap <n>` (tests) lowers that old cap, so a few colonies show it.
constexpr size_t kListMax = 1024;
static bool g_all_fix = true;
COOP_FIX("space.colony_spice_all", "BUG-0834", g_all_fix,
         "space: the stored spice of every shared colony is synced, not only of the first 48");
static size_t g_old_cap = kMaxColonies;
static uint32_t g_cut;
// BUG-0840: the host's colony list also holds the mirror of a guest's own colony in a shared star system
// (space_allies.cpp add_planet_own: the guest's colony shown as one of the host's empire, with the mirror's cities):
// the host sent the mirror's spice (about 0) for that planet and the guest wrote it into its real colony. The host
// leaves such mirrors out. `coop.fix space.colony_spice_mirror off`: sent like a colony (0.7.12).
static bool g_mirror_fix = true;
COOP_FIX("space.colony_spice_mirror", "BUG-0840", g_mirror_fix,
         "space: a partner's own colony shown in a shared star system is not synced from the host's mirror of it");
static uint32_t g_mirror_skipped;
constexpr double kSendEvery = 10.0, kHostScanEvery = 0.1, kCheckEvery = 0.5, kPendingHold = 4.0;
constexpr float kEps = 0.01f;

struct Colony {
    uint32_t id = 0;            // PlanetID (record +0x184)
    std::vector<float*> cities; // stored spice of each city of the player's cCivData (this frame only)
};

static uint32_t player_pol()
{
    void* emp = a_PlayerEmpire ? cdecl_call<void*>(a_PlayerEmpire) : nullptr;
    return emp ? F<uint32_t>(emp, 0x84) : 0;
}

// the player's colonies (SpacePlayerData +0x20 vector<cPlanet*>, record +0x13C) and their cities
// (record +0x15C cCivData with +0x14 == the player's pol, its +0x3C cCityData vector, docs/re/space.md 5.2)
static std::vector<Colony> colonies(uint32_t pol, bool host_side = false, bool capped = true)
{
    std::vector<Colony> out;
    void* spd = a_Spd ? *(void**)a_Spd : nullptr;
    if (!spd || !pol)
        return out;
    void** b = F<void**>(spd, 0x20);
    void** e = F<void**>(spd, 0x24);
    if (!b || e < b || e - b > (g_all_fix ? (ptrdiff_t)kListMax : 256))
        return out;
    size_t cap = g_all_fix || !capped ? kListMax : g_old_cap; // (the test listing shows every colony)
    for (void** it = b; it < e; ++it) {
        if (out.size() >= cap) {
            g_cut++;
            break;
        }
        void* rec = *it ? F<void*>(*it, 0x13C) : nullptr;
        if (!rec)
            continue;
        Colony c;
        c.id = F<uint32_t>(rec, 0x184);
        if (host_side && g_mirror_fix && spaceext::allies_own_mirror(c.id)) {
            g_mirror_skipped++; // BUG-0840: a partner's own colony, shown here: the partner's game has its spice
            continue;
        }
        void** cb = F<void**>(rec, 0x15C);
        void** ce = F<void**>(rec, 0x160);
        for (void** civ = cb; civ && ce >= cb && ce - cb < 64 && civ < ce; ++civ)
            if (*civ && F<uint32_t>(*civ, 0x14) == pol) {
                void** yb = F<void**>(*civ, 0x3C);
                void** ye = F<void**>(*civ, 0x40);
                for (void** y = yb; y && ye >= yb && ye - yb < 64 && y < ye; ++y)
                    if (*y && c.cities.size() < kMaxCities)
                        c.cities.push_back(&F<float>(*y, 0x1C));
            }
        if (!c.cities.empty())
            out.push_back(std::move(c));
    }
    return out;
}

// Pass 3 (SGA-13): Unified Space Rivals gate across space_planets, space_trade, and space_badges.
static bool is_rivals_mode()
{
    return spaceext::rivals() || spacerivals::active() || spacerivals::stage_rivals_wanted();
}

static bool active()
{
    return g_fix && spaceext::connected() && spaceext::in_space() && !is_rivals_mode() && !own_world::space_other();
}

// ---- host
static std::map<uint32_t, std::vector<float>> g_sent; // PlanetID -> what was sent last
static double g_last_send = -100;
static double g_last_host_scan = -100;
static bool g_host_dirty = true;
static uint32_t g_host_scan_epoch = 0;
static uint32_t g_tx, g_taken_rx, g_taken_applied;

static void host_tick(double now)
{
    uint32_t wep = spaceext::world_epoch();
    if (wep != g_host_scan_epoch) {
        g_host_scan_epoch = wep;
        g_host_dirty = true;
    }
    if (!g_host_dirty && now - g_last_host_scan < kHostScanEvery && now - g_last_send < kSendEvery)
        return;
    g_last_host_scan = now;
    g_host_dirty = false;
    uint32_t pol = player_pol();
    auto cols = colonies(pol, true);
    bool changed = false;
    std::map<uint32_t, std::vector<float>> now_v;
    for (auto& c : cols) {
        auto& v = now_v[c.id];
        v.reserve(c.cities.size());
        for (float* p : c.cities)
            v.push_back(std::isfinite(*p) ? *p : 0.f);
        auto s = g_sent.find(c.id);
        if (s == g_sent.end() || s->second.size() != v.size())
            changed = true;
        else
            for (size_t i = 0; i < v.size(); i++)
                if (std::fabs(v[i] - s->second[i]) > kEps)
                    changed = true;
    }
    if (!changed && now - g_last_send < kSendEvery)
        return;
    g_last_send = now;
    g_sent = now_v;
    // in parts of at most kMaxColonies colonies (a guest applies each part to the colonies it names)
    auto it = now_v.begin();
    size_t rem = now_v.size();
    do {
        net::Writer w;
        wire::space_planets::Spice msg;
        msg.pol = pol;
        size_t n = std::min<size_t>(kMaxColonies, rem);
        msg.colonies.reserve(n);
        for (size_t k = 0; k < n; k++, ++it)
            msg.colonies.push_back({it->first, it->second});
        rem -= n;
        msg.write(w);
        spaceext::send(K_SPICE, w);
        g_tx++;
    } while (it != now_v.end());
}

// BUG-0822: a guest's K_SPICE_TAKEN that came while the host was not in Space (an editor, an adventure: active()
// false) was dropped; the guest sends it once, so back in Space the host's next K_SPICE wrote the old amounts into
// every game and the spice could be collected again. Now it waits (memory only, for the Space world it came in) and
// is applied on the host's first Space frame back. `coop.fix space.colony_spice_away off`: dropped (0.7.12).
static bool g_away_fix = true;
COOP_FIX("space.colony_spice_away", "BUG-0822", g_away_fix,
         "space: shared colony spice a guest collects while the host is in an editor is taken from the host's colony too");
// BUG-1682: delta-based K_SPICE_TAKEN + Guest-to-Guest apply while Host is away in Editor/GA (prevents 2x-3x spice dupe
// and concurrent absolute-value overwrites). Optional trailing tag 0xD1 + f32[n] taken deltas keeps wire compatibility.
static bool g_spice_delta_fix = true;
COOP_FIX("space.colony_spice_delta", "BUG-1682", g_spice_delta_fix,
         "space: apply K_SPICE_TAKEN by delta and relay to other guests immediately even while the host is in an editor");
static constexpr uint8_t kDeltaTag = 0xD1;

struct Taken {
    uint8_t origin;
    uint32_t pol, id, epoch;
    std::vector<float> left;
    bool has_delta = false;
    std::vector<float> delta;
};
static std::vector<Taken> g_taken_wait;
static uint32_t g_taken_queued, g_taken_late, g_taken_stale;

struct GuestColony {
    std::vector<float> last;  // the cities' values after our last write or check
    double pending_until = 0; // a collection was sent: only lower host values are written until then
};
static std::map<uint32_t, GuestColony> g_gc;

static void apply_taken(const Taken& t, bool is_host_side = true)
{
    if (t.pol != player_pol())
        return;
    uint8_t origin = t.origin;
    uint32_t id = t.id;
    const std::vector<float>& left = t.left;
    g_taken_rx++;
    for (auto& c : colonies(t.pol, is_host_side)) {
        if (c.id != id || c.cities.size() != left.size())
            continue;
        float took = 0;
        for (size_t i = 0; i < left.size(); i++) {
            float cur = std::isfinite(*c.cities[i]) ? *c.cities[i] : 0.f;
            if (g_spice_delta_fix && t.has_delta && i < t.delta.size() && std::isfinite(t.delta[i]) &&
                t.delta[i] > kEps && t.delta[i] < 1e6f) {
                float nxt = std::max(0.f, cur - t.delta[i]);
                took += cur - nxt;
                *c.cities[i] = nxt;
            } else if (std::isfinite(left[i]) && left[i] >= 0 && left[i] < cur - kEps) {
                took += cur - left[i];
                *c.cities[i] = left[i]; // legacy peer fallback
            }
        }
        if (!is_host_side) {
            auto& gc = g_gc[c.id];
            gc.last.resize(c.cities.size());
            for (size_t i = 0; i < c.cities.size(); i++)
                gc.last[i] = *c.cities[i];
        }
        if (took > 0) {
            g_taken_applied++;
            H->log(M, SK_INFO, "space planets: player %u collected %.0f spice of colony %08X: taken here too", origin, took, id);
        }
    }
    if (is_host_side)
        g_last_send = -100; // the new values go out now
}

static bool read_taken(uint8_t origin, net::Reader& r, Taken& t)
{
    wire::space_planets::SpiceTaken msg;
    if (!msg.read(r))
        return false;
    t.origin = origin;
    t.pol = msg.pol;
    t.id = msg.id;
    t.left = std::move(msg.left);
    t.has_delta = false;
    t.delta.clear();
    if (r.left() >= 1 + t.left.size() * 4) {
        uint8_t tag = r.u8();
        if (tag == kDeltaTag) {
            t.delta.reserve(t.left.size());
            for (size_t i = 0; i < t.left.size(); i++)
                t.delta.push_back(r.f32());
            if (r.ok())
                t.has_delta = true;
            else
                t.delta.clear();
        }
    }
    t.epoch = spaceext::world_epoch();
    return true;
}

// the host back in Space: the collections that came while it was away, in the same Space world
static void taken_wait_tick()
{
    if (g_taken_wait.empty())
        return;
    auto v = std::move(g_taken_wait);
    g_taken_wait.clear();
    for (auto& t : v) {
        if (t.epoch != spaceext::world_epoch()) {
            g_taken_stale++;
            continue;
        }
        g_taken_late++;
        apply_taken(t, true);
    }
}

// ---- guest
static double g_last_check = -100;
static uint32_t g_rx, g_written, g_taken_tx;
// BUG-1039: g_gc lived for the whole session: after another Space world (a rejoin or a load of the host's save) or a
// Rivals period (no sync, the values frozen), the first host K_SPICE compared the guest's new values with the old ones
// and every lower one went to the host as a collection (K_SPICE_TAKEN): the host's colonies dropped to the older
// amounts. On: the last-known values are of one Space world and of one Allies period; the first K_SPICE after either
// only writes. `coop.fix space.colony_spice_epoch off`: kept for the session (0.7.13).
static bool g_gc_epoch_fix = true;
COOP_FIX("space.colony_spice_epoch", "BUG-1039", g_gc_epoch_fix,
         "space: a guest's colony spice of an older world or of a Rivals period is not sent to the host as collected");
static uint32_t g_gc_epoch, g_gc_dropped;
static void gc_fresh()
{
    if (!g_gc_epoch_fix)
        return;
    uint32_t e = spaceext::world_epoch();
    if (is_rivals_mode() || e != g_gc_epoch) {
        if (!g_gc.empty())
            g_gc_dropped++;
        g_gc.clear();
        g_gc_epoch = is_rivals_mode() ? 0 : e;
    }
}

static void guest_check_cols(uint32_t pol, const std::vector<Colony>& cols, double now)
{
    for (const auto& c : cols) {
        auto it = g_gc.find(c.id);
        if (it == g_gc.end() || it->second.last.size() != c.cities.size())
            continue; // no host value for it yet
        GuestColony& g = it->second;
        bool took = false;
        std::vector<float> v;
        v.reserve(c.cities.size());
        std::vector<float> deltas;
        deltas.reserve(c.cities.size());
        for (size_t i = 0; i < c.cities.size(); i++) {
            float cur = *c.cities[i];
            v.push_back(cur);
            float d = (std::isfinite(cur) && std::isfinite(g.last[i]) && cur < g.last[i] - 0.5f) ? (g.last[i] - cur) : 0.f;
            deltas.push_back(d);
            if (d > 0.f) // taken out by this game (not our write)
                took = true;
        }
        if (took) {
            net::Writer w;
            wire::space_planets::SpiceTaken{pol, c.id, v}.write(w);
            if (g_spice_delta_fix) {
                w.u8(kDeltaTag);
                for (float d : deltas)
                    w.f32(d);
            }
            spaceext::send(K_SPICE_TAKEN, w);
            g_taken_tx++;
            g.pending_until = now + kPendingHold;
            H->log(M, SK_INFO, "space planets: this game collected spice of colony %08X: the host is told", c.id);
        }
        g.last = std::move(v);
    }
}

static void guest_check(double now, bool force = false)
{
    if (!force && now - g_last_check < kCheckEvery)
        return;
    g_last_check = now;
    gc_fresh(); // BUG-1039
    uint32_t pol = player_pol();
    auto cols = colonies(pol);
    guest_check_cols(pol, cols, now);
}

static void guest_state(net::Reader& r, double now)
{
    wire::space_planets::Spice msg;
    if (!msg.read(r) || msg.pol != player_pol()) // another galaxy (the player's empire is not the host's)
        return;
    uint32_t pol = msg.pol;
    std::unordered_map<uint32_t, std::vector<float>> host;
    host.reserve(msg.colonies.size());
    for (auto& [id, vals] : msg.colonies) {
        auto& v = host[id]; // a planet listed twice: its values one after the other, as before
        v.insert(v.end(), vals.begin(), vals.end());
    }
    g_rx++;
    g_last_check = now;
    gc_fresh(); // BUG-1039
    auto cols = colonies(pol);
    guest_check_cols(pol, cols, now); // single scan: check local collection before writing host values
    for (const auto& c : cols) {
        auto h = host.find(c.id);
        if (h == host.end() || h->second.size() != c.cities.size())
            continue;
        GuestColony& g = g_gc[c.id];
        bool hold = now < g.pending_until;
        g.last.resize(c.cities.size());
        for (size_t i = 0; i < c.cities.size(); i++) {
            float hv = h->second[i];
            if (!std::isfinite(hv) || hv < 0 || hv > 1e6f)
                continue;
            if (std::fabs(*c.cities[i] - hv) > kEps && (!hold || hv < *c.cities[i])) {
                *c.cities[i] = hv;
                g_written++;
            }
            g.last[i] = *c.cities[i];
        }
    }
}

// ---- solar system orbital sync (K_SOLAR_ORBITS = 84, active in both Space Together and Space Rivals)
static double g_orbit_last_send = -100;
static uint32_t g_orbit_last_star = 0;
static uint64_t g_orbit_last_partners = 0;
static uint32_t g_orbit_tx, g_orbit_rx, g_orbit_applied, g_orbit_ufo_shifted;

static uint8_t solar_leader(uint32_t place, bool& has_partner, uint64_t& partner_mask)
{
    uint8_t leader = spaceext::my_id();
    has_partner = false;
    partner_mask = 0;
    const auto& c = spaceext::ctx();
    if (!place || !c.partners)
        return leader;
    for (const auto& p : c.partners()) {
        if (p.place != place)
            continue;
        has_partner = true;
        if (p.id < 64)
            partner_mask |= (1ull << p.id);
        if (p.id < leader)
            leader = p.id;
    }
    return leader;
}

static bool solar_planet_span(void**& b, void**& e)
{
    b = e = nullptr;
    if (!a_Spd || !skg::readable((void*)a_Spd, 4))
        return false;
    void* spd = *(void**)a_Spd;
    if (!spd || !skg::readable(spd, 0x14))
        return false;
    void* star = F<void*>(spd, 0x08);
    if (!star || !skg::readable(star, 0x44))
        return false;
    void* solar = F<void*>(star, 0x40);
    if (!solar || !skg::readable(solar, 0x18))
        return false;
    void** sb = F<void**>(solar, 0x10);
    void** se = F<void**>(solar, 0x14);
    if (!sb || se <= sb || se - sb > 64 || !skg::readable(sb, (size_t)(se - sb) * sizeof(void*)))
        return false;
    b = sb;
    e = se;
    return true;
}

static void solar_orbits_tick(double now)
{
    if (!g_orbits_fix || !spaceext::connected() || !spaceext::in_space() || own_world::space_other() || !a_Context || !a_Spd)
        return;
    if (cdecl_call<int>(a_Context) != 1) {
        g_orbit_last_star = 0;
        g_orbit_last_partners = 0;
        return;
    }
    const auto& c = spaceext::ctx();
    uint32_t place = c.my_place ? c.my_place() : 0;
    if (!(place & 0x80000000u))
        return;
    uint32_t star_id = place & 0x7FFFFFFFu;
    if (!star_id)
        return;
    bool has_partner = false;
    uint64_t partner_mask = 0;
    uint8_t leader = solar_leader(place, has_partner, partner_mask);
    if (!has_partner || leader != spaceext::my_id()) {
        g_orbit_last_star = star_id;
        g_orbit_last_partners = partner_mask;
        return;
    }
    bool immediate = (star_id != g_orbit_last_star) || ((partner_mask & ~g_orbit_last_partners) != 0);
    if (!immediate && now - g_orbit_last_send < 0.5)
        return;
    void** b = nullptr;
    void** e = nullptr;
    if (!solar_planet_span(b, e))
        return;
    wire::space_planets::SolarOrbits msg;
    msg.star = star_id;
    for (void** it = b; it < e && msg.planets.size() < wire::space_planets::kMaxSolarPlanets; ++it) {
        void* pl = *it;
        if (!pl || !skg::readable(pl, 0x140))
            continue;
        void* rec = F<void*>(pl, 0x13C);
        if (!rec || !skg::readable(rec, 0x188))
            continue;
        uint32_t pid = F<uint32_t>(rec, 0x184);
        if (!pid)
            continue;
        const auto& pos = F<float[3]>(pl, 0x04);
        if (!std::isfinite(pos[0]) || !std::isfinite(pos[1]) || !std::isfinite(pos[2]))
            continue;
        msg.planets.push_back({pid, pos[0], pos[1], pos[2]});
    }
    if (msg.planets.empty())
        return;
    net::Writer w;
    msg.write(w);
    spaceext::send(K_SOLAR_ORBITS, w);
    g_orbit_tx++;
    g_orbit_last_send = now;
    g_orbit_last_star = star_id;
    g_orbit_last_partners = partner_mask;
}

static void on_solar_orbits(uint8_t origin, const wire::space_planets::SolarOrbits& msg)
{
    if (!g_orbits_fix || !spaceext::connected() || !spaceext::in_space() || own_world::space_other() || !a_Context || !a_Spd)
        return;
    if (spaceext::is_host() && origin != 0 && own_world::peer_elsewhere(origin))
        return;
    if (cdecl_call<int>(a_Context) != 1)
        return;
    const auto& c = spaceext::ctx();
    uint32_t place = c.my_place ? c.my_place() : 0;
    if (!(place & 0x80000000u) || (place & 0x7FFFFFFFu) != msg.star)
        return;
    bool has_partner = false;
    uint64_t partner_mask = 0;
    uint8_t leader = solar_leader(place, has_partner, partner_mask);
    if (!has_partner || leader == spaceext::my_id() || origin != leader)
        return;
    g_orbit_rx++;
    void** b = nullptr;
    void** e = nullptr;
    if (!solar_planet_span(b, e))
        return;
    std::map<uint32_t, wire::space_planets::SolarPlanetPos> target_by_pid;
    for (const auto& pp : msg.planets)
        target_by_pid[pp.planet] = pp;
    struct Moved {
        float old_p[3];
        float new_p[3];
    };
    std::map<void*, Moved> updated;
    // Pass 1: update planets whose orbital position drifted beyond threshold
    for (void** it = b; it < e && (size_t)(it - b) < wire::space_planets::kMaxSolarPlanets; ++it) {
        void* pl = *it;
        if (!pl || !skg::readable(pl, 0x1C4))
            continue;
        void* rec = F<void*>(pl, 0x13C);
        if (!rec || !skg::readable(rec, 0x188))
            continue;
        uint32_t pid = F<uint32_t>(rec, 0x184);
        auto fit = target_by_pid.find(pid);
        if (fit == target_by_pid.end())
            continue;
        float old_p[3] = {F<float>(pl, 0x04), F<float>(pl, 0x08), F<float>(pl, 0x0C)};
        const auto& tp = fit->second;
        float dx = tp.x - old_p[0], dy = tp.y - old_p[1], dz = tp.z - old_p[2];
        float d = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (!std::isfinite(d) || d <= 0.35f)
            continue;
        float new_p[3];
        if (d > 1.5f) {
            new_p[0] = tp.x;
            new_p[1] = tp.y;
            new_p[2] = tp.z;
        } else {
            new_p[0] = old_p[0] + 0.5f * dx;
            new_p[1] = old_p[1] + 0.5f * dy;
            new_p[2] = old_p[2] + 0.5f * dz;
        }
        void* vt = *(void**)pl;
        if (!vt || !skg::readable(vt, 0x3C))
            continue;
        skg::vcall<void>(pl, 0x38 / 4, (const float*)new_p); // cPlanet::SetPosition
        updated[pl] = {{old_p[0], old_p[1], old_p[2]}, {new_p[0], new_p[1], new_p[2]}};
        g_orbit_applied++;
    }
    if (updated.empty())
        return;
    // Pass 2: sync moons' mParentLastPos (+0x148) so cSolarSystem::Update does not double-shift them
    for (void** it = b; it < e && (size_t)(it - b) < wire::space_planets::kMaxSolarPlanets; ++it) {
        void* pl = *it;
        if (!pl || !skg::readable(pl, 0x1C4))
            continue;
        void* parent = F<void*>(pl, 0x1C0);
        auto pit = parent ? updated.find(parent) : updated.end();
        if (pit != updated.end()) {
            F<float>(pl, 0x148) = pit->second.new_p[0];
            F<float>(pl, 0x14C) = pit->second.new_p[1];
            F<float>(pl, 0x150) = pit->second.new_p[2];
        }
    }
    // Pass 3: shift docked local UFO with its target planet (mbAtDestination +0x74C, mpTargetPlanet +0x75C)
    void* ufo_mgr = a_PlayerUFOGet ? cdecl_call<void*>(a_PlayerUFOGet) : nullptr;
    void* u = (ufo_mgr && skg::readable(ufo_mgr, 0x44)) ? F<void*>(ufo_mgr, 0x40) : nullptr;
    if (u && skg::readable(u, 0x760) && F<uint8_t>(u, 0x74C) != 0) {
        void* target = F<void*>(u, 0x75C);
        auto tit = target ? updated.find(target) : updated.end();
        if (tit != updated.end()) {
            float d[3] = {
                tit->second.new_p[0] - tit->second.old_p[0],
                tit->second.new_p[1] - tit->second.old_p[1],
                tit->second.new_p[2] - tit->second.old_p[2],
            };
            float upos[3] = {F<float>(u, 0x38) + d[0], F<float>(u, 0x3C) + d[1], F<float>(u, 0x40) + d[2]};
            void* loco = (uint8_t*)u + 0x34;
            void* lvt = skg::readable(loco, 4) ? *(void**)loco : nullptr;
            if (lvt && skg::readable(lvt, 0x3C))
                skg::vcall<void>(loco, 0x38 / 4, (const float*)upos); // cSpatialObject::SetPosition
            F<float>(u, 0x718) += d[0];
            F<float>(u, 0x71C) += d[1];
            F<float>(u, 0x720) += d[2];
            F<float>(u, 0x750) += d[0];
            F<float>(u, 0x754) += d[1];
            F<float>(u, 0x758) += d[2];
            g_orbit_ufo_shifted++;
        }
    }
}

// ---- feature
static void tick(double now)
{
    solar_orbits_tick(now);
    if (!spaceext::is_host())
        gc_fresh(); // BUG-1039: a Rivals period or another world ends the last-known values
    if (!active())
        return;
    if (spaceext::is_host()) {
        taken_wait_tick(); // BUG-0822: first what came while away
        host_tick(now);
    } else
        guest_check(now);
}

static void on_message(uint8_t kind, uint8_t origin, net::Reader& r)
{
    if (!spaceext::is_host() && own_world::space_other())
        return;
    // BUG-1614: star generation template / 0x1000 flag sync applies in both Together and Space Rivals
    if (kind == K_STAR_GEN) {
        wire::space_planets::StarGen msg;
        if (spaceext::connected() && msg.read(r))
            spacecoop::on_star_gen(origin, msg.star, msg.flags, msg.tpl);
        return;
    }
    if (kind == K_STAR_SPECIES) {
        wire::space_planets::StarSpecies msg;
        // BUG-1648: accept K_STAR_SPECIES from any player (first visitor of an unvisited tech 2..5 star).
        if (spaceext::connected() && origin != spaceext::my_id() && msg.read(r))
            spacecoop::on_star_species(origin, msg.star, msg.key.v);
        return;
    }
    if (kind == K_SOLAR_ORBITS) {
        wire::space_planets::SolarOrbits msg;
        if (msg.read(r))
            on_solar_orbits(origin, msg);
        return;
    }
    // BUG-0822: the host out of Space in a session (an editor, an adventure) keeps a guest's collection for later
    if (kind == K_SPICE_TAKEN && spaceext::is_host() && !active() && g_away_fix && g_fix && spaceext::connected() &&
        !is_rivals_mode() && spaceext::world_epoch() && !(origin != 0 && own_world::peer_elsewhere(origin))) {
        Taken t;
        if (read_taken(origin, r, t) && g_taken_wait.size() < 256) {
            g_taken_wait.push_back(std::move(t));
            g_taken_queued++;
        }
        return;
    }
    if (!active())
        return;
    if (kind == K_SPICE && origin == 0 && !spaceext::is_host())
        guest_state(r, H->time_seconds());
    else if (kind == K_SPICE_TAKEN && spaceext::is_host()) {
        if (origin != 0 && own_world::peer_elsewhere(origin))
            return;
        Taken t;
        if (read_taken(origin, r, t)) {
            apply_taken(t, true);
            g_host_dirty = true;
        }
    } else if (kind == K_SPICE_TAKEN && !spaceext::is_host() && g_spice_delta_fix && origin != spaceext::my_id()) {
        // BUG-1682 + Pass 3 (SGA-15): Flush any local unsent spice pickup BEFORE apply_taken overwrites gc.last[].
        Taken t;
        if (read_taken(origin, r, t)) {
            if (H)
                guest_check(H->time_seconds(), true);
            apply_taken(t, false);
        }
    }
}

// lifecycle-exempt: a Space feature (space_ext.h), run by spaceext::session_end_all from the spacecoop.session hook
static void on_session_end()
{
    g_sent.clear();
    g_gc.clear();
    g_gc_epoch = 0;
    g_last_send = -100;
    g_last_host_scan = -100;
    g_host_dirty = true;
    g_host_scan_epoch = 0;
    g_taken_wait.clear();
    g_old_cap = kMaxColonies;
    g_orbit_last_send = -100;
    g_orbit_last_star = 0;
    g_orbit_last_partners = 0;
}

static std::string status()
{
    char b[420];
    snprintf(b, sizeof b,
             "colonyspice: fix=%d tx=%u taken_rx=%u taken=%u rx=%u written=%u taken_tx=%u queued=%u late=%u stale=%u cut=%u "
             "mirrors_skipped=%u gc_dropped=%u orbits_tx=%u orbits_rx=%u orbits_applied=%u orbits_ufo=%u",
             (int)g_fix, g_tx, g_taken_rx, g_taken_applied, g_rx, g_written, g_taken_tx, g_taken_queued, g_taken_late,
             g_taken_stale, g_cut, g_mirror_skipped, g_gc_dropped, g_orbit_tx, g_orbit_rx, g_orbit_applied,
             g_orbit_ufo_shifted);
    return b;
}

static std::string debug(const std::vector<std::string>& a)
{
    // coop.space colonyspice [set <PlanetID hex> <spice> | cap <n>]: this game's colonies and the stored spice of each city
    char b[96];
    if (a.size() > 2 && a[0] == "set") { // tests: every city of that colony stores <spice> (as the game's production does)
        uint32_t id = (uint32_t)strtoul(a[1].c_str(), nullptr, 16);
        float v = (float)atof(a[2].c_str());
        int n = 0;
        for (auto& c : colonies(player_pol(), false, false))
            if (c.id == id)
                for (float* p : c.cities)
                    *p = v, n++;
        g_host_dirty = true;
        snprintf(b, sizeof b, "colony %08X: %d cities set to %.1f\n", id, n, v);
        return b;
    }
    if (a.size() > 1 && a[0] == "cap") { // tests (BUG-0834): the old cap of space.colony_spice_all off
        g_old_cap = (size_t)std::max(1, atoi(a[1].c_str()));
        snprintf(b, sizeof b, "old cap %u colonies (used with space.colony_spice_all off)\n", (unsigned)g_old_cap);
        return b;
    }
    std::string s = status() + "\n";
    for (auto& c : colonies(player_pol(), false, false)) {
        snprintf(b, sizeof b, "colony %08X cities %zu:", c.id, c.cities.size());
        s += b;
        for (float* p : c.cities) {
            snprintf(b, sizeof b, " %.1f", *p);
            s += b;
        }
        s += "\n";
    }
    return s;
}

static bool init(const SkHost* h, SkMod* m)
{
    H = h;
    M = m;
    a_Spd = H->sym("Simulator::SpacePlayerData::ptr");
    a_PlayerEmpire = H->sym("Simulator::GetPlayerEmpire");
    a_Context = H->sym("SporeCoop::Space_GetCurrentContext");
    a_PlayerUFOGet = H->sym("Simulator::cSimulatorPlayerUFO::Get");
    return a_Spd && a_PlayerEmpire;
}

static bool reg = spaceext::add({.name = "colonyspice",
                                 .kind_lo = 80,
                                 .kind_hi = 84,
                                 .init = init,
                                 .tick = tick,
                                 .on_message = on_message,
                                 .on_session_end = on_session_end,
                                 .status = status,
                                 .debug = debug});

} // namespace spaceplanets
