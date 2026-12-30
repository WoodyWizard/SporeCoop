// The host's side of the Civ stage: E1's owner claims (BUG-1153), dealing the cities, the vehicle table pass and
// the snapshot it sends (host_tick), the buildings' hit points, the guests' commands (host_command); moved out of
// civ.cpp (C8 of 0.7.15, BUG-1164).
#include <cstdio>

#include "civ_internal.h"
#include "civ_rivals.h"
#include "civ_wallet.h"
#include "i18n.h"
#include "net/compat.h"
#include "own_world.h"
#include "rivals.h"
#include "wire/civ.h"

namespace civ {

// ---------------- host ----------------
// E1 (BUG-1153), every host tick: who is here; the store's claims of a world just opened go to its cities and vehicles
static void claims_tick()
{
    g_present.clear();
    for (auto& p : C.sess->players()) {
        std::string k = store::key_of(p.id);
        if (!k.empty())
            g_present[k] = p.id;
    }
    if (!g_store_fix || civ_rivals::active())
        return;
    pstore::Store* w = store::world();
    if (w && store::serial() != g_claims_serial) {
        g_claims_serial = store::serial();
        g_city_spots.clear();
        g_veh_spots.clear();
        g_city_claim.clear();
        g_veh_claim.clear();
        g_cities_matched = g_vehs_matched = false;
        if (const pstore::Record* r = w->get_world("civ.owners"); r && r->ver == 1) {
            pstore::In in(r->data);
            if (!claims::get_spots(in, g_city_spots) || !claims::get_spots(in, g_veh_spots)) {
                g_city_spots.clear();
                g_veh_spots.clear();
            }
        }
    }
    void* pc = player_civ();
    if (!pc)
        return;
    if (!g_cities_matched) {
        auto cities = vec_of((uint8_t*)pc + kCivCities);
        if (cities.empty())
            return;
        std::vector<std::array<float, 3>> pos;
        for (void* c : cities) {
            net::Vec3 q = city_pos(c);
            pos.push_back({q.x, q.y, q.z});
        }
        auto m = claims::match(pos, g_city_spots, 5.0f);
        for (size_t i = 0; i < cities.size(); i++)
            if (m[i] >= 0) {
                const auto& sp = g_city_spots[m[i]];
                g_city_claim[cities[i]] = sp.key;
                if (sp.flags & 1)
                    g_city_gifted.insert(cities[i]);
                if (sp.flags & 2)
                    g_city_captured.insert(cities[i]);
                g_n.claim_cities++;
            }
        g_cities_matched = true;
        g_city_spots.clear();
    }
    if (!g_vehs_matched && hv_count()) {
        uint32_t ppol = pol_of(pc);
        std::vector<void*> vs;
        std::vector<std::array<float, 3>> pos;
        hv_each([&](const HvRef& x) {
            if (x.h->pol == ppol) {
                vs.push_back(x.v);
                net::Vec3 q = veh_pos(x.v);
                pos.push_back({q.x, q.y, q.z});
            }
        });
        auto m = claims::match(pos, g_veh_spots, 6.0f);
        for (size_t i = 0; i < vs.size(); i++)
            if (m[i] >= 0) {
                const auto& sp = g_veh_spots[m[i]];
                g_veh_claim[vs[i]] = sp.key;
                int id = present_id(sp.key);
                if (HvRef x = hv_find(vs[i]))
                    x.h->owner = id >= 0 ? (uint8_t)id : C.sess->my_id();
                g_n.claim_vehs++;
            }
        g_vehs_matched = true;
        g_veh_spots.clear();
    }
}

// BUG-1418 (audit CIV-6 A): a host is connected() alone (net/session.h), so host_tick deals every city to it and this
// refresh stamped the host's key on each 2 s later: when a guest joined, every non-capital city was claimed by the host
// and the joiner got only the shared capital. A deal made while the host plays alone is no claim now: a city keeps the
// claim it has (from the store, a capture, a gift or a purchase, which claim at the event) and an unclaimed one stays
// unclaimed for the deal at the next join. Off: the solo deal claims (0.7.16).
static bool g_fix_solo_claims = true;
COOP_FIX("civ.solo_claims", "BUG-1418", g_fix_solo_claims,
         "civ: a host playing alone claims no city by its own deal (a joiner gets a city of its own)");
// BUG-1418 (audit CIV-6 B): `coop.store adopt` renamed the claim keys but not the owner table: the cities and vehicles
// the host held for the absent player stayed the host's, and the next refresh wrote the host's key back over the
// adopted claims. Now the adopted player owns them at once. Off: the owner table is left as it was (0.7.16).
static bool g_fix_adopt_owners = true;
COOP_FIX("civ.adopt_owners", "BUG-1418", g_fix_adopt_owners,
         "civ: coop.store adopt gives the adopted player its claimed cities and vehicles at once");
uint32_t g_solo_unclaimed, g_adopt_owned;

// every 2 s: the claims follow the owners of the objects whose claimed player is here (a gift, a capture, a deal); an
// absent player's claim stays
static void claims_refresh()
{
    if (!g_store_fix || !g_cities_matched || civ_rivals::active())
        return;
    void* pc = player_civ();
    if (!pc)
        return;
    std::unordered_map<void*, std::string> cc;
    bool solo = g_fix_solo_claims && C.sess->players().size() < 2; // BUG-1418: the host alone
    for (void* c : vec_of((uint8_t*)pc + kCivCities)) {
        auto old = g_city_claim.find(c);
        bool has_old = old != g_city_claim.end();
        auto o = g_city_owner.find(c);
        bool shared = o != g_city_owner.end() && o->second == kShared;
        std::string owner_key = o != g_city_owner.end() && !shared && o->second < 0xFE ? store::key_of(o->second) : "";
        std::string k = civlogic::city_claim(has_old, has_old ? old->second : std::string(),
                                             has_old && present_id(old->second) < 0, shared, owner_key, solo);
        if (!k.empty())
            cc[c] = k;
        else if (solo && !has_old)
            g_solo_unclaimed++; // BUG-1418: left for the deal at the next join
    }
    g_city_claim = std::move(cc);
    uint32_t ppol = pol_of(pc);
    std::unordered_map<void*, std::string> vc;
    hv_each([&](const HvRef& x) {
        if (x.h->pol != ppol)
            return;
        auto old = g_veh_claim.find(x.v);
        if (old != g_veh_claim.end() && present_id(old->second) < 0)
            vc[x.v] = old->second;
        else if (x.h->owner < 0xFE && !store::key_of(x.h->owner).empty())
            vc[x.v] = store::key_of(x.h->owner);
    });
    if (g_vehs_matched)
        g_veh_claim = std::move(vc);
}

// the game saves: the claims by position into the store (world record civ.owners v1: city spots, vehicle spots)
static void claims_save(pstore::Store& s, int64_t now)
{
    // BUG-2005: Save & Quit can flush the world store after mode_id() has already transitioned away from kCiv.
    bool has_state = !g_city_spots.empty() || !g_veh_spots.empty() || !g_city_claim.empty() || !g_veh_claim.empty();
    if (!g_store_fix || !g_claims_serial || g_claims_serial != store::serial() || &s != store::world() ||
        (game::mode_id() != modes::kCiv && !has_state) || civ_rivals::active() ||
        rivals::stage_is_rivals(rivals::Stage::Civ))
        return;
    void* pc = nm() ? player_civ() : nullptr;
    if (!pc && g_city_spots.empty() && g_veh_spots.empty())
        return;
    std::vector<claims::Spot> cs = g_city_spots, vs = g_veh_spots; // (not matched yet: as they were read)
    // TCV-05: Validate city and vehicle liveness (including outside kCiv during Save & Quit) before dereferencing.
    if (pc && skg::readable((const uint8_t*)pc + kCivCities, 8)) {
        for (void* c : vec_of((uint8_t*)pc + kCivCities)) {
            if (!c || !city_listed(c) || !skg::readable((const uint8_t*)c + kCityPos, 12))
                continue;
            if (auto it = g_city_claim.find(c); it != g_city_claim.end()) {
                net::Vec3 q = city_pos(c);
                cs.push_back({q.x, q.y, q.z, it->second,
                              (uint8_t)((g_city_gifted.count(c) ? 1 : 0) | (g_city_captured.count(c) ? 2 : 0))});
            }
        }
    }
    for (auto& [v, k] : g_veh_claim) {
        HvRef x = hv_find(v);
        if (x && hv_live(x) && (game::mode_id() == modes::kCiv ? exists(v) : exists_for_save(v)) &&
            skg::readable((const uint8_t*)v + kVPos, 12)) {
            net::Vec3 q = veh_pos(v);
            vs.push_back({q.x, q.y, q.z, k, 0});
        }
    }
    if (cs.empty() && vs.empty() && !s.get_world("civ.owners"))
        return;
    pstore::Out o;
    claims::put_spots(o, cs);
    claims::put_spots(o, vs);
    s.put_world("civ.owners", 1, o.d);
    std::vector<std::string> keys; // BUG-1500: the owners keep their names in the store
    for (auto* v : {&cs, &vs})
        for (auto& sp : *v)
            keys.push_back(sp.key);
    store::mark_owners(s, "civ.owner", keys, now);
}
// BUG-1418 (CIV-6 B): the adopted player (here now with the key `to`) owns its claimed cities (not the capital) and
// vehicles at once
static void adopt_owners(const std::string& to)
{
    if (!g_fix_adopt_owners || !C.sess)
        return;
    int id = -1;
    for (auto& p : C.sess->players())
        if (store::key_of(p.id) == to)
            id = p.id;
    void* pc = player_civ();
    if (id < 0 || !pc)
        return;
    auto cities = vec_of((uint8_t*)pc + kCivCities);
    for (auto& [c, k] : g_city_claim)
        if (k == to && civlogic::adopt_takes_city(std::find(cities.begin(), cities.end(), c) != cities.end(),
                                                  !cities.empty() && cities[0] == c)) {
            g_city_owner[c] = (uint8_t)id;
            g_adopt_owned++;
        }
    for (auto& [v, k] : g_veh_claim)
        if (k == to)
            if (HvRef x = hv_find(v)) {
                x.h->owner = (uint8_t)id;
                g_adopt_owned++;
            }
    H->log(M, SK_INFO, "civ: the adopted player %d owns its claimed cities and vehicles now (BUG-1418)", id);
}
static void claims_opened(); // NET-3 (BUG-1499), below
static bool g_claims_reg = store::add({"civ.owners", claims_save, [](const std::string& from, const std::string& to) {
                                           for (auto* m : {&g_city_claim, &g_veh_claim})
                                               for (auto& [o, k] : *m)
                                                   if (k == from)
                                                       k = to;
                                           for (auto* v : {&g_city_spots, &g_veh_spots})
                                               for (auto& sp : *v)
                                                   if (sp.key == from)
                                                       sp.key = to;
                                           adopt_owners(to); // BUG-1418
                                       }, claims_opened});
std::string solo_status()
{
    char b[160];
    snprintf(b, sizeof b, "solo_claims: fix=%d unclaimed=%u adopt_fix=%d adopt_owned=%u\n", (int)g_fix_solo_claims,
             g_solo_unclaimed, (int)g_fix_adopt_owners, g_adopt_owned);
    return b;
}
// tests (BUG-1418): city ci of the player civ as a save that was never played in co-op leaves it: no claim, no
// capture or gift mark (`coop.civ claims forget <ci>`)
std::string claims_forget(void* city)
{
    size_t n = g_city_claim.erase(city) + g_city_captured.erase(city) + g_city_gifted.erase(city) + g_capture_by.erase(city);
    return "claims forget: " + std::to_string(n) + " entries of the city dropped\n";
}

static void host_assign_cities(const std::vector<uint8_t>& players)
{
    if (civ_rivals::active()) {
        civ_rivals::host_sync_owners();
        g_split_for = players;
        return;
    }
    void* pc = player_civ();
    if (!pc || players.empty())
        return;
    auto cities = vec_of((uint8_t*)pc + kCivCities);
    double now = H->time_seconds();
    // drop cities the player lost (C4: keep freshly captured cities for 12 s while the capture cinematic plays
    // before Spore moves the city into pc + kCivCities, so h_Capture does not re-emit the capture toast)
    constexpr double kCaptureGrace = 12.0;
    for (auto it = g_city_owner.begin(); it != g_city_owner.end();) {
        if (std::find(cities.begin(), cities.end(), it->first) == cities.end()) {
            auto cap = g_capture_by.find(it->first);
            if (cap != g_capture_by.end() && now - cap->second.at < kCaptureGrace)
                ++it;
            else
                it = g_city_owner.erase(it);
        } else {
            ++it;
        }
    }
    if (g_fix_capture_keeps) { // BUG-0875: a capture whose owner change came after its cinematic gets its captor
        for (auto it = g_capture_by.begin(); it != g_capture_by.end();) {
            bool here = std::find(cities.begin(), cities.end(), it->first) != cities.end();
            if (here && !g_city_owner.count(it->first)) {
                g_city_owner[it->first] = it->second.owner;
                g_city_captured.insert(it->first);
            }
            it = here || now - it->second.at > 120.0 ? g_capture_by.erase(it) : std::next(it);
        }
    }
    // (E1: a world whose claims came from the host's disk gets its owners from them, by key, not by name)
    if (g_fix_owners_kept && !g_kept_tried && !cities.empty() && !(g_store_fix && !g_city_claim.empty())) { // BUG-0950
        g_kept_tried = true;
        g_kept_key = world::current_game_key();
        auto it = g_kept_cities.find(g_kept_key);
        size_t got = 0;
        if (!g_kept_key.empty() && it != g_kept_cities.end() && g_city_owner.empty()) {
            for (void* c : cities) {
                net::Vec3 p = city_pos(c);
                const KeptCity* best = nullptr;
                for (auto& k : it->second)
                    if (net::dist(k.pos, p) < 5.0f && (!best || net::dist(k.pos, p) < net::dist(best->pos, p)))
                        best = &k;
                if (!best)
                    continue;
                uint8_t id = 0xFF;
                if (best->owner.empty())
                    id = kShared;
                else
                    for (auto& pl : C.sess->players())
                        if (pl.name == best->owner)
                            id = pl.id;
                if (id == 0xFF)
                    continue;
                g_city_owner[c] = id;
                if (best->gifted)
                    g_city_gifted.insert(c);
                if (best->captured)
                    g_city_captured.insert(c);
                got++;
            }
            g_n.kept_restored += (uint32_t)got;
            H->log(M, SK_INFO, "civ: %u of %u player cities got their owners of this world back (BUG-0950)", (unsigned)got,
                   (unsigned)cities.size());
        }
        if (got == cities.size())
            g_split_for = players; // every city has its owner again: nothing is dealt anew
    }
    bool resplit = players != g_split_for;
    g_split_for = players;
    if (cities.empty())
        return;
    // the first city of the player civ is the capital: the host's; the others in turns
    net::Vec3 cap = city_pos(cities[0]);
    std::sort(cities.begin() + 1, cities.end(),
              [&](void* a, void* b) { return net::dist(city_pos(a), cap) < net::dist(city_pos(b), cap); });
    // fewer cities than players: the capital is shared so that everybody can play from the start
    bool shared = cities.size() < players.size();
    auto present = [&](uint8_t o) { return std::find(players.begin(), players.end(), o) != players.end(); };
    // BUG-0875: a city its captor (or a gift's receiver) keeps while that player is here
    auto kept = [&](void* c) {
        auto it = g_city_owner.find(c);
        return it != g_city_owner.end() && present(it->second) &&
               (g_city_gifted.count(c) || (g_fix_capture_keeps && g_city_captured.count(c)));
    };
    // E1 (BUG-1153): a claimed city's holder (its player, or the host while that player is away); -1: no claim
    auto claimed = [&](void* c) -> int {
        if (!g_store_fix)
            return -1;
        auto it = g_city_claim.find(c);
        if (it == g_city_claim.end() || it->second == "shared")
            return -1;
        return claims::holder(it->second, present_id, C.sess->my_id());
    };
    std::vector<uint8_t> first; // capture_keeps: the players without a city get the free ones first
    if (g_fix_capture_keeps) {
        // GD-59: if capital was explicitly gifted or claimed by another present player, credit that holder
        // instead of assuming host owns cities[0] unconditionally.
        uint8_t cap_holder = 0;
        if (int cl0 = claimed(cities[0]); cl0 >= 0 && present((uint8_t)cl0))
            cap_holder = (uint8_t)cl0;
        else if (kept(cities[0]) && g_city_gifted.count(cities[0]))
            cap_holder = g_city_owner[cities[0]];
        std::unordered_set<uint8_t> has{cap_holder};
        size_t free = 0;
        for (size_t i = 1; i < cities.size(); i++)
            if (int cl = claimed(cities[i]); cl >= 0)
                has.insert((uint8_t)cl);
            else if (kept(cities[i]))
                has.insert(g_city_owner[cities[i]]);
            else
                free++;
        for (size_t j = 1; j <= players.size(); j++)
            if (!has.count(players[j % players.size()]))
                first.push_back(players[j % players.size()]);
        shared = first.size() > free; // the capital stays everybody's while a player would have no city
    }
    if (shared != (g_city_owner.count(cities[0]) && g_city_owner[cities[0]] == kShared))
        resplit = true;
    // BUG-1634: if any present player currently has 0 usable cities (e.g. free cities still held by host
    // after captures/recaptures while capital is not kShared), force a resplit so nobody is locked out.
    if (!resplit && players.size() > 1) {
        std::vector<uint8_t> cur_owners;
        cur_owners.reserve(cities.size());
        for (void* c : cities) {
            auto it = g_city_owner.find(c);
            cur_owners.push_back(it != g_city_owner.end() ? it->second : 0xFF);
        }
        if (civlogic::any_player_cityless(players, cur_owners))
            resplit = true;
    }
    size_t k = 0;
    auto next = [&]() -> uint8_t {
        size_t j = k++;
        return j < first.size() ? first[j] : players[(1 + j - first.size()) % players.size()];
    };
    for (size_t i = 0; i < cities.size(); i++) {
        if (!resplit && g_city_owner.count(cities[i]))
            continue;
        // GD-59: honor persisted claim on cities[0] too once !shared so a gifted capital is not reclaimed on reload.
        if (int cl = (i > 0 || !shared) ? claimed(cities[i]) : -1; cl >= 0) { // E1: its player's, or the host's while it is away
            if (g_city_owner.count(cities[i]) && g_city_owner[cities[i]] != cl)
                (cl == C.sess->my_id() ? g_n.claims_held : g_n.claims_back)++;
            g_city_owner[cities[i]] = (uint8_t)cl;
            continue;
        }
        if (kept(cities[i]) && (i > 0 || (!shared && g_city_gifted.count(cities[i]))))
            continue; // a gift (or a capture: capture_keeps) stays with its owner while that player is here (capital still shares if needed)
        g_city_owner[cities[i]] = i == 0 ? (shared ? kShared : 0) : next();
    }
}

// Trade between the players: every pair of cities of two different players trades, the shared
// treasury earns kTradePerPair every kTradePeriod seconds (a player alone earns nothing extra)
constexpr double kTradePeriod = 30.0;
constexpr int kTradePerPair = 20;
static double g_last_trade;
int g_trade_total, g_trade_pairs, g_trade_payouts;

static void trade_tick(double now)
{
    if (now - g_last_trade < kTradePeriod)
        return;
    g_last_trade = now;
    bool riv = civ_rivals::active();
    void* pc = !riv ? player_civ() : nullptr;
    uint32_t pc_pol = pc ? pol_of(pc) : 0u;
    struct OwnedCity {
        void* city;
        uint8_t owner;
        int idx;
    };
    std::vector<OwnedCity> owned;
    for (auto& [city, o] : g_city_owner) {
        if (!city || o == kShared || o == 0xFF || !game::listed(city))
            continue;
        if (!riv && pc && pol_of(city) != pc_pol)
            continue;
        owned.push_back({city, o, host_index_of_city(city)});
    }
    // GD-58: deterministic sorted order (never arbitrary unordered_map hash order).
    std::sort(owned.begin(), owned.end(), [](const OwnedCity& a, const OwnedCity& b) {
        if (a.owner != b.owner)
            return a.owner < b.owner;
        if (a.idx != b.idx)
            return a.idx < b.idx;
        return (uintptr_t)a.city < (uintptr_t)b.city;
    });
    std::vector<civlogic::TradePairCand> cands;
    for (size_t i = 0; i < owned.size(); i++) {
        for (size_t j = i + 1; j < owned.size(); j++) {
            if (owned[i].owner == owned[j].owner)
                continue;
            bool linked = has_route(owned[i].city, owned[j].city) || has_route(owned[j].city, owned[i].city);
            if (riv) {
                if (!rivals::allied(owned[i].owner, owned[j].owner))
                    continue; // Rivals: only allied players earn cross-player trade payouts
                // BUG-1781 (CIV-05): require a real live trade route (city+0x55C) in Civ Rivals
                if (!linked)
                    continue;
            }
            cands.push_back({owned[i].owner, owned[j].owner, owned[i].idx, owned[j].idx, linked});
        }
    }
    // GD-58: prioritize live trade routes and distribute fairly round-robin across all eligible player pairs.
    auto chosen = civlogic::select_fair_trade_pairs(std::move(cands), 8);
    int pairs = (int)chosen.size(), gain = 0;
    auto economic = [](uint8_t p) { return role(p) == 2; };
    std::vector<std::array<int, 3>> paid; // BUG-1468: (owner a, owner b, gain) of every pair
    for (const auto& c : chosen) {
        // an economic governor at either end doubles the pair (both: triple)
        int g = kTradePerPair * (1 + economic(c.owner_a) + economic(c.owner_b));
        gain += g;
        paid.push_back({c.owner_a, c.owner_b, g});
    }
    g_trade_pairs = pairs;
    if (!pairs)
        return;
    if (riv) {
        for (auto& [a, b, g] : paid)
            civ_rivals::on_allied_trade((uint8_t)a, (uint8_t)b, g);
        g_trade_total += gain;
        g_trade_payouts++;
        return;
    }
    std::string err;
    if (!shared::debug_add("money", gain, err))
        return;
    double out = 0; // BUG-1468 (civ.own_money): each end's half goes to its owner's own money
    for (auto& [a, b, g] : paid)
        out += civ_wallet::host_trade_pair((uint8_t)a, (uint8_t)b, g);
    if (out > 0)
        shared::debug_add("money", -out, err);
    if (g_income_cause_fix) // BUG-1236: the trade between the players' cities has its own notice below
        shared::note_passive(2, gain - out);
    g_trade_total += gain;
    if (g_trade_payouts++ % 6 == 0 && C.notice) { // now and then, not every payout
        char b[200];
        snprintf(b, sizeof b, i18n::tr("trade between the players' cities: +%d every 30 s (%d so far)"),
                 (int)gain, (int)g_trade_total);
        C.notice(b);
    }
}

// spice nodes (cCommodityNode, noun 0x403DF5C): position and owner political id (-1 free)
static std::vector<std::pair<net::Vec3, uint32_t>> spice_nodes()
{
    std::vector<std::pair<net::Vec3, uint32_t>> r;
    game::for_each_object(
        [](void* o, uint32_t n, void* u) {
            net::Vec3 p;
            if (n == kNodeNoun && game::object_alive(o) && game::object_position(o, p))
                ((std::vector<std::pair<net::Vec3, uint32_t>>*)u)->push_back({p, pol_of(o)});
            return true;
        },
        &r);
    return r;
}

std::vector<net::Vec3> player_spice_positions(uint32_t pol)
{
    std::vector<net::Vec3> out;
    if (!pol || pol == 0xFFFFFFFFu)
        return out;
    for (const auto& [p, npol] : spice_nodes())
        if (npol == pol)
            out.push_back(p);
    return out;
}

bool g_in_host_buy = false;
CALL_GUARD("civ.host_buy", g_in_host_buy);

// GD-59: compute how many remaining vehicle slots for `purpose` are reserved for other present players
// under floor(total_slots / players) in Together mode.
int together_reserved_slots(void* civ, int purpose, int raw_slots_left, uint8_t buyer)
{
    if (!civ || raw_slots_left <= 0 || !C.sess || civ_rivals::active())
        return 0;
    auto pls = C.sess->players();
    if (pls.size() <= 1)
        return 0;
    uint32_t pc_pol = pol_of(civ);
    int used_purpose = 0;
    std::array<int, net::kMaxPlayers> owned{};
    hv_each([&](const HvRef& x) {
        void* v = x.v;
        if (!exists(v) || pol_of(v) != pc_pol)
            return;
        if (skg::readable(v, kVPurpose + 4) && F<int>(v, kVPurpose) != purpose)
            return;
        used_purpose++;
        if (x.h->owner < net::kMaxPlayers)
            owned[x.h->owner]++;
    });
    int total_slots = used_purpose + raw_slots_left;
    int buyer_owned = buyer < net::kMaxPlayers ? owned[buyer] : 0;
    std::vector<int> other_owned;
    other_owned.reserve(pls.size());
    for (const auto& pl : pls) {
        if (pl.id != buyer && pl.id < net::kMaxPlayers)
            other_owned.push_back(owned[pl.id]);
    }
    return civlogic::reserved_vehicle_slots_for_others(total_slots, (int)pls.size(), buyer_owned, other_owned);
}


// BUG-0186 probe (coop.civ pushprobe, tests): who moves a mirror on the guest. The vehicles' spatial
// vtable slots SetPosition (0x38) and Teleport (0x44) are pointed here; a call on a mirror that moves
// it more than 2 m, from the game (not guest_tick), is logged with its return address.
using SpSetPos_t = void(__thiscall*)(void*, const float*);
using SpTeleport_t = void(__thiscall*)(void*, const float*, const float*);
static SpSetPos_t g_probe_setpos;
static SpTeleport_t g_probe_tp;
static uintptr_t* g_probe_vt;
static void probe_note(void* sp, const float* p, const char* what, void* ret)
{
    if (g_applying || !p || g_n.probe_hits >= 40)
        return;
    void* v = (uint8_t*)sp - kVSpatial;
    GvRef it = gv_of(v);
    if (!it)
        return;
    net::Vec3 cur = veh_pos(v), to{p[0], p[1], p[2]};
    if (net::dist(cur, to) < 2.f)
        return;
    g_n.probe_hits++;
    H->log(M, SK_WARN, "civ: probe: %s of mirror #%u by %p: (%.1f %.1f %.1f) -> (%.1f %.1f %.1f)", what,
           (unsigned)it.id, ret, cur.x, cur.y, cur.z, to.x, to.y, to.z);
}
static void __fastcall probe_setpos(void* sp, void*, const float* p)
{
    probe_note(sp, p, "SetPosition", __builtin_return_address(0));
    g_probe_setpos(sp, p);
}
static void __fastcall probe_tp(void* sp, void*, const float* p, const float* q)
{
    probe_note(sp, p, "Teleport", __builtin_return_address(0));
    g_probe_tp(sp, p, q);
}
std::string push_probe()
{
    if (g_probe_vt)
        return "probe on";
    void* v = nullptr;
    gv_each([&](const GvRef& x) {
        if (!v && gv_ok(x))
            v = x.v;
    });
    if (!v)
        return "no mirror";
    uintptr_t* vt = *(uintptr_t**)((uint8_t*)v + kVSpatial);
    DWORD old;
    if (!VirtualProtect(vt + 0x38 / 4, 0x10, PAGE_READWRITE, &old))
        return "no access";
    g_probe_setpos = (SpSetPos_t)vt[0x38 / 4];
    g_probe_tp = (SpTeleport_t)vt[0x44 / 4];
    vt[0x38 / 4] = (uintptr_t)&probe_setpos;
    vt[0x44 / 4] = (uintptr_t)&probe_tp;
    VirtualProtect(vt + 0x38 / 4, 0x10, old, &old);
    g_probe_vt = vt;
    char b[96];
    snprintf(b, sizeof b, "probe on vtable %p", (void*)vt);
    return b;
}
void boost_tick(double now);
// a vehicle given away (or taken by a capture) stays selected on the giver's screen and its orders
// went to the game directly on the host: only the owner keeps a vehicle selected
void drop_foreign_selection()
{
    uint8_t me = C.sess->my_id();
    for (void* v : all_vehicles())
        if (F<uint8_t>(v, kVSelected)) {
            uint8_t o = owner_of_vehicle(v);
            if (o != 0xFF && o != me) {
                thiscall<int>(a_SetSelected, (uint8_t*)v + kVSpatial, 0);
                g_n.unselected++;
            }
        }
}

// The host's world stands still while one of its cinematics plays (a captured city's caption waits
// for OK): everybody is told why the vehicles stopped
static bool g_movie;
bool movie_playing()
{
    void* cm = a_CinematicMgr ? skg::cdecl_call<void*>(a_CinematicMgr) : nullptr;
    return cm && F<uint32_t>(cm, 0x2C) != 0;
}
// BUG-0187: with guests in the session the host's caption closes itself after kCaptionWait seconds
// (the game's EndCinematic, as Enter does), so a host who is away does not stop everybody's game.
// `coop.civ fix caption 0`: the old wait for the host's OK (tests).
bool g_fix_caption = true;
COOP_FIX("civ.caption", "BUG-0187", g_fix_caption, "civ: the host's capture caption closes itself when guests wait");
double g_caption_wait = 8.0, g_movie_since;
// BUG-0224: only a cinematic that a capture started is ended. Before, every cinematic of the host
// in Civ (a city purchase, the camera when a city appears, superweapons) was cut after 8 s. A
// capture (h_Capture, host, any nation) arms; the 8 s count from the arm time while a cinematic
// plays (a purchase chain may never drop +0x2C between its cinematic and the caption). Disarmed
// when the cinematic ends after it was seen, when no cinematic came within kArmWindow, after an
// end, and at a session end or world change. Accepted: a capture during another long cinematic
// ends that one (the caption is queued behind it and everybody waits anyway).
constexpr double kArmWindow = 3.0;
double g_caption_armed;  // time of the last capture, 0 = not armed
static bool g_armed_seen;       // a cinematic played since the arm
void caption_arm()
{
    g_caption_armed = H->time_seconds();
    g_armed_seen = false;
    g_n.caption_arms++;
}
void caption_disarm()
{
    g_caption_armed = 0;
    g_armed_seen = false;
}
static void movie_tick()
{
    bool on = movie_playing();
    double now = H->time_seconds();
    if (g_caption_armed > 0) {
        if (on)
            g_armed_seen = true;
        else if (g_armed_seen || now - g_caption_armed > kArmWindow)
            caption_disarm(); // the caption ended, or the capture showed none
    }
    double since = g_caption_armed > 0 && g_movie_since > 0 ? g_caption_armed : -1;
    if (on && g_movie && g_fix_caption && since > 0 && now - since > g_caption_wait &&
        C.sess->players().size() >= 2) {
        g_movie_since = -1; // once per cinematic
        caption_disarm();
        H->run_outside_frame(
            [](void*) {
                uintptr_t end = H->sym("SporeCoop::cCinematicManager_EndCinematic");
                void* cm = a_CinematicMgr ? skg::cdecl_call<void*>(a_CinematicMgr) : nullptr;
                if (!end || !cm || !F<uint32_t>(cm, 0x2C) || game::mode_id() != modes::kCiv)
                    return;
                thiscall<void>(end, cm);
                g_n.captions_closed++;
                if (C.notice && !civ_rivals::active())
                    C.notice(i18n::tr("the caption closed by itself: the world goes on"));
            },
            nullptr);
    }
    if (on == g_movie)
        return;
    g_movie = on;
    g_movie_since = on ? now : 0;
    if (on && C.notice && !civ_rivals::active()) {
        char b[256];
        std::string who = C.sess->name_of(C.sess->my_id());
        if (g_fix_caption && g_caption_armed > 0 && C.sess->players().size() >= 2)
            snprintf(b, sizeof b, i18n::tr("%s watches a cinematic: the world waits for the OK (or %d s)"),
                     who.c_str(), (int)g_caption_wait);
        else
            snprintf(b, sizeof b, i18n::tr("%s watches a cinematic: the world waits for the OK"), who.c_str());
        C.notice(b);
    }
}

// BUG-0493 / BUG-1783 (CIV-14): a guest's building for the city the host's own planner edits (a shared capital)
// is built when that planner closes; stored with LiveRef + stage_epoch and purged on kPlayerLeave.
std::vector<HeldBuild> g_held_builds; // kept for civ_internal.h linkage; active entries live in g_held_builds_safe
struct HeldBuildSafe {
    uint8_t from = 0;
    game::LiveRef city_ref{};
    uint32_t epoch = 0;
    uint32_t noun = 0;
    net::Vec3 pos{};
    float paid = 0.0f;
};
static std::vector<HeldBuildSafe> g_held_builds_safe;
void clear_held_builds()
{
    g_held_builds.clear();
    g_held_builds_safe.clear();
}
size_t held_builds_count() { return g_held_builds_safe.size(); }
PLAYER_STATE("civ.held_builds",
             [](uint8_t id) {
                 std::erase_if(g_held_builds_safe, [id](const HeldBuildSafe& h) { return h.from == id; });
             },
             [](uint8_t id) -> size_t {
                 size_t n = 0;
                 for (const auto& h : g_held_builds_safe)
                     n += (h.from == id);
                 return n;
             });
// BUG-0807: "the money is gone and the building disappears". A guest pays a building in its own planner (the shared
// money), and the host builds the same one (CMD_BUILD). When the host's game cannot build it (no free slot left: the
// host's own building took it in the same moment; the city is another player's now; its model is missing here), the
// host only counted a rejected command, the guest's reconcile then demolished the guest's building as an extra one and
// the price stayed paid. Now the guest sends what it paid (a float after the place; an older guest sends nothing) and
// the host gives that back to the shared money (at most kRefundMax) and tells the guest why.
// BUG-0807: refund a guest's building when the host's game cannot build it, with a notice.
float g_build_refunded;
float g_build_fail_cost = 0.0f; // BUG-2015: authoritative native cost of the last failed build_in_city
static void refund_build(uint8_t from, float paid, const char* why);
const char* g_build_fail = ""; // why the last build_in_city failed

static int city_bld_slot_count(void* city)
{
    if (!city || !skg::readable((const uint8_t*)city + kCitySlots, 8))
        return 0;
    uint8_t* sb = F<uint8_t*>(city, kCitySlots);
    uint8_t* se = F<uint8_t*>(city, kCitySlots + 4);
    if (!sb || se <= sb || (se - sb) > 64 * 0x18)
        return 0;
    return std::min(32, (int)((se - sb) / 0x18));
}
// BUG-0602 diagnostics: the layout slot a building is in (-1: none) and the distance from p to the nearest slot
int slot_of(void* city, void* b, const net::Vec3& p, float* nearest, void** occ)
{
    uint8_t* sb = F<uint8_t*>(city, kCitySlots);
    uint8_t* se = F<uint8_t*>(city, kCitySlots + 4);
    int in = -1;
    float best = 3.4e38f;
    for (int k = 0; sb && sb + (k + 1) * 0x18 <= se && k < 64; k++) {
        uint8_t* sl = sb + k * 0x18;
        if (F<void*>(sl, 4) == b)
            in = k;
        net::Vec3 q{F<float>(sl, 0xC), F<float>(sl, 0x10), F<float>(sl, 0x14)};
        float d = net::dist(p, q);
        if (d < best) {
            best = d;
            if (occ)
                *occ = F<void*>(sl, 4);
        }
    }
    if (nearest)
        *nearest = best;
    return in;
}
static std::unordered_set<void*> g_host_offslot_seen;
void clear_host_offslot_seen() { g_host_offslot_seen.clear(); }
void* build_in_city(void* city, uint32_t noun, const net::Vec3& pos, bool pay);
// BUG-0602: a building the host's game has off the layout slot this game gives it (SnapBuildingToSlot takes the
// free slot nearest the host's spot, 8-9 m away in campaign_space): the reconciliation found no building within
// 4 m of the host's, destroyed this one and built it again, hundreds of times (buildings_fixed=+281/-281), and the
// building stood elsewhere in the guest's game. A guest's building made for the host's stands where the host's
// stands (its slot kept: the city's lists and the planner's slot stay the game's).
void to_host_spot(void* b, const net::Vec3& p)
{
    net::Vec3 bp{};
    if (!b || !game::object_position(b, bp) || net::dist(bp, p) <= 1.f)
        return;
    float q[3] = {p.x, p.y, p.z};
    vcall<void>((uint8_t*)b + 0x34, 0x38 / 4, (const float*)q); // spatial SetPosition, as build_in_city does
    // its layout slot goes with it (cLayoutSlot +0xC), so the slot nearest the building stays its own (the
    // planner picks a building by that, BUG-0491) and a later snap finds the host's spot
    for (void* c : g_host_cities) {
        uint8_t* sb = c ? F<uint8_t*>(c, kCitySlots) : nullptr;
        uint8_t* se = c ? F<uint8_t*>(c, kCitySlots + 4) : nullptr;
        for (int k = 0; sb && sb + (k + 1) * 0x18 <= se && k < 64; k++)
            if (F<void*>(sb + k * 0x18, 4) == b) {
                F<float>(sb + k * 0x18, 0xC) = p.x;
                F<float>(sb + k * 0x18, 0x10) = p.y;
                F<float>(sb + k * 0x18, 0x14) = p.z;
            }
    }
    g_n.bfix_moved++;
}

// ---- BUG-0529: the hit points of a city's buildings ----
// The snapshot's building rows (one city per cycle) carry noun, place and the ruined flag: a guest got the
// host's ruins, never the hit points of a building that still stands, so a city the host's vehicles hit stood
// whole on the guest until a building fell. The host now sends the hit points of the same city's buildings
// (MSG_CIV_STATE chunk 0xFD, chunks 0: an older guest drops it) when they changed and every 3 s; the guest
// lowers a building's hit points with the game's combatant damage (no attacker: its own damage look, no
// capture or alarm) and raises them (the host's repair) by setting them.
constexpr uint32_t kCityHallNoun = 0x18EA1EB;
std::unordered_map<void*, std::pair<uint32_t, double>> g_hp_sent; // host: city -> hash of the hit points, when
static bool hp_building(void* bl)
{
    uint32_t n = game::noun_id(bl);
    return type_for_noun(n) || n == kCityHallNoun;
}
static int16_t pack_quat_comp(float v)
{
    if (!std::isfinite(v))
        return 0;
    float c = std::max(-1.0f, std::min(1.0f, v));
    return (int16_t)std::lround(c * 32767.0f);
}
static void host_send_building_hp(size_t ci, void* city, double now)
{
    std::vector<void*> blds;
    for (void* bl : vec_of((uint8_t*)city + kCityBuildings))
        if (hp_building(bl) && blds.size() < 40)
            blds.push_back(bl);
    std::vector<std::array<int16_t, 4>> rots(blds.size(), {0, 0, 0, 0});
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < blds.size(); i++) {
        void* bl = blds[i];
        h = (h ^ (uint32_t)(int)std::lround(F<float>(bl, kBuildingState + 4))) * 16777619u;
        if (skg::readable(bl, kVRot + 16)) {
            auto& q = F<float[4]>(bl, kVRot);
            civ_rivals_logic::Quat4 rq{q[0], q[1], q[2], q[3]};
            if (civ_rivals_logic::finite_quat(rq)) {
                float norm = std::sqrt(rq.x * rq.x + rq.y * rq.y + rq.z * rq.z + rq.w * rq.w);
                if (norm > 1e-4f) {
                    float s = (rq.w < 0.0f) ? (-1.0f / norm) : (1.0f / norm);
                    rots[i] = {pack_quat_comp(rq.x * s), pack_quat_comp(rq.y * s), pack_quat_comp(rq.z * s),
                               pack_quat_comp(rq.w * s)};
                    h = (h ^ (uint32_t)(uint16_t)rots[i][0] ^ ((uint32_t)(uint16_t)rots[i][1] << 16)) * 16777619u;
                    h = (h ^ (uint32_t)(uint16_t)rots[i][2] ^ ((uint32_t)(uint16_t)rots[i][3] << 16)) * 16777619u;
                }
            }
        }
    }
    auto& last = g_hp_sent[city];
    if (last.first == h && now - last.second < 3.0)
        return;
    last = {h, now};
    wire::civ::BuildingHpChunk chunk;
    chunk.city_idx = (uint8_t)ci;
    chunk.rows.reserve(blds.size());
    for (void* bl : blds) {
        net::Vec3 bp;
        game::object_position(bl, bp);
        chunk.rows.push_back({game::noun_id(bl), bp, F<float>(bl, kBuildingState + 4)});
    }
    // BUG-1782 (CIV-07): optional backward-compatible building orientation tail (ROT1 + n * 4 * i16)
    if (!blds.empty() && 6 + blds.size() * 20 + 4 + blds.size() * 8 <= g_chunk_budget) {
        chunk.has_rots = true;
        chunk.rots = rots;
    }
    net::Writer w;
    chunk.write(w);
    for (auto& pl : C.sess->players())
        if (pl.id != 0)
            C.sess->send_unreliable_to(pl.id, net::MSG_CIV_STATE, w);
    g_n.hp_tx++;
}

