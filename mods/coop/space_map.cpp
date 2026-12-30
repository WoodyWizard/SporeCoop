// Space feature "map" (MSG_SPACE kinds 10..19): the roster of every player's empire (space_map.h)
// and the partners and their colonies on the galaxy map. docs/re/space.md 13.
#include "space_map.h"
#include "lifecycle.h"
#include "player_life.h"

#include "net/compat.h"
#include "net/utf8.h"

#include <windows.h>

#include <algorithm>
#define _USE_MATH_DEFINES
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>

#include "game.h"
#include "modes.h"
#include "mouse.h"
#include "space_ext.h"
#include "spacecoop.h"
#include "sporekit_game.hpp"
#include "space_kept.h"
#include "kept_disk.h"
#include "autosave.h"
#include "autosave_glue.h"
#include "wire/space_map.h"
#include "cell_logic.h"
#include "find.h"
#include "fixes.h"
#include "own_world.h"
#include "space_allies.h"
#include "space_rivals.h"
#include "world.h"

using skg::cdecl_call;
using skg::thiscall;

namespace spacemap {

static const SkHost* H;
static SkMod* M;

template <typename T>
static T& F(void* p, uintptr_t off) { return *(T*)((uint8_t*)p + off); }

enum Kind : uint8_t {
    K_ROSTER = 10,     // u32 version, u8 part, u8 parts, [part 0: head], u8 n, n colonies
    K_ROSTER_REQ = 11, // (nothing): everybody sends its roster now (a player joined / rejoined)
    K_KEPT = 12,       // host -> guest (BUG-0195): u8 target id, u8 n, n x u32 PlanetID: your own colonies, kept
    K_KEPT_DONE = 13,  // guest -> host: u8 n, n x u32 PlanetID it could not make its own (dropped by the host)
    K_COLONY = 14,      // guest -> host (BUG-1151): one part of an own colony's cities (wire::space_map::ColonyPart)
    K_KEPT_COLONY = 15, // host -> guest (BUG-1151): one part of a kept colony's cities, sent before its K_KEPT
};

// packets are at most 1200 bytes (kind, origin and the session header come on top)
constexpr size_t kChunkBytes = 1000;
constexpr double kPeriod = 5.0, kScan = 1.0;
// BUG-1203: the autosave's "a colony founded" is a colony id this Space world never had (autosave::NewIds), not a
// count that went up: the host's read misses a colony for a moment after each save of its game, and the count's
// 2 -> 1 -> 2 made it save itself every 8 s. `coop.fix world.autosave_colony_ids off`: the count (0.7.15 before the fix).
static bool g_colony_ids_fix = true;
COOP_FIX("world.autosave_colony_ids", "BUG-1203", g_colony_ids_fix,
         "space: the host's autosave after a new colony comes once per colony, not after every save of its game");
static bool g_planet_gap_fix = true;
COOP_FIX("space.roster_planet_gap", "BUG-1203", g_planet_gap_fix,
         "space: right after a save a colony of another star system stays in the player's roster (no colony gone and back)");
static uint32_t g_planet_gaps; // reads that kept a star's colonies over its empty planet list (coop.space map status)
static autosave::NewIds g_new_colonies; // host: the colonies of this Space world seen so far (its own, its guests' own)

static uintptr_t a_PlayerEmpire, a_StarMgr, a_PlayerUFOGet;

// ---------------- reading the game ----------------
static bool readable(const void* p, size_t n) { return p && !IsBadReadPtr(p, n); }

// eastl::string16 {begin, end, capacity} -> UTF-8
static std::string str16(void* s)
{
    if (!readable(s, 12))
        return "";
    const char16_t* b = F<const char16_t*>(s, 0);
    const char16_t* e = F<const char16_t*>(s, 4);
    if (!b || e <= b || e - b > 256 || !readable(b, (e - b) * 2))
        return "";
    std::string out;
    for (const char16_t* c = b; c < e; c++) {
        uint32_t u = *c;
        if (u == 0)
            break;
        if (u >= 0xD800 && u <= 0xDBFF && c + 1 < e && c[1] >= 0xDC00 && c[1] <= 0xDFFF) { // surrogate pair
            u = 0x10000 + ((u - 0xD800) << 10) + ((uint32_t)c[1] - 0xDC00);
            c++;
        } else if (u >= 0xD800 && u <= 0xDFFF) {
            continue;
        }
        if (u < 0x80)
            out += (char)u;
        else if (u < 0x800) {
            out += (char)(0xC0 | u >> 6);
            out += (char)(0x80 | (u & 0x3F));
        } else if (u < 0x10000) {
            out += (char)(0xE0 | u >> 12);
            out += (char)(0x80 | ((u >> 6) & 0x3F));
            out += (char)(0x80 | (u & 0x3F));
        } else {
            out += (char)(0xF0 | u >> 18);
            out += (char)(0x80 | ((u >> 12) & 0x3F));
            out += (char)(0x80 | ((u >> 6) & 0x3F));
            out += (char)(0x80 | (u & 0x3F));
        }
    }
    return out;
}

// eastl::vector<T*> {begin, end, capacity}: the pointers, empty if not readable
static std::vector<void*> ptr_vec(void* v, size_t max = 4096)
{
    std::vector<void*> out;
    if (!readable(v, 8))
        return out;
    void** b = F<void**>(v, 0);
    void** e = F<void**>(v, 4);
    if (!b || e <= b || (size_t)(e - b) > max || !readable(b, (e - b) * 4))
        return out;
    out.assign(b, e);
    return out;
}

static void* player_empire() { return a_PlayerEmpire ? cdecl_call<void*>(a_PlayerEmpire) : nullptr; }

// (ids come from the network: the game's own GetStarRecord faults on an id that is no star)
static void* star_record(uint32_t id)
{
    void* r = spacecoop::star_record(id);
    return readable(r, 0xB0) ? r : nullptr;
}

std::string star_name(uint32_t star)
{
    void* r = star_record(star);
    return r ? str16((uint8_t*)r + 0x60) : ""; // cStarRecord::mName
}

static uint32_t star_of(uint32_t place)
{
    if (place & 0x80000000u)
        return place & 0x7FFFFFFFu;
    if (place & 0x40000000u)
        return place & 0xFFFFFFu; // PlanetID: star in the low 24 bits
    return 0;
}

// the six spices of the game: prop files spice1..spice6 (group SpaceTrading 0x034D97FA, instance =
// FNV-1 of the name; their text "Red Spice" ..., Spore_Game.package / PatchData.package)
struct Spice {
    uint32_t key;
    const char *en, *ru;
};
static const Spice kSpices[] = {
    {0x1CA01562u, "Red Spice", "Красная специя"},     {0x1CA01561u, "Blue Spice", "Синяя специя"},
    {0x1CA01560u, "Yellow Spice", "Жёлтая специя"},   {0x1CA01567u, "Green Spice", "Зелёная специя"},
    {0x1CA01566u, "Pink Spice", "Розовая специя"},    {0x1CA01565u, "Purple Spice", "Фиолетовая специя"},
};
static const Spice* spice_of(uint32_t key)
{
    for (auto& s : kSpices)
        if (s.key == key)
            return &s;
    return nullptr;
}

// cEmpire (ModAPI layout, checked at runtime, docs/re/space.md 13.1): cIdentityColorable at +0x0C
// (mIDColorID +0x10, mCachedColor ColorRGB floats +0x30), mEmpireName string16 +0x3C, mPoliticalID
// +0x84, mStars vector<cStarRecord*> +0x88, mHomeStar +0xB0, mHomePlanet +0xB4, money +0xD0.
// cStarRecord: position +0x3C, mEmpireID +0x54, mName +0x60, StarID +0x70, mPlanets +0x84.
// cPlanetRecord: mName +0x18, mCivData +0x15C (cCivData: pol +0x14, mCities vector +0x3C),
// PlanetID +0x184, tech level +0x194 (5 = empire colony), spice key +0x198.
static bool read_local(Roster& r)
{
    void* emp = player_empire();
    if (!readable(emp, 0xD4))
        return false;
    r.political_id = F<uint32_t>(emp, 0x84);
    r.empire_name = str16((uint8_t*)emp + 0x3C);
    const float* c = &F<float>(emp, 0x30);
    if (c[0] >= 0 && c[0] <= 1.001f && c[1] >= 0 && c[1] <= 1.001f && c[2] >= 0 && c[2] <= 1.001f &&
        c[0] + c[1] + c[2] > 0.01f)
        r.color = 0xFF000000u | (uint32_t)(c[0] * 255.f + .5f) << 16 | (uint32_t)(c[1] * 255.f + .5f) << 8 |
                  (uint32_t)(c[2] * 255.f + .5f);
    r.home_star = F<uint32_t>(emp, 0xB0);
    r.home_planet = F<uint32_t>(emp, 0xB4);
    if (r.home_star == 0xFFFFFFFFu)
        r.home_star = 0;
    if (r.home_planet == 0xFFFFFFFFu)
        r.home_planet = 0;
    r.money = F<int>(emp, 0xD0);
    r.place = spaceext::ctx().my_place ? spaceext::ctx().my_place() : 0;
    r.star_now = star_of(r.place);
    if (r.star_now) {
        r.star_now_name = star_name(r.star_now);
        if (void* s = star_record(r.star_now)) {
            auto& q = F<float[3]>(s, 0x3C);
            r.galaxy_pos = {q[0], q[1], q[2]};
        }
    } else if (void* mgr = a_PlayerUFOGet ? cdecl_call<void*>(a_PlayerUFOGet) : nullptr) {
        void* u = F<void*>(mgr, 0x40);
        if (readable(u, 0x48)) {
            auto& q = F<float[3]>(u, 0x38);
            r.galaxy_pos = {q[0], q[1], q[2]};
        }
    }
    r.colonies.clear();
    // BUG-1203: right after a save of the game a star system other than the current one has its planet list empty for
    // a moment (its planet count +0xAC still says 3: lab 20261116-085747, star 0046000C), so its colonies were missing
    // from that read and back in the next one. Such a star keeps the colonies the last read found there.
    // `coop.fix space.roster_planet_gap off`: the read as it is (the colonies go and come back, 0.7.14).
    static std::map<uint32_t, std::vector<Colony>> s_last; // star -> its colonies in the last read
    static uint32_t s_last_world;
    if (s_last_world != spaceext::world_epoch()) {
        s_last.clear();
        s_last_world = spaceext::world_epoch();
    }
    std::map<uint32_t, std::vector<Colony>> now;
    for (void* s : ptr_vec((uint8_t*)emp + 0x88, 1024)) {
        if (r.colonies.size() >= 250)
            break; // BUG-1040: the cap ends the whole scan, not only this star's planets
        if (!readable(s, 0xB0))
            continue;
        std::vector<void*> planets = ptr_vec((uint8_t*)s + 0x84, 64);
        uint32_t star = F<uint32_t>(s, 0x70) & 0xFFFFFFu;
        if (planets.empty() && F<uint8_t>(s, 0xAC) && g_planet_gap_fix) {
            auto it = s_last.find(star);
            if (it != s_last.end()) {
                g_planet_gaps++;
                for (const Colony& c : it->second)
                    if (r.colonies.size() < 250)
                        r.colonies.push_back(c);
                now[star] = it->second;
            }
            continue;
        }
        size_t first = r.colonies.size();
        for (void* p : planets) {
            if (!readable(p, 0x1A4) || F<int>(p, 0x194) != 5)
                continue;
            Colony col;
            col.planet = F<uint32_t>(p, 0x184);
            col.star = col.planet & 0xFFFFFFu;
            if (spaceext::allies_own_mirror(col.planet))
                continue; // the partner's colony, shown as one of mine (BUG-0197)
            bool mine = F<uint32_t>(s, 0x54) == r.political_id;
            for (void* cd : ptr_vec((uint8_t*)p + 0x15C, 32))
                if (readable(cd, 0x48) && F<uint32_t>(cd, 0x14) == r.political_id) {
                    mine = true;
                    void** b = F<void**>(cd, 0x3C);
                    void** e = F<void**>(cd, 0x40);
                    if (b && e > b && e - b < 1000)
                        col.cities = (uint16_t)(col.cities + (e - b));
                }
            if (!mine)
                continue;
            col.name = str16((uint8_t*)p + 0x18);
            col.star_name = str16((uint8_t*)s + 0x60);
            memcpy(col.spice, (uint8_t*)p + 0x198, 12);
            if (const Spice* sp = spice_of(col.spice[0]))
                col.spice_name = sp->en;
            col.home = col.planet == r.home_planet;
            r.colonies.push_back(std::move(col));
            if (r.colonies.size() >= 250)
                break;
        }
        if (r.colonies.size() > first)
            now[star].assign(r.colonies.begin() + (ptrdiff_t)first, r.colonies.end());
    }
    s_last.swap(now);
    return true;
}

// ---------------- the rosters ----------------
static std::map<uint8_t, Roster> g_rosters;
static uint32_t g_changes;
static std::vector<std::function<void(uint8_t)>> g_listeners;

struct Pending {
    uint32_t version = 0;
    uint8_t parts = 0;
    std::set<uint8_t> got;
    Roster r;
};
static std::map<uint8_t, Pending> g_pending;

static std::vector<uint8_t> g_last_bytes; // my roster's content as last sent (change detection)
static uint32_t g_version;
static double g_next_scan, g_last_send;
static bool g_force_send, g_requested;
static std::set<uint8_t> g_players; // session players seen (a new one gets everybody's roster)
static uint32_t g_sent, g_got, g_reqs;

const Roster* roster_of(uint8_t id)
{
    auto it = g_rosters.find(id);
    return it == g_rosters.end() ? nullptr : &it->second;
}

std::vector<uint8_t> roster_ids()
{
    std::vector<uint8_t> v;
    uint8_t me = spaceext::my_id();
    if (g_rosters.count(me))
        v.push_back(me);
    for (auto& [id, r] : g_rosters)
        if (id != me)
            v.push_back(id);
    return v;
}

uint32_t roster_changes() { return g_changes; }
void on_roster_change(std::function<void(uint8_t)> f) { g_listeners.push_back(std::move(f)); }

static void changed(uint8_t id)
{
    g_changes++;
    for (auto& f : g_listeners)
        f(id);
}

// the roster's bytes: wire/space_map.h (C6)
using wire::space_map::put_colony;
using wire::space_map::put_head;

// what counts as a change: everything but the ship's galaxy position (it moves while flying) and
// the money (it changes all the time); those go out with the periodic resend
static std::vector<uint8_t> content(const Roster& r)
{
    net::Writer w;
    Roster c = r;
    c.money = 0;
    put_head(w, c, false);
    for (auto& col : r.colonies)
        put_colony(w, col);
    return w.data;
}

static void send_roster(const Roster& r)
{
    // part 0: the head and the first colonies; then as many parts as the colonies need
    std::vector<wire::space_map::Roster> parts;
    size_t head_bytes;
    {
        net::Writer h;
        put_head(h, r, true);
        head_bytes = h.size();
    }
    size_t i = 0;
    do {
        wire::space_map::Roster part;
        part.version = r.version;
        part.part = (uint8_t)parts.size();
        if (parts.empty())
            part.head = r;
        size_t body = parts.empty() ? head_bytes : 0, cols = 0;
        while (i < r.colonies.size() && part.colonies.size() < 255) {
            net::Writer one;
            put_colony(one, r.colonies[i]);
            if (body + cols + one.size() + 8 > kChunkBytes && !part.colonies.empty())
                break;
            cols += one.size();
            part.colonies.push_back(r.colonies[i]);
            i++;
        }
        part.head.colonies.clear();
        parts.push_back(std::move(part));
    } while (i < r.colonies.size() && parts.size() < 255);
    for (auto& part : parts) {
        part.parts = (uint8_t)parts.size();
        net::Writer w;
        part.write(w);
        spaceext::send(K_ROSTER, w);
    }
    g_sent++;
}

static void kept_roster(uint8_t id);
static void on_roster(uint8_t origin, net::Reader& rd)
{
    wire::space_map::Roster m;
    bool ok = m.read(rd);
    if (!m.head_ok)
        return;
    Pending& pd = g_pending[origin];
    if (pd.version != m.version || pd.parts != m.parts) {
        pd = Pending{};
        pd.version = m.version;
        pd.parts = m.parts;
        pd.r.id = origin;
        pd.r.version = m.version;
    }
    if (pd.got.count(m.part))
        return; // this part again: its colonies are in already
    if (!ok) { // a cut part: the parts so far go too
        g_pending.erase(origin);
        return;
    }
    if (m.part == 0) {
        uint8_t id = pd.r.id;
        uint32_t version = pd.r.version;
        std::vector<Colony> cols = std::move(pd.r.colonies);
        pd.r = std::move(m.head);
        pd.r.id = id;
        pd.r.version = version;
        pd.r.star_now = star_of(pd.r.place);
        pd.r.colonies = std::move(cols);
    }
    for (auto& c : m.colonies)
        pd.r.colonies.push_back(std::move(c));
    pd.got.insert(m.part);
    if (pd.got.size() < m.parts)
        return;
    Roster r = std::move(pd.r);
    g_pending.erase(origin);
    r.updated = H->time_seconds();
    auto old = g_rosters.find(origin);
    bool diff = old == g_rosters.end() || content(old->second) != content(r);
    g_rosters[origin] = std::move(r);
    g_got++;
    kept_roster(origin);
    if (diff)
        changed(origin);
}

static void roster_tick(double now)
{
    if (!spaceext::connected())
        return;
    // players: drop the rosters of those who left, send mine at once when somebody new is there
    std::set<uint8_t> ids;
    for (auto& p : spaceext::ctx().sess->players())
        ids.insert(p.id);
    for (auto it = g_rosters.begin(); it != g_rosters.end();)
        if (!ids.count(it->first)) {
            uint8_t id = it->first;
            it = g_rosters.erase(it);
            g_pending.erase(id);
            changed(id);
        } else
            ++it;
    for (uint8_t id : ids)
        if (!g_players.count(id) && id != spaceext::my_id())
            g_force_send = true;
    g_players = ids;
    if (!spacelogic::spacemap_allows_roster_and_cities(spaceext::is_host(), own_world::space_other())) {
        for (auto it = g_rosters.begin(); it != g_rosters.end();) {
            uint8_t id = it->first;
            it = g_rosters.erase(it);
            g_pending.erase(id);
            changed(id);
        }
        g_pending.clear();
        g_requested = false;
        g_last_bytes.clear();
        return;
    }
    if (!spaceext::in_space())
        return;
    if (!g_requested) { // (re)joined or entered space: ask the others for theirs
        g_requested = true;
        spaceext::send(K_ROSTER_REQ, net::Writer{});
        g_reqs++;
    }
    if (now < g_next_scan && !g_force_send)
        return;
    g_next_scan = now + kScan;
    Roster r;
    r.id = spaceext::my_id();
    if (!read_local(r))
        return;
    std::vector<uint8_t> bytes = content(r);
    bool diff = bytes != g_last_bytes;
    if (diff) {
        g_last_bytes = std::move(bytes);
        g_version++;
    }
    r.version = g_version;
    r.updated = now;
    bool had = g_rosters.count(r.id) != 0;
    { // E2 (BUG-0864): the host's own new colony is a milestone of its autosave
        static int s_mine = -1;
        static uint32_t s_epoch;
        int n = 0;
        std::vector<uint32_t> ids;
        for (auto& c : r.colonies)
            if (!c.home) {
                n++;
                ids.push_back(c.planet);
            }
        bool grew = g_colony_ids_fix ? g_new_colonies.grew(spaceext::world_epoch(), ids) // BUG-1203: a colony never seen here
                                     : s_epoch == spaceext::world_epoch() && s_mine >= 0 && n > s_mine;
        if (grew && spaceext::is_host())
            autosave::milestone("a colony founded");
        s_mine = n;
        s_epoch = spaceext::world_epoch();
    }
    g_rosters[r.id] = r;
    if (diff || !had)
        changed(r.id);
    if (diff || g_force_send || now - g_last_send >= kPeriod) {
        g_force_send = false;
        g_last_send = now;
        send_roster(r);
        if (diff)
            sync_colony_cities_now();
    }
}

static spacekept::KeptStore<std::vector<uint32_t>> g_store; // C5, host: player key (spaceext::kept_key) -> its own colonies
static spacekept::RestoreWindow g_win;                      // C5, guest: the Space world of its join
// BUG-0195 (kept colonies, below): the guest's side
// BUG-1151 / BUG-2123: a guest colony's cities (wire/space_map.h put_cities; space_allies.cpp cities_read / cities_apply)
// Active layouts align with the full supported colony roster (250) with bounded staging; partner and shared
// queues keep their own independent bounds.
static spacelogic::ColonyLayoutCache g_cities; // host: player key -> active/staged planet city layouts
static spacelogic::CityAsmTable g_city_asm; // BUG-1734: bounded 64-entry + TTL + 128-bit dedup assembler
constexpr size_t kMaxPartnerCitiesPerOwner = 200;
constexpr size_t kMaxSharedApplyQueue = 200;
static pstore::NoticeLimiter g_city_save_warn_limit; // BUG-2123: rate-limit colony snapshot save refusal notices
static std::map<uint32_t, std::vector<uint8_t>> g_restore_cities;   // guest: planet -> its cities from the host
static std::map<uint32_t, uint32_t> g_cities_sent_hash;             // guest: planet -> the cities sent last
static std::map<std::pair<uint8_t, uint32_t>, std::vector<uint8_t>> g_partner_cities; // (owner, planet) -> partner cities blob
static std::map<uint32_t, uint32_t> g_host_cities_sent_hash;        // host: planet -> last partner-broadcast layout hash
static std::map<std::pair<uint8_t, uint32_t>, uint32_t> g_relayed_partner_hash; // host: (owner, planet) -> last relayed layout hash
static std::map<uint32_t, uint32_t> g_host_shared_layout_hash;      // guest: shared planet -> last seen host layout hash
static std::set<uint32_t> g_edited_shared_planets;                  // guest: shared colonies edited in Space Together
static std::map<uint32_t, std::pair<uint8_t, std::vector<uint8_t>>> g_pending_shared_apply;
static uint32_t g_pending_shared_epoch = 0;                         // BUG-1733: preserve across Editor visits in same world
static bool g_shared_apply_queued = false;
static spacelogic::PacedCityReplayQueue g_city_send_q; // BUG-1736 / BUG-2143: paced ref-based unicast K_KEPT_COLONY queue
static double g_cities_next, g_host_cities_next;
static uint32_t g_cities_serial, g_cities_parts_in, g_cities_kept, g_cities_sent, g_cities_back, g_cities_applied,
    g_cities_failed, g_partner_cities_sent, g_partner_cities_in, g_shared_cities_persisted;
static std::string g_cities_world; // full normalized "<slot>/<planet>" bound to g_cities (BUG-2127)
static uint32_t blob_hash(const std::vector<uint8_t>& d)
{
    uint32_t h = 0x811C9DC5u;
    for (uint8_t c : d)
        h = (h ^ c) * 0x01000193u;
    return h;
}
// Layout-only hash of a colony city blob: ignores ticking spice so unchanged colonies are not rebroadcast every 3 s.
static uint32_t layout_hash(const std::vector<uint8_t>& d)
{
    std::vector<wire::space_map::City> v;
    std::vector<spaceallies::CityExtra> extras;
    bool is_v2 = false;
    if (!spaceallies::get_cities_v2(d, v, extras, &is_v2) || v.empty())
        return blob_hash(d);
    for (auto& c : v)
        c.spice = 0.0f;
    return blob_hash(spaceallies::put_cities_v2(v, extras, is_v2));
}
static void send_cities(uint8_t kind, uint8_t to, uint32_t planet, const std::vector<uint8_t>& raw_blob)
{
    // Pass 3 (PRB-02): Downgrade v2 city blobs to v1 if any connected peer is <= space 1.12.
    std::vector<uint8_t> compat;
    const std::vector<uint8_t>& blob =
        (!raw_blob.empty() && raw_blob[0] == 2 && !spaceallies::all_peers_support_cities_v2())
            ? (compat = spaceallies::downgrade_cities_to_v1(raw_blob))
            : raw_blob;
    if (blob.size() > wire::space_map::kBlobMax)
        return;
    uint32_t h = blob_hash(blob);
    for (size_t off = 0; off < blob.size(); off += wire::space_map::kPartBytes) {
        wire::space_map::ColonyPart m;
        m.to = to;
        m.planet = planet;
        m.hash = h;
        m.total = (uint16_t)blob.size();
        m.offset = (uint16_t)off;
        m.bytes.assign(blob.begin() + off, blob.begin() + std::min(blob.size(), off + wire::space_map::kPartBytes));
        net::Writer w;
        m.write(w);
        spaceext::send(kind, w);
    }
}
static void send_cities_to(uint8_t peer, uint8_t kind, uint8_t to, uint32_t planet, const std::vector<uint8_t>& raw_blob)
{
    // Pass 3 (PRB-02): Downgrade v2 city blobs to v1 for target peers on space <= 1.12.
    std::vector<uint8_t> compat;
    const std::vector<uint8_t>& blob =
        (!raw_blob.empty() && raw_blob[0] == 2 && !spaceallies::peer_supports_cities_v2(peer))
            ? (compat = spaceallies::downgrade_cities_to_v1(raw_blob))
            : raw_blob;
    if (blob.size() > wire::space_map::kBlobMax)
        return;
    uint32_t h = blob_hash(blob);
    for (size_t off = 0; off < blob.size(); off += wire::space_map::kPartBytes) {
        wire::space_map::ColonyPart m;
        m.to = to;
        m.planet = planet;
        m.hash = h;
        m.total = (uint16_t)blob.size();
        m.offset = (uint16_t)off;
        m.bytes.assign(blob.begin() + off, blob.begin() + std::min(blob.size(), off + wire::space_map::kPartBytes));
        net::Writer w;
        m.write(w);
        spaceext::send_to(peer, kind, w);
    }
}
static void store_partner_city(uint8_t owner, uint32_t planet, const std::vector<uint8_t>& blob)
{
    auto key = std::make_pair(owner, planet);
    if (!g_partner_cities.count(key)) {
        size_t count = 0;
        for (const auto& [k, _] : g_partner_cities)
            if (k.first == owner)
                count++;
        if (count >= kMaxPartnerCitiesPerOwner)
            return;
    }
    g_partner_cities[key] = blob;
}
static void queue_shared_apply(uint32_t planet, uint8_t sender, std::vector<uint8_t> blob)
{
    uint32_t ep = spaceext::world_epoch();
    if (!ep)
        return;
    if (g_pending_shared_epoch != ep) {
        g_pending_shared_apply.clear();
        g_pending_shared_epoch = ep;
    }
    if (g_pending_shared_apply.size() < kMaxSharedApplyQueue || g_pending_shared_apply.count(planet))
        g_pending_shared_apply[planet] = {sender, std::move(blob)};
}
// one part; true and `out` when the blob is whole (its hash checked, 128-bit chunk dedup + cap + TTL)
static bool take_part(uint8_t from, const wire::space_map::ColonyPart& m, std::vector<uint8_t>& out)
{
    uint32_t asm_key = ((uint32_t)from << 8) | m.to;
    g_cities_parts_in++;
    double now = H ? H->time_seconds() : 0.0;
    return g_city_asm.take(asm_key, m.planet, m.hash, m.total, m.offset, m.bytes.data(), m.bytes.size(), now, out);
}

static void flush_shared_cities(void*)
{
    g_shared_apply_queued = false;
    if (!spaceext::connected()) {
        g_pending_shared_apply.clear();
        g_pending_shared_epoch = 0;
        return;
    }
    uint32_t ep = spaceext::world_epoch();
    if (g_pending_shared_epoch != ep) {
        g_pending_shared_apply.clear();
        g_pending_shared_epoch = ep;
        return;
    }
    if (!spacelogic::spacemap_allows_roster_and_cities(spaceext::is_host(), own_world::space_other()))
        return;
    if (!spaceext::in_space())
        return; // BUG-1733: keep queued shared colony edits across Space Editor visits in the same world!
    auto todo = std::move(g_pending_shared_apply);
    g_pending_shared_apply.clear();
    for (auto& [planet, item] : todo) {
        std::string why = spaceallies::apply_shared_colony_cities(planet, item.second);
        if (why.empty()) {
            g_shared_cities_persisted++;
            civ::note_space_planet_persisted(item.first, planet);
            if (spaceext::is_host()) {
                // BUG-2143: host's live planet now holds the applied shared edit; drop any stale
                // owner-specific partner cache for this planet so it cannot replay over newer layouts.
                std::erase_if(g_partner_cities,
                              [&](const auto& kv) { return kv.first.first != 0 && kv.first.second == planet; });
                std::erase_if(g_relayed_partner_hash,
                              [&](const auto& kv) { return kv.first.first != 0 && kv.first.second == planet; });
                g_host_cities_sent_hash.erase(planet);
                g_host_cities_next = 0;
            }
        } else if (why == "wait") {
            // BUG-1647: do not drop the city blob while the player is landed on that planet; retry off-planet.
            g_pending_shared_apply[planet] = std::move(item);
        }
    }
}

const std::vector<uint8_t>* partner_city_blob(uint8_t owner, uint32_t planet)
{
    auto it = g_partner_cities.find({owner, planet});
    return it != g_partner_cities.end() && !it->second.empty() ? &it->second : nullptr;
}

void sync_colony_cities_now(uint32_t edited_planet)
{
    if (spaceext::is_host()) {
        if (edited_planet) {
            g_host_cities_sent_hash.erase(edited_planet);
            g_pending_shared_apply.erase(edited_planet); // BUG-2143: newer host edit supersedes unapplied guest edit
        }
        g_host_cities_next = 0;
    } else {
        if (edited_planet) {
            g_cities_sent_hash.erase(edited_planet);
            g_edited_shared_planets.insert(edited_planet);
        }
        g_cities_next = 0;
    }
}
static spacelogic::GuestRestoreState g_guest_restore;  // BUG-2125: resumable multi-tick guest colony restore
static spacelogic::HostKeptTransfer g_kept_transfers;  // BUG-2124 / BUG-2126: correlated host restore coordinator
static pstore::NoticeLimiter g_compat_warn_limit;      // BUG-2126: rate-limit older-peer restore warnings
// guest (g_win.join): the Space world when it joined. The host's list arrives with the guest's first roster, which
// may come from the guest's own world before the host's arrives (lab 20261104-100007: applied there, lost with
// the load): it is applied once a world was loaded since the join (the host shares its world on every join)

static void roster_end()
{
    std::vector<uint8_t> ids;
    for (auto& [id, r] : g_rosters)
        ids.push_back(id);
    g_rosters.clear();
    g_pending.clear();
    g_players.clear();
    g_last_bytes.clear();
    g_requested = false;
    g_force_send = false;
    g_win.session_end(); // BUG-0195: the next session's join
    g_store.session_end(); // BUG-1787 (SPACE-18): clear stale peer bindings in kept-colony store on session end
    g_guest_restore.reset_session();
    g_kept_transfers.reset_session();
    g_restore_cities.clear(); // BUG-1151
    g_cities_sent_hash.clear();
    g_city_asm.clear();
    g_partner_cities.clear();
    g_host_cities_sent_hash.clear();
    g_relayed_partner_hash.clear();
    g_host_shared_layout_hash.clear();
    g_edited_shared_planets.clear();
    g_pending_shared_apply.clear();
    g_pending_shared_epoch = 0;
    g_city_send_q.reset_session();
    g_cities_next = 0;
    g_host_cities_next = 0;
    for (uint8_t id : ids)
        changed(id);
}

// ---------------- a guest's own colonies across a rejoin (BUG-0195) ----------------
// Every player flies in a copy of the host's save: a colony a guest founds lives only in the guest's
// running game, and a guest that leaves and joins again loads the host's world without it (the host
// shows it meanwhile as a city of the guest's mirror empire, space_allies.cpp, undone before every
// save). The host keeps each guest's own colonies (its roster's colonies that are not the host's) by
// the player's key (space_kept.h) for the Space world it plays (world_epoch); when that player joins again the
// host sends them (K_KEPT) and the guest makes each one a record-level colony of its own empire
// (spaceext::colonize_own) before it answers (K_KEPT_DONE with the planets it could not take: a star
// of another empire now). Until that answer the host does not take the guest's roster for the list
// (its first roster after the load has none of them). Memory only: a host that restarts its game
// starts with no list (docs/11-rivals.md#rivals-guest-colonies has the side-file design).
// `coop.fix space.keep_colonies off`: nothing kept, the colonies are gone after the rejoin (0.7.5).
static bool g_keep_fix = true;
COOP_FIX("space.keep_colonies", "BUG-0195", g_keep_fix, "space: a guest's own colonies come back when it rejoins (the host keeps them)");

const std::vector<uint8_t>* partner_city_blob_by_name(const std::string& name, uint32_t planet)
{
    if (name.empty() || !planet)
        return nullptr;
    for (const auto& [key, e] : g_store.entries()) {
        if (e.name != name)
            continue;
        if (const auto* blob = g_cities.find_active(key, planet); blob && !blob->empty())
            return blob;
    }
    return nullptr;
}

std::vector<KeptMirrorInfo> host_kept_colonies()
{
    std::vector<KeptMirrorInfo> out;
    if (!g_keep_fix || !spaceext::is_host())
        return out;
    for (const auto& [key, e] : g_store.entries()) {
        if (e.name.empty() || e.value.empty())
            continue;
        KeptMirrorInfo info;
        info.name = e.name;
        info.id = e.id;
        info.restoring = e.restoring;
        info.planets = e.value;
        out.push_back(std::move(info));
    }
    return out;
}
// The host's list per player key (spaceext::kept_key, BUG-1107) is g_store (space_kept.h, C5).
static uint32_t g_kept_sent, g_kept_done, g_restored, g_restore_failed;
// BUG-1488 (audit SPC-14 c): the guest applied the host's kept list (K_KEPT: its own colonies of the co-op galaxy) in
// the first Space frame of any world loaded since its join, checked only by the world epoch: a guest that joined from
// the menu (or reloaded) and then played a Space save of its own (supported: BUG-0709, BUG-0816) made those planets its
// colonies there (and with BUG-1151 took NPC stars), in its own save, which it then saved. Now the list waits while
// own_world::space_other() and is applied in the host's world. `coop.fix space.kept_own_save off`: 0.7.16.1.
static bool g_restore_own_fix = true;
COOP_FIX("space.kept_own_save", "BUG-1488", g_restore_own_fix,
         "space: the host's list of a guest's kept colonies is not applied in a Space save of the guest's own");
static uint32_t g_restore_own_held; // frames the list waited in an own save
// BUG-0810: a crash rejoin (the token of BUG-0235) drops the old entry and accepts the new one in the same message,
// and the newcomer gets the lowest free id: the same one. kept_tick never saw the player missing, k.id stayed, and
// the rejoined guest's first (empty) roster became its kept list. The session's leave (PLAYER_LEAVE, player_life)
// now marks the entry as left. `coop.fix space.kept_leave off`: only the per-frame check (0.7.12).
static bool g_kept_leave_fix = true;
COOP_FIX("space.kept_leave", "BUG-0810", g_kept_leave_fix,
         "space: a guest's kept colonies come back after a crash rejoin that keeps its player id");
static uint32_t g_kept_left;
// BUG-1578 (GitHub #223): when a Space guest reloads the host's world mid-session without disconnecting (leaving Space
// to Galaxy Menu / Loading and returning with the same player id), g_store.bind() saw first==false, never sent K_KEPT,
// and the guest's fresh empty roster overwrote the host's kept colony list with []. Also in Space Rivals the guest's
// emigrated homeworld (c.home) is not the host's homeworld, so skipping c.home lost all homeworld cities on reload.
// Now leaving Space tears down the guest's binding (arming K_KEPT on return), fast reloads check share_serial, Space
// Rivals includes the guest's emigrated homeworld in kept cities/colonies, and restore waits for emigration to finish.
static bool g_keep_reload_fix = true;
COOP_FIX("space.keep_colonies_reload", "BUG-1578", g_keep_reload_fix,
         "space: a guest's own colonies and Space Rivals emigrated homeworld cities are restored across in-session world reloads");
static uint32_t g_kept_reloads;
static std::map<uint8_t, uint32_t> g_kept_share_ser;
// E1 (BUG-1149): the host's list also goes into the per-player store on its disk (store.h: next to its save, written
// with every save of the game) and is read from it when the Space world opens, so a guest's colonies come back the next
// evening (both quit, the host loads its save again, the guest joins again) the way they come back after a rejoin.
// `coop.fix store.space_colonies off`: memory only (a host restart loses them, 0.7.14).
static bool g_disk_fix = true;
COOP_FIX("store.space_colonies", "BUG-1149", g_disk_fix,
         "space: a guest's own colonies are kept on the host's disk next to its save and come back in the next session");
static kept_disk::Backend<std::vector<uint32_t>> g_disk{
    "space.colonies", 1,
    [](const std::vector<uint32_t>& v) {
        pstore::Out o;
        for (uint32_t p : v)
            o.u32(p);
        return o.d;
    },
    [](const std::vector<uint8_t>& d, std::vector<uint32_t>& v) {
        if (d.size() % 4 || d.size() > 4 * 2000)
            return false;
        pstore::In in(d);
        v.clear();
        while (in.ok && in.p < d.size())
            v.push_back(in.u32());
        return in.end();
    }};
static void send_kept(spacekept::Entry<std::vector<uint32_t>>& k);
static void host_disk_sync(bool refresh_slot = true);
static bool g_store_reg = store::add({"space.colonies",
                                      [](pstore::Store& s, int64_t now) {
                                          if (!g_disk_fix || !g_keep_fix)
                                              return;
                                          if (!g_disk.serial || g_disk.serial != store::serial() || g_disk.world != s.world ||
                                              !g_cities_serial || g_cities_serial != store::serial() ||
                                              g_cities_world != s.world || &s != store::world())
                                              return;
                                          // BUG-2123: stage all linked space.colonies + space.cities* records atomically
                                          // before committing any, keeping the previous coherent snapshot intact on failure.
                                          auto res = spacelogic::stage_commit_space_colonies(
                                              s, g_store, g_cities, g_disk.encode, now, pstore::kMaxRecordBytes);
                                          if (res.ok()) {
                                              g_disk.written += res.colonies_written;
                                              return;
                                          }
                                          const char* why =
                                              res.status == spacelogic::SnapshotCommitStatus::TooManyParts
                                                  ? "too many city parts (>16)"
                                                  : res.status == spacelogic::SnapshotCommitStatus::RecordLimitExceeded
                                                        ? "single city record exceeds 256 KiB"
                                                        : res.status == spacelogic::SnapshotCommitStatus::FileLimitExceeded
                                                              ? "store exceeds 8 MiB file limit"
                                                              : "store rejected record";
                                          if (H && M)
                                              H->log(M, SK_WARN,
                                                     "space map: could not persist colony snapshot for world '%s': %s "
                                                     "(record=%s planet=%08X bytes=%zu; previous snapshot kept)",
                                                     s.world.c_str(), why,
                                                     res.failed_record.empty() ? "-" : res.failed_record.c_str(),
                                                     res.failed_planet, res.encoded_bytes);
                                          double tnow = H ? H->time_seconds() : 0.0;
                                          if (g_city_save_warn_limit.allow(tnow, s.world + ":" + why))
                                              spaceext::notice(
                                                  std::string("Could not save Space colony layouts (") + why +
                                                  "); previous saved snapshot was kept.");
                                      },
                                      [](const std::string& from, const std::string& to) {
                                          if (!g_store.rekey(from, to))
                                              return;
                                          g_kept_transfers.rekey_cancel(from, to);
                                          g_cities.rekey(from, to); // BUG-1151 / BUG-2123
                                          for (auto& [k, e] : g_store.entries())
                                              if (k == to && e.id != spacekept::kNoId && !e.value.empty())
                                                  send_kept(e); // the player is here: its colonies at once
                                      },
                                      [] { // NET-3 (BUG-1499): the save opened the store itself
                                          if (spaceext::connected() && spaceext::is_host())
                                              host_disk_sync(false);
                                      }});
PLAYER_STATE("space_map_kept",
             [](uint8_t id) {
                 g_kept_share_ser.erase(id);
                 g_kept_transfers.cancel_peer(id);
                 if (g_kept_leave_fix)
                     g_kept_left += (uint32_t)g_store.leave(id);
             },
             [](uint8_t id) -> size_t { return g_store.bound(id) + g_kept_share_ser.count(id); });
SESSION_STATE("space_map_share_ser", nullptr, [] { g_kept_share_ser.clear(); },
              []() -> size_t { return g_kept_share_ser.size(); });

// ---- the host keeps them in g_store, the guest restores in the window of g_win (space_kept.h, C5) ----
static void seed_partner_cities_for(const std::string& key, uint8_t id, const std::vector<uint32_t>& planets,
                                    bool overwrite)
{
    if (!spaceext::colony_cities_on() || key.empty() || id == 0 || id == spacekept::kNoId)
        return;
    const auto* active = g_cities.active_for(key);
    if (!active)
        return;
    for (uint32_t p : planets) {
        auto c = active->find(p);
        if (c == active->end() || c->second.empty())
            continue;
        auto pit = g_partner_cities.find({id, p});
        if (pit == g_partner_cities.end() || pit->second.empty() || (overwrite && pit->second != c->second)) {
            g_partner_cities[{id, p}] = c->second;
            spaceallies::on_partner_cities_updated(id, p);
        }
    }
}

static bool peer_supports_kept_batches(uint8_t id)
{
    bool has = false;
    std::vector<net::FamilyRev> fam;
    return spaceext::peer_families(id, has, fam) &&
           net::compat::has_minor(fam, has, (uint8_t)net::Family::space, 1, wire::space_map::kSpaceMinorKeptBatch);
}

static std::string host_restore_slot_key()
{
    std::string w = store::world_name();
    return w.empty() ? pstore::world_of_game_key(world::current_game_key()) : w;
}

static void emit_kept_batch(const std::string& owner_key, const spacelogic::HostKeptTransfer::OutBatch& pkt)
{
    if (spaceext::colony_cities_on() && !owner_key.empty()) { // BUG-1151: each colony's cities first, so the restore has them
        seed_partner_cities_for(owner_key, pkt.to, pkt.planets, true);
        if (const auto* active = g_cities.active_for(owner_key))
            for (uint32_t p : pkt.planets)
                if (auto c = active->find(p); c != active->end()) {
                    send_cities_to(pkt.to, K_KEPT_COLONY, pkt.to, p, c->second);
                    g_cities_back++;
                }
    }
    wire::space_map::Kept m;
    m.to = pkt.to;
    m.planets = pkt.planets;
    m.has_tag = pkt.has_tag;
    m.transfer_id = pkt.transfer_id;
    m.batch_index = pkt.batch_index;
    m.total_batches = pkt.total_batches;
    m.allow_legacy_250 = pkt.allow_legacy_250;
    net::Writer w;
    m.write(w);
    spaceext::send_to(pkt.to, K_KEPT, w);
    g_kept_sent++;
    if (H && M)
        H->log(M, SK_INFO,
               "space map: %u own colonies of %s sent back to it (tid=%u batch=%u/%u tagged=%d, BUG-0195/BUG-2124)",
               (unsigned)pkt.planets.size(), spaceext::name_of(pkt.to).c_str(), pkt.transfer_id,
               (unsigned)pkt.batch_index, (unsigned)pkt.total_batches, (int)pkt.has_tag);
}

static void send_kept(spacekept::Entry<std::vector<uint32_t>>& k)
{
    std::string owner_key;
    for (auto& [key, e] : g_store.entries())
        if (&e == &k) {
            owner_key = key;
            break;
        }
    if (owner_key.empty() || k.value.empty())
        return;
    double now = H ? H->time_seconds() : 0.0;
    spacelogic::HostKeptTransfer::OutBatch pkt;
    auto outcome = g_kept_transfers.begin_transfer(owner_key, k.id, spaceext::world_epoch(), host_restore_slot_key(),
                                                   k.value, peer_supports_kept_batches(k.id), now, pkt);
    if (outcome == spacelogic::HostKeptTransfer::BeginOutcome::BlockedOldPeer) {
        // BUG-2126: protect full stored roster (>250) from being shortened by an older <= space 1.13 guest.
        g_store.begin(k, now);
        std::string pname = spaceext::name_of(k.id);
        if (H && M)
            H->log(M, SK_WARN,
                   "space map: blocked >250 kept-colony restore (%u colonies) for older peer %s (<= space 1.13); "
                   "full host roster retained (BUG-2126)",
                   (unsigned)k.value.size(), pname.c_str());
        if (g_compat_warn_limit.allow(now, owner_key + ":old_peer_blocked"))
            spaceext::notice(pname + " uses an older SporeCoop that cannot safely restore " +
                             std::to_string(k.value.size()) +
                             " colonies; kept roster was protected on host until they update.");
        return;
    }
    if (outcome == spacelogic::HostKeptTransfer::BeginOutcome::BlockedOversizeGroup) {
        // BUG-2132: never split a single star across batches; protect full stored roster when a star exceeds cap.
        g_store.begin(k, now);
        std::string pname = spaceext::name_of(k.id);
        const auto* tr = g_kept_transfers.find(owner_key);
        uint32_t bad_star = tr ? tr->oversize_star : 0u;
        size_t bad_cnt = tr ? tr->oversize_count : 0u;
        if (H && M)
            H->log(M, SK_WARN,
                   "space map: blocked kept-colony restore (%u colonies) for %s: star %06X has %zu colonies (> %u cap); "
                   "full host roster retained (BUG-2132)",
                   (unsigned)k.value.size(), pname.c_str(), bad_star, bad_cnt, (unsigned)spacelogic::kKeptBatchMax);
        if (g_compat_warn_limit.allow(now, owner_key + ":oversize_star_blocked"))
            spaceext::notice("Could not split a single star's kept colonies for " + pname +
                             "; kept roster was protected on host.");
        return;
    }
    if (outcome != spacelogic::HostKeptTransfer::BeginOutcome::SentBatch)
        return;
    g_store.begin(k, now);
    emit_kept_batch(owner_key, pkt);
}

static bool try_resync_kept(uint8_t id, bool force)
{
    if (!g_keep_fix || !spaceext::is_host() || id == 0 || id == spaceext::my_id())
        return false;
    std::string key = spaceext::kept_key(id);
    if (key.empty())
        return false;
    double now = H ? H->time_seconds() : 0.0;
    spacelogic::HostKeptTransfer::OutBatch pkt;
    if (!g_kept_transfers.resync_timed_out(key, id, spaceext::world_epoch(), host_restore_slot_key(), now, force, pkt))
        return false;
    emit_kept_batch(key, pkt);
    if (H && M)
        H->log(M, SK_INFO,
               "space map: resyncing timed-out colony restore for %s (tid=%u batch=%u/%u tagged=%d force=%d, BUG-2133)",
               spaceext::name_of(id).c_str(), pkt.transfer_id, (unsigned)pkt.batch_index, (unsigned)pkt.total_batches,
               (int)pkt.has_tag, (int)force);
    return true;
}

static void kept_roster(uint8_t id)
{
    if (!g_keep_fix || !spaceext::is_host() || id == spaceext::my_id() || !roster_of(spaceext::my_id()))
        return;
    std::string key = spaceext::kept_key(id);
    if (key.empty())
        return;
    bool first = false;
    auto& k = g_store.bind(key, id, spaceext::name_of(id), true, &first);
    seed_partner_cities_for(key, id, k.value, false);
    if (first && !k.value.empty()) { // this player's first roster since it joined/reloaded: its colonies back first
        g_kept_share_ser[id] = world::share_serial(id);
        send_kept(k);
        return;
    }
    if (k.restoring || g_kept_transfers.is_protected(key)) {
        uint32_t share_ser = world::share_serial(id);
        auto sit = g_kept_share_ser.find(id);
        bool share_changed = (sit != g_kept_share_ser.end() && sit->second != share_ser);
        if (g_keep_reload_fix && share_changed && !k.value.empty() && world::since_share(id) < 120.0) {
            // Guest reloaded a fresh world share while an earlier restore was still protected/timed out.
            g_kept_share_ser[id] = share_ser;
            g_kept_reloads++;
            send_kept(k);
            return;
        }
        try_resync_kept(id, false);
        return;
    }
    std::vector<uint32_t> own;
    bool keep_rival_home = g_keep_reload_fix && spacerivals::stage_rivals_wanted();
    for (auto& c : g_rosters[id].colonies)
        if ((!c.home || keep_rival_home) && own_colony(id, c))
            own.push_back(c.planet);
    uint32_t share_ser = world::share_serial(id);
    auto sit = g_kept_share_ser.find(id);
    bool share_changed = (sit != g_kept_share_ser.end() && sit->second != share_ser);
    if (g_keep_reload_fix && share_changed && !k.value.empty() && own.size() < k.value.size() &&
        world::since_share(id) < 120.0) {
        // BUG-1578: fast in-session reload completed between frames before peer_mode was seen in Galaxy menu/Load
        g_kept_share_ser[id] = share_ser;
        g_kept_reloads++;
        send_kept(k);
        return;
    }
    g_kept_share_ser[id] = share_ser;
    if (g_disk_fix && store::unreadable() && !g_disk.serial)
        return; // BUG-2127: hold roster updates while the current slot's store file is unreadable
    bool grew = g_colony_ids_fix ? g_new_colonies.grew(spaceext::world_epoch(), own) && k.have // BUG-1203
                                 : k.have && own.size() > k.value.size();
    if (grew)
        autosave::milestone("a colony founded"); // E2 (BUG-0864): a guest's new colony
    if (g_store.keep(k, std::move(own)))
        g_cities.reconcile_roster(key, k.value); // BUG-2123: prune removed colonies and promote staged layouts
}

// the host: what the host's disk keeps for this Space world into the kept store (every frame; NET-3, BUG-1499: also
// when a save opened the store itself)
static void host_disk_sync(bool refresh_slot)
{
    {
        // BUG-2127: resolve and bind the full normalized slot before hydrating on any world transition.
        if (refresh_slot)
            store::tick(pstore::world_of_game_key(world::current_game_key()));
        const uint32_t ep = spaceext::world_epoch();
        bool emptied = g_store.world(ep); // another Space world: its players' colonies are not this one's
        spacekept::SyncOutcome outcome = spacekept::SyncOutcome::Skipped;
        if (g_disk_fix && g_keep_fix)
            outcome = g_disk.sync(g_store, emptied, spaceext::in_space(), ep); // E1: what the host's disk keeps for this world
        if (emptied || outcome == spacekept::SyncOutcome::SwitchedSlot) {
            g_cities.clear(); // BUG-1151: the cities of another world's colonies
            g_cities_serial = 0;
            g_cities_world.clear();
            g_kept_transfers.reset_world();
            g_partner_cities.clear();
            g_host_cities_sent_hash.clear();
            g_relayed_partner_hash.clear();
            g_city_send_q.clear();
        }
        if (g_disk_fix && g_keep_fix && spaceext::in_space() && g_disk.serial &&
            g_disk.serial == store::serial() && !g_disk.world.empty() &&
            (g_cities_serial != g_disk.serial || g_cities_world != g_disk.world)) { // ... and from the disk
            g_cities_serial = g_disk.serial;
            g_cities_world = g_disk.world;
            if (pstore::Store* w = store::world(); w && w->world == g_disk.world) {
                std::map<std::string, std::map<uint32_t, std::vector<uint8_t>>> disk_cities;
                for (size_t pi = 0; pi < spacelogic::kCityStoreMaxParts; pi++) {
                    std::string feat = spacelogic::city_record_name(pi);
                    for (auto& key : w->keys_with(feat))
                        if (const pstore::Record* r = w->get(key, feat); r && r->ver == 1)
                            spacelogic::unpack_city_record(r->data, wire::space_map::kBlobMax, disk_cities[key]);
                }
                for (const auto& [key, blobs] : disk_cities)
                    g_cities.load_from_disk(key, blobs, wire::space_map::kBlobMax);
            }
            for (auto& [key, e] : g_store.entries())
                if (e.id != spacekept::kNoId && !e.value.empty())
                    seed_partner_cities_for(key, e.id, e.value, false);
            if (!g_store.entries().empty())
                spaceallies::on_partner_cities_updated(0xFF, 0);
        }
    }
}

static bool g_kept_restore_queued = false;

static void sync_guest_restore_scope(uint32_t wep)
{
    uint32_t host_ep = g_win.from_host(wep) ? wep : 0u;
    std::string slot_key = host_ep ? pstore::world_of_game_key(spaceext::game_key()) : std::string();
    if (g_guest_restore.sync_scope(host_ep, spaceext::my_id(), slot_key))
        g_restore_cities.clear();
}

static void flush_kept_restore_task(void*)
{
    g_kept_restore_queued = false;
    if (!spaceext::connected() || spaceext::is_host() || !spaceext::in_space())
        return;
    const uint32_t wep = spaceext::world_epoch();
    sync_guest_restore_scope(wep);
    double now = H ? H->time_seconds() : 0.0;
    // Drain any late-arriving K_KEPT_COLONY blobs that finished assembling after K_KEPT restore finished.
    if (spaceallies::should_drain_late_kept_cities(
            g_guest_restore.task.active, !g_restore_cities.empty(), spaceext::colony_cities_on(), spaceext::in_space(),
            g_win.from_host(wep), g_guest_restore.has_completed_in_epoch(wep),
            g_keep_reload_fix && spacerivals::emigration_in_progress(),
            spacelogic::should_hold_kept_restore_in_own_save(g_restore_own_fix, own_world::space_other()))) {
        for (auto it = g_restore_cities.begin(); it != g_restore_cities.end();) {
            uint32_t p = it->first;
            std::string why = spaceext::colony_cities_apply(p, it->second);
            if (why == "wait") {
                ++it;
                continue;
            }
            if (why.empty()) {
                g_cities_applied++;
                g_cities_sent_hash.erase(p);
            } else {
                g_cities_failed++;
                H->log(M, SK_WARN, "space map: late cities of kept colony %08X not written: %s", p, why.c_str());
            }
            it = g_restore_cities.erase(it);
        }
    }
    if (!g_guest_restore.task.active || !spaceext::in_space() || wep == g_win.join)
        return;
    if (g_keep_reload_fix && spacerivals::emigration_in_progress())
        return; // BUG-1578: let Space Rivals finish homeworld emigration before restoring colonies & homeworld cities
    if (spacelogic::should_hold_kept_restore_in_own_save(g_restore_own_fix, own_world::space_other())) { // BUG-1488: not into a Space save of my own; kept for the host's
        g_restore_own_held++;
        return;
    }
    bool any_missing_blob = false;
    for (uint32_t p : g_guest_restore.task.waiting)
        if (!g_restore_cities.count(p)) {
            any_missing_blob = true;
            break;
        }
    if (spaceallies::should_wait_for_kept_cities(spaceext::colony_cities_on(), any_missing_blob, now,
                                                 g_guest_restore.task.wait_until))
        return;
    spacelogic::GuestRestoreState::CompletedReply reply;
    bool finished = g_guest_restore.step(
        [](uint32_t p, const std::set<uint32_t>& restore_set) { return spaceext::colonize_own(p, &restore_set); },
        [](uint32_t p) -> std::string {
            auto it = g_restore_cities.find(p);
            if (it == g_restore_cities.end())
                return "";
            std::string why = spaceext::colony_cities_apply(p, it->second);
            if (why == "wait")
                return "wait";
            if (why.empty())
                g_cities_applied++;
            else {
                g_cities_failed++;
                H->log(M, SK_WARN, "space map: the cities of kept colony %08X not written: %s", p, why.c_str());
            }
            g_restore_cities.erase(it);
            return ""; // the colony itself is back
        },
        [](uint32_t) { g_restored++; },
        [](uint32_t p, const std::string& why) {
            g_restore_failed++;
            H->log(M, SK_WARN, "space map: kept colony %08X can not be mine again: %s", p, why.c_str());
        },
        reply);
    if (!finished)
        return;
    wire::space_map::KeptDone d;
    d.failed = std::move(reply.failed);
    d.has_tag = reply.key.tagged;
    d.transfer_id = reply.key.transfer_id;
    d.batch_index = reply.key.batch_index;
    d.total_batches = reply.key.total_batches;
    net::Writer w;
    d.write(w);
    spaceext::send_to(0, K_KEPT_DONE, w);
    g_force_send = true; // the roster with them, at once
    if (g_restored)
        spaceext::notice(spaceext::tr("Your colonies are back in your empire."));
}

static void kept_tick(double now)
{
    if (spaceext::is_host()) {
        host_disk_sync();
        std::set<uint8_t> here;
        for (auto& p : spaceext::ctx().sess->players()) {
            here.insert(p.id);
            if (p.id != 0 && spaceext::ctx().peer_mode) {
                uint32_t pm = spaceext::ctx().peer_mode(p.id);
                if (g_keep_reload_fix && spacekept::mode_tears_down_space(pm)) {
                    g_kept_transfers.cancel_peer(p.id);
                    size_t unbound = g_store.leave(p.id);
                    if (unbound) {
                        g_kept_reloads += (uint32_t)unbound;
                        H->log(M, SK_INFO,
                               "space map: guest %u left Space (mode %08X): kept colonies armed for reload restore (BUG-1578)",
                               p.id, pm);
                    }
                } else if (g_keep_fix && spaceext::in_space() && roster_of(0) && pm == modes::kSpace) {
                    // BUG-2071 + BUG-1488: a guest on its own Space save never sends K_ROSTER; deliver
                    // unbound kept colonies once the guest enters Space so its restore gate holds them.
                    std::string key = spaceext::kept_key(p.id);
                    auto it = key.empty() ? g_store.entries().end() : g_store.entries().find(key);
                    if (it != g_store.entries().end() &&
                        spacelogic::should_host_send_unbound_kept_in_space(
                            g_keep_fix, spaceext::in_space(), roster_of(0) != nullptr, pm == modes::kSpace,
                            it->second.id == spacekept::kNoId, !it->second.value.empty())) {
                        auto& k = g_store.bind(key, p.id, spaceext::name_of(p.id), true);
                        seed_partner_cities_for(key, p.id, k.value, false);
                        g_kept_share_ser[p.id] = world::share_serial(p.id);
                        send_kept(k);
                    }
                }
            }
        }
        // Unbind departed peers in g_store (retaining stored rosters), and drive retries through g_kept_transfers
        // so retries change send time ONLY without restarting the transfer (BUG-2124).
        for (auto& [_, e] : g_store.entries())
            if (e.id != spacekept::kNoId && !here.count(e.id)) {
                e.id = spacekept::kNoId;
                e.restoring = false;
            }
        g_kept_transfers.tick_retries(
            now, [&](uint8_t id) { return here.count(id) != 0; },
            [](const std::string& owner_key, const spacelogic::HostKeptTransfer::OutBatch& pkt) {
                emit_kept_batch(owner_key, pkt);
            },
            [](const std::string& owner_key, const spacelogic::HostKeptTransfer::Active& a) {
                if (H && M)
                    H->log(M, SK_WARN,
                           "space map: colony restore retries paused for %s (tid=%u batch=%u/%u); awaiting late reply "
                           "or resync while retaining %u protected colonies (BUG-2133)",
                           spaceext::name_of(a.peer_id).c_str(), a.transfer_id, (unsigned)a.batch_index,
                           (unsigned)a.total_batches, (unsigned)a.immutable_roster.size());
                (void)owner_key;
            });
        // BUG-1736 / BUG-1787 / BUG-2143 (SPACE-15): drain paced unicast K_KEPT_COLONY queue by resolving
        // each planet reference against the current authoritative layout at send time.
        const bool shared_mode = !spaceext::rivals() && !spacerivals::active();
        const uint32_t host_wep = spaceext::world_epoch();
        if (!g_city_send_q.empty() && spaceext::colony_cities_on()) {
            const Roster* hr = roster_of(0);
            auto has_host_colony = [&](uint32_t planet) {
                return hr && std::any_of(hr->colonies.begin(), hr->colonies.end(),
                                         [&](const Colony& c) { return c.planet == planet; });
            };
            g_city_send_q.drain(
                host_wep, [&](uint8_t id) { return here.count(id) != 0; },
                [&](uint8_t id) -> uint32_t {
                    return spaceext::ctx().sess ? (uint32_t)spaceext::ctx().sess->pending_to(id) : 0u;
                },
                [&](const spacelogic::PacedCityReplayQueue::Ref& ref, uint8_t& out_owner, std::vector<uint8_t>& out_blob) {
                    return spacelogic::resolve_paced_city_ref(
                        ref, shared_mode, spaceext::in_space(), host_wep, g_pending_shared_epoch, has_host_colony,
                        [](uint32_t planet) { return spaceext::colony_cities(planet); },
                        [](uint32_t planet, uint8_t& sender, std::vector<uint8_t>& blob) {
                            auto it = g_pending_shared_apply.find(planet);
                            if (it == g_pending_shared_apply.end() || it->second.second.empty())
                                return false;
                            sender = it->second.first;
                            blob = it->second.second;
                            return true;
                        },
                        [](uint8_t owner, uint32_t planet, std::vector<uint8_t>& blob) {
                            auto it = g_partner_cities.find({owner, planet});
                            if (it == g_partner_cities.end() || it->second.empty())
                                return false;
                            blob = it->second;
                            return true;
                        },
                        out_owner, out_blob);
                },
                [](uint8_t peer, uint8_t send_owner, uint32_t planet, const std::vector<uint8_t>& blob) {
                    send_cities_to(peer, K_KEPT_COLONY, spaceallies::encode_partner_city_to(send_owner), planet, blob);
                    g_partner_cities_sent++;
                });
        }
        // Broadcast Host's own colony layouts and relay cached Guest colony layouts to all Guests
        // using K_KEPT_COLONY with m.to = 0x80 | owner_id (zero wire version bump).
        if (spaceext::colony_cities_on() && spaceext::in_space() && now >= g_host_cities_next) {
            g_host_cities_next = now + 3.0;
            std::set<uint32_t> host_planets;
            if (const Roster* hr = roster_of(0)) {
                for (const auto& c : hr->colonies) {
                    host_planets.insert(c.planet);
                    // BUG-2143: do not overwrite an unapplied pending guest edit with stale pre-edit host layout.
                    if (shared_mode && g_pending_shared_epoch == host_wep && host_wep != 0 &&
                        g_pending_shared_apply.count(c.planet))
                        continue;
                    std::vector<uint8_t> blob = spaceext::colony_cities(c.planet);
                    if (blob.empty())
                        continue;
                    uint32_t h = layout_hash(blob);
                    if (g_host_cities_sent_hash[c.planet] == h)
                        continue;
                    g_host_cities_sent_hash[c.planet] = h;
                    send_cities(K_KEPT_COLONY, spaceallies::encode_partner_city_to(0), c.planet, blob);
                    g_partner_cities_sent++;
                }
            }
            for (const auto& [k, blob] : g_partner_cities) {
                if (k.first == 0 || blob.empty())
                    continue;
                if (shared_mode && host_planets.count(k.second))
                    continue; // BUG-2143: shared planet is governed solely by host/pending shared layout
                uint32_t h = layout_hash(blob);
                if (g_relayed_partner_hash[k] == h)
                    continue;
                g_relayed_partner_hash[k] = h;
                send_cities(K_KEPT_COLONY, spaceallies::encode_partner_city_to(k.first), k.second, blob);
                g_partner_cities_sent++;
            }
        }
        return;
    }
    const uint32_t wep = spaceext::world_epoch();
    g_win.joined(spaceext::in_space(), wep);
    sync_guest_restore_scope(wep);
    bool want_late_drain = spaceallies::should_drain_late_kept_cities(
        g_guest_restore.task.active, !g_restore_cities.empty(), spaceext::colony_cities_on(), spaceext::in_space(),
        g_win.from_host(wep), g_guest_restore.has_completed_in_epoch(wep),
        g_keep_reload_fix && spacerivals::emigration_in_progress(),
        spacelogic::should_hold_kept_restore_in_own_save(g_restore_own_fix, own_world::space_other()));
    bool want_restore = g_guest_restore.task.active && spaceext::in_space() && wep != g_win.join &&
                        !(g_keep_reload_fix && spacerivals::emigration_in_progress());
    // BUG-1151 / BUG-1578: my own colonies' cities (and Space Together shared colonies edited locally) to the host
    if (spacelogic::spacemap_allows_roster_and_cities(spaceext::is_host(), own_world::space_other()) &&
        spaceext::colony_cities_on() && !g_guest_restore.task.active && spaceext::in_space() &&
        g_win.from_host(wep) && now >= g_cities_next) {
        g_cities_next = now + 2.5;
        const Roster* me = roster_of(spaceext::my_id());
        const Roster* host = roster_of(0);
        // Pass 3 (SGA-30): Align with Host's stage_rivals_wanted() check and use layout_hash() so
        // ticking spice does not flood K_COLONY every 2.5 s.
        bool keep_rival_home = g_keep_reload_fix && (spacerivals::active() || spacerivals::stage_rivals_wanted());
        bool shared_mode = !spaceext::rivals() && !spacerivals::active() && !spacerivals::stage_rivals_wanted();
        uint32_t my_place = spaceext::ctx().my_place ? spaceext::ctx().my_place() : 0u;
        uint32_t landed_planet = (my_place & 0x40000000u) ? (my_place & 0x3FFFFFFFu) : 0u;
        if (me && host)
            for (auto& c : me->colonies) {
                if (g_restore_cities.count(c.planet))
                    continue;
                bool is_host_col = std::any_of(host->colonies.begin(), host->colonies.end(),
                                               [&](const Colony& h) { return h.planet == c.planet; });
                bool edited_shared = shared_mode && is_host_col && g_edited_shared_planets.count(c.planet) != 0;
                if (!edited_shared && ((!keep_rival_home && c.home) || is_host_col))
                    continue;
                std::vector<uint8_t> blob = spaceext::colony_cities(c.planet);
                uint32_t h = layout_hash(blob);
                if (!blob.empty() && g_cities_sent_hash[c.planet] != h) {
                    g_cities_sent_hash[c.planet] = h;
                    send_cities(K_COLONY, 0, c.planet, blob);
                    g_cities_sent++;
                }
                if (spacelogic::should_clear_edited_shared_planet(edited_shared, c.planet, landed_planet))
                    g_edited_shared_planets.erase(c.planet);
            }
    }
    if ((want_late_drain || want_restore) && !g_kept_restore_queued && H) {
        g_kept_restore_queued = true;
        H->run_outside_frame(flush_kept_restore_task, nullptr);
    }
}

static void on_kept(uint8_t origin, net::Reader& r, bool done)
{
    if (done) {
        wire::space_map::KeptDone d;
        if (!spaceext::is_host() || !d.read(r))
            return;
        double now = H ? H->time_seconds() : 0.0;
        std::string owner_key;
        spacelogic::HostKeptTransfer::OutBatch next_pkt;
        std::vector<uint32_t> final_roster;
        auto outcome = g_kept_transfers.on_kept_done(origin, spaceext::world_epoch(), host_restore_slot_key(),
                                                     d.has_tag, d.transfer_id, d.batch_index, d.total_batches, d.failed,
                                                     now, owner_key, next_pkt, final_roster);
        if (outcome == spacelogic::HostKeptTransfer::DoneOutcome::SentNextBatch) {
            emit_kept_batch(owner_key, next_pkt);
            return;
        }
        if (outcome == spacelogic::HostKeptTransfer::DoneOutcome::Completed) {
            if (auto* k = g_store.done(origin, 0, false)) {
                k->value = std::move(final_roster);
                k->have = true;
                g_cities.reconcile_roster(owner_key, k->value);
                g_kept_done++;
            }
        }
        return;
    }
    wire::space_map::Kept m;
    if (!m.read(r) || m.to != spaceext::my_id() || spaceext::is_host())
        return;
    // BUG-2125 / BUG-2124: resumable multi-tick guest restore; suppress duplicates while active, return cached
    // final reply (with accumulated failures & echoed tag) on completed duplicates, never replay completed planets.
    sync_guest_restore_scope(spaceext::world_epoch());
    spacelogic::RestoreBatchKey bkey{m.has_tag, m.transfer_id, m.batch_index, m.total_batches};
    spacelogic::GuestRestoreState::CompletedReply cached;
    auto act = g_guest_restore.on_kept_request(bkey, m.planets, H ? H->time_seconds() : 0.0, 2.5, cached);
    if (act == spacelogic::GuestRestoreState::AcceptResult::ReturnCachedReply) {
        wire::space_map::KeptDone d;
        d.failed = std::move(cached.failed);
        d.has_tag = cached.key.tagged;
        d.transfer_id = cached.key.transfer_id;
        d.batch_index = cached.key.batch_index;
        d.total_batches = cached.key.total_batches;
        net::Writer w;
        d.write(w);
        spaceext::send_to(0, K_KEPT_DONE, w);
        return;
    }
    if (act == spacelogic::GuestRestoreState::AcceptResult::Started)
        g_cities_sent_hash.clear(); // BUG-1578: re-sync cities after restore completes
}

static std::string kept_status()
{
    std::string s;
    char b[240];
    snprintf(b, sizeof b,
             "kept: fix=%d reload_fix=%d players=%u sent=%u done=%u restored=%u failed=%u pending=%u left=%u reloads=%u own_held=%u\n",
             (int)g_keep_fix, (int)g_keep_reload_fix, (unsigned)g_store.size(), g_kept_sent, g_kept_done, g_restored,
             g_restore_failed, (unsigned)g_guest_restore.task.waiting.size(), g_kept_left, g_kept_reloads,
             g_restore_own_held);
    s += b;
    s += "  disk: fix=" + std::to_string((int)g_disk_fix) + " " + g_disk.status() + " (restored " +
         std::to_string(g_store.restored()) + ")\n";
    size_t nc = g_cities.total_active();
    s += "  cities: fix=" + std::to_string((int)spaceext::colony_cities_on()) + " kept=" + std::to_string(nc) +
         " staged=" + std::to_string(g_cities.total_staged()) + " parts_in=" + std::to_string(g_cities_parts_in) +
         " got=" + std::to_string(g_cities_kept) + " sent=" + std::to_string(g_cities_sent) + " back=" +
         std::to_string(g_cities_back) + " applied=" + std::to_string(g_cities_applied) + " failed=" +
         std::to_string(g_cities_failed) + " pending=" + std::to_string(g_restore_cities.size()) + " partner=" +
         std::to_string(g_partner_cities.size()) + " partner_sent=" + std::to_string(g_partner_cities_sent) +
         " partner_in=" + std::to_string(g_partner_cities_in) + " shared_persisted=" +
         std::to_string(g_shared_cities_persisted) + "\n";
    for (auto& [n, k] : g_store.entries()) {
        snprintf(b, sizeof b, "  kept '%s' id=%d restoring=%d colonies=%u:", k.name.c_str(), k.id == spacekept::kNoId ? -1 : k.id,
                 (int)k.restoring, (unsigned)k.value.size());
        s += b;
        for (uint32_t p : k.value) {
            snprintf(b, sizeof b, " %08X", p);
            s += b;
        }
        s += "\n";
    }
    return s;
}

bool own_colony(uint8_t id, const Colony& c)
{
    if (id == spaceext::my_id())
        return true;
    const Roster* me = roster_of(spaceext::my_id());
    if (!me)
        return true;
    for (auto& m : me->colonies)
        if (m.planet == c.planet)
            return false;
    return true;
}

// ---------------- colours ----------------
static int color_dist(uint32_t a, uint32_t b)
{
    int d = 0;
    for (int s = 0; s < 24; s += 8)
        d += std::abs((int)((a >> s) & 0xFF) - (int)((b >> s) & 0xFF));
    return d;
}

uint32_t player_color(uint8_t id)
{
    if (pfind::g_colors_fix && pfind::color_index(id) >= 0)
        return pfind::color_of(id); // F2: the session's player colour, the same in every stage and on every game
    static const uint32_t pal[] = {0xFFFFD040, 0xFF60C8FF, 0xFFFF70D0, 0xFF80FF80, 0xFFFF9040};
    const Roster* r = roster_of(id);
    const Roster* me = roster_of(spaceext::my_id());
    uint32_t c = r ? r->color : 0;
    if (id == spaceext::my_id())
        return c ? c : pal[0];
    if (c && (!me || !me->color || color_dist(c, me->color) > 120))
        return c;
    return pal[1 + id % 4];
}

// ---------------- the galaxy map ----------------
// In the galaxy view every partner gets a name tag in its colour on its star (or where its ship
// flies), the stars of its colonies a mark; a click on a tag travels there (docs/re/space.md 13).
// Drawn by the overlay (projected star positions, cStarRecord +0x3C, with the game camera), only
// in the galaxy view, never while a comm screen or a cinematic covers it (coop.cpp already hides
// the world labels under the pause menu and the co-op window).
static uintptr_t a_Context, a_ActivePlanet, a_CommMgr, a_CommActive, a_CinematicMgr, a_TravelCost, a_ActiveStarRecord, a_AddMoney,
    a_Teleport;

struct Tag {
    uint8_t id;
    uint32_t star;        // 0: a partner's ship in flight (the nearest star is the target)
    bool colony;
    int x0, y0, x1, y1;   // the clickable box (back buffer pixels)
    int sx, sy;           // the projected point of the star / ship
    net::Vec3 pos;        // galaxy coordinates
    bool event_beacon = false; // free raid/eco/mission jump shortcut to `star`
};
static std::vector<Tag> g_tags; // drawn in the last frame (main thread: draw and tick)
static bool g_covered, g_lmb, g_drawn; // g_drawn: the overlay drew the map since the last tick
static double g_cover_checked;
static uint32_t g_tag_clicks, g_trips, g_trip_cost, g_frames_drawn, g_frames_covered;
static std::map<uint8_t, size_t> g_col_pick; // the Space page: which colony of a partner is shown
// BUG-0422: the departed player's roster and colonies were shown for a newcomer under its id, and the newcomer
// (already "seen") was not sent everybody's rosters
PLAYER_STATE(
    "space_map",
    [](uint8_t id) {
        g_rosters.erase(id);
        g_pending.erase(id);
        g_players.erase(id);
        g_col_pick.erase(id);
        std::erase_if(g_partner_cities, [&](const auto& kv) { return kv.first.first == id; });
        std::erase_if(g_relayed_partner_hash, [&](const auto& kv) { return kv.first.first == id; });
        g_city_send_q.on_peer_leave(id);
    },
    [](uint8_t id) -> size_t {
        size_t pc = 0;
        for (const auto& kv : g_partner_cities)
            pc += (kv.first.first == id);
        return g_rosters.count(id) + g_pending.count(id) + g_players.count(id) + g_col_pick.count(id) + pc +
               g_city_send_q.count_for_peer(id);
    });

static int context() { return spaceext::in_space() && a_Context ? cdecl_call<int>(a_Context) : -1; } // BUG-1881
static void* active_planet_record()
{
    void* p = spaceext::in_space() && a_ActivePlanet ? cdecl_call<void*>(a_ActivePlanet) : nullptr;
    return readable(p, 0x140) ? F<void*>(p, 0x13C) : nullptr;
}

static bool galaxy_pos_of_star(uint32_t star, net::Vec3& out)
{
    void* r = star_record(star);
    if (!r)
        return false;
    auto& q = F<float[3]>(r, 0x3C);
    out = {q[0], q[1], q[2]};
    return true;
}

// where a partner is: its star, or its ship in the galaxy view (its live player state, only while
// it is in Space)
struct Where {
    uint32_t star = 0; // 0: in flight in the galaxy view
    net::Vec3 pos{};   // galaxy coordinates
};
static bool where_is(uint8_t id, Where& w)
{
    if (spaceext::ctx().partners)
        for (auto& p : spaceext::ctx().partners())
            if (p.id == id) {
                w.star = star_of(p.place);
                if (w.star)
                    return galaxy_pos_of_star(w.star, w.pos);
                w.pos = p.pos; // the galaxy view: the ship's position is in galaxy coordinates
                return std::isfinite(p.pos.x) && (p.pos.x != 0 || p.pos.y != 0 || p.pos.z != 0);
            }
    return false; // not in Space (or no state yet): no tag (its roster may be old)
}

// the star nearest to a galaxy point (a partner's ship in flight): the sectors of cStarManager
// +0xC8 (docs/re/space.md 9.1)
static uint32_t nearest_star(const net::Vec3& at, float max_d = 3.f)
{
    void* sm = a_StarMgr ? cdecl_call<void*>(a_StarMgr) : nullptr;
    if (!readable(sm, 0xD0))
        return 0;
    uint8_t* sb = F<uint8_t*>(sm, 0xC8);
    uint8_t* se = F<uint8_t*>(sm, 0xCC);
    if (!sb || se <= sb || (se - sb) / 20 > 4096 || !readable(sb, se - sb))
        return 0;
    uint32_t best = 0;
    float bd = max_d;
    for (uint8_t* sec = sb; sec + 20 <= se; sec += 20) {
        void** b = F<void**>(sec, 0);
        void** e = F<void**>(sec, 4);
        if (!b || e <= b || e - b > 4096 || !readable(b, (e - b) * 4))
            continue;
        for (void** it = b; it < e; ++it) {
            void* r = *it;
            if (!readable(r, 0x74))
                continue;
            auto& q = F<float[3]>(r, 0x3C);
            float d = net::dist(net::Vec3{q[0], q[1], q[2]}, at);
            if (d < bd) {
                bd = d;
                best = F<uint32_t>(r, 0x70);
            }
        }
    }
    return best;
}

// UTF-8 code points * 9 px (Arial 18 bold, like coop.cpp's text_width)
static int text_w(const std::string& s) { return utf8::overlay_width(s); }

static void text(int x, int y, uint32_t argb, const std::string& s)
{
    H->overlay_text(x + 1, y + 1, 0xC0000000, s.c_str()); // a shadow: readable on bright nebulae
    H->overlay_text(x, y, argb, s.c_str());
}

static bool project(const net::Vec3& p, int sw, int sh, int& x, int& y)
{
    float w[3] = {p.x, p.y, p.z}, sc[2] = {0, 0};
    if (!H->world_to_screen(w, sc) || !std::isfinite(sc[0]) || !std::isfinite(sc[1]))
        return false;
    x = (int)sc[0];
    y = (int)sc[1];
    return x >= 0 && y >= 0 && x < sw && y < sh;
}

static void draw_map(const spaceext::OverlayInput& overlay)
{
    g_tags.clear();
    g_drawn = true;
    if (!spaceext::in_space() || !spaceext::connected() || context() != 2)
        return;
    if (g_covered) {
        g_frames_covered++;
        return;
    }
    g_frames_drawn++;
    int sw = 0, sh = 0;
    H->screen_size(&sw, &sh);
    uint8_t me = spaceext::my_id();
    bool rivals_fow = spaceext::rivals() || spacerivals::active();
    // colonies first (the partners' tags go on top): a hollow diamond around each colony star,
    // the owner's name next to it while few are on the screen (zoomed in), else at the home star
    for (uint8_t id : roster_ids()) {
        if (id == me || (rivals_fow && !spacerivals::can_jump_to_partner(id))) // BUG-1786 (DESIGN-01)
            continue;
        const Roster* r = roster_of(id);
        uint32_t col = player_color(id);
        std::string nm = spaceext::name_of(id);
        struct S {
            uint32_t star;
            int x, y;
            bool home;
            net::Vec3 p;
        };
        std::vector<S> vis;
        std::set<uint32_t> seen;
        for (auto& c : r->colonies) {
            if (!own_colony(id, c) || !seen.insert(c.star).second)
                continue;
            net::Vec3 p;
            int x, y;
            if (galaxy_pos_of_star(c.star, p) && project(p, sw, sh, x, y))
                vis.push_back({c.star, x, y, c.home, p});
        }
        bool names = vis.size() <= 8, rings = vis.size() <= 30;
        for (auto& v : vis) {
            if (rings) // a dotted ring around the star, like a territory mark
                for (int k = 0; k < 10; k++) {
                    double a = k * 2 * M_PI / 10;
                    text(v.x + (int)std::lround(14 * std::cos(a)) - 3, v.y + (int)std::lround(14 * std::sin(a)) - 10,
                         col, "•");
                }
            else
                text(v.x - 6, v.y - 10, col, "○");
            if (names || v.home) {
                std::string t = v.home ? nm + spaceext::tr("'s home") : nm;
                text(v.x + 18, v.y - 10, (col & 0x00FFFFFF) | 0xD0000000, t);
                // only the name is clickable: a click on the star itself stays the game's (its
                // own flight in range, the star's card)
                g_tags.push_back({id, v.star, true, v.x + 16, v.y - 12, v.x + 20 + text_w(t), v.y + 12, v.x, v.y, v.p});
            } else // (no label: nothing to click; a click on the star itself stays the game's)
                g_tags.push_back({id, v.star, true, 0, 0, -1, -1, v.x, v.y, v.p});
        }
    }
    // the partners: "▼ Bob" above their star (or ship), an arrow on the screen edge when off screen
    for (uint8_t id : roster_ids()) {
        if (id == me || (rivals_fow && !spacerivals::can_jump_to_partner(id))) // BUG-1786 (DESIGN-01)
            continue;
        Where w;
        if (!where_is(id, w))
            continue;
        uint32_t col = player_color(id);
        std::string t = spaceext::name_of(id);
        if (!w.star)
            t += spaceext::tr(" (flying)");
        int x, y;
        if (project(w.pos, sw, sh, x, y)) {
            std::string s = "▼ " + t; // ▼
            int tw = text_w(s);
            text(x - tw / 2, y - 36, col, s);
            g_tags.push_back({id, w.star, false, x - tw / 2 - 4, y - 38, x + tw / 2 + 4, y - 12, x, y, w.pos});
            continue;
        }
        float sc[2] = {-1e9f, -1e9f}, p3[3] = {w.pos.x, w.pos.y, w.pos.z};
        bool front = H->world_to_screen(p3, sc) != 0 && sc[0] > -1e8f;
        if (sw <= 0)
            continue;
        if (!front) {
            // not projectable (outside the view): the direction from my ship towards it, found by
            // walking the galaxy segment from the ship to the farthest point still on the screen
            void* mgr = a_PlayerUFOGet ? cdecl_call<void*>(a_PlayerUFOGet) : nullptr;
            void* u = mgr ? F<void*>(mgr, 0x40) : nullptr;
            int mx, my;
            net::Vec3 me{};
            if (readable(u, 0x48)) {
                me = {F<float>(u, 0x38), F<float>(u, 0x3C), F<float>(u, 0x40)};
                if (project(me, sw, sh, mx, my)) {
                    float lo = 0, hi = 1;
                    for (int it = 0; it < 12; it++) {
                        float m = (lo + hi) / 2;
                        net::Vec3 q{me.x + (w.pos.x - me.x) * m, me.y + (w.pos.y - me.y) * m, me.z + (w.pos.z - me.z) * m};
                        int qx, qy;
                        if (project(q, sw, sh, qx, qy)) {
                            lo = m;
                            sc[0] = (float)qx, sc[1] = (float)qy;
                            front = true;
                        } else
                            hi = m;
                    }
                }
            }
        }
        if (!pfind::arrows_on()) // F2: the edge arrows follow all.partner_arrows (never in Rivals mode)
            continue;
        float cx = sw / 2.f, cy = sh / 2.f;
        float dx = front ? sc[0] - cx : 0.f, dy = front ? sc[1] - cy : 1.f;
        float fx, fy;
        if (!cell_logic::edge_point(cx, cy, dx, dy, 90, 60, 1, 0.5f, fx, fy)) // a NaN position (BUG-0160)
            continue;
        int ex = (int)fx, ey = (int)fy;
        const char* arrow = std::fabs(dx) > std::fabs(dy) ? (dx > 0 ? "►" : "◄") : (dy > 0 ? "▼" : "▲");
        std::string s = std::string(arrow) + " " + t;
        int tw = text_w(s);
        text(ex - tw / 2, ey - 10, col, s);
        g_tags.push_back({id, w.star, false, ex - tw / 2 - 4, ey - 12, ex + tw / 2 + 4, ey + 12, -1, -1, w.pos});
    }
    // BUG-2048: partner raid, eco-disaster, and mission beacons on the galaxy map (respecting Space Rivals FoW).
    if (overlay.events_and_eco_ui) {
        for (const auto& ev : overlay.map_events) {
            bool can_jump =
                !rivals_fow || (ev.origin != me && ev.star != 0 && spacerivals::can_jump_to_partner(ev.origin));
            if (!spacelogic::map_event_beacon_visible(ev, me, rivals_fow, can_jump))
                continue;
            net::Vec3 ep;
            int ex = 0, ey = 0;
            if (!galaxy_pos_of_star(ev.star, ep) || !project(ep, sw, sh, ex, ey))
                continue;
            uint32_t ecol = ev.kind == 0u ? 0xFFFF4838u : (ev.kind == 1u ? 0xFF78FF50u : 0xFF55E8FFu);
            std::string nm = spaceext::name_of(ev.origin);
            std::string label;
            if (ev.kind == 0u)
                label = std::string("! ") + spaceext::tr("RAID: ", "НАЛЁТ: ") + nm;
            else if (ev.kind == 1u)
                label = std::string("! ") + spaceext::tr("ECO: ", "ЭКО: ") + nm;
            else
                label = std::string("* ") + spaceext::tr("MISSION: ", "ЗАДАНИЕ: ") + nm;
            int tw = text_w(label);
            text(ex - tw / 2, ey + 14, ecol, label);
            g_tags.push_back({ev.origin, ev.star, false, ex - tw / 2 - 4, ey + 12, ex + tw / 2 + 4, ey + 34, ex, ey, ep, true});
        }
    }
}

// a comm screen (talking to an empire) or a cinematic covers the galaxy view
static void cover_tick(double now)
{
    if (now - g_cover_checked < 0.2)
        return;
    g_cover_checked = now;
    bool c = false;
    void* cm = a_CommMgr ? cdecl_call<void*>(a_CommMgr) : nullptr;
    if (cm && a_CommActive)
        c = thiscall<bool>(a_CommActive, cm);
    void* cin = a_CinematicMgr ? cdecl_call<void*>(a_CinematicMgr) : nullptr;
    if (cin && F<uint32_t>(cin, 0x2C) != 0)
        c = true;
    g_covered = c;
}

// a trip to a star: free to a partner (as the 0.6 jump), the normal galaxy flight cost to one of a
// partner's colonies (the game's own price for the distance, cheaper to own / allied stars:
// 0xFFC390), without the drive's range limit (a partner's colony is a friendly port)
static std::string fly_to(uint32_t star, bool pay, uint8_t owner = 0xFF)
{
    if (!star)
        return "no star";
    // SP-04: in Space Rivals only allow flying directly to allied partners' colonies.
    if (owner != 0xFF) {
        if (!spacerivals::can_jump_to_partner(owner))
            return spaceext::tr("cannot fly to a rival (allies only in Rivals mode)");
    } else if (spaceext::rivals() || spacerivals::active()) {
        uint8_t me = spaceext::my_id();
        bool rival_star = false;
        bool allowed_star = false;
        for (auto& [pid, r] : g_rosters) {
            for (auto& c : r.colonies) {
                if (c.star != star)
                    continue;
                if (pid == me || spacerivals::can_jump_to_partner(pid))
                    allowed_star = true;
                else
                    rival_star = true;
            }
        }
        if (rival_star && !allowed_star)
            return spaceext::tr("cannot fly to a rival (allies only in Rivals mode)");
    }
    int cost = 0;
    void* emp = player_empire();
    if (pay && a_TravelCost && a_ActiveStarRecord && a_PlayerUFOGet && emp) {
        void* cur = cdecl_call<void*>(a_ActiveStarRecord);
        void* dst = star_record(star);
        void* ufo = cdecl_call<void*>(a_PlayerUFOGet);
        if (cur && dst && ufo && cur != dst)
            cost = thiscall<int>(a_TravelCost, ufo, cur, dst);
        if (cost < 0 || cost > 10000000)
            cost = 0;
        if (cost > F<int>(emp, 0xD0)) {
            char b[96];
            snprintf(b, sizeof b, "%s %d", spaceext::tr("not enough money for the trip:"),
                     cost);
            return b;
        }
    }
    std::string e = spacecoop::travel(star);
    if (!e.empty())
        return e;
    g_trips++;
    if (cost > 0 && a_AddMoney && emp) {
        thiscall<void>(a_AddMoney, emp, -cost);
        g_trip_cost += (uint32_t)cost;
    }
    return "";
}

static bool g_teleport_fix = true;
COOP_FIX("map.teleport", "BUG-0063", g_teleport_fix, "space: flying to a partner in the galaxy view is refused, costs nothing");

// to a partner: its star system (the 0.6 jump), or, while it flies in the galaxy view, the star
// next to its ship (SpaceTeleportTo: instant and free in the galaxy view, docs/re/space.md 7.3)
static std::string go_to_partner(uint8_t id)
{
    // SP-04: enforce Space Rivals ally-only jump/teleport check even when the partner is in galaxy view (w.star == 0).
    if (!spacerivals::can_jump_to_partner(id))
        return spaceext::tr("cannot jump to a rival (allies only in Rivals mode)");
    Where w;
    if (!where_is(id, w))
        return "the partner's place is not known";
    if (w.star) {
        std::string e = spacecoop::jump(id);
        if (e.empty())
            g_trips++;
        return e;
    }
    uint32_t s = nearest_star(w.pos);
    if (!s)
        return "no star near the partner";
    if (context() == 2 && a_Teleport) {
        // BUG-0063: through spacecoop (refused while disabled, the energy put back);
        // `coop.space map teleportfix 0`: the old direct call (tests)
        if (g_teleport_fix) {
            std::string e = spacecoop::teleport_in_galaxy(s);
            if (e.empty())
                g_trips++;
            return e;
        }
        void* r = star_record(s);
        if (!r)
            return "no star record";
        cdecl_call<void>(a_Teleport, r);
        g_trips++;
        return "";
    }
    return spacecoop::travel(s);
}

static void click_task(void* p)
{
    Tag* t = (Tag*)p;
    std::string e = t->colony ? fly_to(t->star, true, t->id)
                              : (t->event_beacon && t->star ? fly_to(t->star, false, t->id) : go_to_partner(t->id));
    if (!e.empty())
        spaceext::notice(spaceext::tr("can't fly there: ") + e);
    delete t;
}

// a primary click on a tag (the virtual cursor of the tests too: input.click posts the window's
// WM_LBUTTONDOWN). BUG-0090 / BUG-0145: the click comes from the game window's own messages
// (mouse.h), so clicks in other windows over the game and the secondary button of a swapped mouse
// are not taken. `coop.space map clickfix 0` (mouse::g_fix): the old polling of the physical left button (tests).
static uint32_t g_click_seen;
static void click_tick()
{
    HWND w = (HWND)H->game_window();
    mouse::install(w);
    int x = 0, y = 0;
    POINT pt;
    RECT rc;
    if (context() != 2 || g_covered) {
        // BUG-1582: clear stale galaxy tags and ignore clicks outside uncovered galaxy view so clicks in system/planet
        // view or over dialogs never trigger phantom fly_to / go_to_partner jumps.
        g_tags.clear();
        g_click_seen = mouse::clicks();
        g_lmb = false;
        return;
    }
    if (mouse::g_fix) {
        uint32_t n = mouse::clicks();
        bool edge = n != g_click_seen;
        g_click_seen = n;
        g_lmb = false;
        if (!edge || g_tags.empty() || !w)
            return;
        mouse::last_click(x, y);
        pt = {x, y};
    } else {
        bool down = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
        bool edge = down && !g_lmb;
        g_lmb = down;
        g_click_seen = mouse::clicks();
        if (!edge || g_tags.empty())
            return;
        if (!w || !GetCursorPos(&pt) || !ScreenToClient(w, &pt))
            return;
    }
    if (!GetClientRect(w, &rc) || rc.right <= 0 || rc.bottom <= 0)
        return;
    int sw = 0, sh = 0;
    H->screen_size(&sw, &sh);
    x = sw > 0 ? pt.x * sw / rc.right : pt.x;
    y = sh > 0 ? pt.y * sh / rc.bottom : pt.y;
    // partners' tags are on top: the last drawn wins
    for (auto it = g_tags.rbegin(); it != g_tags.rend(); ++it)
        if (x >= it->x0 && x <= it->x1 && y >= it->y0 && y <= it->y1) {
            g_tag_clicks++;
            H->run_outside_frame(click_task, new Tag(*it));
            return;
        }
}

// ---------------- the Space page ----------------
static std::string place_text(uint8_t id)
{
    Where w;
    if (!where_is(id, w))
        return spaceext::tr("somewhere in space");
    if (!w.star) {
        uint32_t s = nearest_star(w.pos);
        std::string n = s ? star_name(s) : "";
        return n.empty() ? spaceext::tr("flying in the galaxy")
                         : std::string(spaceext::tr("flying near ")) + n;
    }
    const Roster* r = roster_of(id);
    std::string n = r && r->star_now == w.star && !r->star_now_name.empty() ? r->star_now_name : star_name(w.star);
    if (n.empty())
        n = spaceext::tr("a star");
    for (auto& p : spaceext::ctx().partners ? spaceext::ctx().partners() : std::vector<spacecoop::Partner>{})
        if (p.id == id && (p.place & 0x40000000u) && r)
            for (auto& c : r->colonies)
                if (c.planet == (p.place & 0x3FFFFFFFu) && !c.name.empty())
                    return spaceext::tr("on ") + c.name + " (" + n + ")";
    return spaceext::tr("at ") + n;
}

static std::string spice_text(const Colony& c)
{
    if (const Spice* sp = spice_of(c.spice[0]))
        return spaceext::tr(sp->en, sp->ru);
    if (!c.spice_name.empty())
        return c.spice_name;
    if (!c.spice[0])
        return spaceext::tr("no spice");
    char b[24];
    snprintf(b, sizeof b, "spice %08X", c.spice[0]);
    return b;
}

static std::vector<spaceext::Row> rows()
{
    std::vector<spaceext::Row> v;
    if (!spaceext::in_space() || !spaceext::connected() ||
        !spacelogic::spacemap_allows_roster_and_cities(spaceext::is_host(), own_world::space_other()))
        return v;
    uint8_t me = spaceext::my_id();
    uint32_t here = star_of(spaceext::ctx().my_place ? spaceext::ctx().my_place() : 0);
    bool rivals_fow = spaceext::rivals() || spacerivals::active();
    for (uint8_t id : roster_ids()) {
        if (id == me || (rivals_fow && !spacerivals::can_jump_to_partner(id))) // BUG-1786 (DESIGN-01)
            continue;
        const Roster* r = roster_of(id);
        std::string nm = spaceext::name_of(id);
        uint32_t col = player_color(id);
        Where w;
        bool known = where_is(id, w);
        spaceext::Row a;
        a.text = nm + ": " + place_text(id);
        a.color = col;
        if (known && (!w.star || w.star != here) && spacerivals::can_jump_to_partner(id)) {
            a.button = spaceext::tr("Fly there");
            a.on_click = [id] {
                std::string e = go_to_partner(id);
                if (!e.empty())
                    spaceext::notice(spaceext::tr("can't fly there: ") + e);
            };
        }
        v.push_back(std::move(a));
        if (!r)
            continue;
        // the partner's own colonies (those we both have since the start are in my game too), one
        // at a time: "Next" picks the following one (the page has few rows)
        std::vector<const Colony*> own;
        for (auto& c : r->colonies)
            if (own_colony(id, c))
                own.push_back(&c);
        if (own.empty())
            continue;
        size_t n = own.size();
        size_t& pick = g_col_pick[id];
        if (pick >= n)
            pick = 0;
        if (n > 1) {
            spaceext::Row b;
            b.text = std::string("  ") + nm + spaceext::tr("'s colonies: ") + std::to_string(pick + 1) +
                     "/" + std::to_string(n) + spaceext::tr(" (\u25CB on the galaxy map)");
            b.color = col;
            b.button = spaceext::tr("Next");
            b.on_click = [id] { g_col_pick[id]++; };
            v.push_back(std::move(b));
        }
        const Colony& c = *own[pick];
        spaceext::Row cr;
        std::string sn = c.star_name.empty() ? star_name(c.star) : c.star_name;
        std::string cities = std::to_string(c.cities) +
                             (c.cities == 1 ? spaceext::tr(" city") : spaceext::tr(" cities"));
        cr.text = std::string("  ") + (n == 1 ? spaceext::tr("colony ") : "") +
                  (c.name.empty() ? spaceext::tr("a planet") : c.name) + (sn.empty() ? "" : " (" + sn + ")") +
                  ": " + spice_text(c) + ", " + cities;
        cr.color = col;
        if (c.star != here && spacerivals::can_jump_to_partner(id)) {
            cr.button = spaceext::tr("Fly there");
            uint32_t star = c.star;
            uint8_t owner = id;
            cr.on_click = [star, owner] {
                std::string e = fly_to(star, true, owner);
                if (!e.empty())
                    spaceext::notice(spaceext::tr("can't fly there: ") + e);
            };
        }
        v.push_back(std::move(cr));
    }
    return v;
}

// ---------------- the feature ----------------
static std::string fmt_roster(const Roster& r)
{
    char b[256];
    snprintf(b, sizeof b, "roster %u (%s) v%u home %u/%08X place %08X at %.2f %.2f %.2f empire '%s' color %08X pol %08X money %d colonies %u age %.1f\n",
             r.id, spaceext::name_of(r.id).c_str(), r.version, r.home_star, r.home_planet, r.place, r.galaxy_pos.x,
             r.galaxy_pos.y, r.galaxy_pos.z, r.empire_name.c_str(), r.color, r.political_id, r.money,
             (unsigned)r.colonies.size(), H->time_seconds() - r.updated);
    std::string s = b;
    for (auto& c : r.colonies) {
        snprintf(b, sizeof b, "  colony %08X star %u '%s' at '%s' spice %08X '%s' cities %u%s%s\n", c.planet, c.star,
                 c.name.c_str(), c.star_name.c_str(), c.spice[0], c.spice_name.c_str(), c.cities, c.home ? " home" : "",
                 own_colony(r.id, c) ? " own" : " shared");
        s += b;
    }
    return s;
}

static std::string status()
{
    char b[300];
    snprintf(b, sizeof b,
             "map: rosters=%u changes=%u sent=%u got=%u reqs=%u version=%u tags=%u covered=%d drawn=%u hidden=%u "
             "clicks=%u trips=%u trip_cost=%u planet_gaps=%u",
             (unsigned)g_rosters.size(), g_changes, g_sent, g_got, g_reqs, g_version, (unsigned)g_tags.size(),
             (int)g_covered, g_frames_drawn, g_frames_covered, g_tag_clicks, g_trips, g_trip_cost, g_planet_gaps);
    return b;
}

static std::string debug(const std::vector<std::string>& a)
{
    if (a.empty() || a[0] == "status")
        return status() + "\n";
    if (a[0] == "roster") { // coop.space map roster [id]
        std::string s;
        for (uint8_t id : roster_ids())
            if (a.size() < 2 || atoi(a[1].c_str()) == id)
                s += fmt_roster(g_rosters[id]);
        return s.empty() ? "no rosters\n" : s;
    }
    if (a[0] == "kept") // BUG-0195: the host's list of its guests' own colonies, the guest's restore
        return kept_status();
    if (a[0] == "send") { // tests: send my roster now
        g_force_send = true;
        return "sending\n";
    }
    if (a[0] == "tags") { // tests: the tags of the last frame (box, the projected star / ship point)
        std::string s;
        char b[200];
        for (auto& t : g_tags) {
            snprintf(b, sizeof b, "tag %u %s star %u box %d %d %d %d at %d %d pos %.3f %.3f %.3f\n", t.id,
                     t.colony ? "colony" : "player", t.star, t.x0, t.y0, t.x1, t.y1, t.sx, t.sy, t.pos.x, t.pos.y,
                     t.pos.z);
            s += b;
        }
        snprintf(b, sizeof b, "context %d covered %d\n", context(), (int)g_covered);
        return s + b;
    }
    if (a[0] == "project" && a.size() > 1) { // tests: where a star is on the screen
        net::Vec3 p;
        uint32_t star = (uint32_t)strtoul(a[1].c_str(), nullptr, 0);
        if (!galaxy_pos_of_star(star, p))
            return "no star\n";
        float w[3] = {p.x, p.y, p.z}, sc[2] = {-1, -1};
        int ok = H->world_to_screen(w, sc);
        char b[160];
        snprintf(b, sizeof b, "star %u '%s' pos %.3f %.3f %.3f screen %d %d %d\n", star, star_name(star).c_str(), p.x,
                 p.y, p.z, ok, (int)sc[0], (int)sc[1]);
        return b;
    }
    if (a[0] == "fly" && a.size() > 1) { // tests: the colony trip (cost) to a star; "free": no cost
        std::string e = fly_to((uint32_t)strtoul(a[1].c_str(), nullptr, 0), !(a.size() > 2 && a[2] == "free"));
        return e.empty() ? "flying\n" : e + "\n";
    }
    if ((a[0] == "clickfix" || a[0] == "teleportfix") && a.size() > 1) { // BUG-0090/0145, BUG-0063 (tests)
        bool& on = a[0] == "clickfix" ? mouse::g_fix : g_teleport_fix; // clickfix: the menu intro's click too
        on = a[1] != "0";
        return a[0] + " " + (on ? "1" : "0") + "\n";
    }
    if (a[0] == "postclick" && a.size() > 2) { // tests: only the window message of a primary click, no
        // button state (a swapped mouse's primary button: the physical right one, WM_LBUTTONDOWN)
        HWND w = (HWND)H->game_window();
        if (!w)
            return "no window\n";
        LPARAM lp = MAKELPARAM(atoi(a[1].c_str()), atoi(a[2].c_str()));
        PostMessageW(w, WM_LBUTTONDOWN, MK_LBUTTON, lp);
        PostMessageW(w, WM_LBUTTONUP, 0, lp);
        return "posted\n";
    }
    if (a[0] == "go" && a.size() > 1) { // tests: what a click on a partner's tag does
        std::string e = go_to_partner((uint8_t)atoi(a[1].c_str()));
        return e.empty() ? "going\n" : e + "\n";
    }
    if (a[0] == "planets") { // tests: stars near the ship (or a star) with their planet records
        // coop.space map planets [star]: PlanetID name type tech atmosphere temperature water
        std::vector<uint32_t> stars;
        if (a.size() > 1)
            stars.push_back((uint32_t)strtoul(a[1].c_str(), nullptr, 0));
        else {
            Roster me;
            read_local(me);
            void* sm = a_StarMgr ? cdecl_call<void*>(a_StarMgr) : nullptr;
            uint8_t* sb = readable(sm, 0xD0) ? F<uint8_t*>(sm, 0xC8) : nullptr;
            uint8_t* se = sb ? F<uint8_t*>(sm, 0xCC) : nullptr;
            for (uint8_t* sec = sb; sb && sec + 20 <= se && stars.size() < 40; sec += 20)
                for (void* r : ptr_vec(sec, 4096))
                    if (readable(r, 0x98) && net::dist(net::Vec3{F<float>(r, 0x3C), F<float>(r, 0x40), F<float>(r, 0x44)},
                                                       me.galaxy_pos) < (a.size() > 2 ? atof(a[2].c_str()) : 4.0))
                        stars.push_back(F<uint32_t>(r, 0x70));
        }
        std::string s;
        char b[200];
        for (uint32_t st : stars) {
            void* r = star_record(st);
            if (!r)
                continue;
            net::Vec3 p;
            galaxy_pos_of_star(st, p);
            snprintf(b, sizeof b, "star %u '%s' empire %08X type %d at %.2f %.2f %.2f\n", st, star_name(st).c_str(),
                     F<uint32_t>(r, 0x54), F<int>(r, 0x48), p.x, p.y, p.z);
            s += b;
            for (void* pl : ptr_vec((uint8_t*)r + 0x84, 64))
                if (readable(pl, 0x1A4)) {
                    snprintf(b, sizeof b,
                             "  planet %08X '%s' type %d tech %d scores %.2f %.2f %.2f civs %u spice %08X nodes %u\n",
                             F<uint32_t>(pl, 0x184), str16((uint8_t*)pl + 0x18).c_str(), F<int>(pl, 0x28),
                             F<int>(pl, 0x194), F<float>(pl, 0xB0), F<float>(pl, 0xB4), F<float>(pl, 0xB8),
                             (unsigned)ptr_vec((uint8_t*)pl + 0x15C, 32).size(), F<uint32_t>(pl, 0x198),
                             (unsigned)ptr_vec((uint8_t*)pl + 0xE4, 256).size());
                    s += b;
                }
            if (s.size() > 7000)
                break;
        }
        return s.empty() ? "no stars\n" : s;
    }
    if (a[0] == "colonize") { // tests: fire the colony tool (Colony Incredi-Pak) at the ground under the cursor
        // cPlaceColonyToolStrategy::OnHit(tool, pos, kHitGround, 0) is what the tool does on a click
        // (charge, drop animation, CreateColony), without the aiming check "Colonies must be placed
        // near spice" (docs/re/space.md 13.4). The terrain cursor (noun 0x18C40BC) is the point.
        uintptr_t onhit = H->sym("Simulator::cPlaceColonyToolStrategy::OnHit"),
                  gettool = H->sym("Simulator::cPlayerInventory::GetTool"),
                  game = H->sym("Simulator::cSimulatorSpaceGame::ptr");
        if (!onhit || !gettool || !game || context() != 0)
            return "not on a planet\n";
        // BUG-1881: firing the colony tool on an already-colonized planet (tech 5) crashes 3 s later in GetSpeciesProfile+0x12.
        if (void* rec = active_planet_record(); readable(rec, 0x198) && F<int>(rec, 0x194) == 5)
            return "this planet already is a colony\n";
        void* sg = *(void**)game;
        void* inv = readable(sg, 0x44) ? F<void*>(sg, 0x40) : nullptr;
        uint32_t key[3] = {0x733B280Cu, 0, 0}; // placecolony
        void* tool = inv ? thiscall<void*>(gettool, inv, key) : nullptr;
        if (!tool)
            return "no colony tool (coop.space tool add placecolony)\n";
        // the ground point under the ship: cPlanetModel::GetHeightAt(dir) is the terrain's distance
        // from the planet's centre (the planet's coordinates are centred on it); a colony at the
        // centre (the terrain cursor sits at 0,0,0 off the ground) made the game fault in a loop
        uintptr_t pmget = H->sym("Simulator::cPlanetModel::Get"), height = H->sym("Simulator::cPlanetModel::GetHeightAt");
        void* pm = pmget ? cdecl_call<void*>(pmget) : nullptr;
        void* mgr = a_PlayerUFOGet ? cdecl_call<void*>(a_PlayerUFOGet) : nullptr;
        void* u = mgr ? F<void*>(mgr, 0x40) : nullptr;
        if (!pm || !height || !readable(u, 0x48))
            return "no planet model / ship\n";
        float ship[3] = {F<float>(u, 0x38), F<float>(u, 0x3C), F<float>(u, 0x40)};
        float sl = std::sqrt(ship[0] * ship[0] + ship[1] * ship[1] + ship[2] * ship[2]);
        float h = thiscall<float>(height, pm, ship);
        if (sl < 1 || !(h > sl * 0.3f && h < sl))
            return "no ground under the ship\n";
        net::Vec3 at{ship[0] / sl * h, ship[1] / sl * h, ship[2] / sl * h};
        float pos[3] = {at.x, at.y, at.z};
        bool ok = thiscall<bool>(onhit, nullptr, tool, pos, 1, 0);
        char b[120];
        snprintf(b, sizeof b, "colony tool %s at %.1f %.1f %.1f\n", ok ? "fired" : "refused", pos[0], pos[1], pos[2]);
        return b;
    }
    if (a[0] == "cost" && a.size() > 1) { // tests: the price of the trip to a star
        void* cur = a_ActiveStarRecord ? cdecl_call<void*>(a_ActiveStarRecord) : nullptr;
        void* dst = star_record((uint32_t)strtoul(a[1].c_str(), nullptr, 0));
        void* ufo = a_PlayerUFOGet ? cdecl_call<void*>(a_PlayerUFOGet) : nullptr;
        if (!cur || !dst || !ufo || !a_TravelCost)
            return "no cost\n";
        void* emp = player_empire();
        char b[96];
        snprintf(b, sizeof b, "cost %d money %d\n", thiscall<int>(a_TravelCost, ufo, cur, dst),
                 emp ? F<int>(emp, 0xD0) : -1);
        return b;
    }
    return "usage: coop.space map [status | roster [id] | send | tags | project <star> | fly <star> [free] | go <id> | "
           "cost <star> | planets [star] | colonize]\n";
}

static bool init(const SkHost* h, SkMod* m)
{
    H = h;
    M = m;
    a_PlayerEmpire = H->sym("Simulator::GetPlayerEmpire");
    a_StarMgr = H->sym("Simulator::cStarManager::Get");
    a_PlayerUFOGet = H->sym("Simulator::cSimulatorPlayerUFO::Get");
    a_Context = H->sym("SporeCoop::Space_GetCurrentContext");
    a_ActivePlanet = H->sym("SporeCoop::Space_GetActivePlanet");
    a_CommMgr = H->sym("Simulator::cCommManager::Get");
    a_CommActive = H->sym("Simulator::cCommManager::IsCommScreenActive");
    a_CinematicMgr = H->sym("Simulator::cCinematicManager::Get");
    a_TravelCost = H->sym("SporeCoop::cSimulatorPlayerUFO_TravelCost");
    a_ActiveStarRecord = H->sym("Simulator::GetActiveStarRecord");
    a_AddMoney = H->sym("Simulator::cEmpire::AddMoney");
    a_Teleport = H->sym("Simulator::SpaceTeleportTo");
    bool ok = a_PlayerEmpire && a_StarMgr;
    H->log(M, ok ? SK_INFO : SK_WARN, "space map: roster %s", ok ? "on" : "off (symbols missing)");
    return ok;
}

static void tick(double now)
{
    // no overlay frame since the last tick (coop.cpp skips the world labels under the pause menu
    // and the co-op window): no tags to show or click
    if (!g_drawn)
        g_tags.clear();
    g_drawn = false;
    roster_tick(now);
    if (spaceext::connected())
        kept_tick(now);
    if (!spaceext::in_space() ||
        !spacelogic::spacemap_allows_roster_and_cities(spaceext::is_host(), own_world::space_other()))
        return;
    // BUG-1647: retry shared colony city blobs that previously returned "wait" while landed on the target planet.
    if (!g_pending_shared_apply.empty() && !g_shared_apply_queued) {
        static double next_shared_retry = 0.0;
        if (now >= next_shared_retry) {
            next_shared_retry = now + 1.0;
            g_shared_apply_queued = true;
            H->run_outside_frame(flush_shared_cities, nullptr);
        }
    }
    cover_tick(now);
    click_tick();
}

static void on_message(uint8_t kind, uint8_t origin, net::Reader& r)
{
    const bool allow_map = spacelogic::spacemap_allows_roster_and_cities(spaceext::is_host(), own_world::space_other());
    if (kind == K_ROSTER) {
        if (allow_map)
            on_roster(origin, r);
    } else if (kind == K_ROSTER_REQ) {
        if (!allow_map)
            return;
        g_force_send = true;
        // BUG-2133: an active peer requesting rosters after retry expiry gets an explicit protected resync.
        if (spaceext::is_host() && origin != 0)
            try_resync_kept(origin, true);
        // BUG-1736 / BUG-2143: enqueue planet references ONLY for the requesting peer and resolve the
        // single current layout per planet at send time (never freezing stale snapshots or replaying an
        // older owner-specific copy for a shared Space Together planet).
        if (spaceext::is_host() && spaceext::colony_cities_on() && origin != 0) {
            const bool shared_mode = !spaceext::rivals() && !spacerivals::active();
            const uint32_t wep = spaceext::world_epoch();
            const Roster* hr = roster_of(0);
            std::set<uint32_t> host_planets;
            if (hr) {
                for (const auto& c : hr->colonies) {
                    host_planets.insert(c.planet);
                    if (spaceext::in_space() ||
                        (shared_mode && g_pending_shared_epoch == wep && wep != 0 &&
                         g_pending_shared_apply.count(c.planet))) {
                        g_city_send_q.enqueue(origin, 0, c.planet, wep, shared_mode);
                    }
                }
            }
            if (shared_mode && g_pending_shared_epoch == wep && wep != 0) {
                for (const auto& [planet, _] : g_pending_shared_apply)
                    g_city_send_q.enqueue(origin, 0, planet, wep, true);
            }
            for (const auto& [k, blob] : g_partner_cities) {
                if (k.first == 0 || k.first == origin || blob.empty())
                    continue;
                if (shared_mode && host_planets.count(k.second))
                    continue; // shared planet resolved once via canonical shared ref above
                g_city_send_q.enqueue(origin, k.first, k.second, wep, false);
            }
        }
    } else if (kind == K_KEPT || kind == K_KEPT_DONE)
        on_kept(origin, r, kind == K_KEPT_DONE);
    else if ((kind == K_COLONY || kind == K_KEPT_COLONY) && spaceext::colony_cities_on()) { // BUG-1151
        wire::space_map::ColonyPart m;
        std::vector<uint8_t> blob;
        if (!m.read(r))
            return;
        if (kind == K_COLONY && !allow_map)
            return;
        if (kind == K_COLONY && spaceext::is_host() && m.to == 0 && origin != spaceext::my_id()) {
            if (!take_part(origin, m, blob))
                return;
            const Roster* hr = roster_of(0);
            bool is_host_col = hr && std::any_of(hr->colonies.begin(), hr->colonies.end(),
                                                 [&](const Colony& c) { return c.planet == m.planet; });
            if (is_host_col && !spaceext::rivals() && !spacerivals::active()) {
                // Guest edited a shared Space Together colony: keep in epoch-tagged queue across Host Editor
                // visits and promptly relay validated blob to other Guests (BUG-1733), without leaving a
                // duplicate owner-specific entry in g_partner_cities that could replay over newer host edits (BUG-2143).
                uint32_t h = layout_hash(blob);
                std::erase_if(g_partner_cities,
                              [&](const auto& kv) { return kv.first.first != 0 && kv.first.second == m.planet; });
                std::erase_if(g_relayed_partner_hash,
                              [&](const auto& kv) { return kv.first.first != 0 && kv.first.second == m.planet; });
                g_partner_cities_in++;
                if (g_host_cities_sent_hash[m.planet] != h) {
                    g_host_cities_sent_hash[m.planet] = h;
                    send_cities(K_KEPT_COLONY, spaceallies::encode_partner_city_to(origin), m.planet, blob);
                    g_partner_cities_sent++;
                }
                queue_shared_apply(m.planet, origin, std::move(blob));
                if (!g_shared_apply_queued && spaceext::in_space()) {
                    g_shared_apply_queued = true;
                    H->run_outside_frame(flush_shared_cities, nullptr);
                }
                return;
            }
            if (g_keep_fix) {
                std::string key = spaceext::kept_key(origin);
                auto it = g_store.entries().find(key); // (no bind: the roster's first report decides the restore)
                bool restoring = (it != g_store.entries().end() && it->second.restoring) ||
                                 g_kept_transfers.is_protected(key);
                const std::vector<uint32_t>* accepted =
                    (it != g_store.entries().end() && it->second.have) ? &it->second.value : nullptr;
                if (g_cities.admit(key, m.planet, blob, restoring, accepted, wire::space_map::kBlobMax))
                    g_cities_kept++;
            }
            uint32_t h = layout_hash(blob);
            store_partner_city(origin, m.planet, blob);
            g_partner_cities_in++;
            spaceallies::on_partner_cities_updated(origin, m.planet);
            if (g_relayed_partner_hash[{origin, m.planet}] != h) {
                g_relayed_partner_hash[{origin, m.planet}] = h;
                send_cities(K_KEPT_COLONY, spaceallies::encode_partner_city_to(origin), m.planet, blob);
                g_partner_cities_sent++;
            }
        } else if (kind == K_KEPT_COLONY && !spaceext::is_host() && origin == 0) {
            uint8_t owner = 0;
            if (spaceallies::is_partner_city_broadcast(m.to, owner)) {
                if (!allow_map || !take_part(0, m, blob))
                    return;
                if (owner == spaceext::my_id())
                    return;
                uint32_t lh = layout_hash(blob);
                store_partner_city(owner, m.planet, blob);
                g_partner_cities_in++;
                spaceallies::on_partner_cities_updated(owner, m.planet);
                // BUG-1647 / BUG-1733: apply off-planet shared colony layouts from ANY Space Together partner
                // including Guest 2's first sighting of another Guest's edit (or any layout differing from local).
                if (!spaceext::rivals() && !spacerivals::active()) {
                    const Roster* mr = roster_of(spaceext::my_id());
                    bool is_shared = mr && std::any_of(mr->colonies.begin(), mr->colonies.end(),
                                                       [&](const Colony& c) { return c.planet == m.planet; });
                    if (is_shared) {
                        auto prev = g_host_shared_layout_hash.find(m.planet);
                        bool changed_after_join = (prev != g_host_shared_layout_hash.end() && prev->second != lh);
                        bool first_sighting_diff =
                            (prev == g_host_shared_layout_hash.end() &&
                             (owner != 0 || (spaceext::in_space() && lh != layout_hash(spaceext::colony_cities(m.planet)))));
                        // BUG-1787 (SPACE-07): only record shared layout hash when is_shared is true.
                        g_host_shared_layout_hash[m.planet] = lh;
                        if (changed_after_join || first_sighting_diff) {
                            queue_shared_apply(m.planet, owner, std::move(blob));
                            if (!g_shared_apply_queued && spaceext::in_space()) {
                                g_shared_apply_queued = true;
                                H->run_outside_frame(flush_shared_cities, nullptr);
                            }
                        }
                    }
                }
            } else if (g_keep_fix && m.to == spaceext::my_id() && (allow_map || g_guest_restore.task.active)) {
                if (take_part(0, m, blob))
                    g_restore_cities[m.planet] = std::move(blob);
                else if (g_guest_restore.task.active)
                    g_guest_restore.task.wait_until = std::max(g_guest_restore.task.wait_until, H->time_seconds() + 1.5);
            }
        }
    }
}

static bool reg = spaceext::add({.name = "map",
                                 .kind_lo = 10,
                                 .kind_hi = 19,
                                 .init = init,
                                 .tick = tick,
                                 .on_message = on_message,
                                 .on_session_end = roster_end,
                                 .draw_overlay = draw_map,
                                 .rows = rows,
                                 .status = status,
                                 .debug = debug});

} // namespace spacemap
