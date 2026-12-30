#include "tribe.h"
#include "tribe_internal.h"
#include "tribe_rivals.h"
#include "tribe_rivals_logic.h"
#include "rivals.h"
#include "tribe_logic.h"
#include "wire/tribe_cmd.h"
#include "call_guard.h"
#include "lifecycle.h"
#include "mirror_registry.h"
#include "player_life.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <unordered_map>
#include <unordered_set>

#include "civ.h"
#include "coop_ui.h"
#include "creations.h"
#include "driver.h"
#include "effects.h"
#include "game.h"
#include "modes.h"
#include "npc.h"
#include "own_world.h"
#include "savestrip.h"
#include "stage_epoch.h"
#include "world.h"
#include "owner_claims.h"
#include "autosave_glue.h"
#include "store.h"
#include "wsync.h"
#include "wire/tribe_anim.h"
#include "net/held_cmds.h"
#include "net/ids.h"
#include "net/interp.h"
#include "net/snapshot_rx.h"
#include "net/validate.h"
#include "sporekit_game.hpp"
#include "fixes.h"
#include "settings.h"
#include "fields.h"

using skg::thiscall;
using skg::vcall;

namespace tribe {

// BUG-0841 (evidence): members the host's game moved from one tribe to another (none seen: the game adds only new
// citizens to a tribe, docs/re/tribe.md#tribe-member-moves); unowned: into the player tribe with owner 0xFE
uint32_t g_member_moves, g_member_moves_unowned;

// E1 (BUG-1154): the owners of the player tribe's members across joins, leaves, a game over and sessions. The owner
// table (g_hm) lived only in the host's memory, and every change of the players (a join, a leave, a new session) and
// every world change (a game over, a load) dealt every member anew in turns: a child a guest bought, members it was
// given and its chief went to other players. Now each member has a claim: its owner's stable key (store.h key_of; the
// host is "host"). A claimed member is its player's whenever that player is here; while it is away the host holds it
// (never another guest). A player who joins with no member gets an even share from the player with the most (members
// the game made for a player, babies and gifts, move last). The claims go into the per-player store on the host's disk
// with every save (owner_claims.h: by position, world record tribe.owners) and come back to the same members after a
// load (the game over's reload too). `coop.fix store.tribe_owners off`: dealt in turns as before (0.7.14).
bool g_owners_fix = true;
COOP_FIX("store.tribe_owners", "BUG-1154", g_owners_fix,
         "tribe: tribe members keep their owners across joins, leaves, a game over and sessions (kept on the host's disk)");
std::unordered_map<void*, std::string> g_member_claim; // host: player tribe member -> its owner's stable key
std::unordered_map<void*, uint8_t> g_member_flags;      // host: 1 born for its player, 2 a gift
static std::vector<claims::Spot> g_member_spots;              // host: read from the store, not matched yet
uint32_t g_mclaims_serial, g_mclaims_read, g_mclaims_moved, g_mclaims_held;
bool g_members_matched;
static std::map<std::string, uint8_t> g_tpresent;
static double g_mclaims_at;
static int tpresent(const std::string& k)
{
    auto it = g_tpresent.find(k);
    return it == g_tpresent.end() ? -1 : it->second;
}
// a claimed member's holder (its player, or the host for an absent one), -1: no claim
static int claim_holder(void* c)
{
    if (!g_owners_fix)
        return -1;
    auto it = g_member_claim.find(c);
    return it == g_member_claim.end() ? -1 : claims::holder(it->second, tpresent, C.sess->my_id());
}
void member_claim(void* c, uint8_t owner, uint8_t flag)
{
    std::string k = store::key_of(owner);
    if (!g_owners_fix || k.empty())
        return;
    g_member_claim[c] = k;
    if (flag)
        g_member_flags[c] |= flag;
}
// TR-1 (BUG-1429): the 2 s follow below ran first in host_tick, before the adopt loop and the resplit: after a world
// change (a load, the game over's reload) with a player here the members had no entries yet (hm null) and every
// present player's claim was dropped (the host's too), then all were dealt in turns; at a join it saw the newcomer
// here while its members were still held by the host and rewrote their claims to "host" before the resplit; after
// `coop.store adopt` (claim keys renamed, roster unchanged) it rewrote them to the holder's key. On: the follow runs
// after the adopt loop and the resplit of the same tick, keeps a claim whose member has no entry yet, and an adopt
// redoes the split. Off: as 0.7.16.
static bool g_claims_order_fix = true;
COOP_FIX("tribe.claims_order", "BUG-1429", g_claims_order_fix,
         "tribe: who owns which tribe member is kept when the host loads its world again (a game over too), when a player joins and after coop.store adopt");
// TR-6 (BUG-1430): the first tick after a world change resplit (and balanced) with no member entries yet: a present
// player with no claim on a world whose members are all claimed got none, and split_for == players held that until the
// next join or leave. On: the balance of a resplit runs after the adopt loop. Off: before it (0.7.16).
static bool g_claims_balance_fix = true;
COOP_FIX("tribe.claims_balance", "BUG-1430", g_claims_balance_fix,
         "tribe: after the host loads its world again a player whose members were all claimed by others still gets its share");
// BUG-1450: the balance gave a player with no member the first plain member in member order: the game's leader (the
// host's chief #1 with the staff) when the host was the giver (lab 20261122-194210 tribe_held_item: after the guest's
// rejoin #1 was "Bob's chief"; the guest's claims had been lost by TR-1's join window). On: the leader never moves in a
// balance (tribe_logic::balance's `fixed`). Off: as 0.7.16.
static bool g_balance_leader_fix = true;
COOP_FIX("tribe.balance_leader", "BUG-1450", g_balance_leader_fix,
         "tribe: the host's chief (the tribe's leader with the staff) stays the host's when a player joins with no member of its own");
// tests (BUG-1450): `coop.tribe claims_at_join 1` makes the 2 s follow due in the tick of the next join (the window of
// TR-1's join case, about 1 tick in 17), so the lab hits it every time
bool g_claims_at_join;
uint32_t g_claims_join_forced;
static void member_claims_follow(void* pt, double now, const std::vector<void*>& ms);
static void member_claims_tick(void* pt, double now, bool follow = true)
{
    g_tpresent.clear();
    for (auto& p : C.sess->players()) {
        std::string k = store::key_of(p.id);
        if (!k.empty())
            g_tpresent[k] = p.id;
    }
    if (!g_owners_fix || !pt)
        return;
    pstore::Store* w = store::world();
    if (w && store::serial() != g_mclaims_serial) { // the world's store opened (or the world changed): its claims
        g_mclaims_serial = store::serial();
        g_member_spots.clear();
        g_member_claim.clear();
        g_member_flags.clear();
        g_members_matched = false;
        if (const pstore::Record* r = w->get_world("tribe.owners"); r && r->ver == 1) {
            pstore::In in(r->data);
            if (!claims::get_spots(in, g_member_spots))
                g_member_spots.clear();
        }
    }
    auto ms = members(pt);
    if (!g_members_matched && !ms.empty()) {
        std::vector<std::array<float, 3>> pos;
        for (void* c : ms) {
            net::Vec3 q = game::position(c);
            pos.push_back({q.x, q.y, q.z});
        }
        auto m = claims::match(pos, g_member_spots, 2.5f);
        for (size_t i = 0; i < ms.size(); i++)
            if (m[i] >= 0) {
                g_member_claim[ms[i]] = g_member_spots[m[i]].key;
                if (g_member_spots[m[i]].flags)
                    g_member_flags[ms[i]] = g_member_spots[m[i]].flags;
                g_mclaims_read++;
            }
        g_members_matched = true;
        g_member_spots.clear();
    }
    if (follow)
        member_claims_follow(pt, now, ms);
}
static void member_claims_follow(void* pt, double now, const std::vector<void*>& ms)
{
    if (!g_owners_fix || !pt || !g_members_matched || now - g_mclaims_at < 2.0)
        return;
    g_mclaims_at = now; // every 2 s: the claims follow the owners of members whose claimed player is here
    std::unordered_map<void*, std::string> mc;
    for (void* c : ms) {
        auto old = g_member_claim.find(c);
        HEntry* hm = hm_of(c);
        if (old != g_member_claim.end() && tpresent(old->second) < 0)
            mc[c] = old->second;
        else if (hm && hm->data.owner < 0xFE && !store::key_of(hm->data.owner).empty())
            mc[c] = store::key_of(hm->data.owner);
        else if (g_claims_order_fix && !hm && old != g_member_claim.end())
            mc[c] = old->second; // TR-1: no entry yet (adopted later in this tick): the claim stays
    }
    g_member_claim = std::move(mc);
    for (auto it = g_member_flags.begin(); it != g_member_flags.end();)
        it = g_member_claim.count(it->first) ? std::next(it) : g_member_flags.erase(it);
}
// TCV-07 (#232): Only living, attached adults (age != 0) are selectable and controllable villagers.
static bool is_living_adult(void* c)
{
    return c && !game::is_dead(c) && !g_detached.count(c) &&
           skg::readable((const uint8_t*)c + kAgeOff, 1) && F<uint8_t>(c, kAgeOff) != 0;
}

// a player here without a member gets an even share: from the player with the most, its plain adults first
static void member_balance(void* pt, const std::vector<uint8_t>& players)
{
    if (!g_owners_fix || players.empty())
        return;
    auto ms = members(pt);
    std::map<uint8_t, std::vector<void*>> by;
    size_t total_adults = 0;
    for (void* c : ms)
        if (is_living_adult(c))
            if (HEntry* hm = hm_of(c)) {
                by[hm->data.owner].push_back(c);
                total_adults++;
            }
    // (D3: tribe_logic::balance, the rule; here its moves)
    auto plain = [](void* m) { return !g_member_flags.count(m); };
    auto moves = g_balance_leader_fix
                     ? tribe_logic::balance(by, players, total_adults, plain, [](void* m) { return is_leader(m); })
                     : tribe_logic::balance(by, players, total_adults, plain);
    for (auto& [c, p] : moves) {
        if (HEntry* hm = hm_of(c))
            hm->data.owner = p;
        member_claim(c, p, 0);
        g_mclaims_moved++;
    }
}
// the game saves: the claims by position (world record tribe.owners v1)
static void member_claims_save(pstore::Store& s, int64_t now)
{
    // BUG-2005: Save & Quit can flush the world store after mode_id() has already transitioned away from kTribe.
    bool has_state = !g_member_spots.empty() || !g_member_claim.empty();
    if (!g_owners_fix || !g_mclaims_serial || g_mclaims_serial != store::serial() || &s != store::world() ||
        (game::mode_id() != modes::kTribe && !has_state))
        return;
    std::vector<claims::Spot> v = g_member_spots; // (not matched yet: as read)
    if (void* pt = player_tribe())
        for (void* c : members(pt))
            if (auto it = g_member_claim.find(c); it != g_member_claim.end()) {
                net::Vec3 q = game::position(c);
                auto f = g_member_flags.find(c);
                v.push_back({q.x, q.y, q.z, it->second, f == g_member_flags.end() ? (uint8_t)0 : f->second});
            }
    if (v.empty() && !s.get_world("tribe.owners"))
        return;
    pstore::Out o;
    claims::put_spots(o, v);
    s.put_world("tribe.owners", 1, o.d);
    std::vector<std::string> keys; // BUG-1500: the owners keep their names in the store
    for (auto& sp : v)
        keys.push_back(sp.key);
    store::mark_owners(s, "tribe.owner", keys, now);
}
// NET-3 (BUG-1499): the save opened the world's store itself: its claims are read and matched now and follow the
// owners of this moment (as the next ticks would), so this save writes them
static void member_claims_opened()
{
    if (!active() || !is_host() || game::mode_id() != modes::kTribe)
        return;
    if (void* pt = player_tribe()) {
        g_mclaims_at = 0; // the follow runs now
        member_claims_tick(pt, H->time_seconds());
    }
}
static bool g_mclaims_reg = store::add({"tribe.owners", member_claims_save, [](const std::string& from, const std::string& to) {
                                            for (auto& [c, k] : g_member_claim)
                                                if (k == from)
                                                    k = to;
                                            for (auto& sp : g_member_spots)
                                                if (sp.key == from)
                                                    sp.key = to;
                                            if (g_claims_order_fix)
                                                g_host.split_for.clear(); // TR-1: the renamed claims go to their player
                                        }, member_claims_opened});

// BUG-1854 / TCV-07 (#232): Rebalance living controllable adults whenever living/adult counts change
// (births, baby maturation, deaths) so no player is stranded at 0 controllable adults while another player holds
// >= 2 living adults (including >= 1 non-leader). Never transfer a baby as a rebalance fix.
static bool member_balance_living_zeros(void* pt, const std::vector<uint8_t>& players)
{
    if (!pt || players.size() <= 1)
        return false;
    auto ms = members(pt);
    std::map<uint8_t, std::vector<void*>> living_by;
    for (uint8_t p : players)
        living_by[p];
    for (void* c : ms)
        if (is_living_adult(c))
            if (HEntry* hm = hm_of(c); hm && hm->data.owner < tribe_logic::kNobody)
                living_by[hm->data.owner].push_back(c);
    auto plain = [](void* m) { return !g_member_flags.count(m); };
    auto moves = tribe_logic::rebalance_zero_member_players(living_by, players, plain, [](void* m) { return is_leader(m); });
    for (auto& [c, p] : moves) {
        if (HEntry* hm = hm_of(c))
            hm->data.owner = p;
        member_claim(c, p, 0);
        g_mclaims_moved++;
    }
    return !moves.empty();
}

static size_t g_last_pt_living = 0;
static size_t g_last_pt_living_adults = 0;
static std::unordered_set<uint16_t> g_host_dead_sent; // BUG-2030: track dead members for immediate reliable death push
LIFECYCLE_STATE(
    "tribe.host_living", lifecycle::kSession | lifecycle::kWorld, nullptr,
    [] {
        g_last_pt_living = 0;
        g_last_pt_living_adults = 0;
        g_host_dead_sent.clear();
    },
    []() -> size_t { return g_host_dead_sent.size(); });

// BUG-1855 / BUG-1856: defined in tribe_anims.cpp (keeps tribe_internal.h untouched)
void flush_member_anims(double now, bool force);
void send_member_max_hp(double now);
// BUG-2028 / BUG-2030: defined in tribe.cpp (keeps tribe_internal.h untouched)
void clear_tame_bone_loop(void* c, bool overridden);
bool tribe_goal_already_credited(void* target_tribe);

void host_tick(double now)
{
    test_vel_tick(now);
    // BUG-1855: Flush K_START combat/behaviour animations at 50 ms cadence without waiting for the 120 ms snapshot tick.
    flush_member_anims(now, false);
    // BUG-2030: Detect newly dead citizens immediately so death transitions bypass the 120 ms wait and push reliably.
    bool death_edge_pending = false;
    g_host.members.for_each([&](HEntry& e_) {
        if (!death_edge_pending && hm_ok(e_) && game::is_dead(e_.ref.p) && !g_host_dead_sent.count(e_.id))
            death_edge_pending = true;
    });
    if (!death_edge_pending && now - g_last_send < 0.12)
        return;
    g_last_send = now;
    gameover_host_tick(now); // BUG-0960
    baby_tick(now); // BUG-0671
    ff_host_tick(now); // BUG-0899
    void* pt = player_tribe();
    auto tribes = all_tribes();
    std::vector<uint8_t> players;
    for (auto& p : C.sess->players())
        players.push_back(p.id);
    std::sort(players.begin(), players.end());
    const bool rivals_on = tribe_rivals::active(); // WP-R4 (BUG-1548): each player owns a whole cTribe
    if (!rivals_on) {
        if (g_claims_at_join && pt && players.size() > g_host.split_for.size()) { // tests (BUG-1450): a join in this tick
            g_claims_at_join = false;
            g_claims_join_forced++;
            g_mclaims_at = -1e9; // the follow is due now
        }
        member_claims_tick(pt, now, !g_claims_order_fix); // E1 (BUG-1154); TR-1: the follow after the adopt loop
    }
    bool resplit = false;
    if (!rivals_on && players != g_host.split_for && pt) {
        resplit = true;
        arrival_place_due(now); // BUG-0340: a player arrived or rejoined
        // the players changed: split the player tribe again, in member order (E1: a claimed member to its player)
        g_host.split_for = players;
        g_host.dealt = 0;
        for (void* c : members(pt)) {
            HEntry* it = hm_of(c);
            if (!it)
                continue;
            int cl = claim_holder(c);
            if (cl >= 0)
                g_mclaims_held += cl == C.sess->my_id() && g_member_claim[c] != "host";
            it->data.owner = tribe_logic::resplit_owner(cl, players, g_host.dealt); // (D3)
        }
        if (!g_claims_balance_fix)
            member_balance(pt, players);
    }
    struct Entry {
        uint16_t id;
        uint8_t tribe, owner, age;
        void* c;
        bool body = false; // BUG-0620
    };
    std::vector<Entry> entries;
    std::unordered_set<uint16_t> seen; // the ids of this pass (C1: the sweep's "seen")
    // BUG-1854: Precompute current living member counts per player in player_tribe() for lowest-count fresh assignment.
    std::map<uint8_t, size_t> living_counts;
    for (uint8_t p : players)
        living_counts[p] = 0;
    if (!rivals_on && pt) {
        for (void* c : members(pt))
            if (c && !game::is_dead(c))
                if (HEntry* cur = hm_of(c); cur && cur->data.owner < tribe_logic::kNobody)
                    living_counts[cur->data.owner]++;
    }
    for (size_t ti = 0; ti < tribes.size() && ti < 32; ti++) {
        void* tr = tribes[ti];
        bool player = tr == pt;
        // BUG-1858: Conquered enemy tribes leave KO'd members (especially mpLeader) stuck in +0x340/+0x354 -> 1/9 pop.
        bool enemy_conquered = !player && (!rivals_on || !tribe_rivals::is_player_owned_tribe(tr)) &&
                               skg::readable(tr, 0x557) && F<uint8_t>(tr, 0x556) != 0;
        if (enemy_conquered && skg::readable(tr, 4)) {
            uintptr_t vt = *(const uintptr_t*)tr;
            if (vt >= 0x10000u && skg::readable((const void*)vt, 0xA0)) {
                std::vector<void*> dead_to_remove;
                for (void* c : members(tr))
                    if (c && game::is_dead(c))
                        dead_to_remove.push_back(c);
                for (void* c : dead_to_remove) {
                    // P1-30: Do not null tr+0x11C manually; cTribe::RemoveMember (EP1 0x00C96070) calls
                    // cTribe::SetLeader(nullptr) (0x00C007A0) when IsLeader(c) is true, releasing +0x11C cleanly.
                    vcall<void>(tr, 0x9C / 4, c, 1); // cTribe::RemoveMember(c, destroy=1)
                }
            }
        }
        for (void* c : members(tr)) {
            const mirror::Ref ref{c, game::object_serial(c), kMemberNoun};
            uint16_t id = 0;
            bool fresh = false;
            if (!g_kept_refs_fix && g_host.members.id_of(c, id)) {
                // (tribe.kept_refs off: the entry at the address stays that member's whatever was built there)
            } else if (!g_host.members.adopt(ref, [] { return net::alloc_id(g_host.next_id, HIds{}); }, // BUG-0154, BUG-0951
                                   [](uint16_t) { g_kept_stale++; }, id, &fresh))
                continue; // (no id free)
            HEntry* it = g_host.members.find(id);
            if (!it)
                continue;
            seen.insert(id);
            if (rivals_on) {
                it->data.owner = tribe_rivals::owner_of_tribe(tr);
            } else if (fresh) { // the owner (D3: tribe_logic::new_owner): E1's claim, else lowest living count (BUG-1854); BUG-0671's purchase
                auto bf = g_host.born_for.find(c);
                bool bought = bf != g_host.born_for.end();
                it->data.owner = tribe_logic::new_owner(player, player ? claim_holder(c) : -1, players, g_host.dealt,
                                                        bought ? (int)bf->second : -1,
                                                        bought && net::is_player(*C.sess, bf->second),
                                                        player ? &living_counts : nullptr);
                if (player && !game::is_dead(c) && it->data.owner < tribe_logic::kNobody)
                    living_counts[it->data.owner]++;
                if (bought)
                    g_host.born_for.erase(bf);
            }
            if (it->data.tribe && it->data.tribe != tr) { // BUG-0841: a known member in another tribe now
                g_member_moves++;
                if (player && it->data.owner == 0xFE)
                    g_member_moves_unowned++;
            }
            it->data.tribe = tr;
            it->data.body_since = 0;
            if (player || (rivals_on && tribe_rivals::is_player_owned_tribe(tr)))
                clear_tame_bone_loop(c, false); // BUG-2028: drop stale tame bone 0xC when outside Action 25
            entries.push_back({id, (uint8_t)ti, it->data.owner, F<uint8_t>(c, kAgeOff), c});
        }
    }
    // BUG-0620: the bodies of members that left their list dead are kept and sent (D3: tribe_logic::body_hold); the
    // other entries the pass did not see go
    auto body = [&](HEntry& e, bool alive_obj) {
        void* c = e.ref.p;
        auto ti = std::find(tribes.begin(), tribes.end(), e.data.tribe);
        auto h = tribe_logic::body_hold(alive_obj, alive_obj && game::is_dead(c), ti == tribes.end() ? -1 : (int)(ti - tribes.begin()),
                                        e.data.body_since, now, kBodyMax);
        e.data.body_since = h.since;
        if (!h.keep)
            return false;
        g_host.bodies_sent++;
        entries.push_back({e.id, (uint8_t)(ti - tribes.begin()), e.data.owner, F<uint8_t>(c, kAgeOff), c, true});
        return true;
    };
    g_host.members.sweep([&](uint16_t id) { return seen.count(id) != 0; },
               [&](HEntry& e, bool alive_obj) { return body(e, alive_obj) ? mirror::Unseen::Keep : mirror::Unseen::Remove; },
               [](HEntry&, bool) {}); // (no game call: the game removed the member)
    bool owners_changed = false;
    if (resplit && g_claims_balance_fix) { // TR-6 (BUG-1430): with this tick's new entries (a world change has only them)
        member_balance(pt, players);
        owners_changed = true;
    }
    if (!rivals_on && pt) {
        size_t cur_living = 0, cur_living_adults = 0;
        for (void* c : members(pt)) {
            if (c && !game::is_dead(c)) {
                cur_living++;
                if (is_living_adult(c))
                    cur_living_adults++;
            }
        }
        if (resplit || cur_living != g_last_pt_living || cur_living_adults != g_last_pt_living_adults) {
            g_last_pt_living = cur_living;
            g_last_pt_living_adults = cur_living_adults;
            if (member_balance_living_zeros(pt, players))
                owners_changed = true;
        }
    }
    if (owners_changed) {
        for (Entry& e : entries) // (this tick's snapshot with the owners the balance gave)
            if (HEntry* it = g_host.members.find(e.id))
                e.owner = it->data.owner;
    }
    if (!rivals_on && g_claims_order_fix && pt) // TR-1 (BUG-1429): the claims follow the owners this tick's split and adoption gave
        member_claims_follow(pt, now, members(pt));
    // chunks that fit one packet; every chunk carries the tribe table. A chunk larger than a packet
    // is dropped by the connection: with 24 members per chunk (fixed until 2026-10-23) the first
    // chunk (the player tribe first) never arrived once the planet had 24 citizens, and the guest
    // removed those mirrors at the end of every cycle (play_tribe.py: the guest's tribe emptied)
    g_cycle++;
    size_t nt = std::min<size_t>(tribes.size(), 32);
    std::vector<TribeInfo> infos; // BUG-0381
    for (size_t ti = 0; ti < nt; ti++)
        infos.push_back(tribes[ti] == pt ? TribeInfo{} : tribe_info(tribes[ti]));
    size_t head = 2 + 1 + 1 + 1 + nt * 13 + 1 + kTrailerSize + (infos.empty() ? 0 : 4 + 1 + nt * kTribeInfo);
    size_t per = std::max<size_t>(1, (net::kMaxPacket - 64 - head) / kEntry);
    size_t chunks = std::max<size_t>(1, (entries.size() + per - 1) / per);
    for (size_t k = 0; k < chunks; k++) {
        net::Writer w;
        w.u16(g_cycle);
        w.u8((uint8_t)k);
        w.u8((uint8_t)chunks);
        w.u8((uint8_t)std::min<size_t>(tribes.size(), 32));
        for (size_t ti = 0; ti < tribes.size() && ti < 32; ti++) {
            net::Vec3 p = tribe_pos(tribes[ti]);
            w.f32(p.x); w.f32(p.y); w.f32(p.z);
            w.u8(tribes[ti] == pt ? 1 : 0);
        }
        size_t from = k * per, to = std::min(entries.size(), from + per);
        w.u8((uint8_t)(to - from));
        bool chunk_death_edge = false;
        for (size_t i = from; i < to; i++) {
            const Entry& e = entries[i];
            const bool is_dead_now = e.body || game::is_dead(e.c);
            if (is_dead_now) {
                if (g_host_dead_sent.insert(e.id).second)
                    chunk_death_edge = true;
            } else {
                g_host_dead_sent.erase(e.id);
            }
            net::Vec3 p = game::position(e.c), v = game::velocity(e.c);
            net::Quat q = game::orientation(e.c);
            w.u16(e.id); w.u8(e.tribe); w.u8(e.owner); w.u8((uint8_t)(e.age | (e.body ? kBodyBit : 0)));
            w.f32(p.x); w.f32(p.y); w.f32(p.z);
            w.f32(v.x); w.f32(v.y); w.f32(v.z);
            w.f32(q.x); w.f32(q.y); w.f32(q.z); w.f32(q.w);
            w.f32(is_dead_now ? 0.f : game::health(e.c)); // (BUG-0620 / BUG-2030: dead flag sends 0 HP immediately)
        }
        w.u32(kStateTrailer); // BUG-0365: the host's clock (guests before 0.7.3.4 stop reading before it)
        w.u32((uint32_t)(now * 1000.0));
        if (!infos.empty()) { // BUG-0381: after the trailer (guests before it stop reading at the trailer)
            w.u32(kTribeInfoTag);
            w.u8((uint8_t)infos.size());
            for (auto& i : infos) {
                w.u32(i.key.instance); w.u32(i.key.type); w.u32(i.key.group);
                w.u8(i.arch);
            }
        }
        for (auto& p : C.sess->players())
            if (p.id != 0) {
                for (auto& i : infos) // the host's own creation among them: its records first (creations.h)
                    if (i.key.instance)
                        creations::host_species_out(p.id, {i.key.instance, i.key.type, i.key.group});
                if (chunk_death_edge)
                    C.sess->send_reliable_to(p.id, net::MSG_TRIBE_STATE, w);
                else
                    C.sess->send_unreliable_to(p.id, net::MSG_TRIBE_STATE, w);
            }
    }
    if (!g_host_dead_sent.empty()) {
        for (auto it = g_host_dead_sent.begin(); it != g_host_dead_sent.end();)
            it = g_host.members.has(*it) ? std::next(it) : g_host_dead_sent.erase(it);
    }
    send_member_anims(now); // BUG-0569
    send_member_max_hp(now); // BUG-1856
    send_member_air();      // BUG-0946
}

// BUG-0744: a guest's gather order on a loose fruit (cFruit, noun 0x2C9CC91) its game has and the host's has not within
// 8 m (each game's fruit roll and are recycled their own way, BUG-0472 / BUG-0497) was rejected: the guest's members
// stood. With the fix the host takes the nearest tree with fruit left (cTreeData +0x48 != 0) within 12 m (the
// usual gather target, CitizenAction 2), else its own nearest fruit within 15 m, so the order is a gather on both games.
// `coop.fix tribe.fruit_order off`: rejected (0.7.11).
static bool g_fruit_order_fix = true;
COOP_FIX("tribe.fruit_order", "BUG-0744", g_fruit_order_fix,
         "tribe: a guest's gather order on a fruit the host's game does not have there gathers the host's nearest fruit or fruit tree");
uint32_t g_fruit_orders_moved;
// BUG-1494 (audit TR-8): fruit_instead read cTreeData +0x48 and +0x4C as one u64; +0x4C is every fruit slot of the tree
// (0x07 / 0x1F, never 0: docs/re/tribe.md CORRECTION 2026-11-13, two u32 masks), so a picked-empty tree passed and the
// guest's members walked to it and gathered nothing. Now only +0x48 (the fruit left, as for_each_tree_pos reads it).
// `coop.fix tribe.tree_mask off`: the u64 read (0.7.16.1).
static bool g_tree_mask_fix = true;
COOP_FIX("tribe.tree_mask", "BUG-1494", g_tree_mask_fix,
         "tribe: a guest's gather order on a fruit the host lacks never goes to a tree with no fruit left");
static void* fruit_instead(const net::Vec3& pos)
{
    void* best = nullptr;
    float bd = 12.f;
    for_each_tree([&](void* t, const net::Vec3& p) {
        float d = net::dist(p, pos);
        if (d < bd && tribe_logic::tree_has_fruit(g_tree_mask_fix, F<uint32_t>(t, 0x48), F<uint32_t>(t, 0x4C))) {
            bd = d;
            best = t;
        }
    });
    return best ? best : game::find_object(kFruitNoun, pos, 15.f);
}

// BUG-1053 (class BUG-0426, the live pointer package L2 of 0.7.14): the host ran a guest's command on the members and
// targets of its table g_hm, rebuilt from the game's lists only every kHostInterval: a member the host's game removed
// since (taken out of its tribe and destroyed, a raid's fall) was still there, and DoAction got the destroyed citizen
// as the order's target (or the member, checked by its own memory only, object_alive). Now a member or target of the
// table is used only while it is the same object in the game's list (game::alive with the serial the table kept,
// inside the frame's game::LiveScope: one walk); else the command is rejected as gone. The same check guards
// give_on_host and near_own_chief (a hook inside the game's update: the list is walked there).
// `coop.fix tribe.cmd_listed off`: the table's pointers as they were (0.7.13).
bool g_cmd_listed_fix = true;
COOP_FIX("tribe.cmd_listed", "BUG-1053", g_cmd_listed_fix,
         "tribe: the host never runs a guest's order on a member or target its game removed since the last table cycle");
uint32_t g_cmd_gone;
// host: c of g_hm is the member the table made it for and in the game's list now
static bool hm_live(void* c)
{
    HEntry* it = hm_of(c);
    if (!it)
        return false;
    if (!g_cmd_listed_fix || game::alive(game::LiveRef{c, it->ref.serial, kMemberNoun}))
        return true;
    g_cmd_gone++;
    return false;
}

// BUG-0899: Host-side friendly fire attack orders between members of different players inside the shared player tribe.
struct FfOrder {
    uint16_t victim_id = 0;
    double next_walk = 0, next_hit = 0;
};
static std::unordered_map<uint16_t, FfOrder> g_ff_orders;
static uint32_t g_ff_orders_total;

void ff_clear_orders()
{
    g_ff_orders.clear();
    ff_note_counts(g_ff_orders_total, 0);
}

void ff_cancel_member(uint16_t id)
{
    g_ff_orders.erase(id);
    ff_note_counts(g_ff_orders_total, (uint32_t)g_ff_orders.size());
}

bool ff_try_order(uint16_t att_id, uint8_t att_owner, void* target, int action)
{
    if (tribe_rivals::active()) {
        ff_cancel_member(att_id);
        return false; // BUG-1554: Tribe Rivals uses separate player tribes + War PvP, never same-tribe FF
    }
    void* pt = player_tribe();
    if (!pt || action != 7 || !target || !is_citizen(target) || F<void*>(target, kOwnerTribeOff) != pt) {
        ff_cancel_member(att_id);
        return false;
    }
    HEntry* vh = hm_of(target);
    if (!vh || vh->data.owner >= tribe_logic::kNobody || vh->data.owner == att_owner) {
        ff_cancel_member(att_id);
        return false;
    }
    if (!tribe_logic::can_ff_target(ff_on(), att_owner, vh->data.owner)) {
        ff_cancel_member(att_id);
        return true; // refuse same-tribe cross-player attack while FF is off
    }
    double now = H->time_seconds();
    g_ff_orders[att_id] = {vh->id, 0.0, now + 0.15};
    g_ff_orders_total++;
    ff_note_counts(g_ff_orders_total, (uint32_t)g_ff_orders.size());
    return true;
}

void ff_host_tick(double now)
{
    if (g_ff_orders.empty())
        return;
    if (!ff_on() || !is_host() || !active() || tribe_rivals::active()) {
        ff_clear_orders();
        return;
    }
    void* pt = player_tribe();
    if (!pt) {
        ff_clear_orders();
        return;
    }
    for (auto it = g_ff_orders.begin(); it != g_ff_orders.end();) {
        HEntry* ah = g_host.members.find(it->first);
        HEntry* vh = g_host.members.find(it->second.victim_id);
        void* ac = ah ? ah->ref.p : nullptr;
        void* vc = vh ? vh->ref.p : nullptr;
        bool ok = ac && vc && hm_live(ac) && hm_live(vc) && F<void*>(ac, kOwnerTribeOff) == pt &&
                  F<void*>(vc, kOwnerTribeOff) == pt && !game::is_dead(ac) && !game::is_dead(vc) &&
                  game::health(ac) > 0 && game::health(vc) > 0 &&
                  tribe_logic::can_ff_target(true, ah->data.owner, vh->data.owner);
        if (!ok) {
            it = g_ff_orders.erase(it);
            continue;
        }
        net::Vec3 ap = game::position(ac), vp = game::position(vc);
        float d = net::dist(ap, vp);
        auto step = tribe_logic::ff_combat_step(d, now, it->second.next_walk, it->second.next_hit);
        if (step == tribe_logic::FfStep::Walk) {
            void* rec = thiscall<void*>(a_DoAction, ac, 4, (void*)nullptr, (void*)nullptr);
            float p[3] = {vp.x, vp.y, vp.z};
            if (rec)
                thiscall<void>(a_SetValueVector3, (uint8_t*)rec + 0x39, (const float*)p);
            it->second.next_walk = now + 0.5;
        } else if (step == tribe_logic::FfStep::Hit) {
            note_healer_ff_damage(it->second.victim_id, now); // GD-11: exclude FF damage from healer food bonus
            ff_deal_hit(vc, ac, 8.f);
            it->second.next_hit = now + 1.2;
        }
        ++it;
    }
    ff_note_counts(g_ff_orders_total, (uint32_t)g_ff_orders.size());
}

static void* resolve_target(const Target& t)
{
    if (t.kind == 1) {
        void* c = hm_obj(t.id);
        if (!c)
            return nullptr;
        return !g_cmd_listed_fix || hm_live(c) ? c : nullptr; // (BUG-1053)
    }
    if (t.kind == 2 && t.noun) {
        void* o = game::find_object(t.noun, t.pos, 8.f);
        // BUG-1856: Older guests send cHitSphere (0x02E72CAE) when targeting an enemy baby; unwrap to cCreatureCitizen*.
        if (o && t.noun == 0x02E72CAEu && skg::readable((const uint8_t*)o + 0x24C, 4)) {
            void* owner = F<void*>(o, 0x24C);
            if (owner && game::listed(owner, kMemberNoun))
                return owner;
        }
        return o;
    }
    if (t.kind == 3)
        return find_tree(t.pos, 1.f);
    return nullptr;
}

// host: members of `from` change hands (a gift); owners travel with the snapshots
void give_on_host(uint8_t from, uint8_t to, const std::vector<uint16_t>& ids)
{
    if (tribe_rivals::active()) // BUG-1680: no unit transfers in Tribe Rivals
        return;
    void* pt = player_tribe();
    double now = H ? H->time_seconds() : 0.0;
    int n = 0;
    int blocked = 0;
    for (uint16_t id : ids) {
        HEntry* hm = g_host.members.find(id);
        void* c = hm ? hm->ref.p : nullptr;
        if (!c || hm->data.owner != from || (g_cmd_listed_fix && !hm_live(c)) || // (BUG-1053)
            F<void*>(c, kOwnerTribeOff) != pt)
            continue;
        // GD-31 (BUG-1810): Block gifting recently damaged (< 15s) members or a chief while owner rescue CD is active.
        if (!tribe_logic::can_give_member(is_chief(c), now, member_last_damaged_at(id), chief_last_saved_at(from))) {
            blocked++;
            continue;
        }
        hm->data.owner = to;
        member_claim(c, to, 2); // E1 (BUG-1154): the receiver's from now on
        n++;
    }
    g_gifts += n;
    if (n && C.notice) {
        char b[200];
        snprintf(b, sizeof b,
                 n == 1 ? i18n::tr("%s gave %d tribe member to %s") : i18n::tr("%s gave %d tribe members to %s"),
                 C.sess->name_of(from).c_str(), n, C.sess->name_of(to).c_str());
        C.notice(b);
    }
    else if (!n && blocked && C.notice)
        C.notice(C.sess->name_of(from) + ": " +
                 i18n::tr("cannot gift a recently damaged member or a chief on rescue cooldown"));
}
// BUG-1068: "a village only guests raided falls without counting for the stage's goal". The goal bar counts a village
// when its cTribeToTribeMission ends (TribeToTribeMission_Update 0xC2F750 sees the conquered flag +0x556 or the
// alliance, docs/re/tribe.md#tribe-conquest-sync); the mission is made by TribeMission_SetTargetTribe 0xCD3D70, which
// the host's game calls from its own input only (DoActionGeneric 0xCD0C20, input actions 0xC raid / 0xE, 0x10 gift).
// A guest's order runs here through DoAction without it: the village had no mission, its fall counted nothing.
// Now a guest's raid (CitizenAction 15) or gift (9) on another tribe's object makes that village's mission as the
// host's click does (wsync::goal_target: SetTargetTribe outside the frame; the goal card follows it, as for the host's
// own clicks). `coop.fix tribe.guest_mission off`: 0.7.13.
static bool g_guest_mission_fix = true;
COOP_FIX("tribe.guest_mission", "BUG-1068", g_guest_mission_fix,
         "tribe: a village the guests raid or give gifts to counts for the stage's goal, as one the host acts on");
uint32_t g_guest_missions;
// the village (cTribe) of an order's target: the tribe itself, a hut (+0x230), a tool (+0x1F8), a member (+0x1014),
// or a food mat (0x629BAFE, matched via cTribe +0x260 mpFoodMat, BUG-1573)
static void* tribe_of_target_obj(void* o)
{
    if (!o || !game::object_alive(o))
        return nullptr;
    uint32_t noun = game::noun_id(o);
    if (noun == 0x629BAFEu) { // kFoodMatNoun: find owning tribe via mpFoodMat (+0x260)
        for (void* t : all_tribes())
            if (t && skg::readable((uint8_t*)t + 0x260, 4) && F<void*>(t, 0x260) == o)
                return t;
        return nullptr;
    }
    if (noun == 0x018C431Cu && skg::readable((uint8_t*)o + 0x128, 4)) { // cGameBundle on a tribe's food mat
        void* cont = F<void*>(o, 0x128);
        for (void* t : all_tribes()) {
            if (!t || !skg::readable((uint8_t*)t + 0x20C, 0x10))
                continue;
            if (cont && cont == (uint8_t*)t + 0x20C)
                return t;
            void** b = F<void**>(t, 0x210);
            void** e = F<void**>(t, 0x214);
            if (b && e > b && (e - b) <= 64 && skg::readable(b, (size_t)(e - b) * sizeof(void*)))
                for (void** it = b; it < e; ++it)
                    if (*it == o)
                        return t;
        }
        return nullptr;
    }
    void* t = noun == kTribeNoun        ? o
              : noun == 0x1E4DAAEu      ? F<void*>(o, 0x230)          // cTribeHut (docs/re/tribe.md "Raids on buildings")
              : noun == 0x18C8F0Cu      ? F<void*>(o, 0x1F8)          // cTribeTool
              : noun == 0x18EB4B7u      ? F<void*>(o, kOwnerTribeOff) // cCreatureCitizen
                                        : nullptr;
    if (!t)
        return nullptr;
    auto ts = all_tribes();
    return std::find(ts.begin(), ts.end(), t) != ts.end() ? t : nullptr;
}

void* target_village(void* o)
{
    void* t = tribe_of_target_obj(o);
    return (!t || t == player_tribe()) ? nullptr : t;
}

// BUG-1561 / BUG-2166: defined in tribe.cpp (keeps tribe_internal.h untouched)
extern bool g_guest_social_fix;
bool host_social_play(uint8_t from, uint32_t slot, const std::vector<uint16_t>& ids);
void baby_on_host_receipt(uint8_t from, const net::Vec3& pos, const tribe_logic::BabyReceipt& receipt);
// BUG-1564: defined in tribe_abilities.cpp.
bool queue_consequence_ability(uint8_t from, int type);

static_assert(wire::tribe_cmd::kKindMoveTool == tribe_logic::kCmdMoveTool,
              "wire::tribe_cmd::kKindMoveTool must match tribe_logic::kCmdMoveTool");

void host_command(uint8_t from, net::Reader& r)
{
    wire::tribe_cmd::Command cmd;
    if (!cmd.read(r)) { // BUG-1718 / BUG-1999: structured decode + finite coords/quat + id cap
        g_cmds_rejected++;
        return;
    }
    const uint8_t kind = cmd.kind;
    const std::vector<uint16_t>& ids = cmd.ids;
    const int action = (int)cmd.action;
    const Target tgt{cmd.target.kind, cmd.target.id, cmd.target.noun, cmd.target.pos};
    const net::Vec3& pos = cmd.pos;
    if (kind == CMD_BABY) { // BUG-0671 / BUG-2166
        tribe_logic::BabyReceipt receipt{};
        if (g_guest_baby_fix && from != 0 && game::mode_id() == modes::kTribe && C.sess &&
            net::is_player(*C.sess, from) && !own_world::peer_elsewhere(from) &&
            tribe_logic::read_baby_receipt(r, receipt))
            baby_on_host_receipt(from, pos, receipt);
        else
            g_cmds_rejected++;
        return;
    }
    if (kind == CMD_CONQUER) { // BUG-0879: allow NPC village away conquest in both Together and Tribe Rivals
        if (g_away_conquest_fix && from != 0 && game::mode_id() == modes::kTribe && C.sess &&
            net::is_player(*C.sess, from) && !own_world::peer_elsewhere(from))
            conquer_on_host(from, pos);
        else
            g_cmds_rejected++;
        return;
    }
    if (kind == CMD_GIVE) { // RTS-14: no unit transfers in Tribe Rivals
        if (!tribe_rivals::active() && action >= 0 && action <= 0xFF && net::is_player(*C.sess, (uint8_t)action))
            give_on_host(from, (uint8_t)action, ids);
        else
            g_cmds_rejected++;
        return;
    }
    if (kind == tribe_logic::kCmdSocialPlay) { // BUG-1561: guest plays instrument slot 3/4/5 during Tribal social performance
        if (!host_social_play(from, (uint32_t)action, ids))
            g_cmds_rejected++;
        return;
    }
    if (kind == tribe_logic::kCmdConsequenceAbility) { // BUG-1564: guest activates Tribe consequence ability (types 52..57)
        if (!queue_consequence_ability(from, action))
            g_cmds_rejected++;
        return;
    }
    if (kind == tribe_logic::kCmdSellTool) { // BUG-1642: Together guest sells a tool shack
        if (!host_sell_together_tool(from, action))
            g_cmds_rejected++;
        return;
    }
    if (kind == tribe_logic::kCmdMoveTool) { // BUG-1662 / BUG-1718 / BUG-1778 (TRIBE-14): guest moves/rotates a tool shack
        extern bool host_move_tool_ex(uint8_t, int, const net::Vec3&, const net::Vec3&, const net::Quat&, bool);
        if (!cmd.has_move_ext || !host_move_tool_ex(from, action, tgt.pos, pos, cmd.rot, cmd.is_final))
            g_cmds_rejected++;
        return;
    }
    if (kind == tribe_logic::kCmdStanceEmote) { // BUG-1662: guest stance toggle cheer/threaten emote
        if (!host_stance_emote(from, action, ids))
            g_cmds_rejected++;
        return;
    }
    // CitizenAction values of the game's own orders are 0..28 (docs/re/tribe.md 2)
    if (kind == CMD_ACTION && (action < 0 || action > 28)) {
        g_cmds_rejected++;
        return;
    }
    if (kind != CMD_ACTION && kind != CMD_WALK)
        return;
    void* pt = player_tribe();
    const bool rivals_on = tribe_rivals::active();
    void* sender_tribe = rivals_on ? tribe_rivals::tribe_of_player(from) : pt; // WP-R4 (BUG-1548)
    void* target = kind == CMD_ACTION ? resolve_target(tgt) : nullptr;
    char b[160];
    snprintf(b, sizeof b, "from=%u kind=%u n=%u action=%d target=%u/%u/%X (%.1f %.1f %.1f) -> %p", from, kind,
             (unsigned)ids.size(), action, tgt.kind, tgt.id, tgt.noun, tgt.pos.x, tgt.pos.y, tgt.pos.z, target);
    g_last_cmd = b;
    if (kind == CMD_ACTION && !target && g_fruit_order_fix && tgt.kind == 2 && tgt.noun == kFruitNoun && action == 2 &&
        (target = fruit_instead(tgt.pos))) { // BUG-0744
        g_fruit_orders_moved++;
        char m[96];
        snprintf(m, sizeof m, " (no such fruit here: %s %p instead)", is_tree(target) ? "tree" : "fruit", target);
        g_last_cmd += m;
    }
    if (kind == CMD_ACTION && tgt.kind != 0 && !target) {
        g_cmds_rejected++;
        g_last_cmd += tgt.kind == 1 && g_host.members.has(tgt.id) ? " rejected: the target is gone (BUG-1053)" : " rejected: no such target here";
        return; // the object is gone on the host
    }
    // P0-12: Gate Action 26 (social performance) on non-null sender_tribe+0x11C (mpLeader) so CommunityApproach::Start
    // (NULL+0xC0) and SOCIAL_BAND_PLAY_Tick (NULL+0xB20) cannot crash Host when Chieftain is dead/respawning.
    if (kind == CMD_ACTION && action == 26) {
        const bool has_leader = sender_tribe && skg::readable((const uint8_t*)sender_tribe + 0x11C, 4) &&
                                F<void*>(sender_tribe, 0x11C) != nullptr;
        if (!tribe_logic::can_dispatch_social_action(has_leader)) {
            g_cmds_rejected++;
            g_last_cmd += " rejected: tribe has no chieftain (+0x11C null, P0-12)";
            H->log(M, SK_WARN, "tribe: rejected player %u social order (action 26): tribe %p has null +0x11C (P0-12)",
                   from, sender_tribe);
            return;
        }
    }
    // BUG-1986: In Tribe Together, merge Action 26 (socialize) into an existing active SocialSession on the same
    // enemy tribe so Host and Guest villagers always join ONE shared performance regardless of which villager they clicked.
    if (kind == CMD_ACTION && action == 26 && target && !rivals_on) {
        if (void* merged = find_together_social_merge_target(target))
            target = merged;
    }
    // BUG-1554 & BUG-1571: In Tribe Rivals, bypass ff_try_order and gate hostile rival orders on rivals::at_war()
    // and wipe PvP immunity.
    uint8_t target_owner = tribe_rivals::kNoOwner;
    if (rivals_on && kind == CMD_ACTION && target) {
        if (void* tt = tribe_of_target_obj(target))
            target_owner = tribe_rivals::owner_of_tribe(tt);
    }
    bool at_war_target = rivals_on && rivals::valid_player(target_owner) && rivals::at_war(from, target_owner);
    bool vic_immune = rivals_on && rivals::valid_player(target_owner) && tribe_rivals::is_immune(target_owner);
    auto order_dec = tribe_rivals::decide_host_order(rivals_on, action, from, target_owner, at_war_target, vic_immune);

    // BUG-1642: Reconstruct stack App::Property Vector3 (type 0x31) for Fishing Action 1 hotspot.
    uint8_t fish_prop[0x18] = {};
    void* action_prop = nullptr;
    if (kind == CMD_ACTION && action == 1 && a_PropInitVec3 && std::isfinite(pos.x) && std::isfinite(pos.y) &&
        std::isfinite(pos.z) && (pos.x != 0.f || pos.y != 0.f || pos.z != 0.f)) {
        float pv[3] = {pos.x, pos.y, pos.z};
        thiscall<void*>(a_PropInitVec3, fish_prop, (const float*)pv);
        action_prop = fish_prop;
    }

    // BUG-1854 / TCV-07 (#232): Shared Chieftain fallback when total living adults < players.size() and `from` has 0 living adults.
    size_t sender_total_living = 0, sender_own_living = 0;
    if (!rivals_on && sender_tribe) {
        for (void* m : members(sender_tribe)) {
            if (!is_living_adult(m))
                continue;
            sender_total_living++;
            if (HEntry* mh = hm_of(m); mh && mh->data.owner == from)
                sender_own_living++;
        }
    }
    const size_t player_count = C.sess ? C.sess->players().size() : 1;

    // BUG-1718: Validate owned live citizens BEFORE running Action 25 DomesticateAnimal.
    struct ValidOrderMember {
        uint16_t id;
        uint8_t owner;
        void* c;
    };
    std::vector<ValidOrderMember> valid_members;
    valid_members.reserve(ids.size());
    for (uint16_t id : ids) {
        HEntry* hm = g_host.members.find(id);
        void* c = hm ? hm->ref.p : nullptr;
        if (!c) {
            g_cmds_rejected++;
            continue;
        }
        bool owner_ok = (hm->data.owner == from) ||
                        tribe_logic::allow_shared_chieftain(rivals_on, sender_total_living, player_count,
                                                            sender_own_living, hm->data.owner);
        if (!owner_ok ||
            (g_cmd_listed_fix ? !hm_live(c) : !game::object_alive(c)) || F<void*>(c, kOwnerTribeOff) != sender_tribe) { // (BUG-1053)
            g_cmds_rejected++;
            continue;
        }
        valid_members.push_back({id, hm->data.owner, c});
    }

    int eff_action = action;
    uint8_t eff_kind = kind;
    net::Vec3 eff_pos = pos;

    // BUG-1882 & BUG-2028: Action 13 (egg) requires an existing egg pen (+0x19C8), while Action 25 (tame)
    // creates +0x19C4 on the first pet inside DomesticateAnimal -> SetupDomesticatedHerd (0x00C90080), which
    // requires tribe+0x2D4 (kTribeStampPropOff) != nullptr. Pre-check +0x2D4 here and verify +0x19C4 after
    // domesticate_animal() before dispatching Action 25.
    if (eff_kind == CMD_ACTION && eff_action == 13) {
        const bool has_egg_pen = sender_tribe && skg::readable((const uint8_t*)sender_tribe + 0x19C4, 8) &&
                                 F<void*>(sender_tribe, 0x19C8) != nullptr;
        if (!has_egg_pen) {
            g_cmds_rejected++;
            g_last_cmd += " rejected: tribe has no egg pen (BUG-1882)";
            H->log(M, SK_WARN, "tribe: rejected player %u egg order (action 13): tribe %p has no egg pen (BUG-1882)",
                   from, sender_tribe);
            return;
        }
    } else if (eff_kind == CMD_ACTION && eff_action == 25) {
        const bool can_setup_pen = sender_tribe && skg::readable((const uint8_t*)sender_tribe + kTribeStampPropOff, 4) &&
                                   F<void*>(sender_tribe, kTribeStampPropOff) != nullptr;
        if (!can_setup_pen) {
            g_cmds_rejected++;
            g_last_cmd += " rejected: tribe has no layout prop +0x2D4 for animal pen (BUG-1882/BUG-2028)";
            H->log(M, SK_WARN,
                   "tribe: rejected player %u tame order (action 25): tribe %p has null +0x2D4 (BUG-1882/BUG-2028)",
                   from, sender_tribe);
            return;
        }
    }

    // BUG-1642 / BUG-1718 / BUG-1777 (TRIBE-07) / BUG-2028: Match vanilla DoActionGeneric (0x00CD13DF..0x00CD149D):
    // call DomesticateAnimal ONLY when species_rel == 6 (Allied); rewrite Friendly (species_rel == 4) to Action 20
    // (FeedWild, 0x00D9DC40) so wild animals are never prematurely painted; verify animal pen +0x19C4 exists after
    // domesticate_animal() and dispatch Action 25 to ONLY 1 closest live adult (group 0x05656480 allows 1 citizen).
    if (eff_kind == CMD_ACTION && eff_action == 25 && target && sender_tribe) {
        const net::Vec3 tpos = game::position(target);
        size_t live_adult_n = 0;
        float min_d = 1e9f;
        int best_adult_idx = -1;
        for (size_t i = 0; i < valid_members.size(); i++) {
            void* c = valid_members[i].c;
            if (!game::is_dead(c) && skg::readable((const uint8_t*)c + kAgeOff, 1) && F<uint8_t>(c, kAgeOff) == 1) {
                live_adult_n++;
                float d = net::dist(game::position(c), tpos);
                if (d < min_d) {
                    min_d = d;
                    best_adult_idx = (int)i;
                }
            }
        }
        bool walk_only_order = false;
        auto count_live_dom_pets = [](void* tribe) -> size_t {
            if (!tribe || !skg::readable((const uint8_t*)tribe + 0x19CC, 4))
                return 0;
            void* dom_h = F<void*>(tribe, 0x19CC);
            if (!dom_h || !skg::readable((const uint8_t*)dom_h + 0x40, 8))
                return 0;
            void** hb = F<void**>(dom_h, 0x40);
            void** he = F<void**>(dom_h, 0x44);
            if (!hb || he < hb || (size_t)(he - hb) > 16 || !skg::readable(hb, (size_t)(he - hb) * sizeof(void*)))
                return 0;
            size_t cnt = 0;
            for (void** it = hb; it < he; ++it)
                if (*it && game::listed(*it, 0x18EB45Eu) && !game::is_dead(*it))
                    cnt++;
            return cnt;
        };
        if (game::noun_id(target) == 0x18EB45Eu && !is_domesticated_animal(target, sender_tribe)) {
            auto dom_dec = tribe_logic::decide_domesticate_order(live_adult_n, is_epic_animal(target),
                                                                 animal_species_rel(target), min_d);
            if (dom_dec == tribe_logic::DomesticateAction::Reject) {
                g_cmds_rejected++;
                g_last_cmd += " rejected: domesticate preconditions failed (BUG-1718/BUG-1777/BUG-2028)";
                return;
            }
            if (dom_dec == tribe_logic::DomesticateAction::FeedWild) {
                eff_action = tribe_logic::kActionFeedWild;
                g_last_cmd += " (rewritten Friendly tame -> FeedWild action 20: BUG-2028)";
            } else if (dom_dec == tribe_logic::DomesticateAction::DomesticateNow) {
                // Pass 2 #302 P2 #6: Enforce actual pen capacity (< 3 live pets) and verify domestication succeeded.
                if (!tribe_logic::can_domesticate_with_pen_count(count_live_dom_pets(sender_tribe))) {
                    g_cmds_rejected++;
                    g_last_cmd += " rejected: animal pen full (3/3 pets)";
                    return;
                }
                if (!domesticate_animal(target, sender_tribe) || !is_domesticated_animal(target, sender_tribe)) {
                    g_cmds_rejected++;
                    g_last_cmd += " rejected: domesticate_animal failed";
                    return;
                }
            } else if (dom_dec == tribe_logic::DomesticateAction::WalkOnly) {
                // Pass 2 #302 P2 #6: Always convert distant (>80m) undomesticated pet clicks to CMD_WALK even when
                // the pen already exists, matching retail DoActionGeneric instead of running Action 25 on a wild pet.
                walk_only_order = true;
            }
        }
        if (eff_action == 25) {
            if (best_adult_idx < 0) {
                g_cmds_rejected++;
                g_last_cmd += " rejected: no live adult for tame (BUG-2028)";
                return;
            }
            if (walk_only_order) {
                eff_kind = CMD_WALK;
                eff_pos = tpos;
            } else {
                const bool has_pen = skg::readable((const uint8_t*)sender_tribe + 0x19C4, 4) &&
                                     F<void*>(sender_tribe, 0x19C4) != nullptr;
                if (!has_pen) {
                    g_cmds_rejected++;
                    g_last_cmd += " rejected: tribe animal pen +0x19C4 still null after domesticate (BUG-1882/BUG-2028)";
                    H->log(M, SK_WARN,
                           "tribe: rejected player %u tame order (action 25): tribe %p +0x19C4 still null (BUG-2028)",
                           from, sender_tribe);
                    return;
                }
                ValidOrderMember single = valid_members[(size_t)best_adult_idx];
                valid_members.clear();
                valid_members.push_back(single);
            }
        }
    }

    int ran = 0;
    for (const auto& vm : valid_members) {
        uint16_t id = vm.id;
        void* c = vm.c;
        if (eff_kind == CMD_WALK) {
            ff_cancel_member(id);
            clear_tame_bone_loop(c, true); // BUG-2028: cleanly exit stuck Action 25 / bone 0xC before walking
            void* rec = thiscall<void*>(a_DoAction, c, 4, (void*)nullptr, (void*)nullptr);
            float p[3] = {eff_pos.x, eff_pos.y, eff_pos.z};
            if (rec)
                thiscall<void>(a_SetValueVector3, (uint8_t*)rec + 0x39, (const float*)p);
        } else if (order_dec == tribe_rivals::OrderDecision::BlockHostile) {
            g_cmds_rejected++;
            continue;
        } else if (order_dec == tribe_rivals::OrderDecision::RunFriendlyFire) {
            clear_tame_bone_loop(c, true);
            if (!ff_try_order(id, vm.owner, target, eff_action))
                thiscall<void*>(a_DoAction, c, eff_action, target, action_prop);
        } else {
            if (eff_action != tribe_logic::kActionTamePet)
                clear_tame_bone_loop(c, true); // BUG-2028: cleanly exit stuck Action 25 / bone 0xC on Eat/non-tame order
            thiscall<void*>(a_DoAction, c, eff_action, target, action_prop);
        }
        g_cmds_done++;
        ran++;
    }
    // Ignore empty or stale orders, including ones still in flight when the tribe was wiped.
    if (ran && rivals_on && order_dec == tribe_rivals::OrderDecision::AllowNative &&
        tribe_rivals::is_hostile_citizen_action(action) && rivals::valid_player(target_owner) && target_owner != from)
        tribe_rivals::note_pvp_aggression(from, target_owner);
    // BUG-1068 / BUG-1561 / BUG-2030: the village's goal mission, as the host's own raid, gift, or social performance
    // click makes it (skipping villages already credited in TribeStage+0x40 mGoalProgressHistory).
    // BUG-1554: in Tribe Rivals, guest NPC raids/gifts belong to the guest, never the host's goal bar.
    if (ran && g_guest_mission_fix && !rivals_on && eff_kind == CMD_ACTION &&
        tribe_logic::guest_mission_action(eff_action, g_guest_social_fix) && from != C.sess->my_id())
        if (void* v = target_village(target); v && !tribe_goal_already_credited(v) && wsync::goal_target(v)) {
            g_guest_missions++;
            g_last_cmd += " (the village's goal mission: BUG-1068)";
        }
}

} // namespace tribe