void together_note_build_settled(uint8_t from, float built_cost, float sell_refund, float failed_want = 0.0f);
void together_request_build_refund(uint8_t from, float want, const char* why);
void sync_shared_spend_pool(double now);

static void refund_build(uint8_t from, float paid, const char* why)
{
    if (!C.sess || from == C.sess->my_id() || civ_rivals::active())
        return;
    together_request_build_refund(from, paid, why);
}

// NET-3 (BUG-1499): the save opened the world's store itself: its claims are read and matched now and follow the
// owners of this moment (as the next ticks would), so this save writes them
static void claims_opened()
{
    if (!active() || !is_host() || game::mode_id() != modes::kCiv)
        return;
    claims_tick();
    if (g_fix_owners_kept)
        claims_refresh();
}

static double g_last_kin_send = 0.0;
static uint16_t g_kin_tx_seq = 0;

// BUG-0438: 20 Hz kinematics stream for moving vehicles (chunk kVehKinChunk 0xF8, chunks 0), sent only to civ 1.3+ peers.
static void host_send_veh_kin(double now)
{
    if (!g_veh_burst_fix || !C.sess)
        return;
    if (!net::state_due(now, g_last_kin_send, 0.f, 0.f, civlogic::kVehKinPeriod))
        return;
    std::vector<uint8_t> peers;
    for (auto& pl : C.sess->players()) {
        if (pl.id == 0)
            continue;
        bool has = false;
        std::vector<net::FamilyRev> fam;
        if (C.sess->peer_families(pl.id, has, fam) &&
            net::compat::has_minor(fam, has, (uint8_t)net::Family::civ, 1, 3))
            peers.push_back(pl.id);
    }
    if (peers.empty())
        return;
    struct KinRow {
        uint16_t id;
        net::Vec3 pos;
        net::Quat rot;
        net::Vec3 vel;
        float top;
    };
    std::vector<KinRow> rows;
    auto vehicles = all_vehicles();
    for (void* v : vehicles) {
        HvRef x = hv_find(v);
        if (!x || F<uint8_t>(v, kVDead))
            continue;
        HV& hv = *x.h;
        net::Vec3 p = veh_pos(v);
        float top = F<float>(v, 0x218);
        if (!std::isfinite(top) || top < 0.f || top > 10000.f)
            top = 0.f;
        float loco[3] = {F<float>(v, kVVel), F<float>(v, kVVel + 4), F<float>(v, kVVel + 8)};
        float pf[3] = {p.x, p.y, p.z};
        float prev[3] = {hv.prev_pos.x, hv.prev_pos.y, hv.prev_pos.z};
        float vf[3] = {};
        civlogic::veh_vel_pick(loco, pf, prev, hv.have_prev, now - hv.prev_t, 2.f * top + 10.f, vf);
        hv.prev_pos = p;
        hv.prev_t = now;
        hv.have_prev = true;
        float sp2 = vf[0] * vf[0] + vf[1] * vf[1] + vf[2] * vf[2];
        if (sp2 > 0.09f)
            hv.last_moving_at = now;
        float lp[3] = {hv.last_kin_pos.x, hv.last_kin_pos.y, hv.last_kin_pos.z};
        if (!civlogic::veh_kin_send(vf, pf, lp, hv.have_kin, now, hv.last_moving_at))
            continue;
        hv.last_kin_pos = p;
        hv.have_kin = true;
        rows.push_back({x.id, p, veh_rot(v), {vf[0], vf[1], vf[2]}, top});
    }
    if (rows.empty())
        return;
    const uint32_t ms = net::now_ms();
    constexpr size_t kMaxPerKin = 24; // 9 + 24 * 46 = 1113 <= kMaxPacket
    for (size_t off = 0; off < rows.size(); off += kMaxPerKin) {
        size_t cnt = std::min(kMaxPerKin, rows.size() - off);
        g_kin_tx_seq++;
        wire::civ::VehKinChunk chunk;
        chunk.seq = g_kin_tx_seq;
        chunk.time_ms = ms;
        chunk.rows.reserve(cnt);
        for (size_t i = off; i < off + cnt; i++) {
            const KinRow& r = rows[i];
            chunk.rows.push_back({r.id, r.pos, r.rot, r.vel, r.top});
        }
        net::Writer w;
        chunk.write(w);
        for (uint8_t pid : peers)
            C.sess->send_unreliable_to(pid, net::MSG_CIV_STATE, w);
        g_n.kin_tx++;
    }
}

