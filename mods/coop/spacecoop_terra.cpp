#include "lifecycle.h"
#include "spacecoop.h"
#include "spacecoop_internal.h"
#include "space_dispatch_internal.h"
#include "call_guard.h"
#include "player_life.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <limits>
#include <unordered_map>
#include <unordered_set>

#include "creations.h"
#include "game.h"
#include "i18n.h"
#include "modes.h"
#include "net/utf8.h"
#include "net/validate.h"
#include "own_world.h"
#include "rivals.h"
#include "space_allies.h"
#include "space_ext.h"
#include "space_logic.h"
#include "space_map.h"
#include "space_rivals.h"
#include "space_rivals_logic.h"
#include "squadron.h"
#include "sporekit_game.hpp"
#include "fixes.h"
#include "settings.h"
#include "wire/space_core.h"
#include "wire/space_planets.h"
#include "modsdk_hooks.h"

using skg::cdecl_call;
using skg::thiscall;
using skg::vcall;

namespace spacecoop {

// ---------------- terraforming ----------------
// Terra_t declared in spacecoop_internal.h.
Terra_t o_Terra[3];
// BUG-0883: the deltas above go only to partners on the same planet (K_TERRA), and the game does not add a delta to
// the record as it is: the terrain tick integrates it over seconds with a decay (0xC7FC50), so a partner elsewhere
// could not add the sum to its record either. Terraforming done alone stayed in the user's game. Now, after the
// player's own terraforming, the planet record's values (+0xB0 atmosphere, +0xB4 temperature, +0xB8 water) go to
// everyone while they change (K_TERRA_REC, at most once a second, until 30 s after the last change); a partner who is
// not on that planet, or is on it without terraforming running there (flag +0x2030 off), sets its record of the
// planet to them. Off: deltas only, to partners on the planet (0.7.12 and before).
static bool g_terra_elsewhere_fix = true;
COOP_FIX("space.terra_elsewhere", "BUG-0883", g_terra_elsewhere_fix,
         "space: terraforming done with no partner on the planet reaches the partners' planet records too");
uint32_t g_terra_rec_place, g_terra_rec_sent, g_terra_rec_got, g_terra_rec_set;
double g_terra_rec_until, g_terra_rec_last_send;
float g_terra_rec_last[3] = {-1, -1, -1};
static void note_terra(int which, void* planet, float d)
{
    if (g_applying || !in_space() || !connected() || (!spaceext::is_host() && own_world::space_other()) ||
        !a_ActivePlanet || planet != cdecl_call<void*>(a_ActivePlanet))
        return;
    uint32_t place = C.my_place ? C.my_place() : 0;
    if (!(place & 0x40000000u))
        return;
    if (g_terra_planet != place) {
        g_terra_acc[0] = g_terra_acc[1] = g_terra_acc[2] = 0;
        g_terra_planet = place;
    }
    g_terra_acc[which] += d;
    if (g_terra_rec_place != place)
        g_terra_rec_last[0] = g_terra_rec_last[1] = g_terra_rec_last[2] = -1;
    g_terra_rec_place = place; // BUG-0883
    g_terra_rec_until = H->time_seconds() + 30;
}

// GD-21 (BUG-1815): Determine planet ownership & enforce Rivals War + protected homeworld gates.
static bool local_owns_planet(uint32_t pid)
{
    if (!pid)
        return false;
    void* sr = star_record(pid & 0xFFFFFFu);
    uint32_t sp = (sr && skg::readable(sr, 0x58)) ? F<uint32_t>(sr, 0x54) : 0xFFFFFFFFu;
    uint32_t mp = player_pol();
    return mp != 0xFFFFFFFFu && sp == mp && !spaceext::allies_own_mirror(pid);
}

bool block_non_owner_homeworld(uint32_t pid)
{
    if (!spaceext::is_host() && own_world::space_other())
        return false;
    bool riv = space_rivals_active() || spaceext::rivals();
    return pid && spacerivals::should_block_non_owner_homeworld_action(
                      riv, spacerivals::is_protected_homeworld_planet(pid), local_owns_planet(pid));
}

bool rivals_world_packet_allowed(uint8_t origin, uint32_t pid)
{
    bool riv = space_rivals_active() || spaceext::rivals();
    if (!riv || !pid)
        return true;
    bool prot = spacerivals::is_protected_homeworld_planet(pid);
    uint8_t owner_id = 0xFF;
    if (local_owns_planet(pid)) {
        owner_id = C.sess ? C.sess->my_id() : 0;
    } else {
        for (uint8_t id : spacemap::roster_ids()) {
            const spacemap::Roster* ro = spacemap::roster_of(id);
            if (!ro)
                continue;
            if (ro->home_planet == pid) {
                owner_id = id;
                break;
            }
            for (const auto& c : ro->colonies) {
                if (c.planet == pid) {
                    owner_id = id;
                    break;
                }
            }
            if (owner_id != 0xFF)
                break;
        }
    }
    bool sender_owns = (owner_id == origin);
    bool target_rival_owned = (owner_id != 0xFF && owner_id != origin) || (prot && !sender_owns);
    uint8_t check_target = (owner_id != 0xFF) ? owner_id : (C.sess ? C.sess->my_id() : 0);
    bool at_war = spacerivals::active()
                      ? rivals::at_war(check_target, origin)
                      : (spaceext::relation(check_target, origin) == spaceext::Relation::War);
    return spacerivals::allow_rivals_world_packet(riv, prot, sender_owns, target_rival_owned, at_war);
}

static bool dispatch_space_terra(int which, float& d)
{
    if (!in_space() || !modsdk_hooks::has_hooks(SC_HOOK_SPACE_TERRAFORM))
        return true;
    const uint32_t pid = active_planet_id_now();
    ScEvSpaceTerraform ev{};
    ev.struct_size = static_cast<uint32_t>(sizeof(ev));
    ev.peer_id = (C.sess && C.sess->connected()) ? static_cast<uint32_t>(C.sess->my_id()) : 0u;
    ev.star_id = pid & 0xFFFFFFu;
    ev.planet_id = pid;
    ev.temp_delta = (which == 2) ? d : 0.f;
    ev.atmo_delta = (which == 0) ? d : 0.f;
    ev.old_tscore = 0;
    ev.new_tscore = 0;
    if (void* rec = active_planet_record(); rec && skg::readable(rec, 0xBC) && a_TScore) {
        const float atmo = F<float>(rec, 0xB0);
        const float temp = F<float>(rec, 0xB4);
        ev.old_tscore = cdecl_call<int>(a_TScore, atmo, temp);
        const float na = (which == 0) ? std::clamp(atmo + d, 0.f, 1.f) : atmo;
        const float nt = (which == 2) ? std::clamp(temp + d, 0.f, 1.f) : temp;
        ev.new_tscore = cdecl_call<int>(a_TScore, na, nt);
    }
    ev.is_host = spaceext::is_host() ? 1u : 0u;
    const ScHookResult rc = modsdk_hooks::dispatch(SC_HOOK_SPACE_TERRAFORM, &ev);
    if (rc == SC_HOOK_BLOCK)
        return false;
    if (rc == SC_HOOK_MODIFIED) {
        const float nv = (which == 2) ? ev.temp_delta : (which == 0 ? ev.atmo_delta : d);
        if (std::isfinite(nv))
            d = nv;
    }
    return true;
}

void SK_THISCALL h_TerraA(void* tm, void* p, float d)
{
    if (!g_applying && in_space() && connected() && block_non_owner_homeworld(active_planet_id_now()))
        return;
    if (!dispatch_space_terra(0, d))
        return;
    note_terra(0, p, d);
    o_Terra[0](tm, p, d);
}
void SK_THISCALL h_TerraW(void* tm, void* p, float d)
{
    if (!g_applying && in_space() && connected() && block_non_owner_homeworld(active_planet_id_now()))
        return;
    if (!dispatch_space_terra(1, d))
        return;
    note_terra(1, p, d);
    o_Terra[1](tm, p, d);
}
void SK_THISCALL h_TerraT(void* tm, void* p, float d)
{
    if (!g_applying && in_space() && connected() && block_non_owner_homeworld(active_planet_id_now()))
        return;
    if (!dispatch_space_terra(2, d))
        return;
    note_terra(2, p, d);
    o_Terra[2](tm, p, d);
}

// BUG-0883: the record of the planet the player terraformed, sent while it changes
void* active_planet_record()
{
    void* p = in_space() && a_ActivePlanet ? cdecl_call<void*>(a_ActivePlanet) : nullptr;
    void* rec = p && !IsBadReadPtr(p, 0x140) ? F<void*>(p, 0x13C) : nullptr;
    return rec && !IsBadReadPtr(rec, 0xBC) ? rec : nullptr;
}
// BUG-1155: a K_TERRA_REC was skipped by a player whose game had not generated that star's planets or was not in Space
// (BUG-1042's checks), and it is sent only while the planet changes (30 s): a player who was in an editor, far away
// or not yet in the session never got the terraforming, and a guest's terraforming never reached the host's record
// (so not its save) when the host had not generated that star. Now a skipped record waits and is applied once the
// planet exists here in Space; the host keeps the latest values of each planet (its own and its guests') and sends
// the ones of a star system to a partner who enters it, all of them to a partner who joins.
// `coop.fix space.terra_rec_late off`: skipped, sent only while it changes (0.7.14).
bool g_terra_late_fix = true;
COOP_FIX("space.terra_rec_late", "BUG-1155", g_terra_late_fix,
         "space: a partner's terraforming reaches a game that generates that planet later or was outside Space, and a player who arrives later");
// TerraVals struct in spacecoop_internal.h.
std::unordered_map<uint32_t, TerraVals> g_terra_kept, g_terra_pending; // PlanetID -> record values
std::unordered_map<uint8_t, uint32_t> g_terra_partner_star;           // host: partner -> its star (0 galaxy)
PLAYER_STATE("spacecoop.terra_partners", [](uint8_t id) { g_terra_partner_star.erase(id); },
             [](uint8_t id) -> size_t { return g_terra_partner_star.count(id); });
uint32_t g_terra_epoch, g_terra_pended, g_terra_pend_applied, g_terra_resent;
double g_terra_late_last;
constexpr size_t kTerraPendingMax = 128;
static void terra_keep(uint32_t planet, const float v[3])
{
    if (!g_terra_late_fix || !spaceext::is_host() || !(planet & 0xFFFFFFu))
        return;
    g_paced_world_replay.put_terra(spaceext::world_epoch(), planet, TerraVals{{v[0], v[1], v[2]}}, g_terra_kept);
}
static void terra_rec_tick(double now)
{
    if (!g_terra_elsewhere_fix || !g_terra_rec_place || now > g_terra_rec_until || now - g_terra_rec_last_send < 1.0)
        return;
    uint32_t mine = C.my_place ? C.my_place() : 0;
    void* rec = mine == g_terra_rec_place ? active_planet_record() : nullptr;
    if (!rec)
        return;
    float v[3] = {F<float>(rec, 0xB0), F<float>(rec, 0xB4), F<float>(rec, 0xB8)};
    bool changed = false;
    for (int i = 0; i < 3; i++)
        changed |= std::fabs(v[i] - g_terra_rec_last[i]) > 0.0005f;
    if (!changed)
        return;
    net::Writer w;
    wire::space_core::TerraRec{g_terra_rec_place, {v[0], v[1], v[2]}}.write(w);
    send(K_TERRA_REC, w);
    terra_keep(g_terra_rec_place & 0x3FFFFFFFu, v); // BUG-1155
    memcpy(g_terra_rec_last, v, sizeof v);
    g_terra_rec_last_send = now;
    g_terra_rec_until = now + 30;
    g_terra_rec_sent++;
}

void terra_tick(double now)
{
    if (now - g_terra_last < 0.5)
        return;
    g_terra_last = now;
    if (!spaceext::is_host() && own_world::space_other())
        return;
    terra_rec_tick(now);
    if (!g_terra_planet || (!g_terra_acc[0] && !g_terra_acc[1] && !g_terra_acc[2]))
        return;
    bool here = false;
    // BUG-1648: include Neutral/War rivals on the same planet so live terraforming animations sync in Space Rivals too.
    for (auto& p : partners_here(false))
        (void)p, here = true;
    if (here) {
        net::Writer w;
        wire::space_core::Terra{g_terra_planet, {g_terra_acc[0], g_terra_acc[1], g_terra_acc[2]}}.write(w);
        send(K_TERRA, w);
        g_terra_sent++;
    }
    g_terra_acc[0] = g_terra_acc[1] = g_terra_acc[2] = 0;
}

// BUG-0749: the planet's terrain data (planet +0x154) integrates the atmosphere / temperature deltas into the planet
// record (+0xB0 / +0xB4) only while its terraforming flag +0x2030 is on (0xC83280 -> 0xC7FC50): the game sets it when
// the player's own terraforming tool hits (0x1050BC0 -> 0xC7E490(data, 1)) and clears it when the change is done. A
// partner's deltas came without it, so they waited in +0x1FD4 / +0x1FD8 and the planet never changed on the partner's
// game (terra_got counted, the record stayed). Now the received deltas switch the flag on as a tool does.
// Off: the deltas only (0.7.11).
static bool g_terra_apply_fix = true;
COOP_FIX("space.terra_apply", "BUG-0749", g_terra_apply_fix,
         "space: a partner's terraforming switches the planet's terraforming on, so its deltas change the planet");
uintptr_t a_TerraSetActive;
uint32_t g_terra_enabled;

// BUG-1489 (audit SPC-15): K_TERRA's deltas went into the game unchecked (wire/space_core.h leaves non-finite values to
// the handler, and only apply_terra_rec checked them): a NaN from a modified peer passes `d != 0` and the terrain tick
// integrates it into the active planet's record (atmosphere / temperature / water NaN, saved with the world). Now a
// non-finite delta refuses the message and a finite one is clamped to +-1 (spacelogic::terra_delta). Honest games send
// small deltas of their own tools: no change for them. `coop.fix space.terra_finite off`: 0.7.16.1.
static bool g_terra_finite_fix = true;
COOP_FIX("space.terra_finite", "BUG-1489", g_terra_finite_fix,
         "space: a partner's terraforming change with a non-finite value is refused, a huge one clamped");
uint32_t g_terra_refused;
static std::unordered_map<uint32_t, double> g_remote_terra_diplo_until; // Pass 2 (#302 #5): planet_id -> expiry

void clear_remote_terra_diplo()
{
    g_remote_terra_diplo_until.clear();
}

bool suppress_remote_terra_diplo(uint32_t ev)
{
    if (!spacelogic::is_terra_diplo_event(ev))
        return false;
    if (g_applying || is_remote_genesis_active())
        return true;
    uint32_t pid = active_planet_id_now();
    if (!pid || !H)
        return false;
    auto it = g_remote_terra_diplo_until.find(pid);
    if (it == g_remote_terra_diplo_until.end())
        return false;
    double now = H->time_seconds();
    if (now <= it->second)
        return true;
    g_remote_terra_diplo_until.erase(it);
    return false;
}

void apply_terra(uint32_t planet_place, const float d_in[3])
{
    const float* d = d_in;
    uint32_t mine = C.my_place ? C.my_place() : 0;
    if (mine != planet_place || !a_TerraMgr || !a_ActivePlanet)
        return;
    void* tm = cdecl_call<void*>(a_TerraMgr);
    void* p = cdecl_call<void*>(a_ActivePlanet);
    if (!tm || !p)
        return;
    float dv[3] = {d[0], d[1], d[2]};
    if (g_terra_finite_fix) // BUG-1489: a modified peer's NaN / inf / huge value never reaches the planet
        for (int i = 0; i < 3; i++)
            if (!spacelogic::terra_delta(d[i], dv[i])) {
                g_terra_refused++;
                return;
            }
    d = dv;
    {
        callguard::Hold applying(g_applying);
        for (int i = 0; i < 3; i++)
            if (d[i] != 0 && o_Terra[i])
                o_Terra[i](tm, p, d[i]);
        if (g_terra_apply_fix && a_TerraSetActive && (d[0] != 0 || d[2] != 0)) { // BUG-0749
            void* data = !IsBadReadPtr(p, 0x158) ? F<void*>(p, 0x154) : nullptr;
            if (data && !IsBadReadPtr(data, 0x2034) && !F<uint8_t>(data, 0x2030)) {
                thiscall<void>(a_TerraSetActive, data, 1);
                g_terra_enabled++;
            }
            // Pass 2 (#302 #5): Suppress duplicate NPC terraforming diplomacy (0x526e531/0x526e535)
            // fired locally when mbFinishPending (+0x2030) completes on this partner's copy.
            if (H) {
                if (g_remote_terra_diplo_until.size() >= 64)
                    g_remote_terra_diplo_until.clear();
                g_remote_terra_diplo_until[planet_place & 0x3FFFFFFFu] = H->time_seconds() + 20.0;
            }
        }
    }
    g_terra_got++;
}

// BUG-0883: a partner's planet record values after its own terraforming
// BUG-1042: a partner's K_TERRA_REC was written through cStarManager::GetPlanetRecord with no check: it indexes the star
// table with no bound and reads records[i] of a star whose planets this game never generated (count +0xAC = 0: the null
// read of BUG-0284), and it ran outside Space too. Now the star comes from the bounded star_record, its planets must be
// generated here and the planet index under their count, and the game must be in Space; else the record is skipped.
// `coop.fix space.terra_rec_checked off`: the unchecked call (0.7.13).
static bool g_terra_rec_checked_fix = true;
COOP_FIX("space.terra_rec_checked", "BUG-1042", g_terra_rec_checked_fix,
         "space: a partner's terraforming record of a star not generated here, a bad id or one outside Space is skipped");
uint32_t g_terra_rec_skipped;
// the record of PlanetID `planet` (index << 24 | star) through the game, or null when the game would read past its data
void* planet_record_checked(uint32_t planet)
{
    static uintptr_t get_rec = H->sym("Simulator::cStarManager::GetPlanetRecord");
    void* sm = a_StarMgr ? cdecl_call<void*>(a_StarMgr) : nullptr;
    if (!sm || !get_rec)
        return nullptr;
    if (g_terra_rec_checked_fix) {
        void* star = star_record(planet & 0xFFFFFFu);
        uint32_t i = (planet >> 24) & 0x3Fu;
        if (!in_space() || !star || IsBadReadPtr(star, 0xB0) || i >= F<uint8_t>(star, 0xAC)) {
            g_terra_rec_skipped++;
            return nullptr;
        }
    }
    return thiscall<void*>(get_rec, sm, planet & 0x3FFFFFFFu);
}
bool apply_terra_rec(uint32_t planet_place, const float v[3])
{
    if (!g_terra_elsewhere_fix || !(planet_place & 0x40000000u) || !a_StarMgr)
        return true;
    if (!in_space() && g_terra_rec_checked_fix) {
        g_terra_rec_skipped++;
        return false;
    }
    uint32_t mine = C.my_place ? C.my_place() : 0;
    void* rec = nullptr;
    if (mine == planet_place) {
        void* p = a_ActivePlanet ? cdecl_call<void*>(a_ActivePlanet) : nullptr;
        void* data = p && !IsBadReadPtr(p, 0x158) ? F<void*>(p, 0x154) : nullptr;
        if (data && !IsBadReadPtr(data, 0x2034) && F<uint8_t>(data, 0x2030))
            return true; // terraforming runs here: the live deltas (K_TERRA) move this record
        rec = active_planet_record();
    } else
        rec = planet_record_checked(planet_place & 0x3FFFFFFFu);
    if (!rec || IsBadWritePtr(rec, 0xDC))
        return false; // not generated here / outside Space (BUG-1155: waits)
    int old_t = a_TScore ? cdecl_call<int>(a_TScore, F<float>(rec, 0xB0), F<float>(rec, 0xB4)) : -1;
    for (int i = 0; i < 3; i++)
        if (std::isfinite(v[i]))
            F<float>(rec, 0xB0 + 4 * i) =
                (i == 2) ? spacelogic::sanitize_terra_water(v[i]) : std::min(1.f, std::max(0.f, v[i]));
    // Pass 2 (#302 #4) + Pass 3 (SGA-27): Update cPlanetRecord::mType (+0x28 = t + 2, SPSimPlanetLowLOD.cpp:2960-2968).
    // Only clear off-planet species vectors (+0xBC/+0xD0) when T-score drops all the way to T0 so
    // Wildlife Sanctuaries (+0x2C & 0x800), mCollapseTimer grace periods, and slot types are preserved.
    if (a_TScore) {
        int new_t = cdecl_call<int>(a_TScore, F<float>(rec, 0xB0), F<float>(rec, 0xB4));
        if (new_t >= 0 && new_t <= 3) {
            if (F<int>(rec, 0x28) >= 2)
                F<int>(rec, 0x28) = new_t + 2;
            if (spacelogic::should_clear_offplanet_species_on_terra(old_t, new_t, mine == planet_place)) {
                for (uintptr_t vec_off : {uintptr_t(0xBC), uintptr_t(0xD0)}) {
                    uint8_t* b = F<uint8_t*>(rec, vec_off);
                    uint8_t* e = F<uint8_t*>(rec, vec_off + 4);
                    if (b && e > b && ((uintptr_t)(e - b) % 12u) == 0u) {
                        size_t cnt = (size_t)(e - b) / 12u;
                        if (cnt <= 64u)
                            F<uint8_t*>(rec, vec_off + 4) = b;
                    }
                }
            }
        }
    }
    g_terra_rec_set++;
    return true;
}
static std::vector<std::pair<uint32_t, TerraVals>> g_terra_rx_deferred;
static uint32_t g_terra_rx_deferred_epoch = 0;

void clear_deferred_terra_recs()
{
    g_terra_rx_deferred.clear();
    g_terra_rx_deferred_epoch = 0;
}

static void pend_terra_rec_locked(uint32_t id, const TerraVals& vals)
{
    if (g_terra_late_fix && g_terra_rec_checked_fix &&
        (g_terra_pending.count(id) || g_terra_pending.size() < kTerraPendingMax)) {
        g_terra_pending[id] = vals;
        g_terra_pended++;
    }
}

void drain_deferred_terra_recs(bool in_space_now)
{
    if (g_terra_rx_deferred.empty())
        return;
    const uint32_t ep = spaceext::world_epoch();
    auto items = std::move(g_terra_rx_deferred);
    g_terra_rx_deferred.clear();
    if (!ep || (g_terra_rx_deferred_epoch != 0 && g_terra_rx_deferred_epoch != ep)) {
        g_terra_rx_deferred_epoch = ep;
        return;
    }
    for (const auto& [planet_place, vals] : items) {
        const uint32_t id = planet_place & 0x3FFFFFFFu;
        if (in_space_now && in_space()) {
            if (apply_terra_rec(planet_place, vals.v)) {
                g_terra_pending.erase(id);
                continue;
            }
            pend_terra_rec_locked(id, vals);
        } else {
            if (g_terra_rec_checked_fix)
                g_terra_rec_skipped++;
            pend_terra_rec_locked(id, vals);
        }
    }
}

void on_terra_rec(uint32_t planet_place, const float v[3])
{
    float cv[3] = {};
    const bool valid = spacelogic::sanitize_terra_rec(v, cv);
    const auto act = spacelogic::classify_terra_rec_intake(valid, in_space(), g_terra_rec_checked_fix, g_terra_late_fix);
    if (act == spacelogic::TerraRecIntake::RejectInvalid) {
        g_terra_refused++;
        return;
    }
    g_terra_rec_got++;
    const uint32_t id = planet_place & 0x3FFFFFFFu;
    const TerraVals vals{{cv[0], cv[1], cv[2]}};
    terra_keep(id, cv); // BUG-1155 / BUG-2241: keep latest values even while outside Space
    if (act == spacelogic::TerraRecIntake::QueueAwayPending) {
        g_terra_rec_skipped++;
        pend_terra_rec_locked(id, vals);
        return;
    }
    if (act == spacelogic::TerraRecIntake::DropAwaySkipped) {
        if (g_terra_rec_checked_fix)
            g_terra_rec_skipped++;
        return;
    }
    // DeferApplyInSpace (SGA-09 / BUG-2241): defer cPlanetRecord mutation out of Present()
    // while retaining the latest values if the player leaves Space before the drain runs.
    const uint32_t ep = spaceext::world_epoch();
    if (!ep)
        return;
    if (g_terra_rx_deferred_epoch != ep) {
        g_terra_rx_deferred.clear();
        g_terra_rx_deferred_epoch = ep;
    }
    bool updated = false;
    for (auto& kv : g_terra_rx_deferred) {
        if ((kv.first & 0x3FFFFFFFu) == id) {
            kv.first = planet_place;
            kv.second = vals;
            updated = true;
            break;
        }
    }
    if (!updated && g_terra_rx_deferred.size() < kTerraPendingMax)
        g_terra_rx_deferred.push_back({planet_place, vals});
    schedule_deferred_world_ops();
}
void send_terra_rec(uint32_t planet, const TerraVals& t)
{
    if (!spaceext::is_host() && own_world::space_other())
        return;
    net::Writer w;
    wire::space_core::TerraRec{planet | 0x40000000u, {t.v[0], t.v[1], t.v[2]}}.write(w);
    send(K_TERRA_REC, w);
    g_terra_resent++;
}
void send_terra_rec_to(uint8_t peer, uint32_t planet, const TerraVals& t)
{
    net::Writer w;
    wire::space_core::TerraRec{planet | 0x40000000u, {t.v[0], t.v[1], t.v[2]}}.write(w);
    send_to(peer, K_TERRA_REC, w);
    g_terra_resent++;
}


} // namespace spacecoop