// B7.3: newly bought vehicles (CMD_BUY -> hv_add) may not enter all_vehicles() until a tick or two later.
// Track a 5 s birth grace window so g_hvr.sweep does not drop them before they appear in the world list and
// let the nearest_player_city() fallback reassign a guest's brand-new vehicle to Host (owner 0 on kShared capital).
struct HvBirth {
    void* v = nullptr;
    uint32_t serial = 0;
    double born_at = 0.0;
};
static std::unordered_map<uint16_t, HvBirth> g_hv_born;
LIFECYCLE_STATE("civ.hv_birth", lifecycle::kSession | lifecycle::kWorld, nullptr, [] { g_hv_born.clear(); },
                []() -> size_t { return g_hv_born.size(); });

// BUG-2043: Host -> Guest spice geyser 5s capture bar & hostile derrick takeover progress sync.
static std::unordered_map<void*, uint32_t> g_host_node_cap_hashes;
static double g_last_node_cap_send = -100.0;
LIFECYCLE_STATE(
    "civ.host_node_captures", lifecycle::kSession | lifecycle::kWorld, nullptr,
    [] {
        g_host_node_cap_hashes.clear();
        g_last_node_cap_send = -100.0;
    },
    []() -> size_t { return g_host_node_cap_hashes.size(); });

static uint32_t hash_geyser_capture_row(const civlogic::GeyserCaptureRow& r)
{
    uint32_t h = 2166136261u;
    auto mix = [&](uint32_t v) {
        h ^= v;
        h *= 16777619u;
    };
    mix(r.claiming_active);
    mix(r.claiming_pol);
    mix(r.claiming_veh_id);
    mix((uint32_t)(r.elapsed_ms / 200u));
    for (int k = 0; k < 3; k++) {
        mix(r.hostile_pol[k]);
        mix((uint32_t)(civlogic::clamp_hostile_progress(r.hostile_prog[k]) * 100.0f));
    }
    return h;
}

void host_send_node_captures(double now)
{
    if (!g_fix_geyser_capture_ui || !C.sess || !is_host() || now - g_last_node_cap_send < 0.12)
        return;
    struct NodeScan {
        std::vector<std::pair<void*, net::Vec3>> nodes;
    } scan;
    game::for_each_live_object(
        [](void* o, uint32_t n, void* u) {
            net::Vec3 p{};
            if (n == kNodeNoun && game::object_position(o, p))
                ((NodeScan*)u)->nodes.push_back({o, p});
            return true;
        },
        &scan);
    std::vector<civlogic::GeyserCaptureRow> active_rows;
    std::vector<civlogic::GeyserCaptureRow> cancel_rows;
    std::unordered_set<void*> live_seen;
    uint8_t idx = 0;
    for (const auto& [node, pos] : scan.nodes) {
        live_seen.insert(node);
        if (!skg::readable(node, 0x230)) {
            idx++;
            continue;
        }
        civlogic::GeyserCaptureRow row{};
        row.node_idx = idx++;
        row.x = pos.x;
        row.y = pos.y;
        row.z = pos.z;
        uint32_t state = F<uint32_t>(node, 0x1EC);
        if (state == 1u) {
            row.claiming_active = 1;
            row.claiming_pol = F<uint32_t>(node, 0x214);
            void* cveh = F<void*>(node, 0x1E0);
            if (cveh) {
                HvRef hv = hv_find(cveh);
                if (hv)
                    row.claiming_veh_id = hv.id;
            }
            uint8_t running = F<uint8_t>(node, 0x208);
            uint32_t clock_fn = F<uint32_t>(node, 0x20C);
            uint64_t accum = F<uint64_t>(node, 0x1F8);
            uint64_t start_t = F<uint64_t>(node, 0x200);
            uint64_t el = accum;
            if (running && clock_fn) {
                uint64_t now_t = skg::cdecl_call<uint64_t>((uintptr_t)clock_fn);
                if (now_t >= start_t)
                    el += (now_t - start_t);
            }
            row.elapsed_ms = civlogic::clamp_geyser_elapsed_ms(el > 65535u ? 65535u : (uint32_t)el);
        }
        for (int k = 0; k < 3; k++) {
            float prog = civlogic::clamp_hostile_progress(F<float>(node, 0x224 + (size_t)k * 4));
            row.hostile_prog[k] = prog;
            row.hostile_pol[k] = prog > 0.0f ? F<uint32_t>(node, 0x218 + (size_t)k * 4) : 0xFFFFFFFFu;
        }
        bool active_now = civlogic::geyser_capture_row_active(row);
        auto it = g_host_node_cap_hashes.find(node);
        if (active_now) {
            uint32_t h = hash_geyser_capture_row(row);
            if (it == g_host_node_cap_hashes.end() || it->second != h || now - g_last_node_cap_send >= 0.45) {
                g_host_node_cap_hashes[node] = h;
                if (active_rows.size() < 20)
                    active_rows.push_back(row);
            }
        } else if (it != g_host_node_cap_hashes.end()) {
            g_host_node_cap_hashes.erase(it);
            if (cancel_rows.size() < 20)
                cancel_rows.push_back(row); // Send final inactive row reliably so Guest cancels beam/bar cleanly
        }
    }
    for (auto it = g_host_node_cap_hashes.begin(); it != g_host_node_cap_hashes.end();) {
        if (!live_seen.count(it->first))
            it = g_host_node_cap_hashes.erase(it);
        else
            ++it;
    }
    if (active_rows.empty() && cancel_rows.empty())
        return;
    g_last_node_cap_send = now;
    auto send_rows = [&](const std::vector<civlogic::GeyserCaptureRow>& batch, bool reliable) {
        if (batch.empty())
            return;
        wire::civ::NodeCaptureChunk chunk;
        chunk.rows.reserve(batch.size());
        for (const auto& row : batch) {
            wire::civ::NodeCaptureRow wr;
            wr.node_idx = row.node_idx;
            wr.pos = {row.x, row.y, row.z};
            wr.claiming_active = row.claiming_active;
            wr.claiming_pol = row.claiming_pol;
            wr.claiming_veh_id = row.claiming_veh_id;
            wr.elapsed_ms = row.elapsed_ms;
            for (int k = 0; k < 3; k++) {
                wr.hostile_pol[k] = row.hostile_pol[k];
                wr.hostile_prog[k] = row.hostile_prog[k];
            }
            chunk.rows.push_back(wr);
        }
        net::Writer w;
        chunk.write(w);
        for (auto& pl : C.sess->players())
            if (pl.id != 0) {
                if (reliable)
                    C.sess->send_reliable_to(pl.id, net::MSG_CIV_STATE, w);
                else
                    C.sess->send_unreliable_to(pl.id, net::MSG_CIV_STATE, w);
            }
    };
    send_rows(active_rows, false);
    send_rows(cancel_rows, true);
}

// BUG-2044: Host -> Guest vehicle roster order status badges & under-attack amber pulse (kVehRosterChunk 0xF2).
static uint32_t g_host_veh_roster_hash = 0;
static double g_last_veh_roster_send = -100.0;
LIFECYCLE_STATE(
    "civ.host_veh_roster", lifecycle::kSession | lifecycle::kWorld, nullptr,
    [] {
        g_host_veh_roster_hash = 0;
        g_last_veh_roster_send = -100.0;
    },
    []() -> size_t { return g_host_veh_roster_hash ? 1u : 0u; });

void host_send_veh_roster_status(double now)
{
    if (!g_fix_roster_order_badges || !C.sess || !is_host() || now - g_last_veh_roster_send < 0.15)
        return;
    std::vector<std::pair<uint16_t, uint8_t>> rows;
    auto vehicles = all_vehicles();
    rows.reserve(vehicles.size());
    uint32_t h = 2166136261u;
    for (void* v : vehicles) {
        HvRef x = hv_find(v);
        if (!x || !skg::readable(v, kVDead + 1) || F<uint8_t>(v, kVDead))
            continue;
        int otype = 0;
        if (skg::readable(v, kVOrders + 8)) {
            uint8_t* ob = F<uint8_t*>(v, kVOrders);
            uint8_t* oe = F<uint8_t*>(v, kVOrders + 4);
            if (ob && oe > ob && skg::readable(ob, 0x14))
                otype = *(int*)(ob + 0x10);
        }
        bool alert = F<uint8_t>(v, kVUnderAttack) != 0;
        uint8_t packed = civlogic::pack_veh_roster_status(otype, alert);
        rows.push_back({x.id, packed});
        h = (h ^ ((uint32_t)x.id << 8 | packed)) * 16777619u;
        if (rows.size() >= 240)
            break;
    }
    if (rows.empty())
        return;
    if (h == g_host_veh_roster_hash && now - g_last_veh_roster_send < 1.5)
        return;
    g_host_veh_roster_hash = h;
    g_last_veh_roster_send = now;
    net::Writer w;
    wire::civ::VehRosterChunk{std::move(rows)}.write(w);
    for (auto& pl : C.sess->players())
        if (pl.id != 0)
            C.sess->send_unreliable_to(pl.id, net::MSG_CIV_STATE, w);
}

void host_tick(double now)
{
    sync_shared_spend_pool(now);
    if (!g_held_builds_safe.empty() && !planner_city()) {
        auto held = std::move(g_held_builds_safe);
        g_held_builds_safe.clear();
        uint32_t cur_epoch = game::stage_epoch(modes::kCiv);
        for (auto& h : held) {
            void* live_city = (h.epoch == cur_epoch) ? game::live(h.city_ref) : nullptr;
            bool listed = live_city && city_listed(live_city);
            void* b = nullptr;
            if (listed) {
                uint8_t co = owner_of_city(live_city);
                if (co == h.from || co == kShared) {
                    g_build_from = h.from;
                    b = build_in_city(live_city, h.noun, h.pos, false);
                    g_build_from = -1;
                }
            }
            if (b) {
                float native_pr = vcall<float>(b, 0x5C / 4);
                together_note_build_settled(h.from, civ_rivals_logic::authoritative_building_price(native_pr, h.paid),
                                            0.0f);
            } else if (listed && type_for_noun(h.noun) != 0) {
                float cap = civ_rivals_logic::catalog_max_building_cost(h.noun);
                if (g_build_fail_cost > 0.f)
                    cap = std::min(cap, g_build_fail_cost);
                float safe_paid = (city_bld_slot_count(live_city) > 0 && std::isfinite(h.paid) && h.paid > 0.f)
                                      ? std::min(h.paid, cap)
                                      : 0.f;
                if (safe_paid > 0.f)
                    refund_build(h.from, safe_paid, g_build_fail); // BUG-0807 / BUG-1724 / BUG-2015
            }
        }
    }
    trade_tick(now);
    boost_tick(now);
    movie_tick();
    host_send_shots(now); // BUG-0477
    host_send_tribes(now); // BUG-0539
    influence_host_tick(now); // BUG-1285, BUG-1287
    ff_host_tick(now); // BUG-0899
    host_send_veh_kin(now); // BUG-0438: 20 Hz moving-vehicle kinematics
    if (g_veh_burst_fix) {
        if (!net::state_due(now, g_last_send, 0.f, 0.f, 0.1))
            return;
    } else {
        if (now - g_last_send < 0.1)
            return;
        g_last_send = now;
    }
    drop_foreign_selection();
    std::vector<uint8_t> players;
    for (auto& p : C.sess->players())
        players.push_back(p.id);
    std::sort(players.begin(), players.end());
    bool roster_changed = players != g_split_for;
    claims_tick(); // E1 (BUG-1153)
    host_assign_cities(players);
    if (g_fix_owners_kept && !civ_rivals::active() && now - g_kept_at > 2.0) { // BUG-0950: the owners of this world, by position and name
        g_kept_at = now;
        claims_refresh(); // E1 (BUG-1153)
        if (void* pc = player_civ()) {
            if (g_kept_key.empty())
                g_kept_key = world::current_game_key();
            std::vector<KeptCity> v;
            for (void* c : vec_of((uint8_t*)pc + kCivCities)) {
                auto it = g_city_owner.find(c);
                if (it == g_city_owner.end() || it->second == 0xFF)
                    continue;
                v.push_back({city_pos(c), it->second == kShared ? std::string() : C.sess->name_of(it->second),
                             g_city_gifted.count(c) > 0, g_city_captured.count(c) > 0});
                if (it->second != kShared && v.back().owner.empty())
                    v.pop_back(); // a player without a name: not kept
            }
            if (!g_kept_key.empty() && !v.empty()) {
                g_kept_cities[g_kept_key] = std::move(v);
                g_n.kept_saved++;
            }
        }
    }
    // BUG-0031: the vehicles of a player who left go to the owner of the nearest player city (the
    // cities were split anew just now); before, nobody could order them, they took slots of the
    // vehicle cap and the next joiner under the reused id inherited them
    // BUG-0223: the game's vehicle list first, then the table pruned against it (alive check before
    // the pol read), then the orphan loop over vehicles that still exist: before, both read the memory
    // of vehicles that may have been freed since the last tick
    void* pc = player_civ();
    uint32_t ppol = pc ? pol_of(pc) : 0;
    g_host_cities = all_cities();
    auto vehicles = all_vehicles();
    std::unordered_set<void*> alive(vehicles.begin(), vehicles.end());
    // C1 (BUG-1140): the table pass is the registry's sweep: an entry whose vehicle left the game's list, or whose
    // address holds a vehicle of another world or nation (BUG-0059) or another vehicle of the same nation
    // (BUG-0951: another serial), is not seen and goes (no game call: the host's game owns its vehicles).
    // B7.3: keep newly bought vehicles (CMD_BUY -> hv_add) for up to 5 s while they wait to appear in all_vehicles().
    constexpr double kHvBirthGrace = 5.0;
    g_hvr.sweep(
        [&](uint16_t id) {
            auto* e = g_hvr.find(id);
            void* v = e ? e->ref.p : nullptr;
            if (!v) {
                g_hv_born.erase(id);
                return false;
            }
            if (alive.count(v)) {
                g_hv_born.erase(id);
            } else {
                auto bit = g_hv_born.find(id);
                bool grace = bit != g_hv_born.end() && bit->second.v == v && bit->second.serial == e->ref.serial &&
                             now - bit->second.born_at <= kHvBirthGrace && skg::readable(v, kVDead + 1) &&
                             !F<uint8_t>(v, 0x21) && !F<uint8_t>(v, kVDead);
                if (!grace) {
                    if (bit != g_hv_born.end())
                        g_hv_born.erase(bit);
                    return false;
                }
            }
            if (pol_of(v) != e->data.pol) {
                g_hv_born.erase(id);
                return false;
            }
            if (g_veh_lifetime_fix && e->ref.serial && game::object_serial(v) != e->ref.serial) {
                g_hv_born.erase(id);
                g_n.veh_stale++; // BUG-0951: another vehicle of the same nation at the address: a new id and owner
                return false;
            }
            return true;
        },
        [](auto&, bool) { return mirror::Unseen::Remove; }, [](auto&, bool) {});
    for (auto it = g_hv_born.begin(); it != g_hv_born.end();)
        it = (!g_hvr.has(it->first) || now - it->second.born_at > kHvBirthGrace) ? g_hv_born.erase(it) : std::next(it);
    if (roster_changed && g_store_fix) // E1 (BUG-1153): a claimed vehicle goes to its player, or the host holds it
        hv_each([&](const HvRef& x) {
            if (auto it = g_veh_claim.find(x.v); it != g_veh_claim.end()) {
                uint8_t prev = x.h->owner;
                x.h->owner = claims::holder(it->second, present_id, C.sess->my_id());
                if (prev != x.h->owner && !civ_rivals::active())
                    sync_vehicle_roster_owner_change(x.v, prev, x.h->owner);
            }
        });
    if (roster_changed)
        hv_each([&](const HvRef& x) {
            HV& hv = *x.h;
            if (hv.owner >= civlogic::kNpc || civlogic::present(players, hv.owner))
                return;
            uint8_t nearest = 0, owner;
            nearest_player_city(veh_pos(x.v), &nearest);
            if (!civlogic::orphan_owner(hv.owner, players, nearest, owner))
                return;
            uint8_t prev = hv.owner;
            hv.owner = owner;
            if (prev != hv.owner && !civ_rivals::active())
                sync_vehicle_roster_owner_change(x.v, prev, hv.owner);
            g_n.orphans_given++;
        });
    for (void* v : vehicles) {
        if (civ_rivals::active()) {
            int rpid = civ_rivals::player_of_pol(pol_of(v));
            uint8_t owner = rpid >= 0 ? (uint8_t)rpid : civlogic::kNpc;
            if (HvRef ex = hv_find(v)) {
                ex.h->owner = owner;
            } else {
                hv_add(v, owner);
            }
            continue;
        }
        if (hv_find(v))
            continue;
        bool mine = pol_of(v) == ppol;
        uint8_t nearest = civlogic::kNpc; // (no player city: kept)
        if (mine && g_pending_owner < 0)
            nearest_player_city(veh_pos(v), &nearest); // built by that city
        uint8_t owner = civlogic::new_vehicle_owner(mine, g_pending_owner, nearest);
        hv_add(v, owner); // BUG-0154: never a live id, never 0
    }
    g_cycle++;
    host_send_roads(now); // BUG-0494
    // Chunks that fit one packet (kMaxPacket): a larger message is dropped by the connection for
    // good. Until 2026-10-23 chunk 0 carried every city and 24 vehicles (and later the spice nodes and
    // a city's buildings): ~1200 bytes with 9 cities and 24 vehicles, so with a grown planet the
    // guest got no cities, captures or the first 24 vehicles at all. The items are packed in order
    // (cities, spice nodes, one city's buildings, vehicles) into as many chunks as needed.
    // + u32 time (BUG-0122); a vehicle is 41 bytes + its f32 top speed in the tail after the time (BUG-0787)
    constexpr size_t kCityBytes = 25, kNodeBytes = 16, kVehBytes = 45, kHead = 14;
    const size_t kBudget = g_chunk_budget; // net::kMaxPacket - 48 (packet + message headers); tests: less
    std::vector<std::pair<net::Vec3, uint32_t>> nodes;
    if (g_cycle % 10 == 0)
        nodes = spice_nodes();
    // the buildings of one city per snapshot (all cities within a second): the guest reconciles
    // what the incremental messages missed (a capture clears the ruins, ...)
    size_t bci = g_host_cities.empty() ? 0xFF : g_cycle % g_host_cities.size();
    std::vector<void*> blds;
    if (bci != 0xFF)
        for (void* bl : vec_of((uint8_t*)g_host_cities[bci] + kCityBuildings))
            if (type_for_noun(game::noun_id(bl)) && blds.size() < 32) {
                blds.push_back(bl);
                // BUG-0602 diagnostics: a building of the host's city that stands off its layout slot
                net::Vec3 bp{};
                float nd = 0;
                if (game::object_position(bl, bp) && g_n.host_offslot_logged < 12 && !g_host_offslot_seen.count(bl)) {
                    int in = slot_of(g_host_cities[bci], bl, bp, &nd, nullptr);
                    if (in < 0 || nd > 2.f) {
                        g_host_offslot_seen.insert(bl);
                        g_n.host_offslot_logged++;
                        H->log(M, SK_INFO, "civ: BUG-0602: host building %08X of city %u at (%.1f %.1f %.1f): slot %d, nearest slot %.1f m",
                               game::noun_id(bl), (unsigned)bci, bp.x, bp.y, bp.z, in, nd);
                    }
                }
            }
    struct Chunk {
        size_t c0 = 0, c1 = 0, n0 = 0, n1 = 0, v0 = 0, v1 = 0, bytes = kHead;
        bool bld = false;
    };
    std::vector<Chunk> ch(1);
    auto place = [&](size_t sz) -> Chunk& {
        if (ch.back().bytes + sz > kBudget)
            ch.emplace_back();
        ch.back().bytes += sz;
        return ch.back();
    };
    size_t ncity = std::min<size_t>(g_host_cities.size(), 250);
    for (size_t i = 0; i < ncity; i++) {
        Chunk& c = place(kCityBytes);
        if (c.c1 == c.c0)
            c.c0 = i;
        c.c1 = i + 1;
    }
    for (size_t i = 0; i < nodes.size() && i < 250; i++) {
        Chunk& c = place(kNodeBytes);
        if (c.n1 == c.n0)
            c.n0 = i;
        c.n1 = i + 1;
    }
    if (bci != 0xFF)
        place(1 + 17 * blds.size()).bld = true;
    for (size_t i = 0; i < vehicles.size(); i++) {
        Chunk& c = place(kVehBytes);
        if (c.v1 == c.v0)
            c.v0 = i;
        c.v1 = i + 1;
    }
    g_n.last_chunks = (uint32_t)ch.size();
    for (size_t k = 0; k < ch.size() && k < 255; k++) {
        const Chunk& c = ch[k];
        wire::civ::StateChunk msg;
        msg.hdr = {g_cycle, (uint8_t)k, (uint8_t)ch.size()};
        msg.total_cities = (uint8_t)ncity;
        msg.city_start = (uint8_t)c.c0;
        msg.cities.reserve(c.c1 - c.c0);
        for (size_t i = c.c0; i < c.c1; i++) {
            void* city = g_host_cities[i];
            msg.cities.push_back({city_pos(city), pol_of(city), owner_of_city(city),
                                  F<float>(city, kCityCapture), F<uint32_t>(city, kCityCapture + 4)});
        }
        // spice nodes and who owns them (once a second): claims happen on the host only
        msg.nodes.reserve(c.n1 - c.n0);
        for (size_t i = c.n0; i < c.n1; i++)
            msg.nodes.push_back({nodes[i].first, nodes[i].second});
        msg.bld_city = c.bld ? (uint8_t)bci : 0xFF;
        if (c.bld) {
            msg.buildings.reserve(blds.size());
            for (void* bl : blds) {
                net::Vec3 bp;
                game::object_position(bl, bp);
                msg.buildings.push_back({game::noun_id(bl), bp, F<int>(bl, kBuildingState) == 2});
            }
        }
        msg.vehicles.reserve(c.v1 - c.v0);
        msg.top_speeds.reserve(c.v1 - c.v0);
        for (size_t i = c.v0; i < c.v1; i++) {
            void* v = vehicles[i];
            HvRef x = hv_find(v); // (every vehicle of the list is in the table after the pass above)
            const HV hv = x ? *x.h : HV{};
            const uint16_t vid = x ? x.id : 0;
            msg.vehicles.push_back({vid, hv.owner, pol_of(v), (uint8_t)F<int>(v, kVPurpose),
                                    (uint8_t)F<int>(v, kVLoco), veh_pos(v), veh_rot(v), F<float>(v, kVHp)});
            msg.top_speeds.push_back(F<float>(vehicles[i], 0x218));
        }
        msg.has_time = true;
        msg.time_ms = net::now_ms(); // BUG-0122: the host's time of the snapshot (velocity on the guest)
        // BUG-0787: the vehicles' top speeds (+0x218, the alarm boost included) after the time, in the same order
        msg.has_tops = !msg.vehicles.empty();
        net::Writer w;
        msg.write(w);
        g_n.max_chunk = std::max<uint32_t>(g_n.max_chunk, (uint32_t)w.size());
        for (auto& pl : C.sess->players())
            if (pl.id != 0)
                C.sess->send_unreliable_to(pl.id, net::MSG_CIV_STATE, w);
    }
    if (bci != 0xFF) {
        host_send_building_hp(bci, g_host_cities[bci], now); // BUG-0529
        host_send_turrets(bci, g_host_cities[bci], now);     // BUG-0484
    }
    // BUG-1726: sync every city's specialty (cCity + 0x540) via backward-compatible kSpecialtyChunk (0xF4, chunks=0)
    // so non-capital specialty conversions reach all Guests without altering MSG_CIV_STATE main chunk layout.
    {
        static uint32_t s_spec_hash = 0;
        static double s_spec_sent_at = -100.0;
        uint32_t sh = 2166136261u ^ (uint32_t)ncity;
        std::vector<uint8_t> specs(ncity, 0xFF);
        for (size_t i = 0; i < ncity; i++) {
            void* city = g_host_cities[i];
            if (city && skg::readable(city, kCitySpecialty + 4)) {
                int sp = F<int>(city, kCitySpecialty);
                if (sp >= 0 && sp <= 2)
                    specs[i] = (uint8_t)sp;
            }
            sh = (sh ^ specs[i]) * 16777619u;
        }
        if (ncity > 0 && (sh != s_spec_hash || now - s_spec_sent_at >= 3.0)) {
            s_spec_hash = sh;
            s_spec_sent_at = now;
            net::Writer sw;
            wire::civ::SpecialtyChunk{std::move(specs)}.write(sw);
            for (auto& pl : C.sess->players())
                if (pl.id != 0)
                    C.sess->send_unreliable_to(pl.id, net::MSG_CIV_STATE, sw);
        }
    }
    host_send_node_captures(now); // BUG-2043
    host_send_veh_roster_status(now); // BUG-2044
}

static const char* g_buy_fail = "";
void* host_buy(void* city, int loco)
{
    bool riv = civ_rivals::active();
    void* civ = (riv && city) ? F<void*>(city, kCityCiv) : player_civ();
    g_buy_fail = i18n::tr("no such city");
    if (!civ || !city)
        return nullptr;
    bool direct_guest = riv && civ != player_civ(); // BUG-1555: guest civ has mIsPlayer==0 on host (SpendMoney refills NPC budget)
    if (loco == 1 && !civ_rivals::city_is_coastal(city)) {
        g_buy_fail = i18n::tr("this city has no harbor");
        return nullptr;
    }
    int purpose = F<int>(city, kCitySpecialty);
    g_buy_fail = i18n::tr("no vehicle slot left");
    int raw_slots = 0;
    {
        callguard::Hold buy_hold(g_in_host_buy);
        raw_slots = thiscall<int>(a_SlotsLeft, civ, purpose);
    }
    if (raw_slots <= 0)
        return nullptr;
    // GD-59: enforce per-player vehicle slot floor floor(total_slots / players) in Together mode.
    if (!riv && C.sess && C.sess->players().size() > 1) {
        uint8_t buyer = g_pending_owner >= 0 ? (uint8_t)g_pending_owner : C.sess->my_id();
        int reserved = together_reserved_slots(civ, purpose, raw_slots, buyer);
        if (reserved > 0 && raw_slots <= reserved) {
            g_buy_fail = i18n::tr("vehicle slot reserved for another player");
            return nullptr;
        }
    }
    float cost = thiscall<float>(a_VehicleCost, civ, purpose, loco);
    civ_wallet::PayAs pay(riv ? -1 : g_pending_owner); // BUG-1468: Together own-money; Rivals uses the player's own cCivilization
    g_buy_fail = (riv || pay.paying()) ? i18n::tr("not enough money of your own")
                                       : i18n::tr("not enough money");
    float avail = direct_guest ? civ_rivals::civ_money(civ) : thiscall<float>(a_GetMoney, civ);
    if (!civlogic::can_pay(avail, cost))
        return nullptr;
    // Losing the fourth city need not reset the nation's level or its Air key.
    if (loco == 2 && !civ_rivals::civ_air_unlocked(civ)) {
        g_buy_fail = i18n::tr("air vehicles unlock at 4 cities");
        return nullptr;
    }
    g_buy_fail = i18n::tr("the city cannot build it");
    uint32_t* key = thiscall<uint32_t*>(a_DesignKey, civ, skg::cdecl_call<int>(a_DesignId, purpose, loco));
    if (!skg::readable(key, 12) || !civ_rivals_logic::vehicle_design_available(loco, key))
        return nullptr;
    void* v = thiscall<void*>(a_SpawnVehicle, city, purpose, loco, key[0], key[1], key[2], 0);
    if (!v)
        return nullptr;
    thiscall<int>(a_PushEvent, v, 10);
    if (direct_guest)
        civ_rivals::host_spend_civ_money(civ, cost);
    else
        thiscall<void>(a_SpendMoney, civ, cost);
    if (riv)
        civ_rivals::host_mark_assign_dirty();
    return v;
}

static bool g_fix_build_orphan = true;
COOP_FIX("civ.build_orphan", "BUG-0491", g_fix_build_orphan,
         "civ: a building the mod makes for a full city is destroyed, not left in the world outside every slot");
// BUG-0613: a building the mod pays for (`coop.civ build`, the tests' build on either game) was paid with
// cCivilization::SpendMoney, which takes the money below 0 (the game's planner only offers what the money
// covers): the host's game showed -800 while every guest floors the shared total at 0 (shared.cpp), so the
// divergence detector's `Civilization:state:money` row came in every civ_coop run. On: a paid build the money
// does not cover is not built ("not enough money"), as the planner and a purchase (host_buy) do. Off: built and paid.
bool g_fix_build_money = true;
COOP_FIX("civ.build_money", "BUG-0613", g_fix_build_money,
         "civ: a building the mod pays for is not built when the money does not cover it (money never below 0)");
// build `noun` in `city` at the free slot nearest to `pos` (the game's planner sequence)
void* build_in_city(void* city, uint32_t noun, const net::Vec3& pos, bool pay)
{
    g_build_fail = "no free slot";
    g_build_fail_cost = 0.0f;
    uint32_t type = type_for_noun(noun);
    if (!type || !city)
        return nullptr;
    uint32_t remapped[3] = {}, orig_key[3] = {};
    if (!building_model_ok(city, type, noun, remapped, orig_key)) // BUG-0469: the building's design model is not in this game
        return nullptr;
    void* o = thiscall<void*>(a_CreateInstance, nm(), noun);
    void* b = o ? game::cast(o, kBuildingType) : nullptr;
    if (!b)
        return nullptr;
    if (remapped[0]) {
        vcall<void>((uint8_t*)b + 0x34, 0x94 / 4, (const uint32_t*)remapped);
        g_bld_rekeyed[b] = {{orig_key[0], orig_key[1], orig_key[2]}, remapped[0], game::object_serial(b)};
        g_n.bld_rekeys++;
    } else
        thiscall<void>(a_SetBuildingModel, city, b, type);
    float native_cost = vcall<float>(b, 0x5C / 4);
    if (std::isfinite(native_cost) && native_cost > 0.0f)
        g_build_fail_cost = native_cost;
    if (pay && g_fix_build_money) { // BUG-0613
        bool riv = civ_rivals::active();
        void* civ = riv ? F<void*>(city, kCityCiv) : player_civ();
        float avail = (civ && riv && civ != player_civ()) ? civ_rivals::civ_money(civ)
                                                          : (civ ? thiscall<float>(a_GetMoney, civ) : 0.0f);
        if (civ && !civlogic::can_pay(avail, vcall<float>(b, 0x5C / 4))) {
            g_build_fail = "not enough money";
            if (a_DestroyInstance)
                thiscall<void>(a_DestroyInstance, nm(), o);
            return nullptr;
        }
    }
    vcall<void>(b, 0x54 / 4, city); // SetOwnerCity
    float p[3] = {pos.x, pos.y, pos.z};
    vcall<void>((uint8_t*)b + 0x34, 0x38 / 4, (const float*)p);
    if (!thiscall<bool>(a_SnapToSlot, city, b, 1)) {
        // no free slot: the building was made for nothing. It stayed in the world (in no city list and
        // no slot, nobody collects it, the next save keeps it) at the host's spot, over the slot of
        // another building: a pick in the planner faulted on it (BUG-0491). Off: left as it was.
        g_n.build_orphans++;
        if (g_fix_build_orphan && a_DestroyInstance)
            thiscall<void>(a_DestroyInstance, nm(), o);
        return nullptr;
    }
    thiscall<int>(a_AddBuilding, city, b, 0);
    if (pay) {
        bool riv = civ_rivals::active();
        if (void* civ = riv ? F<void*>(city, kCityCiv) : player_civ()) {
            float cost = vcall<float>(b, 0x5C / 4);
            if (riv && civ != player_civ())
                civ_rivals::host_spend_civ_money(civ, cost);
            else
                thiscall<void>(a_SpendMoney, civ, cost);
            if (riv)
                civ_rivals::host_mark_assign_dirty();
        }
    }
    return b;
}

static void* resolve_target(const Target& t)
{
    if (t.kind == 1) {
        HvRef x = hv_by_id(t.id);
        return x && hv_live(x) ? x.v : nullptr; // (BUG-1053)
    }
    if (t.kind == 2)
        return host_city(t.id); // (BUG-1053)
    if (t.kind == 3 && t.noun) {
        if (void* obj = game::find_object(t.noun, t.pos, 15.f))
            return obj;
        // BUG-1689: if a guest clicked a city building/hall/turret whose local slot drifted slightly,
        // fall back to the parent city near that position so direct right-click attack/capture orders succeed.
        if (type_for_noun(t.noun) || t.noun == 0x0436F342u || t.noun == 0x018EA1EBu)
            return local_city_near(t.pos);
    }
    return nullptr;
}

// BUG-0899: Host-side friendly fire attack orders between different players' vehicles and cities.
static bool g_ff_retarget_fix = true;
COOP_FIX("civ.ff_retarget", "BUG-1950", g_ff_retarget_fix,
         "civ: stop friendly fire when a guest's attack on a missing wild creature becomes a move");
struct CivFfOrder {
    uint8_t target_kind = 0; // 1 = vehicle id, 2 = host city index
    uint16_t target_id = 0;
    double next_move = 0, next_fire = 0;
};
static std::unordered_map<uint16_t, CivFfOrder> g_ff_orders;
LIFECYCLE_STATE("civ.ff_orders", lifecycle::kSession | lifecycle::kWorld, nullptr, [] { g_ff_orders.clear(); },
                []() -> size_t { return g_ff_orders.size(); });

void ff_clear_orders() { g_ff_orders.clear(); }
void ff_cancel_vehicle(uint16_t id) { g_ff_orders.erase(id); }

std::string ff_status()
{
    char b[160];
    snprintf(b, sizeof b, "civ_ff: on=%d fix=%d orders=%u active=%u hits=%u blocked=%u\n",
             (int)ff_on(), (int)g_fix_civ_ff, g_n.ff_orders, (unsigned)g_ff_orders.size(), g_n.ff_hits, g_n.ff_blocked);
    return b;
}

bool ff_try_order(uint16_t vid, void* v, uint8_t owner, void* target, int type)
{
    if (!v || !target || (type != 1 && type != 2)) {
        ff_cancel_vehicle(vid);
        return false;
    }
    uint8_t tk = 0;
    uint16_t tid = 0;
    uint8_t vic_owner = 0xFF;
    if (HvRef tv = hv_find(target)) {
        tk = 1;
        tid = tv.id;
        vic_owner = tv.h->owner;
    } else {
        int ci = host_index_of_city(target);
        if (ci >= 0) {
            tk = 2;
            tid = (uint16_t)ci;
            vic_owner = owner_of_city(target);
        }
    }
    if (!tk || vic_owner >= net::kMaxPlayers || vic_owner == owner) {
        ff_cancel_vehicle(vid);
        return false;
    }
    if (!civlogic::can_ff_order(ff_on(), owner, vic_owner, F<int>(v, kVPurpose), (uint8_t)net::kMaxPlayers)) {
        ff_cancel_vehicle(vid);
        return true; // refuse cross-player attack while FF is off (or non-military vehicle)
    }
    double now = H->time_seconds();
    g_ff_orders[vid] = {tk, tid, 0.0, now + 0.25};
    g_n.ff_orders++;
    return true;
}

void ff_host_tick(double now)
{
    if (g_ff_orders.empty())
        return;
    if (!ff_on() || !is_host() || !active()) {
        g_ff_orders.clear();
        return;
    }
    for (auto it = g_ff_orders.begin(); it != g_ff_orders.end();) {
        HvRef av = hv_by_id(it->first);
        if (!av || !hv_live(av) || F<uint8_t>(av.v, kVDead) || F<float>(av.v, kVHp) <= 0 ||
            F<int>(av.v, kVPurpose) != 0) {
            it = g_ff_orders.erase(it);
            continue;
        }
        net::Vec3 ap{}, tp{};
        if (!game::object_position(av.v, ap)) {
            it = g_ff_orders.erase(it);
            continue;
        }
        void* tveh = nullptr;
        void* thall = nullptr;
        uint8_t vo = 0xFF;
        float range = 45.f;
        if (it->second.target_kind == 1) {
            HvRef tv = hv_by_id(it->second.target_id);
            if (tv && hv_live(tv) && !F<uint8_t>(tv.v, kVDead) && F<float>(tv.v, kVHp) > 0 &&
                game::object_position(tv.v, tp)) {
                tveh = tv.v;
                vo = tv.h->owner;
            }
        } else if (it->second.target_kind == 2) {
            void* city = host_city(it->second.target_id);
            void* hall = city ? F<void*>(city, 0x320) : nullptr;
            if (city && hall && F<int>(hall, kBuildingState) != 2 && F<float>(hall, kBuildingState + 4) > 0 &&
                game::object_position(city, tp)) {
                thall = hall;
                vo = owner_of_city(city);
                range = 65.f;
            }
        }
        if ((!tveh && !thall) || !civlogic::can_ff_order(true, av.h->owner, vo, 0, (uint8_t)net::kMaxPlayers)) {
            it = g_ff_orders.erase(it);
            continue;
        }
        float d = net::dist(ap, tp);
        auto step = civlogic::ff_combat_step(d, range, now, it->second.next_move, it->second.next_fire);
        if (step == civlogic::FfStep::Move) {
            o_SetMoveOrder(av.v, tp.x, tp.y, tp.z, 0);
            thiscall<void>(a_OrderStamp, av.v, 0);
            it->second.next_move = now + 0.6;
        } else if (step == civlogic::FfStep::Fire) {
            if (tveh)
                ff_deal_vehicle_hit(tveh, av.v, 35.f);
            else
                ff_deal_hall_hit(thall, av.v, 40.f);
            it->second.next_fire = now + 1.5;
        }
        ++it;
    }
}

using civlogic::CityOrders;
static CityOrders g_city_orders;
LIFECYCLE_STATE("civ.city_orders", lifecycle::kSession | lifecycle::kWorld, nullptr,
                [] { g_city_orders.clear(); }, [] { return g_city_orders.pending.size(); });
PLAYER_STATE("civ.city_orders", [](uint8_t id) { g_city_orders.forget(id); },
             [](uint8_t id) -> size_t {
                 return std::count_if(g_city_orders.pending.begin(), g_city_orders.pending.end(),
                                      [id](const auto& p) { return p.second.involves(id); });
             });

bool host_city_transfer_pending(void* city)
{
    return g_city_orders.transfer_pending(city, game::stage_epoch(modes::kCiv));
}

static void run_city_order(void* ticket)
{
    const uint32_t epoch = game::stage_epoch(modes::kCiv);
    const bool playable = active() && is_host() && !game::leaving_stage() && !planner_open();
    const auto b = g_city_orders.take(ticket, epoch, playable);
    void* city = b.city.p;
    const uint8_t from = b.from;
    if (b.kind == CityOrders::Specialty) {
        if (!playable || b.epoch != epoch)
            return restore_spec_pick(from);
        return civ_rivals::host_resolve_spec_pick(from, net::is_player(*C.sess, from));
    }
    if (b.kind == CityOrders::Transfer) {
        const uint8_t to = b.arg;
        if (civ_rivals::active() || !net::is_player(*C.sess, from) || !net::is_player(*C.sess, to) ||
            !b.allowed(owner_of_city(city)) || F<void*>(city, kCityCiv) != player_civ()) {
            g_n.cmds_rejected++;
            return;
        }
        g_city_owner[city] = to;
        g_city_gifted.insert(city);
        if (g_store_fix && !store::key_of(to).empty())
            g_city_claim[city] = store::key_of(to);
        g_n.gifts++;
        if (from != C.sess->my_id())
            g_n.cmds_done++;
        if (C.notice) {
            char msg[200];
            snprintf(msg, sizeof msg, i18n::tr("%s gave a city to %s"),
                     C.sess->name_of(from).c_str(), C.sess->name_of(to).c_str());
            C.notice(msg);
        }
        return;
    }
    const uint8_t loco = b.arg;
    // City indices can move during host_tick. Check both the current claim and
    // the native civilization in case a capture predates the next ownership pass.
    if (!city || !net::is_player(*C.sess, from) || !b.allowed(owner_of_city(city)) ||
        (civ_rivals::active() ? civ_rivals::player_of_pol(pol_of(city)) != from
                              : F<void*>(city, kCityCiv) != player_civ())) {
        g_n.cmds_rejected++;
        return;
    }
    // host_buy checks current slots, reservations and buyer funds before spawning.
    g_pending_owner = from;
    void* v = host_buy(city, loco);
    if (v) {
        HvRef ex = hv_find(v);
        if (ex && g_veh_lifetime_fix && ex.serial && game::object_serial(v) != ex.serial) {
            hv_drop(ex.id);
            ex = {};
        }
        if (!ex) {
            uint16_t hid = hv_add(v, from); // BUG-0154 (this one could hand out 0)
            if (hid) {
                HvRef added = hv_by_id(hid);
                g_hv_born[hid] = {v, added ? added.serial : game::object_serial(v), H->time_seconds()};
            }
        }
    }
    g_pending_owner = -1;
    if (v)
        own_designs_now(); // BUG-1274: the buyer's own design at once
    if (!v) {
        // the guest's button was enabled (its own count of vehicles may differ for a moment):
        // tell that player why nothing comes
        net::Writer nw;
        nw.str8(std::string(i18n::tr("no vehicle: ")) + g_buy_fail);
        C.sess->send_reliable_to(from, net::MSG_NOTICE, nw);
        g_n.buys_refused++;
        g_n.cmds_rejected++;
        return;
    }
    g_n.cmds_done++;
}

static bool post_city_order(CityOrders::Order order)
{
    if (order.city && !g_city_orders.may_queue(order, owner_of_city(order.city.p)))
        return false;
    return H->run_outside_frame && g_city_orders.request(order, [](void* ticket) {
        H->run_outside_frame(run_city_order, ticket);
    });
}

void post_spec_pick(uint8_t from)
{
    if (!post_city_order({{}, game::stage_epoch(modes::kCiv), from, 0, CityOrders::Specialty}))
        civ_rivals::host_resolve_spec_pick(from, false);
}

void host_command(uint8_t from, net::Reader& r, net::HeldCommands* pending)
{
    uint8_t kind = r.u8();

    auto supersede = [&](uint16_t id) {
        if (pending && !pending->q.empty())
            civlogic::accepted_vehicle_order(pending, from, modes::current_world(), id);
    };
    // BUG-0325 diagnostics: why a vehicle of a command is not the sender's (gone from the host's game, dead,
    // or another owner: a gift or a capture in between), logged with the rejection
    char why[160] = "";
    auto own_vehicle = [&](uint16_t id) -> void* {
        HvRef x = hv_by_id(id);
        if (!x) {
            snprintf(why, sizeof why, " (vehicle %u: not in the host's game)", (unsigned)id);
            return nullptr;
        }
        if (!hv_live(x)) { // BUG-1053: removed by the host's game since the last cycle
            snprintf(why, sizeof why, " (vehicle %u: gone from the host's game since the last cycle)", (unsigned)id);
            return nullptr;
        }
        if (!civlogic::owns(x.h->owner, from)) {
            snprintf(why, sizeof why, " (vehicle %u: owner %u%s)", (unsigned)id, (unsigned)x.h->owner,
                     F<uint8_t>(x.v, kVDead) ? ", dead" : "");
            return nullptr;
        }
        return x.v;
    };
    auto reject = [&] {
        if (C.sess && from != C.sess->my_id()) {
            g_n.cmds_rejected++;
            if (g_n.cmds_rejected <= 20) // BUG-0325 diagnostics: which command, from whom, why
                H->log(M, SK_INFO, "civ: rejected command kind %u from player %u%s", (unsigned)kind, (unsigned)from, why);
        }
    };
    // BUG-1478 (CIV-5): a superweapon, a city purchase or a capture of a guest that plays another Civ world of its own is
    // not the host's world's (its target, its city index are of that world): dropped
    if ((kind == 5 || kind == 6 || kind == 7) && C.sess && from != C.sess->my_id() &&
        !civlogic::host_takes_world_cmd(g_local_play_gate_fix, own_world::peer_elsewhere(from))) {
        snprintf(why, sizeof why, " (the player plays another Civ world)");
        g_n.world_cmds_dropped++;
        return reject();
    }
    if (kind == 5) { // a guest wants to fire a superweapon: everybody votes
        host_superweapon_request(from, r);
        return;
    }
    if (kind == CMD_GIVE) {
        wire::civ::CmdGive g;
        if (!g.read_body(r) || civ_rivals::active() || !net::is_player(*C.sess, g.to))
            return reject();
        const uint8_t what = g.what, to = g.to;
        int given = 0;
        for (uint16_t id : g.ids) {
            if (what == 0) {
                if (void* v = own_vehicle(id)) {
                    HvRef hr = hv_find(v);
                    uint8_t prev = hr.h->owner;
                    hr.h->owner = to; // (own_vehicle found its entry)
                    if (prev != to)
                        sync_vehicle_roster_owner_change(v, prev, to);
                    if (g_store_fix && !store::key_of(to).empty())
                        g_veh_claim[v] = store::key_of(to); // E1: the receiver's from now on
                    given++;
                }
            } else if (void* city = host_city(id)) { // (BUG-1053)
                if (post_city_order({game::live_ref(city, kCityNoun), game::stage_epoch(modes::kCiv),
                                     from, to, CityOrders::Transfer}))
                    given++;
            }
        }
        if (what != 0) {
            if (!given)
                return reject();
            return; // Claim and notify only after the transfer executes.
        }
        g_n.gifts += given;
        if (given && C.notice) {
            char b[200];
            std::string f = C.sess->name_of(from), t = C.sess->name_of(to);
            snprintf(b, sizeof b,
                     given == 1 ? i18n::tr("%s gave %d vehicle to %s") : i18n::tr("%s gave %d vehicles to %s"),
                     f.c_str(), given, t.c_str());
            C.notice(b);
        }
        if (!given)
            return reject();
        if (from != C.sess->my_id()) // the host's own gifts are not guest commands
            g_n.cmds_done++;
        return;
    }
    if (kind == CMD_ORDER) {
        wire::civ::CmdOrder ord;
        const bool ok = ord.read_body(r);
        const uint16_t id = ord.id;
        const int type = ord.type, flag = ord.flag;
        const Target t{ord.target.kind, ord.target.id, ord.target.noun, ord.target.pos};
        // BUG-1728: validate wire order type range and finite target coordinates before any native call.
        if (!ok || !civ_rivals_logic::valid_vehicle_order_type(type) ||
            !std::isfinite(t.pos.x) || !std::isfinite(t.pos.y) || !std::isfinite(t.pos.z))
            return reject();
        void* v = own_vehicle(id);
        void* target = resolve_target(t);
        if (v && t.kind && !target) // BUG-0325 diagnostics: the order's target is not in the host's game
            snprintf(why, sizeof why, " (vehicle %u: target kind %u id %u noun %08X at (%.0f %.0f %.0f) not in the host's game)",
                     (unsigned)id, (unsigned)t.kind, (unsigned)t.id, t.noun, t.pos.x, t.pos.y, t.pos.z);
        if (r.ok() && v && t.kind == 3 && t.noun == kCreatureNoun && !target && g_fix_creature_target) {
            // BUG-0970: wild creatures are not synced in Civ (each game runs its own), so the guest's creature is
            // rarely within 10 m of one of the host's: attack the host's creature nearest to that place (within
            // kCreatureReach), else drive there (the order a right-click on the ground gives)
            target = game::find_object(t.noun, t.pos, kCreatureReach);
            if (!target) {
                supersede(id);
                // BUG-1950: replace the last attack just as CMD_MOVE does.
                if (g_ff_retarget_fix)
                    ff_cancel_vehicle(id);
                g_n.creature_moves++;
                o_SetMoveOrder(v, t.pos.x, t.pos.y, t.pos.z, flag);
                thiscall<void>(a_OrderStamp, v, 0);
                g_n.cmds_done++;
                return;
            }
            g_n.creature_near++;
        }
        if (!r.ok() || !v || (t.kind && !target))
            return reject();
        static int s_obj_logged;
        net::Vec3 tp;
        if (t.kind == 3 && s_obj_logged++ < 20 && game::object_position(target, tp)) // BUG-0970 diagnostics
            H->log(M, SK_INFO, "civ: order %d of vehicle %u: noun %08X at (%.0f %.0f %.0f) is the host's at %.1f m", type,
                   (unsigned)id, t.noun, t.pos.x, t.pos.y, t.pos.z,
                   std::sqrt((tp.x - t.pos.x) * (tp.x - t.pos.x) + (tp.y - t.pos.y) * (tp.y - t.pos.y) +
                             (tp.z - t.pos.z) * (tp.z - t.pos.z)));
        if (civ_rivals::active() && civ_rivals_logic::is_hostile_vehicle_order(type) &&
            civ_rivals::block_attack_order(from, target)) {
            civ_rivals::notify_attack_blocked(from, target);
            snprintf(why, sizeof why, " (Civ Rivals: protected target or no war)");
            return reject();
        }
        supersede(id);
        if (civ_rivals::active() || !ff_try_order(id, v, from, target, type)) {
            // BUG-1689: clear stale order queue before o_SetOrder so 0x00CAC1BB never early-returns when
            // re-issuing an attack/capture order against the same (target, type) from idle.
            if (a_ClearOrders)
                thiscall<void>(a_ClearOrders, v);
            o_SetOrder(v, target, type, flag);
            thiscall<void>(a_OrderStamp, v, 0);
        }
    } else if (kind == CMD_MOVE) {
        wire::civ::CmdMove mv;
        const bool ok = mv.read_body(r);
        const uint16_t id = mv.id;
        const float x = mv.pos.x, y = mv.pos.y, z = mv.pos.z;
        const int flag = mv.flag;
        void* v = own_vehicle(id);
        // BUG-1728: reject non-finite move coordinates before passing to o_SetMoveOrder.
        if (!ok || !v || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z))
            return reject();
        supersede(id);
        ff_cancel_vehicle(id);
        o_SetMoveOrder(v, x, y, z, flag);
        thiscall<void>(a_OrderStamp, v, 0);
    } else if (kind == CMD_BUY) {
        wire::civ::CmdBuy buy;
        const bool ok = buy.read_body(r);
        const uint8_t ci = buy.city_idx, loco = buy.loco;
        void* city = host_city(ci); // (BUG-1053)
        // Resolve ownership when this order runs: an earlier transfer may still be pending.
        if (!ok || !city || loco > 2 ||
            !post_city_order({game::live_ref(city, kCityNoun), game::stage_epoch(modes::kCiv), from, loco}))
            return reject();
        return;
    } else if (kind == CMD_BUILD) {
        wire::civ::CmdBuild bld;
        const bool ok = bld.read_body(r);
        const uint8_t ci = bld.city_idx;
        const uint32_t noun = bld.noun;
        const net::Vec3 p = bld.pos;
        void* city = host_city(ci); // (BUG-1053)
        uint8_t co = city ? owner_of_city(city) : 0xFF;
        float paid = bld.has_paid ? bld.paid : 0.f; // BUG-0807 (an older guest: nothing)
        float max_catalog = civ_rivals_logic::catalog_max_building_cost(noun);
        if (!ok || !std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z) || !std::isfinite(paid) ||
            paid < 0.0f || type_for_noun(noun) == 0 || max_catalog <= 0.0f)
            return reject();
        // BUG-1724: never refund invalid city indices, unowned cities, or unwhitelisted nouns; cap refundable
        // price to authoritative building catalog maximum.
        float safe_paid = std::min(paid, max_catalog);
        if (!city || (co != from && co != kShared)) {
            if (civ_rivals::active())
                civ_rivals::host_mark_assign_dirty();
            return reject();
        }
        if (civ_rivals::active()) {
            // RTS-09: never enqueue into g_held_builds (which skips charging), always charge authoritative
            // cBuilding::GetCost(), and roll back the building if host_charge_player fails.
            if (planner_holds(city) || !a_DestroyBuilding) {
                civ_rivals::host_mark_assign_dirty();
                return reject();
            }
            g_build_from = from;
            void* b = build_in_city(city, noun, p, false);
            g_build_from = -1;
            if (!b) {
                civ_rivals::host_mark_assign_dirty();
                return reject();
            }
            float native_pr = vcall<float>(b, 0x5C / 4);
            float charge = civ_rivals_logic::authoritative_building_price(native_pr, paid);
            if (charge > 0.0f && !civ_rivals::host_charge_player(from, charge)) {
                callguard::Hold applying(g_applying);
                thiscall<void>(a_DestroyBuilding, city, b);
                civ_rivals::host_mark_assign_dirty();
                return reject();
            }
            civ_rivals::host_broadcast_assign_now();
        } else {
            if (planner_holds(city)) {
                game::LiveRef cref = game::live_ref(city, 0x018C43E8u);
                if (cref && g_held_builds_safe.size() < 64)
                    g_held_builds_safe.push_back({from, cref, game::stage_epoch(modes::kCiv), noun, p, safe_paid});
                g_n.planner_held++;
                g_n.cmds_done++;
                return;
            }
            g_build_from = from; // the guest already has it
            void* b = build_in_city(city, noun, p, false); // the guest paid in its planner (shared money)
            g_build_from = -1;
            if (b) {
                float native_pr = vcall<float>(b, 0x5C / 4);
                together_note_build_settled(from, civ_rivals_logic::authoritative_building_price(native_pr, safe_paid),
                                            0.0f);
            } else {
                // BUG-2015: Cap refund to the exact authoritative cost of this single building (and 0 if city has no slots).
                float cap = g_build_fail_cost > 0.0f ? std::min(max_catalog, g_build_fail_cost) : max_catalog;
                float refund = city_bld_slot_count(city) > 0 ? std::min(safe_paid, cap) : 0.0f;
                refund_build(from, refund, g_build_fail);
                return reject();
            }
        }
    } else if (kind == kCmdSpecialty) { // BUG-0982: a guest's answer to the specialty question of its city
        host_specialty_answer(from, r);
        return;
    } else if (kind == 6 /* CMD_BUYCITY, BUG-0877 */ || kind == 7 /* CMD_CAPTURE, BUG-0878 */) {
        uint8_t ci = 0;
        float wire_price = 0.f;
        int type = 2;
        bool ok = false;
        if (kind == 6) {
            wire::civ::CmdBuyCity bc;
            ok = bc.read_body(r);
            ci = bc.city_idx;
            wire_price = bc.price;
        } else {
            wire::civ::CmdCapture cap;
            ok = cap.read_body(r);
            ci = cap.city_idx;
            type = cap.type;
        }
        void* city = host_city(ci); // (BUG-1053)
        bool riv = civ_rivals::active();
        void* pc = riv ? civ_rivals::civ_of_player(from) : player_civ();
        bool on = kind == 6 ? g_fix_buy_city && o_CityBuy : g_fix_away_capture;
        if (!ok || !on || !city || !pc || pol_of(city) == pol_of(pc) || !std::isfinite(wire_price) ||
            wire_price < 0 || type < 0 || type > 2) {
            snprintf(why, sizeof why, " (city %u: %s)", (unsigned)ci, !city ? "not in the host's game" : "refused");
            return reject();
        }
        if (riv && civ_rivals::block_capture(city, pol_of(pc))) {
            if (kind == 6 && C.sess) {
                net::Writer nw;
                bool is_cap = civ_rivals::is_player_capital(city) || civ_rivals::is_reserved_city(city);
                nw.str8(is_cap ? i18n::tr("Rival capitals cannot be bought out")
                               : i18n::tr("Cannot buy out a rival city without War"));
                C.sess->send_reliable_to(from, net::MSG_NOTICE, nw);
                g_n.city_buys_refused++;
            }
            snprintf(why, sizeof why, " (city %u: blocked by Civ Rivals)", (unsigned)ci);
            return reject();
        }
        // BUG-1723: CMD_CAPTURE is strictly restricted to an active Host-away handover window or a city whose
        // authoritative Host capture/convert/buy progress is already at capture threshold.
        if (kind == 7) {
            uint32_t pc_pol = pol_of(pc);
            bool host_near_cap = skg::readable(city, 0x760) &&
                                 civlogic::host_near_capture_threshold(F<float>(city, kCityCapture),
                                                                       F<uint32_t>(city, kCityCapture + 4),
                                                                       F<float>(city, 0x750),
                                                                       F<uint32_t>(city, 0x754), pc_pol);
            if (!host_away_capture_window(H->time_seconds()) && !host_near_cap) {
                snprintf(why, sizeof why, " (city %u: unsolicited capture outside away handover)", (unsigned)ci);
                return reject();
            }
        }
        // BUG-1723 / pass2 (#278 #13): Verify CanBuyCity & GetBuyPrice on Host, validate wire_price against
        // Spore's 5 discrete bid tiers (32k/24k/16k/8k/4k) & acceptance floor, charge validated price, and
        // record BuyCityUnder (0x0526E50A) / BuyCityOver (0x0526E4F5) diplomacy events on Host.
        float real_price = 0.0f;
        civ_rivals_logic::BuyCityBidResult buy_bid{};
        uint32_t prev_owner_pol = pol_of(city);
        if (kind == 6) {
            if (!a_CanBuyCity || !a_GetBuyPrice || !thiscall<bool>(a_CanBuyCity, city, pol_of(pc))) {
                net::Writer nw;
                nw.str8(i18n::tr("the city was not bought: not enough money or no trade route in the host's game"));
                C.sess->send_reliable_to(from, net::MSG_NOTICE, nw);
                g_n.city_buys_refused++;
                snprintf(why, sizeof why, " (city %u: CanBuyCity false on host)", (unsigned)ci);
                return reject();
            }
            real_price = thiscall<float>(a_GetBuyPrice, city, pol_of(pc));
            if (!std::isfinite(real_price) || real_price <= 0.0f) {
                net::Writer nw;
                nw.str8(i18n::tr("the city was not bought: not enough money or no trade route in the host's game"));
                C.sess->send_reliable_to(from, net::MSG_NOTICE, nw);
                g_n.city_buys_refused++;
                snprintf(why, sizeof why, " (city %u: invalid GetBuyPrice %.1f)", (unsigned)ci, real_price);
                return reject();
            }
            buy_bid = civ_rivals_logic::validate_buy_city_bid(wire_price, real_price);
            if (!buy_bid.accepted) {
                net::Writer nw;
                nw.str8(i18n::tr("the city was not bought: offer rejected"));
                C.sess->send_reliable_to(from, net::MSG_NOTICE, nw);
                g_n.city_buys_refused++;
                snprintf(why, sizeof why, " (city %u: invalid or low bid %.0f vs %.0f)", (unsigned)ci, wire_price,
                         real_price);
                return reject();
            }
        }
        // H12-B: never mutate city ownership under Host's open cCityPlanner (matches CMD_BUILD guard).
        if (planner_holds(city)) {
            if (riv)
                civ_rivals::host_mark_assign_dirty();
            if (kind == 6 && C.sess) {
                net::Writer nw;
                nw.str8(i18n::tr("the city was not bought: the host has that city open in the planner"));
                C.sess->send_reliable_to(from, net::MSG_NOTICE, nw);
                g_n.city_buys_refused++;
            }
            g_n.planner_held++;
            snprintf(why, sizeof why, " (city %u: host planner open)", (unsigned)ci);
            return reject();
        }
        float charge_price = kind == 6 ? buy_bid.charge : 0.0f;
        bool refused = false;
        bool direct_guest = riv && pc != player_civ();
        if (kind == 6 && direct_guest && !civlogic::can_pay(civ_rivals::civ_money(pc), charge_price)) {
            refused = true;
        } else {
            extern void* g_buy_capture_city;
            civ_wallet::PayAs pay((kind == 6 && !riv) ? from : -1); // BUG-1468: Together own-money; Rivals uses pc directly
            float money = direct_guest ? civ_rivals::civ_money(pc) : thiscall<float>(a_GetMoney, pc);
            g_buy_capture_city = nullptr;
            {
                CaptureForHold cap_hold(from); // BUG-1728: SEH-safe CALL_GUARD-paired g_capture_for hold
                if (kind == 6)
                    o_CityBuy(city, pol_of(pc), charge_price);
                else
                    h_Capture(city, pol_of(pc), type, 0, 0, 0);
            }
            bool bought = (pol_of(city) == pol_of(pc)) || (g_buy_capture_city == city);
            g_buy_capture_city = nullptr;
            if (kind == 6 && direct_guest) {
                float after = civ_rivals::civ_money(pc);
                if (bought) {
                    // BUG-1555 / BUG-1780 (CIV-02): native SpendMoney refills NPC budgets on mIsPlayer==0 civs and
                    // cinematic City-Buy delays ChangeOwner; charge mWealth immediately when h_Capture accepted it.
                    if (after >= money - 0.5f && charge_price > 0.0f)
                        civ_rivals::host_spend_civ_money(pc, charge_price);
                    civ_rivals::host_broadcast_assign_now();
                } else {
                    refused = after >= money - 0.5f;
                }
            } else {
                // (the owner changes when the capture's cinematic ends: a purchase that took spent the money)
                refused = kind == 6 && !bought && thiscall<float>(a_GetMoney, pc) >= money;
            }
        }
        if (refused) {
            net::Writer nw;
            nw.str8(i18n::tr("the city was not bought: not enough money or no trade route in the host's game"));
            C.sess->send_reliable_to(from, net::MSG_NOTICE, nw);
            g_n.city_buys_refused++;
            return reject();
        }
        if (kind == 6 && buy_bid.diplo_event != 0 && prev_owner_pol && prev_owner_pol != 0xFFFFFFFFu)
            civ_rivals::apply_buy_city_diplo(prev_owner_pol, pol_of(pc), buy_bid.diplo_event, buy_bid.diplo_scale);
        g_n.city_buys_done += kind == 6;
        H->log(M, SK_INFO, "civ: city %u %s for player %u in this game", (unsigned)ci, kind == 6 ? "bought" : "captured",
               (unsigned)from);
    } else
        return reject();
    g_n.cmds_done++;
}


} // namespace civ
