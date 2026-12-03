#include "down_time.h"
#include "tribe.h"
#include "cards.h"
#include "chief_arrival.h"
#include "creature_hp.h"
#include "call_guard.h"
#include "lifecycle.h"
#include "player_life.h"

#include <bitset>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <map>
#include <unordered_map>
#include <unordered_set>

#include "civ.h"
#include "coop_ui.h"
#include "sui.h"
#include "creations.h"
#include "founders.h"
#include "identity.h"
#include "party.h"
#include "tribe_late.h"
#include "tribe_seats.h"
#include "world.h"
#include "parties_net.h"
#include "driver.h"
#include "effects.h"
#include "game.h"
#include "progress_debt.h"
#include "modes.h"
#include "mouse.h"
#include "shared.h"
#include "party_food.h"
#include "gamefixes.h"
#include "notify.h"
#include "own_world.h"
#include "npc.h"
#include "savestrip.h"
#include "space_ext.h"
#include "stage_epoch.h"
#include "world.h"
#include "wsync.h"
#include "net/held_cmds.h"
#include "net/ids.h"
#include "net/interp.h"
#include "net/validate.h"
#include "sporekit_game.hpp"
#include "give_up.h"
#include "fixes.h"
#include "settings.h"
#include "fields.h"

using skg::thiscall;
using skg::vcall;

namespace tribe {

static const SkHost* H;
static SkMod* M;
static Ctx C;
static bool g_ok;

// ---- layout (docs/re/tribe.md) ----
constexpr uint32_t kTribeNoun = 0x18C6D19;
constexpr uint32_t kHutNoun = 0x1E4DAAE, kToolNoun = 0x18C8F0C;
constexpr uintptr_t kMembersOff = 0x340;   // cTribe: vector<cCreatureCitizen*>
constexpr uintptr_t kNativeLeaderOff = 0x11C; // cCommunity::mpLeader
constexpr uintptr_t kTribePosOff = 0x124;  // cTribe spatial position
constexpr uintptr_t kOwnerTribeOff = 0x1014; // cCreatureCitizen::mpOwnerTribe
constexpr uintptr_t kAgeOff = 0xB34;       // 0 baby, 1 adult
constexpr uintptr_t kSelectedOff = 0x12C;  // spatial+0x6C IsSelected
static uintptr_t a_CitizenVt; // Simulator::cCreatureCitizen::vftable
constexpr uint32_t kTreeNoun = 0x6ABEE7E;    // cTreeData (planet flora: fruit trees), not a cGameData
static uintptr_t a_TreeVt;    // Simulator::cTreeData::vftable (main vtable)

static uintptr_t a_GetPlayerTribe, a_DoAction, a_SetValueVector3, a_BTTick, a_DoActionForObjects, a_WalkSelected,
    a_SetSelected, a_CreateCitizen, a_AddMember, a_SpawnNpcTribe, a_SetChieftain, a_SetLeader, a_MaxPop;

template <typename T>
static T& F(void* p, uintptr_t off) { return *(T*)((uint8_t*)p + off); }

static bool is_host() { return C.sess && C.sess->role() == net::Role::Host && C.sess->connected(); }
static bool is_guest() { return C.sess && C.sess->role() == net::Role::Client && C.sess->connected(); }
bool active() { return g_ok && C.sess && C.sess->connected() && game::mode_id() == modes::kTribe; }
// BUG-0151: while the host is away (main menu) nothing simulates or orders the guest's members (the
// host sends no states and drops orders outside Tribe): the guest's own game runs their AI and its
// orders until the host is back. `coop.tribe fix away 0`: the old frozen tribe (tests).
static bool g_fix_away = true;
COOP_FIX("tribe.away", "BUG-0151", g_fix_away, "tribe: while the host is away the guest's own game runs its members");
static uint32_t g_away_orders;
static bool local_play() { return g_fix_away && is_guest() && C.host_away && C.host_away(); }

// BUG-9153: while a guest's game shows its own village as the player's (tribe.own_player_village, persp_update), the
// mod keeps meaning the host's village by player_tribe(); native_player_tribe() is the game's field
static void* g_persp_host;
static void* g_own_village; // guest: its own village (members it owns outside the host's), refreshed by guest_tick (BUG-9152)
static bool g_own_player = true; // tribe.own_player_village (BUG-9153, the switch below)
static bool g_food_share = true; // tribe.food_share (BUG-9154, the switch with party_gift)
static bool g_party_wipe = true; // tribe.party_wipe (BUG-9155, the switch with party_wipe)
static void* native_player_tribe()
{
    void* nm = game::noun_manager();
    return nm ? thiscall<void*>(a_GetPlayerTribe, nm) : nullptr;
}
static void* player_tribe()
{
    if (g_persp_host && game::object_alive(g_persp_host)) return g_persp_host;
    return native_player_tribe();
}
// BUG-9153: Tribe_HutStateIs2 (C90730) reads tribe->mpHut without a null check; the Tribe UI's ring code called it
// for a citizen whose owner had no hut right after a guest's game showed its own village as the player's (MSI crash
// 2026-11-12 14:07, read of 0x154). A tribe without a hut has no hut in that state: false.
static uint32_t g_hutless_reads;
static void* g_hutless_last;
using HutState_t = bool(SK_THISCALL*)(void*);
static HutState_t o_HutState;
static bool SK_THISCALL h_HutState(void* tribe)
{
    if (!tribe || IsBadReadPtr((uint8_t*)tribe + 0x368, 4) || !F<void*>(tribe, 0x368)) {
        ++g_hutless_reads;
        g_hutless_last = tribe;
        return false;
    }
    return o_HutState(tribe);
}

static bool is_citizen(void* c) { return c && !IsBadReadPtr(c, 8) && *(uintptr_t*)c == a_CitizenVt; }

static std::vector<void*> members(void* t)
{
    std::vector<void*> v;
    void** b = F<void**>(t, kMembersOff);
    void** e = F<void**>(t, kMembersOff + 4);
    for (void** it = b; it && it < e && v.size() < 256; ++it)
        if (*it && game::object_alive(*it))
            v.push_back(*it);
    return v;
}

bool stage_end()
{
    // cTribeUI +0x28 / +0x29 (the listener's flags) read 0 back in Tribe after the City Hall (lab 20261105-123325):
    // the game's own sign is the player tribe without its food mat (+0x260 = 0, BUG-0585), which a tribe has from its
    // founding to the City Hall
    if (!g_ok || game::mode_id() != modes::kTribe)
        return false;
    void* t = player_tribe();
    return t && !IsBadReadPtr((uint8_t*)t + 0x260, 4) && F<void*>(t, 0x260) == nullptr && !members(t).empty();
}

static std::vector<void*> all_tribes()
{
    std::vector<void*> v;
    game::for_each_object(
        [](void* o, uint32_t noun, void* u) {
            if (noun == kTribeNoun && game::object_alive(o))
                ((std::vector<void*>*)u)->push_back(o);
            return true;
        },
        &v);
    return v;
}

static net::Vec3 tribe_pos(void* t)
{
    auto& p = F<float[3]>(t, kTribePosOff);
    return {p[0], p[1], p[2]};
}

// ---- planet trees (docs/re/tribe.md, "Trees"): the flora object keeps a sorted vector of patches,
// each patch has three fixed_vectors of intrusive_ptr<cTreeData>; a tree's position is at +0x10.
// Gather orders on a fruit tree name a cTreeData, which is no cGameData: it is found by position.
static bool is_tree(void* t) { return t && !IsBadReadPtr(t, 0x20) && *(uintptr_t*)t == a_TreeVt; }

template <typename Fn>
static void for_each_tree(Fn fn)
{
    static uintptr_t get = H->sym("SporeCoop::Flora_Get");
    uint8_t* fl = get ? skg::cdecl_call<uint8_t*>(get) : nullptr;
    if (!fl || IsBadReadPtr(fl + 0x1E5F0, 8))
        return;
    uint8_t* b = F<uint8_t*>(fl, 0x1E5F0);
    uint8_t* e = F<uint8_t*>(fl, 0x1E5F4);
    constexpr size_t kPatch = 0x19A8;
    if (!b || e < b || (size_t)(e - b) % kPatch || (size_t)(e - b) / kPatch > 20000)
        return;
    for (uint8_t* el = b; el < e; el += kPatch) {
        uint8_t* rec = el + 8;
        for (uintptr_t vo : {0x44u, 0x9Cu, 0xF4u}) {
            void** tb = F<void**>(rec, vo);
            void** te = F<void**>(rec, vo + 4);
            if (!tb || te < tb || te - tb > 64 || IsBadReadPtr(tb, (te - tb) * 4))
                continue;
            for (void** it = tb; it < te; ++it)
                if (is_tree(*it))
                    fn(*it, net::Vec3{F<float>(*it, 0x10), F<float>(*it, 0x14), F<float>(*it, 0x18)});
        }
    }
}

static void* find_tree(const net::Vec3& pos, float max_dist)
{
    void* best = nullptr;
    float bd = max_dist;
    for_each_tree([&](void* t, const net::Vec3& p) {
        float d = net::dist(p, pos);
        if (d < bd) {
            bd = d;
            best = t;
        }
    });
    return best;
}

void for_each_tribe_center(void (*fn)(const std::string& key, const net::Vec3& pos, void* user), void* user)
{
    if (!g_ok)
        return;
    void* pt = player_tribe();
    auto tribes = all_tribes();
    for (size_t i = 0; i < tribes.size(); i++)
        fn("tribe" + std::to_string(i) + (tribes[i] == pt ? "p" : ""), tribe_pos(tribes[i]), user);
}

void for_each_tree_pos(void (*fn)(const net::Vec3& pos, bool fruit, void* user), void* user)
{
    if (g_ok) // +0x48: the fruit left (bits, +0x4C = all slots ~): a tree without fruit is no gather target
        for_each_tree([&](void* t, const net::Vec3& p) { fn(p, F<uint32_t>(t, 0x48) != 0, user); });
}

// ---------------- host ----------------
struct HMember {
    uint16_t id;
    uint8_t owner;
    uint32_t bhv_anim = 0; // BUG-0569: the last animation its behaviour tree started
    uint32_t idle_anim = 0; // BUG-0936: the last animation its idle refresh played (its own idle / walk choice)
    uint32_t hold = 0;      // BUG-0914: the hand's started hold modifier last seen (handle), 0 none
    void* tribe = nullptr; // BUG-0620: the tribe whose member list held it last
    double body_since = 0; // BUG-0620: when it left that list dead (its body), 0: in a list
    uint32_t bt_ticks = 0; // BUG-0531 (diagnostics, `coop.tribe ai`): its behaviour tree's ticks in the host's game
    uint32_t serial = 0;   // BUG-0951: its cGameData::mID when the entry was made
};
// BUG-0951 (class BUG-0426): pointers the Tribe code keeps across frames were checked by their own memory (object_alive):
// the host's member table (a new citizen at a freed member's address took its id and its owner), the target ring of a
// guest's attack order (kept up to 120 s: drawn under whatever the game built at the address), the epic animal, the
// babies the host's game made. Now each keeps the object's serial and is used only while it is that object in the
// game's list (game::alive). Old (`coop.fix tribe.kept_refs off`): object_alive.
static bool g_kept_refs_fix = true;
COOP_FIX("tribe.kept_refs", "BUG-0951", g_kept_refs_fix, "tribe: the attack ring, the epic animal, the babies and the host's member table never follow another object the game built where theirs was");
static uint32_t g_kept_stale;
static bool kept_alive(void* o, uint32_t serial, uint32_t noun)
{
    if (!o)
        return false;
    if (!g_kept_refs_fix)
        return game::object_alive(o);
    if (game::alive(game::LiveRef{o, serial, noun}))
        return true;
    g_kept_stale++;
    return false;
}
// BUG-0620 (docs/re/tribe.md#tribe-member-body): a member that dies for good leaves its tribe's member list
// (+0x1014 = 0) while the game keeps its body (the dead flag +0xB5E, in the object list) for 10-20 s more; the host's
// snapshot dropped it at once and the guest removed its mirror: the body lay on the host only (the detector's
// `Tribe:unmatched:citizen`). With tribe.member_body the host sends the body with its last tribe (health 0: the guest's
// mirror plays the death, tribe.ko) while the game keeps it, at most kBodyMax s. Off: dropped at once (0.7.8).
static bool g_member_body_fix = true;
COOP_FIX("tribe.member_body", "BUG-0620", g_member_body_fix,
         "tribe: the body of a member that died lies in every player's game as long as in the host's");
// BUG-0665 (docs/known-issues.md#issue-tribe-join-body): a guest made no mirror for a body entry, so a guest that joined
// or loaded the world while a dead member's body lay on the host had none (its own loaded member of it, alive in the
// shared save, was removed at the end of the cycle as unknown). With tribe.join_body a body entry without a mirror binds
// or spawns one as a live entry does; guest_tick then plays its death (tribe.ko) and takes it out of its tribe
// (detach_body) as for a member that died while the guest was there. Off: no mirror for a body (0.7.10).
static bool g_join_body_fix = true;
COOP_FIX("tribe.join_body", "BUG-0665", g_join_body_fix,
         "tribe: a guest that joins while a dead member's body lies on the host gets a mirror of that body too");
static uint32_t g_join_bodies;
constexpr double kBodyMax = 60.0;
constexpr uint8_t kBodyBit = 0x80; // in a snapshot entry's age byte: a body (the guest takes it out of its tribe too)
// guest: mirrors taken out of their tribe as bodies (destroyed on removal) -> the tribe they were taken out of
static std::unordered_map<void*, void*> g_detached;
static uintptr_t a_BTTerminate; // BUG-0667: SporeCoop::Citizen_BTTerminate (optional)
static uint32_t g_bodies_detached;
// BUG-0667 (docs/re/tribe.md#tribe-body-teardown): a detached body's mirror was destroyed (DestroyInstance) with its
// +0x1014 cleared. The citizen's teardown (0xC1FFE0) shuts its behaviour tree down, and the exit of a node still active
// there reads the tribe: the eat node 0x0461300F's exit 0xDB0C40 releases its food mat spot through
// cTribe_ReleaseSlot(citizen+0x1014 = null) and faulted in cTribe_ToolLayout's map lookup (0xAC9C7D, data 0x39C). A
// mirror's tree runs only while the host is away (local_play), so the node stayed active from then until the destroy
// (long_tribe on rel/0.7.9, the guest froze after the fault). The game's own RemoveMember destroys a member with its
// tribe still set. tribe.body_teardown: the body gets its tribe back right before it is destroyed (when that tribe
// still exists), and a slot release with no tribe is skipped. Off: destroyed with no tribe, no guard (0.7.9 before).
static bool g_body_teardown_fix = true;
COOP_FIX("tribe.body_teardown", "BUG-0667", g_body_teardown_fix,
         "tribe: a guest destroys a dead member's body with its tribe set (its behaviour tree's exits need it), never faults there");
static uint32_t g_teardown_restored, g_slot_null_skipped;
// guest: the mirror leaves its tribe's member and selectable lists as the host's body left its own (not selectable, not
// counted as a member), the object stays until the host's body goes
// BUG-0961: the host's game takes a dead member's card off the roster (the right edge) through the stage's message
// listener (0xCD81F0 -> 0xCD51F0: cast to a citizen, the roster's card removal 0xCCBCE0 on the stage's game UI +0x240);
// a guest's mirror taken out of its tribe here (detach_body) kept its card: the guest's roster showed one member more
// than its tribe (and the host's) had for as long as the play went on (play_tribe's end frame). The card goes with
// the body now, as on the host. Old (`coop.fix tribe.body_card off`): the card stays.
static bool g_body_card_fix = true;
COOP_FIX("tribe.body_card", "BUG-0961", g_body_card_fix,
         "tribe: a member that died on the host leaves the guest's roster too (one card more stayed there)");
static uint32_t g_body_cards;
// the roster's card of c goes (TribeStage_RemoveMemberCard: nothing when c has none); false: no roster to ask
static bool roster_card_off(void* c)
{
    static uintptr_t get = H->sym("SporeCoop::cTribeUI_Get"), off = H->sym("SporeCoop::TribeStage_RemoveMemberCard");
    void* stage = get ? skg::cdecl_call<void*>(get) : nullptr;
    if (!c || !stage || !off || !skg::readable(stage, 0x244) || !F<void*>(stage, 0x240))
        return false;
    thiscall<void>(off, stage, c);
    return true;
}
static void body_card_off(void* c)
{
    if (g_body_card_fix && roster_card_off(c))
        g_body_cards++;
}

static void detach_body(void* c)
{
    void* t = F<void*>(c, 0x1014);
    if (!t || g_detached.count(c))
        return;
    body_card_off(c); // BUG-0961 (while it is still the tribe's member, as the game's message comes)
    for (uintptr_t off : {(uintptr_t)0x340, (uintptr_t)0x354}) {
        void**& b = F<void**>(t, off);
        void**& e = F<void**>(t, off + 4);
        if (!b || e < b || e - b > 256)
            continue;
        void* want = off == 0x340 ? c : (uint8_t*)c + 0xC0;
        void** w = b;
        for (void** it = b; it != e; ++it)
            if (*it != want)
                *w++ = *it;
        for (void** it = w; it != e; ++it)
            *it = nullptr;
        e = w;
    }
    F<uint8_t>(c, 0x12C) = 0; // (not selected)
    // BUG-0667: the body's behaviour tree is ended while its tribe is still set (as the host's body ended its nodes
    // by dying before its game took it out of the tribe): the exits of the nodes a mirror's skipped tree left active
    // (eat, GrabTool, ...) release their spots now, and nothing is left for its teardown, which may come after the
    // tribes are gone (the world's teardown at a menu exit: long_tribe_short 20261107-043030)
    if (g_body_teardown_fix && a_BTTerminate)
        skg::cdecl_call<void>(a_BTTerminate, c);
    F<void*>(c, 0x1014) = nullptr;
    g_detached[c] = t;
    g_bodies_detached++;
}
static uint32_t g_bodies_sent;
static std::unordered_map<void*, HMember> g_hm;
static std::unordered_map<uint16_t, void*> g_hm_by_id;
static uint16_t g_next_id = 1;
static uint32_t g_player_members_seen = 0;
static std::vector<uint8_t> g_split_for; // player ids the player tribe was split for
static founders::Roster g_order_roster; // host opt-in for this world and session only
// BUG-9135 (roadmap phase 3, docs/re/tribe.md#tribe-multi-founders): up to four founders, the host and up to three
// partners, each partner with a village of their own: founding per unseated partner, orders, food, rescue, outfits and
// performances per founder seat, and the campaign rules counting every founder. `coop.fix tribe.multi_founders off`:
// the two-founder co-op as before (exactly two players, seat 1 the only partner).
static bool g_multi_founders = true;
COOP_FIX("tribe.multi_founders", "BUG-9135", g_multi_founders,
         "tribe: a village of their own for every partner (up to four founders); orders, food, rescue and outfits per seat");
static founders::Outfits g_outfits;
struct OutfitVote {
    uint32_t world = 0, token = 0, previous = 0, model = 0;
    uint8_t owner = 0;
    bool ready = false, saved = false, host_entered = false;
    double idle_since = 0; // BUG-9298 (host): since when its player is out of any editor while the host plays Tribe
};
static OutfitVote g_outfit; // guest: its own outfit vote
// host: the outfit vote of each partner founder seat (1..); with tribe.multi_founders off seat 1 only (BUG-9135)
static std::array<OutfitVote, founders::kMaxSeats> g_votes;
static uint32_t g_outfit_serial;
static bool g_outfit_queued;
static double g_outfit_poll;
static double g_outfit_settled;
static bool g_outfit_recovery = true;
COOP_FIX("tribe.outfit_recovery", "BUG-9044", g_outfit_recovery,
         "tribe: accept a new voted outfit from a recognized earlier founder appearance");
// BUG-9298: an outfit vote its player never answered held every campaign save (save_blocker: outfits_pending) and so
// every guest purchase (world::save_pending) for as long as that player stayed: 25 minutes in the 67-dev report. The
// vote's start reached the guest while it was in its own editor and receive_outfit dropped it (Tribe mode only), so the
// guest never sent a result. On: the host ends a vote whose player has been out of any editor for kOutfitVoteIdle s while
// the host plays Tribe (that village keeps its outfit, the player is told); a guest in an editor of the same world keeps
// the vote's start, so its own outfitter's result answers it. Off: the vote waits for the answer as long as the player stays.
static bool g_outfit_vote_timeout = true;
COOP_FIX("tribe.outfit_vote_timeout", "BUG-9298", g_outfit_vote_timeout,
         "tribe: an outfit vote a player does not answer ends 90 s after that player left its editor (saves and purchases go on)");
// the vote's own outfitters reset the clock; the longest answer seen in the code: a guest's outfitter waits up to 90 s for
// its stage to settle (own_editor_tick) and the result is read up to 30 s after it closes (creations' adoption window)
constexpr double kOutfitVoteIdle = 90;
static uint32_t g_outfit_votes_timed_out;
static bool founder_model(size_t seat, uint32_t model)
{
    return model && (g_outfits.contains(seat, model) || g_order_roster.entries[seat].species == model);
}
static bool g_restore_village_orders = true;
static bool g_guest_order_mode;
static bool g_repair_requested, g_repair_served, g_guest_orders_held;
static double g_extra_since = -1;
static uint32_t g_form_skipped;
static int g_food_cycle = -1;
static float g_home_food = -1, g_guest_food = -1; // guest: the host's village and its own
static std::array<float, founders::kMaxSeats> unknown_food()
{
    std::array<float, founders::kMaxSeats> food;
    food.fill(-1);
    return food;
}
static std::array<float, founders::kMaxSeats> g_seat_food = unknown_food(); // host: every founder village's food by seat
static size_t founder_seats();
static void* founder_village(int seat);
static bool g_partner_totems = true; // tribe.partner_totems (BUG-9318, the switch with h_AddSegment)
bool village_orders() { return is_host() ? g_order_roster.guest().faction != 0 : g_guest_order_mode; }
static uint8_t player_of_seat(int seat);
// BUG-9281: on a galaxy planet the party food (its share, gifts, the HUD's line) is the own party's only
static bool g_food_party = true;
COOP_FIX("tribe.food_party", "BUG-9281", g_food_party,
         "tribe: on a galaxy planet the food share, party gifts and the village food line stay within each party");
static bool food_partners(int a_seat, int b_seat)
{
    if (!g_food_party || !parties::galaxy()) return true;
    const uint8_t a = player_of_seat(a_seat), b = player_of_seat(b_seat);
    return a < 0xFE && b < 0xFE && parties::table_key(a) == parties::table_key(b); // (the host knows every party here)
}
std::string village_food_line()
{
    if (!village_orders()) return {};
    if (is_host()) {
        if (!g_food_party || !parties::galaxy())
            return tribe_seats::food_line_host(g_seat_food.data(), founder_seats());
        std::array<float, founders::kMaxSeats> mine = unknown_food(); // the host's party's villages only
        size_t n = 0;
        for (size_t seat = 0; seat < founder_seats() && seat < mine.size(); ++seat)
            if (seat == 0 || food_partners(0, (int)seat))
                mine[n++] = g_seat_food[seat];
        return tribe_seats::food_line_host(mine.data(), n);
    }
    if (g_food_party && parties::galaxy() && C.sess && !parties::same_party(C.sess->my_id(), 0))
        return {}; // (the host is another party's: its food is not this party's)
    return tribe_seats::food_line_guest(g_home_food, g_guest_food, g_multi_founders);
}
// BUG-0671 (below, h_BabyBorn)
using BabyBorn_t = void(SK_THISCALL*)(void*, float, float, float);
static BabyBorn_t o_BabyBorn;
static std::unordered_map<void*, uint8_t> g_born_for; // host: a new member made for a guest -> its owner
static double g_last_send;
static uint16_t g_cycle;
static uint32_t g_cmds_done, g_cmds_rejected;
static std::string g_last_cmd; // the last order (guest: sent, host: done or why it was rejected), tests
struct PerformanceDispatch {
    uint32_t sequence = 0;
    unsigned target = 0, requested = 0, dispatched = 0, records = 0;
    bool deferred = false;
};
static PerformanceDispatch g_perform_dispatch;
static std::string g_last_local; // the host's own last order (tests)
static uint32_t g_local_orders;
static uint32_t g_gifts;

struct FounderRescue {
    uint16_t member = 0;
    uint32_t faction = 0;
    double until = 0, near_since = -1, grace_until = 0;
    net::Vec3 anchor;
    uint32_t attacker_faction = 0;
    bool hut_down = false;
    bool gave_up = false; // BUG-9118: the founder gave up (hold G / a guest's CMD_GIVE_UP): the timer's result now
};
// by founder seat (BUG-9135; two seats before): the host's rescues, a guest's view of them from MSG_TRIBE_STATE
static std::array<FounderRescue, founders::kMaxSeats> g_founder_rescues;
static std::array<std::pair<uint16_t, double>, founders::kMaxSeats> g_remote_rescues;
// BUG-9118: a downed founder waits 30 s for its partner (10 before); `coop.fix tribe.down_30 off`: 10 s
static bool g_down_30 = true;
COOP_FIX("tribe.down_30", "BUG-9118", g_down_30, "tribe: a downed last villager or village waits 30 s for the partner (10 before)");
static double down_time() { return downed::seconds(g_down_30, 10.0); } // BUG-9149: a minute (core.down_60)
static bool g_give_up_now; // coop.giveup (tests)
// the rescue trailer of MSG_TRIBE_STATE: TRRV for two founder seats as before, TRRS for 3+ (tribe_seats.h)
static_assert(tribe_seats::kMaxSeats == founders::kMaxSeats, "tribe_seats.h mirrors founders::kMaxSeats");
// BUG-9016: replacing the guest's citizens discarded their native chief. The
// co-op chief markers do not restore cCommunity::mpLeader or the native staff.
static bool g_native_chiefs_fix = true;
COOP_FIX("tribe.native_chiefs", "BUG-9016", g_native_chiefs_fix, "tribe: mirror the host's native chieftain after a complete citizen snapshot");
static bool g_growth_fix = true;
COOP_FIX("tribe.growth", "BUG-9021", g_growth_fix,
         "tribe: mirror native baby growth without replacing the citizen");
constexpr uint32_t kNativeChiefsTag = 0x46484354; // TCHF
static bool founder_downed(void* c)
{
    auto it = g_hm.find(c);
    if (it == g_hm.end()) return false;
    for (const auto& rescue : g_founder_rescues)
        if (rescue.until > 0 && (rescue.member == it->second.id ||
            (rescue.hut_down && F<uint32_t>(c, 0x30) == rescue.faction))) return true;
    return false;
}

// ---------------- guest ----------------
static float g_test_lift = 0.f; // tests (BUG-0329): `coop.tribe lift <m>` on a guest
struct GMember {
    void* c = nullptr;
    uint16_t id = 0; // the host's member id
    uint8_t tribe = 0, owner = 0xFE, age = 1;
    bool body = false; // BUG-0620: the host's member is a body out of its tribe's list
    net::Vec3 pos, vel;
    net::Quat rot;
    float hp = 0;
    double seen = 0;
    drive::State ds;
    net::SnapshotBuffer buf; // BUG-0365 (tribe.mirror_time): the host's states by its clock
    net::Vec3 aim;           // coop.track: where the driving aimed this frame
    float aim_speed = 0;     // and the host's speed of that state
    float walk_sp = 0;       // BUG-0619: the speed the smoothed target's mirror is walked at (eased in)
    double walk_t = 0;
    bool jittery = false;    // BUG-0619 (diagnostics)
    float lead_sp = -1;      // BUG-0619: the raw lead's speed while the smoothed target drives it (-1: none)
    double held_since = 0, held_said = -1e9; // BUG-0386 (diagnostics)
    double test_undo_until = 0; // tests (BUG-0386, `coop.tribe undo <id> <s>`): this game undoes the mirror's placing
    net::Vec3 test_undo_at{};   // and its walk: where it is held
    double anim_rx_at = 0, anim_fix_at = 0; // BUG-0569: the last relayed start, the last snapshot play
    const char* not_made = nullptr; // BUG-0685: why no mirror was made for it last time (logged when it changes)
    uint32_t serial = 0;            // BUG-0844: c's cGameData::mID when it was bound
    float air_agl = 0;              // BUG-0946: the host's member over the host's ground (m), when it was off it
    double air_at = -1e9;           // and when that came (MSG_NPC_ANIM kind 9)
    bool air = false;               // placed in the air last frame (drive::air_place)
    uint32_t hold_anim = 0;         // BUG-0914: the animation the host's member took its item in (kind 11), 0 none
    double hold_at = -1e9;          // when that came
    bool hold_bound = false;        // the mirror's hold modifier was started in that animation here
    uint32_t hold_anim_bound = 0;   // (that animation)
    int hold_item = 0;              // BUG-0971: the item the host's member holds in that hold (kind 12), 0 unknown
    double hold_play_at = -1e9;     // BUG-0968: when hold_try last started the host's hold animation on the mirror
    double hold_end_at = -1e9;      // the host's last end (reliable): an older start overtaking it is no new hold
    uint32_t relayed_anim = 0;      // BUG-0936: the last animation the relay (kinds 2 / 3 / 10) played on it
};
static std::unordered_map<uint16_t, GMember> g_gm;
// BUG-0844 (class BUG-0426): a mirror's citizen was kept across frames and checked by its own memory (object_alive):
// the game frees a removed citizen later and gives the block to the next citizen it makes (a member of any tribe,
// the guest's own too). While the host's states paused (its editor, the fork's graduation report) the mirror stayed
// bound to that address: the guest then drove a member of another tribe as the host's member, and the snapshot's end
// called RemoveMember through the citizen's owner field (garbage in a freed block: the fork's crash in
// remove_member). Now a mirror's citizen is used only while it is the object bound (the object list of the frame and
// its serial), and RemoveMember runs only on a live tribe that has it in its member vector; a citizen that is not is
// only forgotten. Old (`coop.fix tribe.mirror_member_lifetime off`): object_alive and the owner field.
static bool g_member_lifetime_fix = true;
COOP_FIX("tribe.mirror_member_lifetime", "BUG-0844", g_member_lifetime_fix, "tribe: a guest never moves or removes another tribe's member that the game built where a removed copy of a host's member was");
static uint32_t g_mirror_stale, g_remove_refused;
static bool mirror_ok(const GMember& g)
{
    if (!g.c)
        return false;
    if (!g_member_lifetime_fix)
        return game::object_alive(g.c);
    return game::alive(game::LiveRef{g.c, g.serial, 0x18EB4B7u}); // (kCitizenNoun)
}
// BUG-0685: a guest's log says when a member mirror goes and why one is not made again (at most kMirrorLogMax lines;
// a mirror's "not made" line only when its reason changes)
constexpr uint32_t kMirrorLogMax = 60;
static uint32_t g_mirror_logs;
#define MIRROR_LOG(...) \
    do { \
        if (g_mirror_logs < kMirrorLogMax) { \
            g_mirror_logs++; \
            H->log(M, SK_INFO, __VA_ARGS__); \
        } \
    } while (0)
// BUG-0365 (see mirror_drive)
static bool g_mirror_walk_fix = true, g_mirror_time_fix = true;
COOP_FIX("tribe.mirror_walk", "BUG-0365", g_mirror_walk_fix, "tribe: a guest's mirror of a walking member walks on the host's path instead of stop-and-go and surges");
COOP_FIX("tribe.mirror_time", "BUG-0365", g_mirror_time_fix, "tribe: a guest's mirrors follow the host's states by its clock (an interpolation buffer), not by their arrival");
static uint32_t g_mirror_walks, g_mirror_timed;
// BUG-0444: the mirrors kept their own distance from the planet's centre (own_height, BUG-0329) and were never
// put onto this game's ground: that is the game's own locomotion, and a guest's game does not update its
// citizens for 20-40 s after a cold join (game time paused, no BehaviorTreeTick) or while it is paused. A member
// the host walked up a slope then was placed on the host's path at its old height, deeper and deeper under the
// guest's ground (2.6-3.3 m for ~20 s in tribe_coop's hunt; 9 m in 60 m up a hill, tribe_mirror_ground).
// tribe.mirror_ground: the ground policy of the animal proxies (npc.proxy_ground, BUG-0399, driver.h): a new
// mirror is made on this game's ground when the host's position is under it, a walking one is placed onto it
// (WalkPlace::ground, and out_of_ground for a mirror deeper than its 3 m), a standing one found more than 0.25 m
// under it is teleported onto it (drive::step's ground). `coop.fix tribe.mirror_ground off`: own height only.
static bool g_mirror_ground_fix = true;
COOP_FIX("tribe.mirror_ground", "BUG-0444", g_mirror_ground_fix, "tribe: a guest's mirrors of members are made and kept on this game's ground, never left under it (as the animal proxies)");
static uint32_t g_mirror_grounded; // diagnostics (coop.tribe): standing mirrors put out of the ground
constexpr double kMirrorDelay = 0.2;  // s: the interpolation delay (the host sends every 0.12 s or more)
// tests (BUG-0481): `coop.tribe delay <s>` on a guest: a planted late mirror (play_tribe's sync check must fail)
static double g_test_delay = kMirrorDelay;
// BUG-0974: since the lead (BUG-0425) the mirrors are shown where the host has its members now and the buffer's
// delay is not read, so the planted delay changed nothing and play_tribe passed with it. Now the delay also holds the
// lead target back (net::SnapshotBuffer::test_lag). Off: the delay is the buffer's interpolation delay only (0.7.13).
static bool g_test_lag_fix = true;
COOP_FIX("tribe.test_delay_lead", "BUG-0974", g_test_lag_fix, "tests: coop.tribe delay also delays the mirrors shown by the lead (play_tribe's planted desync)");
constexpr float kMirrorWalkMax = 8.f; // farther off: drive::step (it teleports at 8 m)
// BUG-0386 (`coop.fix tribe.mirror_keep`): a walked member mirror whose placing this game does not keep is moved by
// teleports with the mark until it is on its path again (WalkPlace::keep_lost, the NPC proxies' rule of BUG-0361).
// Observed (tribe_walk_mobile, fix/w45-remote-bodies-2 lab 20261106-172428 #2, track tribe_walk_guest_walks_173129,
// the guest's own member 2 on the guest): from the frame its game's walk took over (game speed 0 -> 11-12 m/s) every
// placing of 0.38-0.40 m was undone and the game moved it 0.03-0.04 m per frame for 0.9 s while its target walked on at
// 9 m/s; the error grew to 8 m and drive::step teleported it. The placing was never counted as lost (under 0.5 m a
// frame) and keep_lost was off for mirrors. Off: placed without the mark always (0.7.9).
static bool g_mirror_keep_fix = true;
COOP_FIX("tribe.mirror_keep", "BUG-0386", g_mirror_keep_fix, "tribe: a member mirror the guest's game holds back (its placing undone) is moved on its path by marked teleports, not left to fall 8 m behind");
// BUG-0619: a member's lead jump up to this is smoothed (a start known late over a mobile network: 2.9-4 m at 9 m/s;
// the lead's cap kMaxLead x 9 m/s = 5.4 m)
constexpr float kMirrorSmoothMax = 6.f; // m
constexpr float kMirrorWalkAcc = 40.f; // m/s2 (BUG-0619)
constexpr float kMirrorWalkOver = 3.f; // m/s: walked at most this faster than the lead itself (BUG-0619)
constexpr double kPathDt = 0.1;       // s: the interpolated path's velocity is taken over this
static std::unordered_map<void*, uint16_t> g_gid_of;
static std::unordered_set<uint16_t> g_cycle_ids;
static net::CycleTracker g_cyc;                    // the cycle being received and its chunks (BUG-0612)
static uint32_t g_incomplete;                      // cycles whose cleanup was skipped (a chunk missing)
// BUG-0612 (the older-cycle part of BUG-0425's umbrella): a late chunk of an older snapshot cycle started that cycle
// again (the newer cycle's chunks forgotten, older states over newer ones). Off: 0.7.8 (any other cycle restarts).
// (Lineages had backported this as BUG-9090; upstream's ticket and text are kept.)
bool g_cycle_order_fix = true;
COOP_FIX("net.cycle_order", "BUG-0612", g_cycle_order_fix, "net: a late chunk of an older Tribe / Civ snapshot or realign planet-list cycle is dropped, not taken as a new cycle (BUG-0886 too)");
static uint32_t g_spawned, g_removed, g_cmds_sent;
static std::vector<void*> g_local_tribe_of; // host tribe index -> local tribe
// BUG-1051: the guest's cycle tracker of the host's Tribe snapshots belongs to that host's session and world: a guest
// that joined another host (or the same one after it restarted its game, whose counter starts at 1 again) dropped
// every snapshot as "older" until the new counter passed the old one (up to an hour). Reset on every session end and
// world change (lifecycle.h; the drop counter `older` stays for the status). Off: kept (0.7.13).
static bool g_cycle_reset_fix = true;
COOP_FIX("tribe.cycle_reset", "BUG-1051", g_cycle_reset_fix, "tribe: a guest's Tribe snapshot cycle starts over with every session and world, so a new or restarted host's snapshots are not dropped as older");
LIFECYCLE_STATE("tribe.cycle", lifecycle::kSession | lifecycle::kWorld, &g_cycle_reset_fix, [] {
    uint32_t older = g_cyc.older;
    g_cyc.reset();
    g_cyc.older = older;
    g_cycle_ids.clear();
}, []() -> size_t { return (g_cyc.have ? 1 : 0) + g_cycle_ids.size(); });
// BUG-1055: the host tribe index -> local tribe map points into the old world after a load (its users check it
// against all_tribes, the test path frametool did not)
WORLD_STATE("tribe.world_map", nullptr, [] { g_local_tribe_of.clear(); }, []() -> size_t {
    size_t n = 0;
    for (void* t : g_local_tribe_of)
        n += t != nullptr;
    return n;
});
// BUG-0672 (tribe.world_map): the mapping outlived the world it was made in. After a load (a warm reset, a received
// world) the guest's wobj tool kind made the host's tool in tribe index i before the new world's first tribe state had
// mapped it again: tribe_of_index gave the old world's freed tribe (its species +0x18CC already released), and the
// tool's SetPosition (0xC9DB80) re-laid that tribe's spots (0xC98940 type 6), which read the species' size: the fault
// at 0xCE6AE7 (data 0x554). On: the mapping is dropped with the world and an entry is used only while it is one of
// this world's tribes. Off: 0.7.9.
static bool g_world_map_fix = true;
COOP_FIX("tribe.world_map", "BUG-0672", g_world_map_fix,
         "tribe: right after a world load the guest never builds the host's tool buildings into a tribe of the old world");
static uint32_t g_map_stale_skipped;
static bool g_state_hold; // tests (BUG-0672): the guest ignores the host's tribe states (the mapping is not renewed)
static double g_march_until;
static uint32_t g_march_click;
static bool g_attack_click;
static bool g_raid_click;
static bool g_equip_click;
static bool g_heal_click;
static bool g_gift_click;
static bool g_perform_click;
static bool g_performance_fix = true;
COOP_FIX("tribe.performance", "BUG-9035", g_performance_fix,
         "tribe: route guest performances and instrument choices through native sessions");
static bool g_gift_orders = true;
COOP_FIX("tribe.gift_orders", "BUG-9033", g_gift_orders,
         "tribe: relay validated guest food gifts through native citizen AI");
// BUG-9185: the host checks a guest's order against a list of the game's own orders; Hunt (10, an animal) and Party
// (12, the fire pit) were not on it, so a guest's right-click on an animal or its fire pit did nothing (the MSI
// 2026-11-13: "rejected=1" for action 12). Off: both refused as before.
static bool g_hunt_party_orders = true;
COOP_FIX("tribe.hunt_party_orders", "BUG-9185", g_hunt_party_orders,
         "tribe: guest villagers can hunt an animal and party at the fire pit by right-click");
static bool g_heal_orders = true;
static bool g_eat_orders = true;
COOP_FIX("tribe.eat_orders", "BUG-9032", g_eat_orders,
         "tribe: guest villagers can eat from their own native food mat");
COOP_FIX("tribe.heal_orders", "BUG-9031", g_heal_orders,
         "tribe: equipped guest healers can heal living founder citizens");
static int g_build_kind;
static bool g_target_ray = true;
COOP_FIX("tribe.target_ray", "BUG-9019", g_target_ray,
         "tribe: visible targets above the home village sphere can be clicked");

static bool target_near_side(const net::Vec3& camera, const net::Vec3& point)
{
    net::Vec3 direction{point.x - camera.x, point.y - camera.y, point.z - camera.z};
    float length = drive::speed(direction);
    if (length < 1) return false;
    float radius = drive::speed(point) * 0.985f;
    float b = (camera.x * direction.x + camera.y * direction.y + camera.z * direction.z) / length;
    float c = camera.x * camera.x + camera.y * camera.y + camera.z * camera.z - radius * radius;
    float disc = b * b - c;
    return disc <= 0 || -b - std::sqrt(disc) >= length - 2;
}
static uint32_t g_building_sequence, g_building_applied;
static double g_building_sent;
static std::unordered_map<uint32_t, uint32_t> g_building_received;

static bool g_equipment_fix = true;
COOP_FIX("tribe.equipment", "BUG-9022", g_equipment_fix,
         "tribe: mirror native citizen specialization and held tool models");
static uint32_t g_equipment_sequence;
static double g_equipment_sent;
static std::unordered_map<uint16_t, uint32_t> g_equipment_received;

static void host_equipment(double now)
{
    if (now - g_equipment_sent < 0.3) return;
    g_equipment_sent = now;
    ++g_equipment_sequence;
    struct Entry { uint16_t id; uint8_t tool, item; };
    std::vector<Entry> entries;
    for (const auto& [citizen, member] : g_hm) {
        if (!game::object_alive(citizen) || !is_citizen(citizen)) continue;
        unsigned tool = F<uint32_t>(citizen, 0x102C), item = F<uint32_t>(citizen, 0xFFC);
        if (tool <= 11 && item <= 23) entries.push_back({member.id, (uint8_t)tool, (uint8_t)item});
    }
    for (size_t start = 0; start < entries.size(); start += 128) {
        net::Writer packet;
        packet.u32(modes::current_world()); packet.u32(g_equipment_sequence);
        size_t end = std::min(start + 128, entries.size());
        packet.u8((uint8_t)(end - start));
        for (size_t i = start; i < end; ++i) {
            packet.u16(entries[i].id); packet.u8(entries[i].tool); packet.u8(entries[i].item);
        }
        C.sess->send_unreliable_to_guests(net::MSG_TRIBE_EQUIPMENT, packet); // 6I A
    }
}

static bool leader_keeps_staff(void* c, int tool); // BUG-0583 (below, with tribe.leader_tool)
static void guest_equipment(net::Reader& packet)
{
    if (!g_equipment_fix) return;
    uint32_t world = packet.u32(), sequence = packet.u32();
    unsigned count = packet.u8();
    if (!packet.ok() || !world || world != modes::current_world() || count > 128 || packet.left() != count * 4) return;
    struct Entry { uint16_t id; uint8_t tool, item; };
    std::vector<Entry> entries;
    for (unsigned i = 0; i < count; ++i) {
        Entry e{packet.u16(), packet.u8(), packet.u8()};
        if (!e.id || e.tool > 11 || e.item > 23) return;
        entries.push_back(e);
    }
    static uintptr_t specialize = H->sym("SporeCoop::Citizen_SetSpecializedTool");
    static uintptr_t hold = H->sym("SporeCoop::Citizen_SetHandheldItem");
    if (!specialize || !hold) return;
    for (const auto& e : entries) {
        auto previous = g_equipment_received.find(e.id);
        if (previous != g_equipment_received.end() && (int32_t)(sequence - previous->second) <= 0) continue;
        auto member = g_gm.find(e.id);
        if (member == g_gm.end()) continue; // state may arrive after equipment; retry next snapshot
        void* citizen = member->second.c;
        if (!game::object_alive(citizen) || !is_citizen(citizen) || F<uint32_t>(citizen, kAgeOff) != 1) continue;
        // BUG-0583 (upstream tribe.leader_tool): never a weapon or instrument on this game's tribe leader
        if (F<uint32_t>(citizen, 0x102C) != e.tool && !leader_keeps_staff(citizen, e.tool))
            thiscall<void>(specialize, citizen, (int)e.tool);
        // Use the local species' preferred grasper. Host limb indices are not portable.
        if (F<uint32_t>(citizen, 0xFFC) != e.item) thiscall<void>(hold, citizen, (int)e.item, -1);
        g_equipment_received[e.id] = sequence;
    }
}

static void host_buildings(double now)
{
    if (!village_orders() || now - g_building_sent < 0.3) return;
    g_building_sent = now;
    std::vector<void*> buildings;
    game::for_each_object([](void* object, uint32_t noun, void* data) {
        if ((noun == kHutNoun || noun == kToolNoun) && game::object_alive(object)) {
            float hp = F<float>(object, 0x158), maximum = F<float>(object, 0x14C);
            net::Vec3 position{};
            if (std::isfinite(hp) && std::isfinite(maximum) && hp >= 0 && maximum > 0 && hp <= maximum &&
                maximum <= 1e7f && game::object_position(object, position))
                ((std::vector<void*>*)data)->push_back(object);
        }
        return true;
    }, &buildings);
    ++g_building_sequence;
    for (size_t start = 0; start < buildings.size(); start += 24) {
        net::Writer packet;
        packet.u32(modes::current_world()); packet.u32(g_building_sequence);
        size_t end = std::min(start + 24, buildings.size());
        packet.u8((uint8_t)(end - start));
        for (size_t i = start; i < end; ++i) {
            void* object = buildings[i];
            net::Vec3 position{};
            game::object_position(object, position);
            packet.u32(F<uint32_t>(object, 0x24)); packet.u32(game::noun_id(object)); packet.u32(F<uint32_t>(object, 0x30));
            packet.f32(position.x); packet.f32(position.y); packet.f32(position.z);
            packet.f32(F<float>(object, 0x158)); packet.f32(F<float>(object, 0x14C));
        }
        C.sess->send_unreliable_to_guests(net::MSG_TRIBE_BUILDINGS, packet); // 6I A
    }
}

static bool g_tools_fix = true;
COOP_FIX("tribe.tools", "BUG-9023", g_tools_fix,
         "tribe: reconcile native rack creation, placement and removal from host inventories");
static uint32_t g_tools_sequence;
static double g_tools_sent;
static std::unordered_map<uint32_t, uint32_t> g_tools_received;
static uint16_t g_tool_unlocks;
struct TribeInfo {
    game::Key key{};
    uint8_t arch = 0xFF;
};
static TribeInfo tribe_info(void* t);

static bool g_npc_food_fix = true;
COOP_FIX("tribe.npc_food", "BUG-9034", g_npc_food_fix,
         "tribe: mirror NPC food stores after gifts and native food interactions");
static double g_npc_food_sent;
static uint32_t g_npc_food_sequence, g_npc_food_received;
struct VillageStore { uint32_t faction, species; net::Vec3 position; float amount; };

// A locally spawned mirror has its own political ID; even an equal number
// may identify an entirely different NPC (BUG-9063). Reuse the authoritative
// village inventory. Keep only scalar IDs across frames and loads.
static bool g_faction_mapping_fix = true;
COOP_FIX("tribe.faction_mapping", "BUG-9063", g_faction_mapping_fix,
         "tribe: resolve host political IDs to the corresponding local villages");
struct LocalFaction {
    uint32_t object, faction;
    net::Vec3 host_site, ground_offset;
};
static std::unordered_map<uint32_t, LocalFaction> g_local_factions;
static uint32_t g_faction_world;

static uint32_t local_faction(uint32_t remote, const std::vector<void*>& tribes)
{
    if (!g_faction_mapping_fix) return remote;
    auto it = g_local_factions.find(remote);
    if (it == g_local_factions.end() || g_faction_world != modes::current_world()) return 0;
    for (void* t : tribes)
        if (F<uint32_t>(t, 0x24) == it->second.object && F<uint32_t>(t, 0x30) == it->second.faction)
            return it->second.faction;
    return 0;
}

static void bind_factions(uint32_t world, const std::vector<VillageStore>& stores, const std::vector<void*>& tribes)
{
    g_faction_world = world;
    g_local_factions.clear();
    std::unordered_map<uint32_t, unsigned> uses;
    for (const auto& s : stores) {
        void* match = nullptr;
        for (void* t : tribes) {
            const auto pos = tribe_pos(t);
            const float distance = net::dist(pos, s.position);
            if (!(distance < 12.f)) continue;
            auto key = tribe_info(t).key;
            if (!key.instance || (key.instance != s.species && key.instance !=
                creations::local_species({s.species, key.type, key.group}).instance)) continue;
            if (distance >= 3.f) {
                // A reloaded village can stand on a different local terrain
                // radius (BUG-0332). Require the same bearing, local ground,
                // species, world and unique native village before binding.
                const float remote_radius = drive::speed(s.position), local_radius = drive::speed(pos);
                if (!(remote_radius > 1.f && local_radius > 1.f)) continue;
                const float scale = local_radius / remote_radius;
                const net::Vec3 projected{s.position.x*scale, s.position.y*scale, s.position.z*scale};
                if (!(net::dist(projected, pos) < .75f &&
                      std::fabs(local_radius - game::ground_radius(pos)) < 1.f)) continue;
            }
            if (match) { match = nullptr; break; }
            match = t;
        }
        if (!match) continue;
        const auto pos = tribe_pos(match);
        LocalFaction local{F<uint32_t>(match, 0x24), F<uint32_t>(match, 0x30), s.position, {}};
        if (net::dist(pos, s.position) >= 3.f)
            local.ground_offset = {pos.x-s.position.x, pos.y-s.position.y, pos.z-s.position.z};
        if (!local.object || !local.faction) continue;
        g_local_factions.emplace(s.faction, local);
        ++uses[local.faction];
    }
    for (auto it = g_local_factions.begin(); it != g_local_factions.end();)
        if (uses[it->second.faction] != 1) it = g_local_factions.erase(it); else ++it;
}

static void host_npc_food(double now)
{
    if (!g_npc_food_fix || !g_order_roster.guest().faction || now - g_npc_food_sent < 1) return;
    auto tribes = all_tribes();
    if (tribes.size() > 32) return;
    std::vector<VillageStore> stores;
    for (void* t : tribes) {
        double amount = 0;
        uint32_t species = tribe_info(t).key.instance;
        if (!species || !shared::tribe_food(t, amount) || !std::isfinite(amount) || amount < 0 || amount > 1000000) continue;
        stores.push_back({F<uint32_t>(t, 0x30), species, tribe_pos(t), (float)amount});
    }
    net::Writer packet;
    packet.u32(modes::current_world()); packet.u32(++g_npc_food_sequence);
    packet.u8((uint8_t)stores.size());
    for (const auto& s : stores) {
        packet.u32(s.faction); packet.u32(s.species);
        packet.f32(s.position.x); packet.f32(s.position.y); packet.f32(s.position.z); packet.f32(s.amount);
    }
    g_npc_food_sent = now;
    for (const auto& player : C.sess->players()) if (player.id)
        C.sess->send_unreliable_to(player.id, net::MSG_TRIBE_FOOD, packet);
}

static void guest_npc_food(net::Reader& packet)
{
    uint32_t world = packet.u32(), sequence = packet.u32();
    unsigned count = packet.u8();
    if ((!g_npc_food_fix && !g_faction_mapping_fix) || !packet.ok() || !world || world != modes::current_world() || count > 32 ||
        packet.left() != count * 24 || (g_npc_food_received && (int32_t)(sequence - g_npc_food_received) <= 0)) return;
    std::vector<VillageStore> stores;
    std::unordered_set<uint32_t> seen;
    for (unsigned i = 0; i < count; ++i) {
        VillageStore s{packet.u32(), packet.u32(), {packet.f32(), packet.f32(), packet.f32()}, packet.f32()};
        if (!s.faction || !s.species || !seen.insert(s.faction).second || !std::isfinite(s.position.x) ||
            !std::isfinite(s.position.y) || !std::isfinite(s.position.z) || !std::isfinite(s.amount) || s.amount < 0 || s.amount > 1000000) return;
        stores.push_back(s);
    }
    auto tribes = all_tribes();
    if (g_faction_mapping_fix) bind_factions(world, stores, tribes);
    g_npc_food_received = sequence;
    if (!g_npc_food_fix) return;
    for (const auto& s : stores) for (void* t : tribes) {
        if (F<uint32_t>(t, 0x30) != local_faction(s.faction, tribes) ||
            (!g_faction_mapping_fix && net::dist(tribe_pos(t), s.position) > 3)) continue;
        // Founder stores already follow the more frequent complete citizen cycle.
        if (t == player_tribe()) break;
        bool mine = false;
        for (const auto& [id, member] : g_gm) if (member.c && member.owner == C.sess->my_id() &&
            F<void*>(member.c, kOwnerTribeOff) == t) { mine = true; break; }
        if (mine) break;
        auto key = tribe_info(t).key;
        if (key.instance == s.species || key.instance == creations::local_species({s.species, key.type, key.group}).instance)
            shared::mirror_village_food(t, s.amount);
        break;
    }
}

static bool g_relationships_fix = true;
COOP_FIX("tribe.relationships", "BUG-9033", g_relationships_fix,
         "tribe: reconcile ordered native relationship records from the host");
static double g_relationships_sent;
static uint32_t g_relationships_sequence;
static std::map<std::pair<uint32_t, uint32_t>, uint32_t> g_relationships_received;
struct Relationship {
    uint32_t a, b, flags;
    std::vector<std::pair<uint32_t, float>> events;
};

template<class Fn> static bool relationship_walk(void* map, Fn fn)
{
    if (!map || !skg::readable(map, 0x18)) return false;
    std::vector<void*> stack;
    std::unordered_set<void*> seen;
    void* node = F<void*>(map, 0xC);
    while (node || !stack.empty()) {
        while (node) {
            if (!skg::readable(node, 0x40) || seen.size() >= 256 || !seen.insert(node).second) return false;
            stack.push_back(node);
            node = F<void*>(node, 4);
        }
        node = stack.back(); stack.pop_back();
        fn(node);
        node = F<void*>(node, 0);
    }
    return true;
}

static void* relationship_manager()
{
    uintptr_t get = H->sym("Simulator::cRelationshipManager::Get");
    return get ? skg::cdecl_call<void*>(get) : nullptr;
}

static void* relationship_record(void* manager, uint32_t a, uint32_t b)
{
    void* result = nullptr;
    relationship_walk((uint8_t*)manager + 0x24, [&](void* node) {
        if (F<uint32_t>(node, 0x10) == a && F<uint32_t>(node, 0x14) == b) result = (uint8_t*)node + 0x18;
    });
    return result;
}

static bool relationship_events(void* record, std::vector<std::pair<uint32_t, float>>& events)
{
    bool ok = relationship_walk((uint8_t*)record + 8, [&](void* node) {
        events.emplace_back(F<uint32_t>(node, 0x10), F<float>(node, 0x14));
    });
    if (!ok || events.size() > 64) return false;
    for (const auto& [key, value] : events) if (!key || !std::isfinite(value)) return false;
    return true;
}

static void host_relationships(double now)
{
    if (!g_relationships_fix || !g_order_roster.guest().faction || now - g_relationships_sent < 1) return;
    g_relationships_sent = now;
    void* manager = relationship_manager();
    if (!manager) return;
    std::unordered_set<uint32_t> factions;
    for (void* t : all_tribes()) factions.insert(F<uint32_t>(t, 0x30));
    std::vector<Relationship> records;
    if (!relationship_walk((uint8_t*)manager + 0x24, [&](void* node) {
        Relationship r{F<uint32_t>(node, 0x10), F<uint32_t>(node, 0x14), F<uint32_t>(node, 0x1C) & 3u, {}};
        if (r.a != r.b && factions.count(r.a) && factions.count(r.b) && relationship_events((uint8_t*)node + 0x18, r.events))
            records.push_back(std::move(r));
    })) return;
    uint32_t sequence = ++g_relationships_sequence;
    for (const auto& r : records) {
        net::Writer packet;
        packet.u32(modes::current_world()); packet.u32(sequence);
        packet.u32(r.a); packet.u32(r.b); packet.u32(r.flags); packet.u8((uint8_t)r.events.size());
        for (const auto& [key, value] : r.events) { packet.u32(key); packet.f32(value); }
        C.sess->send_unreliable_to_guests(net::MSG_TRIBE_RELATIONSHIPS, packet); // 6I A
    }
}

static void guest_relationships(net::Reader& packet)
{
    uint32_t world = packet.u32(), sequence = packet.u32();
    Relationship r{packet.u32(), packet.u32(), packet.u32(), {}};
    unsigned count = packet.u8();
    if (!g_relationships_fix || !packet.ok() || world != modes::current_world() || !world ||
        !r.a || !r.b || r.a == r.b || r.flags > 3 || count > 64 || packet.left() != count * 8) return;
    uint32_t last = 0;
    for (unsigned i = 0; i < count; ++i) {
        uint32_t key = packet.u32(); float value = packet.f32();
        if (key <= last || !std::isfinite(value)) return;
        r.events.emplace_back(key, value); last = key;
    }
    const auto tribes = all_tribes();
    r.a = local_faction(r.a, tribes);
    r.b = local_faction(r.b, tribes);
    if (!r.a || !r.b || r.a == r.b) return;
    auto pair = std::make_pair(r.a, r.b);
    auto previous = g_relationships_received.find(pair);
    if (previous != g_relationships_received.end() && (int32_t)(sequence - previous->second) <= 0) return;
    bool have_a = false, have_b = false;
    for (void* t : tribes) { have_a |= F<uint32_t>(t, 0x30) == r.a; have_b |= F<uint32_t>(t, 0x30) == r.b; }
    if (!have_a || !have_b) return;
    void* manager = relationship_manager();
    uintptr_t reset = H->sym("Simulator::cRelationshipManager::ResetRelationship");
    uintptr_t index = H->sym("SporeCoop::RelEventMap_Index");
    uintptr_t calculate = H->sym("Simulator::cRelationshipManager::CalculateRelationship");
    if (!manager || !reset || !index || !calculate) return;
    void* record = relationship_record(manager, r.a, r.b);
    std::vector<std::pair<uint32_t, float>> mine;
    bool same = record && relationship_events(record, mine) && mine == r.events;
    if (!same) {
        thiscall<void>(reset, manager, r.a, r.b);
        record = relationship_record(manager, r.a, r.b);
        if (!record) return;
        for (const auto& [key, value] : r.events) {
            float* slot = thiscall<float*>(index, (uint8_t*)record + 8, &key);
            if (!slot) return;
            *slot = value;
        }
    }
    F<uint32_t>(record, 4) = (F<uint32_t>(record, 4) & ~3u) | r.flags;
    if (!same) thiscall<float>(calculate, manager, r.a, r.b, 0);
    g_relationships_received[pair] = sequence;
}

static bool g_conquest_refresh = true;
COOP_FIX("tribe.conquest_refresh", "BUG-9025", g_conquest_refresh,
         "tribe: register guest raid goals and transfer settled native campaign records");
static std::unordered_map<uint32_t, bool> g_village_defeats;
static uint16_t g_campaign_unlocks;
static uint32_t g_campaign_segments;
static bool g_campaign_observed;
static double g_campaign_refresh_at;
static double g_campaign_poll_at;
static uint64_t g_campaign_epoch;
static std::unordered_set<uint32_t> g_campaign_targets;

// Isolated six-rival qualification. The native planet stores fractional
// goal progress. The sidecar identifies the one reward deferred to the next
// totem milestone. Only a deliberately enrolled campaign uses this path.
static founders::SixRivals g_six;
static bool g_six_loaded, g_six_hook_ready;
static uintptr_t g_earned_result_return, a_GrantEarnedTools;
using QueueResult = void(SK_THISCALL*)(void*, unsigned, void*);
static QueueResult o_QueueResult;

static void* tribal_player()
{
    void* manager = game::noun_manager();
    return manager ? F<void*>(manager, 0x74) : nullptr;
}

static void load_six_trial()
{
    if (g_six_loaded || !g_order_roster.guest().faction) return;
    auto planet = world::current_game_key();
    if (planet.empty()) return;
    founders::read_six_rivals(planet, g_order_roster, g_six);
    g_six_loaded = true;
}

static void SK_THISCALL h_QueueResult(void* self, unsigned outcome, void* target)
{
    if (!g_six.extra || (uintptr_t)__builtin_return_address(0) != g_earned_result_return ||
        !is_host() || !active() || !target || (outcome != 1 && outcome != 2)) {
        o_QueueResult(self, outcome, target); return;
    }
    auto* player = tribal_player();
    if (!player || F<float>(player, 0x10F4) != 5.f) return;
    float& points = F<float>(player, 0x10F0);
    if (!game::object_alive(target) || !std::isfinite(points) || points < 3.f || points >= 5.f) return;
    const uint32_t faction = F<uint32_t>(target, 0x30);
    if (!faction || g_order_roster.contains_faction(faction)) return;
    // The remaining three objectives occupy two native milestones (3 to 5).
    int step = (int)std::lround((points - 3.f) * 1.5f);
    if (step > 2 || std::fabs(points - (3.f + step * (2.f / 3.f))) > .001f) return;
    if (!step) {
        auto next = g_six;
        next.deferred = faction; next.outcome = outcome;
        if (!founders::save_six_rivals(world::current_game_key(), g_order_roster, next, false)) {
            if (C.notice) C.notice("Could not record the extended Tribal objective. Check the campaign save.");
            return;
        }
        g_six = next;
    } else {
        if (!g_six.deferred || faction == g_six.deferred) return;
        const float old = points, tier = std::floor(points);
        // Let the native queue grant exactly one milestone, with its normal
        // color, tool unlocks and cinematic, then publish the full fraction.
        size_t rollback = game::swap_open(game::swap_undo_u32, &points, F<uint32_t>(player, 0x10F0), "Tribal trial goal points");
        points = tier;
        o_QueueResult(self, outcome, target);
        bool awarded = points == tier + 1.f;
        points = old;
        game::swap_close(rollback);
        if (!awarded) return;
        if (step == 1) for (void* tribe : all_tribes()) {
            if (F<uint32_t>(tribe, 0x30) == g_six.deferred) {
                skg::cdecl_call<void>(a_GrantEarnedTools, tribe); break;
            }
        }
    }
    points = 3.f + (step + 1) * (2.f / 3.f);
    g_campaign_refresh_at = H->time_seconds() + 2;
}

static void register_campaign_target(uint32_t faction)
{
    if (!g_conquest_refresh || !g_campaign_targets.insert(faction).second) return;
    struct Pending { uint32_t faction; uint64_t epoch; };
    H->run_outside_frame([](void* value) {
        Pending pending = *static_cast<Pending*>(value);
        delete static_cast<Pending*>(value);
        if (pending.epoch != g_campaign_epoch || !active() || !is_host()) return;
        uintptr_t get = H->sym("SporeCoop::TribeGoalUI_Get");
        uintptr_t select = H->sym("SporeCoop::TribeGoalUI_SelectTarget");
        void* ui = get ? skg::cdecl_call<void*>(get) : nullptr;
        if (ui && select) for (void* tribe : all_tribes()) {
            if (F<uint32_t>(tribe, 0x30) != pending.faction) continue;
            // Native raid input registers this goal before issuing action 15.
            // Resolve by faction here: the world may have changed since receipt.
            thiscall<void>(select, ui, tribe);
            return;
        }
        g_campaign_targets.erase(pending.faction);
    }, new Pending{faction, g_campaign_epoch});
}

static uint16_t tool_unlocks()
{
    uintptr_t get = H->sym("SporeCoop::TribalGame_Get");
    uintptr_t check = H->sym("SporeCoop::TribalGame_IsToolUnlocked");
    void* game = get ? skg::cdecl_call<void*>(get) : nullptr;
    uint16_t mask = 0;
    if (game && check) for (int kind = 1; kind <= 9; ++kind)
        if (thiscall<bool>(check, game, kind)) mask |= (uint16_t)(1u << kind);
    return mask;
}

static void host_campaign_tick(double now)
{
    if (!g_conquest_refresh || !g_order_roster.guest().faction || now < g_campaign_poll_at) return;
    g_campaign_poll_at = now + .5;
    bool changed = false;
    for (void* t : all_tribes()) {
        uint32_t faction = F<uint32_t>(t, 0x30);
        if (g_order_roster.contains_faction(faction)) continue;
        bool defeated = F<uint8_t>(t, 0x556) != 0;
        auto previous = g_village_defeats.find(faction);
        if (previous != g_village_defeats.end() && !previous->second && defeated) changed = true;
        g_village_defeats[faction] = defeated;
    }
    uint16_t unlocked = tool_unlocks();
    if (g_campaign_observed && unlocked != g_campaign_unlocks) changed = true;
    g_campaign_unlocks = unlocked;
    // Alliances can award a segment without unlocking a new tool. Observe the
    // native result itself so those victories also reach the guest checkpoint.
    void* home = player_tribe();
    void* totem = home ? F<void*>(home, 0x19D0) : nullptr;
    if (totem && skg::readable(totem, 0x124)) {
        uintptr_t begin = F<uintptr_t>(totem, 0x11C), end = F<uintptr_t>(totem, 0x120);
        if (end >= begin && (end - begin) % 4 == 0 && (end - begin) / 4 <= 64) {
            uint32_t segments = (uint32_t)((end - begin) / 4);
            // BUG-9318: the partner founder totems' pieces count too (a catch-up after the win's share needs one more)
            for (size_t seat = 1; g_partner_totems && seat < founder_seats() && seat < founders::kMaxSeats; ++seat) {
                void* v = founder_village((int)seat);
                void* pt = v ? F<void*>(v, 0x19D0) : nullptr;
                if (pt && game::object_alive(pt) && skg::readable((uint8_t*)pt + 0x11C, 8)) {
                    const uintptr_t b = F<uintptr_t>(pt, 0x11C), e = F<uintptr_t>(pt, 0x120);
                    if (e >= b && (e - b) / 4 <= 64) segments += (uint32_t)((e - b) / 4);
                }
            }
            if (g_campaign_observed && segments != g_campaign_segments) changed = true;
            g_campaign_segments = segments;
        }
    }
    g_campaign_observed = true;
    if (changed) {
        g_campaign_refresh_at = now + 2;
        world::request_autosave();
    }
    if (!g_campaign_refresh_at || now < g_campaign_refresh_at || world::cinematic_playing() ||
        world::load_queued() || world::save_busy()) return;
    // The native goal system owns rewards and totem history. A health packet
    // cannot reproduce those records. Reuse the confirmed-save transfer path;
    // the host keeps playing and an absent partner receives them on reconnect.
    for (const auto& rescue : g_founder_rescues) if (rescue.until) return;
    bool queued = false;
    for (const auto& player : C.sess->players()) if (player.id) {
        std::string error;
        if (!world::share_with(player.id, error, true)) {
            g_campaign_refresh_at = now + 2;
            return;
        }
        queued = true;
    }
    g_campaign_refresh_at = 0;
    if (queued && C.notice) C.notice("Saving Tribal conquest for your partner...");
}

static bool tool_cost(int kind, int& cost)
{
    uintptr_t get = H->sym("Simulator::GetTribeToolData");
    void* data = kind >= 1 && kind <= 9 && get ? skg::cdecl_call<void*>(get, kind) : nullptr;
    if (!data || IsBadReadPtr(data, 0x7C) || F<int>(data, 0xC) != kind) return false;
    cost = F<int>(data, 0x38);
    return cost >= 0 && cost <= 1000000;
}

std::string village_tool_line(int kind)
{
    static const char* names[] = {"", "Flaming Torches", "Stone Axes", "Throwing Spears", "Wooden Horns",
        "Maracas", "Didgeridoos", "Gathering Canes", "Fishing Spears", "Healing Rods"};
    int cost;
    if (!tool_cost(kind, cost)) return "Tool unavailable on this game build.";
    uint16_t mask = is_host() ? tool_unlocks() : g_tool_unlocks;
    return std::string(names[kind]) + ((mask & (1u << kind)) ? " (" + std::to_string(cost) + " food)." : " (ally or conquer to unlock).");
}

// placed_ok (BUG-9153): a rack the planner left marked (+0x84 bit 8) counts; a guest's own planner leaves it so
static bool tool_inventory(void* tribe, std::array<void*, 11>& tools, bool placed_ok = false)
{
    void** begin = F<void**>(tribe, 0x36C), **end = F<void**>(tribe, 0x370);
    if (begin == end) return true;
    if (!begin || end < begin || end - begin > 10 || IsBadReadPtr(begin, (end - begin) * 4)) return false;
    for (void** it = begin; it < end; ++it) {
        void* tool = *it;
        if (!tool || IsBadReadPtr(tool, 0x250) || !game::object_alive(tool) || game::noun_id(tool) != kToolNoun) return false;
        unsigned kind = F<uint32_t>(tool, 0x1FC);
        // The native planner creates a temporary dragged rack before placement.
        // Defer the whole inventory, including deletions, until it is committed.
        if (!kind || kind > 10 || tools[kind] || ((F<uint32_t>(tool, 0x84) & 8) && !placed_ok) ||
            F<void*>(tool, 0x1F8) != tribe) return false;
        tools[kind] = tool;
    }
    return true;
}

static void host_tools(double now)
{
    if (now - g_tools_sent < 0.5) return;
    g_tools_sent = now;
    ++g_tools_sequence;
    uint16_t unlocked = tool_unlocks();
    for (void* tribe : all_tribes()) {
        std::array<void*, 11> tools{};
        if (!tool_inventory(tribe, tools)) continue;
        net::Writer packet;
        packet.u32(modes::current_world()); packet.u32(g_tools_sequence);
        packet.u32(F<uint32_t>(tribe, 0x30));
        net::Vec3 anchor = tribe_pos(tribe);
        packet.f32(anchor.x); packet.f32(anchor.y); packet.f32(anchor.z);
        packet.u16(unlocked);
        packet.u8((uint8_t)std::count_if(tools.begin(), tools.end(), [](void* p) { return p; }));
        for (unsigned kind = 1; kind <= 10; ++kind) if (void* tool = tools[kind]) {
            packet.u8((uint8_t)kind);
            const auto& p = F<net::Vec3>(tool, 0x38);
            const auto& q = F<net::Quat>(tool, 0x44);
            packet.f32(p.x); packet.f32(p.y); packet.f32(p.z);
            packet.f32(q.x); packet.f32(q.y); packet.f32(q.z); packet.f32(q.w);
            packet.f32(F<float>(tool, 0x158)); packet.f32(F<float>(tool, 0x14C));
        }
        C.sess->send_unreliable_to_guests(net::MSG_TRIBE_TOOLS, packet); // 6I A
    }
}

// BUG-9153: a guest's native Tribal Planner (the hut's tools button) places a rack on its own game only. When the host's
// inventory lacks a rack the guest's own village has after the planner (no rack in a drag any more), it is a purchase:
// sent to the host (CMD_BUILD: unlock, food, spot and spacing checked there) instead of removed; the host's state wins
// 4 s later (a refused rack goes). A moved rack goes back to the host's place (no order for that).
static std::array<double, 11> g_rack_asked{};
static uint32_t g_native_tools;
static bool own_rack_purchase(void* tribe, unsigned kind, void* tool);
static void guest_tools(net::Reader& packet)
{
    if (!g_tools_fix) return;
    uint32_t world = packet.u32(), sequence = packet.u32(), faction = packet.u32();
    net::Vec3 anchor{packet.f32(), packet.f32(), packet.f32()};
    uint16_t unlocked = packet.u16();
    unsigned count = packet.u8();
    auto finite = [](const net::Vec3& p) { return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z); };
    if (!packet.ok() || !world || world != modes::current_world() || !faction || !finite(anchor) ||
        (unlocked & ~0x3FEu) || count > 10 || packet.left() != count * 37) return;
    struct State { bool present = false; net::Vec3 position; net::Quat rotation; float hp, maximum; };
    std::array<State, 11> states{};
    for (unsigned i = 0; i < count; ++i) {
        unsigned kind = packet.u8();
        if (!kind || kind > 10 || states[kind].present) return;
        auto& s = states[kind]; s.present = true;
        s.position = {packet.f32(), packet.f32(), packet.f32()};
        s.rotation = {packet.f32(), packet.f32(), packet.f32(), packet.f32()};
        s.hp = packet.f32(); s.maximum = packet.f32();
        float norm = s.rotation.x*s.rotation.x + s.rotation.y*s.rotation.y + s.rotation.z*s.rotation.z + s.rotation.w*s.rotation.w;
        if (!finite(s.position) || net::dist(s.position, anchor) > 200 || !std::isfinite(norm) || norm < 0.9f || norm > 1.1f ||
            !std::isfinite(s.hp) || !std::isfinite(s.maximum) || s.hp < 0 || s.maximum <= 0 || s.hp > s.maximum || s.maximum > 1e7f) return;
    }
    auto previous = g_tools_received.find(faction);
    if (previous != g_tools_received.end() && (int32_t)(sequence - previous->second) <= 0) return;
    void* tribe = nullptr;
    const auto tribes = all_tribes();
    // The original shared-village mode does not broadcast separate village stores.
    uint32_t local = (g_guest_order_mode || g_faction_world) ? local_faction(faction, tribes) : faction;
    if (!local) return;
    net::Vec3 offset{};
    auto binding = g_local_factions.find(faction);
    if (g_faction_mapping_fix && binding != g_local_factions.end()) {
        if (net::dist(anchor, binding->second.host_site) >= 3) return;
        offset = binding->second.ground_offset;
    }
    const net::Vec3 site{anchor.x+offset.x, anchor.y+offset.y, anchor.z+offset.z};
    for (void* t : tribes) if (F<uint32_t>(t, 0x30) == local && net::dist(tribe_pos(t), site) < 3) { tribe = t; break; }
    if (!tribe || !F<void*>(tribe, 0x18CC)) return;
    std::array<void*, 11> tools{};
    // BUG-9153: the guest's own planner is closed: its placements count (a purchase below, or the host's rack)
    const bool own_placed = g_own_player && g_persp_host && tribe == g_own_village && !civ::planner_open();
    if (!tool_inventory(tribe, tools, own_placed)) return;
    static uintptr_t layout = H->sym("SporeCoop::Tribe_UpdateToolLayout");
    if (!layout) return;
    for (unsigned kind = 1; kind <= 10; ++kind) {
        const auto& s = states[kind];
        void* tool = tools[kind];
        if (!s.present) {
            if (tool && !own_rack_purchase(tribe, kind, tool)) vcall<void>(tribe, 0xB8 / 4, tool);
            continue;
        }
        if (kind < g_rack_asked.size()) g_rack_asked[kind] = 0;
        if (tool && own_placed && (F<uint32_t>(tool, 0x84) & 8)) { // the host's rack replaces the planner's placement
            vcall<void>(tribe, 0xB8 / 4, tool);
            tool = nullptr;
        }
        bool created = !tool;
        if (!tool) {
            tool = vcall<void*>(tribe, 0xB4 / 4, (int)kind);
            if (!tool) return;
            vcall<void>(tool, 0x64 / 4, tribe);
        }
        const net::Vec3 placement{s.position.x+offset.x, s.position.y+offset.y, s.position.z+offset.z};
        if (created || net::dist(F<net::Vec3>(tool, 0x38), placement) > 0.01f ||
            std::memcmp(&F<net::Quat>(tool, 0x44), &s.rotation, sizeof(s.rotation))) {
            vcall<void>((uint8_t*)tool + 0x34, 0x44 / 4, &placement, &s.rotation);
            thiscall<void>(layout, tribe, (int)kind);
        }
        F<float>(tool, 0x158) = s.hp; F<float>(tool, 0x14C) = s.maximum;
    }
    g_tools_received[faction] = sequence;
    g_tool_unlocks = unlocked;
}

static void guest_buildings(net::Reader& packet)
{
    uint32_t world = packet.u32(), sequence = packet.u32();
    unsigned count = packet.u8();
    if (!packet.ok() || !world || world != modes::current_world() || count > 24 || packet.left() != count * 32) return;
    struct State { uint32_t id, noun, faction; net::Vec3 position; float hp, maximum; };
    std::vector<State> states;
    for (unsigned i = 0; i < count; ++i) {
        State state{packet.u32(), packet.u32(), packet.u32(), {packet.f32(), packet.f32(), packet.f32()}, packet.f32(), packet.f32()};
        if (!state.id || (state.noun != kHutNoun && state.noun != kToolNoun) ||
            !std::isfinite(state.position.x) || !std::isfinite(state.position.y) || !std::isfinite(state.position.z) ||
            !std::isfinite(state.hp) || !std::isfinite(state.maximum) || state.hp < 0 || state.maximum <= 0 ||
            state.hp > state.maximum || state.maximum > 1e7f) return;
        states.push_back(state);
    }
    const auto tribes = all_tribes();
    for (const auto& state : states) {
        auto previous = g_building_received.find(state.id);
        if (previous != g_building_received.end() && (int32_t)(sequence - previous->second) <= 0) continue;
        uint32_t faction = local_faction(state.faction, tribes);
        if (!faction) continue;
        auto position = state.position;
        auto binding = g_local_factions.find(state.faction);
        if (g_faction_mapping_fix && binding != g_local_factions.end()) {
            const auto offset = binding->second.ground_offset;
            position = {position.x+offset.x, position.y+offset.y, position.z+offset.z};
        }
        void* object = game::find_object(state.noun, position, 3.f);
        if (!object || !game::object_alive(object) || F<uint32_t>(object, 0x30) != faction) continue;
        // Ownership and destruction are native world changes, reconciled by checkpoints.
        // Health snapshots never run a guest-side TakeDamage or its game-over events.
        F<float>(object, 0x158) = state.hp;
        F<float>(object, 0x14C) = state.maximum;
        g_building_received[state.id] = sequence;
        ++g_building_applied;
    }
}

uint8_t owner_of(void* c)
{
    if (C.sess && C.sess->role() == net::Role::Host) {
        auto it = g_hm.find(c);
        return it == g_hm.end() ? 0xFF : it->second.owner;
    }
    auto it = g_gid_of.find(c);
    if (it == g_gid_of.end())
        return 0xFF;
    return g_gm[it->second].owner;
}

// ---------------- hooks ----------------
// a registered partner founder village (BUG-9135: any partner seat; with tribe.multi_founders off seat 1 only)
static bool registered_guest_village(void* t, void* home);
static bool g_guest_ai_fix = true;
COOP_FIX("tribe.guest_ai", "BUG-9020", g_guest_ai_fix,
         "tribe: recognize the registered guest village as player-owned for native citizen AI");
// BUG-9152 (owner 2026-11-12: "why can't they play their village? ... We shouldn't need this button"): on a guest's game
// the game's one player tribe is the host's village; the guest's own village is an NPC tribe there, so the native
// selection (box, click: the terrain cursor's candidate list, cursor +0x164 = the player tribe's mSelectableMembers
// +0x354) and the right-click orders never reached it (the Village page's buttons were the only way). Now, as the Civ
// side does for a guest's nation (civ.cpp h_TerrainCursor, BUG-9135), the cursor's candidates are the guest's own
// village's selectable members and that village counts as player-owned on the guest's game; its orders go to the host
// through the existing hooks (h_DoActionForObjects, h_WalkSelected). `coop.fix tribe.guest_native off`: as before.
static bool g_guest_native = true;
COOP_FIX("tribe.guest_native", "BUG-9152", g_guest_native,
         "tribe: a guest selects and orders its own villagers with the game's own controls (box, click, right-click)");
static uint32_t g_own_village_binds;
static void* own_village_now()
{
    void* home = player_tribe();
    for (const auto& [id, m] : g_gm)
        if (m.c && m.owner == C.sess->my_id() && game::object_alive(m.c))
            if (void* t = F<void*>(m.c, kOwnerTribeOff); t && t != home && game::object_alive(t)) return t;
    return nullptr;
}
void* guest_cursor_candidates()
{
    if (!g_guest_native || !active() || !is_guest() || local_play() || !g_own_village || !game::object_alive(g_own_village))
        return nullptr;
    ++g_own_village_binds;
    return (uint8_t*)g_own_village + 0x354;
}
void* native_cursor_candidates()
{
    void* home = game::mode_id() == modes::kTribe ? player_tribe() : nullptr;
    return home ? (uint8_t*)home + 0x354 : nullptr;
}
using TribePlayerOwned_t = bool(SK_THISCALL*)(void*);
static TribePlayerOwned_t o_TribePlayerOwned;
static bool SK_THISCALL h_TribePlayerOwned(void* spatial)
{
    if (g_guest_ai_fix && active() && is_host() && g_order_roster.guest().faction &&
        registered_guest_village((uint8_t*)spatial - 0x120, player_tribe())) return true;
    // BUG-9152: on a guest's game its own village is its player's (selection, the right-click's choice of order)
    if (g_guest_native && g_own_village && active() && is_guest() && !local_play() &&
        (uint8_t*)spatial - 0x120 == (uint8_t*)g_own_village) return true;
    return o_TribePlayerOwned(spatial);
}
static bool g_shared_capacity = true;
COOP_FIX("tribe.shared_capacity", "BUG-9039", g_shared_capacity,
         "tribe: both founding villages use the shared campaign population limit");
using MaxPopulation_t = int(SK_THISCALL*)(void*);
static MaxPopulation_t o_MaxPopulation;
static int SK_THISCALL h_MaxPopulation(void* tribe)
{
    if (g_shared_capacity && active() && village_orders() && !local_play()) {
        void* home = player_tribe();
        if (home && tribe && tribe != home && game::object_alive(home) && game::object_alive(tribe)) {
            bool founder = is_host() && registered_guest_village(tribe, home);
            if (is_guest()) for (const auto& [id, member] : g_gm) {
                if (member.owner == C.sess->my_id() && member.c && game::object_alive(member.c) &&
                    F<void*>(member.c, kOwnerTribeOff) == tribe) { founder = true; break; }
            }
            // Query the original native getter on the campaign tribe. This
            // follows earned level changes and native/modded tuning without
            // changing the guest's species, faction or village object.
            if (founder) return o_MaxPopulation(home);
        }
    }
    return o_MaxPopulation(tribe);
}
using BTTick_t = int(SK_CDECL*)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
static BTTick_t o_BTTick;
static uint32_t g_bt_skipped, g_bt_calls; // diagnostics (coop.tribe): mirrors' AI ticks skipped / all ticks
// tests (BUG-0667): `coop.tribe localbt <member id> 1|0` on a guest: that mirror's tree runs as while the host is away
static std::unordered_set<void*> g_bt_local;
// tests (BUG-1084, `coop.tribe freezeat <id> <node> [state]`): a guest's mirror whose tree reaches that node (in that
// state or a later one) while the host is away is held there (skipped as if the host were back) until the host is back
struct FreezeAt {
    uint32_t node;
    int state; // the lowest state
    int ticks; // ticks in that node and state before it is held
};
static std::unordered_map<void*, FreezeAt> g_bt_freeze_at;
static std::unordered_set<void*> g_bt_frozen;
// BUG-0667: cTribe_ReleaseSlot (a behaviour node's exit giving a layout spot back) with no tribe is skipped
using ReleaseSlot_t = void(SK_THISCALL*)(void*, int, int);
static ReleaseSlot_t o_ReleaseSlot;
static void SK_THISCALL h_ReleaseSlot(void* t, int type, int slot)
{
    if (!t && g_body_teardown_fix) {
        if (g_slot_null_skipped++ < 8)
            H->log(M, SK_WARN, "tribe: a layout spot release (type %d, slot %d) with no tribe skipped (BUG-0667)", type, slot);
        return;
    }
    o_ReleaseSlot(t, type, slot);
}
// BUG-0667: on a guest a citizen torn down with no tribe gets back the tribe it left last (the game's SetTribe(null),
// e.g. a member's death in this game's own play while the host was away, or detach_body), so the exits of the
// behaviour nodes still active on it (a mirror's tree is skipped: eat 0x0461300F, 0x0551759F, ...) find it; with no
// such tribe left, its tree's stack is emptied first (no exit runs, none can read the null tribe). long_tribe_short
// (20261107-032137): the guest left the world for the menu, the eat exit's slot release was skipped, the next exit
// (0xDA7FB0, reads tribe+0x26C) faulted.
static std::unordered_map<void*, void*> g_left_tribe; // guest: citizen -> the tribe its SetTribe(null) took it out of
static uint32_t g_teardown_tribe_back, g_teardown_bt_emptied;
using SetTribe_t = void(SK_THISCALL*)(void*, void*);
static SetTribe_t o_SetTribe;
static void SK_THISCALL h_SetTribe(void* c, void* t)
{
    if (g_body_teardown_fix && is_guest()) {
        void* old = F<void*>(c, 0x1014);
        if (!t && old) {
            g_left_tribe[c] = old;
            static uint32_t said;
            if (said++ < 24) { // diagnostics (BUG-0667): who takes a citizen out of its tribe on a guest
                char b[160] = "";
                int n = 0;
                const uint32_t* sp = (const uint32_t*)__builtin_frame_address(0);
                for (int i = 0; i < 96 && n < 8; i++)
                    if (sp[i] > 0x401000 && sp[i] < 0x1300000)
                        n += snprintf(b + strlen(b), sizeof b - strlen(b), " %08X", sp[i]) > 0;
                auto gi = g_gid_of.find(c);
                H->log(M, SK_INFO, "tribe: SetTribe(null) on %p (mirror #%d, old tribe %p, dead %u, node %08X); stack:%s (BUG-0667)", c,
                       gi == g_gid_of.end() ? -1 : (int)gi->second, old, F<uint8_t>(c, 0xB5E),
                       F<uint8_t*>(c, 0xB4C) ? *(uint32_t*)(F<uint8_t*>(c, 0xB4C) + 0x1D8) : 0, b);
            }
        }
        else if (t)
            g_left_tribe.erase(c);
    }
    o_SetTribe(c, t);
}
using CitizenTeardown_t = void(SK_THISCALL*)(void*);
static CitizenTeardown_t o_CitizenTeardown;
static void SK_THISCALL h_CitizenTeardown(void* c)
{
    if (g_body_teardown_fix && !F<void*>(c, 0x1014) && (is_guest() || g_left_tribe.count(c) || g_detached.count(c))) {
        auto tribes = all_tribes();
        auto listed = [&](void* t) { return t && std::find(tribes.begin(), tribes.end(), t) != tribes.end(); };
        void* t = nullptr;
        bool add_ref = false;
        if (auto it = g_detached.find(c); it != g_detached.end() && listed(it->second))
            t = it->second; // detach_body kept the reference
        else if (auto it2 = g_left_tribe.find(c); it2 != g_left_tribe.end() && listed(it2->second))
            t = it2->second, add_ref = true; // SetTribe(null) released it
        if (t) {
            if (add_ref)
                vcall<void>(t, 0); // AddRef: the teardown releases +0x1014 (0xC27CF3)
            F<void*>(c, 0x1014) = t;
            g_teardown_tribe_back++;
        } else {
            uint8_t* ai = F<uint8_t*>(c, 0xB4C);
            // the tree's terminate (0xC0D500 -> 0xBC8850) runs the exits unless the stack's first word (ai+0x1D0) is
            // -1, its "no tree running" mark; it then fills the 0x418-byte stack with 0xFF itself
            if (ai && skg::readable(ai, 0x620) && *(int*)(ai + 0x1D0) != -1) {
                if (g_teardown_bt_emptied++ < 8) {
                    auto lt = g_left_tribe.find(c);
                    H->log(M, SK_WARN, "tribe: citizen %p torn down with no tribe in node %08X (depth %d): its tree's exits "
                           "skipped (BUG-0667; left tribe %p, detached %d, tribes listed %u)", c, *(uint32_t*)(ai + 0x1D8),
                           *(int*)(ai + 0x1DC), lt == g_left_tribe.end() ? nullptr : lt->second, (int)g_detached.count(c),
                           (unsigned)tribes.size());
                }
                memset(ai + 0x1D0, 0xFF, 0x418); // as 0xBC8850 leaves it (BUG-0667: depth 0 alone did not stop the exits)
            }
        }
    }
    g_detached.erase(c);
    g_left_tribe.erase(c);
    o_CitizenTeardown(c);
}
// behaviour tree tick (shared by every creature kind): skipped for citizen mirrors on guests
static int SK_CDECL h_BTTick(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t self, uint32_t a5, uint32_t a6,
                             uint32_t a7, uint32_t a8)
{
    g_bt_calls++;
    if (active() && is_host() && founder_downed((void*)self)) return 0;
    // C26E70 caches IsPlayerOwned in citizen AI flags at creation. Re-evaluate
    // only our registered guest citizens, including those loaded from a save.
    if (active() && is_host() && g_order_roster.guest().faction && is_citizen((void*)self) &&
        registered_guest_village(F<void*>((void*)self, kOwnerTribeOff), player_tribe())) {
        if (void* ai = F<void*>((void*)self, 0xB4C)) {
            auto& flags = F<uint32_t>(ai, 0x5FC);
            flags = (flags & ~1u) | (g_guest_ai_fix ? 1u : 0u);
        }
    }
    if (g_body_teardown_fix && g_detached.count((void*)self)) { // BUG-0667: a detached body's tree stays ended
        g_bt_skipped++;
        return 0;
    }
    if (is_guest() && is_citizen((void*)self) && game::mode_id() == modes::kTribe && !local_play() &&
        !g_bt_local.count((void*)self)) {
        g_bt_skipped++;
        return 0;
    }
    if (g_bt_frozen.count((void*)self)) { // (tests, BUG-1084)
        g_bt_skipped++;
        return 0;
    }
    if (!is_guest()) // BUG-0531 (diagnostics): does a host member's tree run
        if (auto it = g_hm.find((void*)self); it != g_hm.end())
            it->second.bt_ticks++;
    int r = o_BTTick(a0, a1, a2, a3, self, a5, a6, a7, a8);
    if (!g_bt_freeze_at.empty()) // (tests, BUG-1084)
        if (auto it = g_bt_freeze_at.find((void*)self); it != g_bt_freeze_at.end()) {
            uint8_t* ai = F<uint8_t*>((void*)self, 0xB4C);
            int depth = ai && skg::readable(ai, 0x620) ? *(int*)(ai + 0x1DC) : -1;
            int st = depth >= 1 && depth < 16 ? *(int*)(ai + 0x1D0 + 4 * (0xF + 0x2B * (depth - 1))) : -1;
            if (depth >= 1 && *(uint32_t*)(ai + 0x1D8) == it->second.node && st >= it->second.state && it->second.ticks-- <= 0) {
                H->log(M, SK_INFO, "tribe: test: citizen %p held in node %08X state %d (BUG-1084)", (void*)self, it->second.node, st);
                g_bt_frozen.insert((void*)self);
                g_bt_freeze_at.erase(it);
            }
        }
    return r;
}

// BUG-1087: a click, a box or a roster card on another player's member selected nothing and said nothing: a new player
// saw "some of my members do not react". On: the refusals of a frame are told once (at most every 5 s, by the tick):
// "That member is <name>'s: you lead only your own members". `coop.fix tribe.foreign_note off`: silent (0.7.13).
static bool g_foreign_note_fix = true;
COOP_FIX("tribe.foreign_note", "BUG-1087", g_foreign_note_fix,
         "tribe: a click on another player's member (or its roster card) says whose member it is");
static uint32_t g_foreign_clicks, g_foreign_told; // refused selections / notes shown (coop.status)
static uint8_t g_foreign_owner = 0xFF;            // the owner of the last refused member, not yet told
static unsigned g_foreign_n;                       // refused members since the last note
static double g_foreign_told_at = -100;
static void foreign_note_tick(double now)
{
    if (!g_foreign_n)
        return;
    if (!g_foreign_note_fix || !C.sess || !C.feed) {
        g_foreign_n = 0;
        return;
    }
    if (now - g_foreign_told_at < 5.0) { // (the refusals of the same click spree)
        g_foreign_n = 0;
        return;
    }
    std::string who = g_foreign_owner < 0xFE ? C.sess->name_of(g_foreign_owner) + "'s" : std::string("not yours");
    C.feed(g_foreign_n == 1 ? "That member is " + who + ": you lead only your own members"
                            : "Those members are " + who + ": you lead only your own members");
    g_foreign_told++;
    g_foreign_told_at = now;
    g_foreign_n = 0;
}

// a player may select only their own members of the player tribe
using SetSelected_t = int(SK_THISCALL*)(void*, int);
static SetSelected_t o_SetSelected;
static int SK_THISCALL h_SetSelected(void* spatial, int sel)
{
    if ((sel & 0xFF) && active()) {
        void* c = (uint8_t*)spatial - 0xC0;
        uint8_t owner = owner_of(c);
        if (owner != 0xFF && owner != C.sess->my_id()) {
            sel = 0;
            g_foreign_clicks++;
            g_foreign_owner = owner;
            g_foreign_n++;
        }
    }
    return o_SetSelected(spatial, sel);
}

struct Target {
    uint8_t kind = 0; // 0 none, 1 citizen id, 2 object by noun + position, 3 tree by position
    uint16_t id = 0;
    uint32_t noun = 0;
    net::Vec3 pos;
};

static Target encode_target(void* t)
{
    Target r;
    if (!t)
        return r;
    auto it = g_gid_of.find(t);
    if (it != g_gid_of.end()) {
        r.kind = 1;
        r.id = it->second;
        return r;
    }
    if (is_tree(t)) { // a planet tree: no cGameData, the host finds its own copy by position
        r.kind = 3;
        r.noun = kTreeNoun;
        r.pos = {F<float>(t, 0x10), F<float>(t, 0x14), F<float>(t, 0x18)};
        return r;
    }
    r.kind = 2;
    r.noun = game::noun_id(t);
    game::object_position(t, r.pos);
    return r;
}

static void write_target(net::Writer& w, const Target& t)
{
    w.u8(t.kind);
    w.u16(t.id);
    w.u32(t.noun);
    w.f32(t.pos.x); w.f32(t.pos.y); w.f32(t.pos.z);
}

static Target read_target(net::Reader& r)
{
    Target t;
    t.kind = r.u8();
    t.id = r.u16();
    t.noun = r.u32();
    t.pos.x = r.f32(); t.pos.y = r.f32(); t.pos.z = r.f32();
    return t;
}

enum : uint8_t { CMD_ACTION = 0, CMD_WALK = 1, CMD_GIVE = 2, CMD_FORAGE = 3, CMD_REPAIR = 4, CMD_REBUILD = 5, CMD_BABY = 6, CMD_BUILD = 7, CMD_INSTRUMENT = 8, CMD_GIVE_UP = 9,
                 CMD_LATE_EDITING = 10, // BUG-9159: action 1 in the creature editor, 2 saved (its creature follows), 0 left without
                 CMD_CONQUER = 11 };    // BUG-0879 (upstream numbers it 4; renumbered after the Lineages kinds)
// CMD_BABY carries one of two payloads: one member id (Lineages BUG-9153: a guest's own village buys a baby,
// buy_guest_baby) or no id and the birth place (upstream BUG-0671: a guest's purchase in the shared tribe, h_BabyBorn).

// BUG-0879: while the host is away the guest's own game plays (tribe.away): a raid of its members can end an NPC
// village there (the hut's fall, the village's conquered flag +0x556, the conquest cinematic), and nothing told the
// host: when it was back its state stood the village up again. A village this guest's game conquers while the host
// is away now goes to the host as CMD_CONQUER (its position; held there until the host is back in Tribe, BUG-0693),
// and the host's game fells that village's hut with the game's own blow by a member of that player.
// `coop.fix tribe.away_conquest off`: 0.7.12.
static bool g_away_conquest_fix = true;
COOP_FIX("tribe.away_conquest", "BUG-0879", g_away_conquest_fix,
         "tribe: a village a guest conquers while the host is away is conquered in the host's game when it is back");
static uint32_t g_conquests_sent, g_conquests_done, g_conquests_refused;

// BUG-9159 (owner decision 2M): host: until when a partner without a creature is making one in the editor (their village
// waits for it instead of a stand-in); 15 minutes at most, a minute after they saved (their creature's key follows)
static double g_late_editing_until[256];
constexpr double kLateEditingMax = 900, kLateEditingSaved = 60;
// host: when each partner was asked to make their creature in the editor (MSG_TRIBE_LATE; 0: not asked in this world)
static double g_editor_asked_at[256];
static bool g_editor_first = true;
COOP_FIX("tribe.late_editor_first", "BUG-9159",
         g_editor_first, "tribe: a late joiner without a creature of their own goes into the creature editor first; the village follows their save");
static bool queue_instrument(uint8_t from, uint16_t id, unsigned tool, uint32_t token);
static bool request_instrument(unsigned tool);
static bool release_completed_performers(uint8_t from);
struct PendingPerformance {
    std::vector<uint16_t> ids;
    Target target;
    uint32_t world = 0;
    uint8_t from = 0;
    double due = 0;
};
static PendingPerformance g_pending_performance;
using AbilityKey_t = bool(SK_CDECL*)(int);
static AbilityKey_t o_AbilityKey;
static bool SK_CDECL h_AbilityKey(int key)
{
    if (active() && is_guest() && !local_play() && village_orders() &&
        key >= '1' && key <= '3' && !performance_line().empty()) {
        request_instrument((unsigned)(key - '1' + 4));
        return true;
    }
    return o_AbilityKey(key);
}
// `seat`: the buyer's founder seat (BUG-9135), `action`: CMD_REBUILD's action word (the seat to rebuild + 1, or 0)
static bool buy_guest_baby(uint8_t from, int seat, uint16_t witness);
static bool buy_guest_tool(uint8_t from, int seat, uint16_t witness, int kind, net::Vec3 pos);
static bool queue_partner_rebuild(uint8_t from, uint16_t member, int action);

// BUG-9303 (a guest, 67-dev: the host's `rejected=` counter at 147 and not one log line): a partner's village orders the
// host's allowlist did not know were dropped without a word: fishing (CitizenAction 1, the fishing spot is the order's
// Vector3 property, DoActionGeneric 0xCD0C20 input 0x22), carcass meat (27), eggs (13), bundles (14), a raid on another
// village's food (8: the target is that cTribe), repairs of the own tools (24), feeding / taming an animal (20 / 25)
// and a right-click on a loose fruit (2 with a cFruit target; the host's tribe.fruit_order fallback was never reached).
// On: these orders run on the host with a target check like hunt's (an object of the host's world, not a party member;
// the raid's village not a founder's, the repair's tool the sender's own), the fishing spot travels in the command's
// position, and every refused command is logged (rate-limited) with what it was. `coop.fix tribe.guest_orders off`: as
// before (dropped, counted only).
static bool g_guest_orders_fix = true;
COOP_FIX("tribe.guest_orders", "BUG-9303", g_guest_orders_fix,
         "tribe: a partner village's fishing, meat, eggs, bundles, food raids, repairs, taming and loose-fruit orders run on the host; refusals are logged");
// BUG-9303: chiefs_tick knew the host's player tribe only, so a partner founder's village had no chief for the aura
// (tribe.chief_aura: +20 % damage next to the own chief). On: each partner village's native chief (tribe +0x11C) leads
// its owner's members (host; no size marker: the game's own chief scale stays). `coop.fix tribe.guest_chief off`: none.
static bool g_guest_chief_fix = true;
COOP_FIX("tribe.guest_chief", "BUG-9303", g_guest_chief_fix,
         "tribe: a partner founder village's native chief gives its members the chief aura");
// BUG-9326 (live 2026-11-21, MSI): a partner's tame order (CitizenAction 25) crashed the host 19 s later in the tame
// node (0xDAD6A3: citizen +0x1014 -> its tribe -> 0xC90060 = tribe +0x19C4, the animal pen, read without a null check).
// The game makes pens for the player tribe only; every other village, a partner founder's on the host too, has none
// (docs/re/tribe.md#tribe-fork-graduation-notes). On: the host refuses a partner's 25 when the member's village has no
// pen, and a partner's egg order (13) when it has no egg pen (+0x19C8), with the refusal logged. Off: the order runs
// (the crash; live also for an egg: the egg node 0xDB1720 reads an object it looks up with 0xD99830(.., 0x175CDC9)
// without a null check, and crashed the host at once for a partner's egg order with the guard off).
// 2026-11-21 (fix/l47-pens, owner decision 8A A): partner villages have pens now (tribe.partner_pens): the guard passes
// those orders when the village has the pen, and an egg order only on the member's own egg pen (the egg node takes its
// target as an ornament, an egg pen; any other target is the same null read).
static bool g_partner_pen_fix = true;
COOP_FIX("tribe.partner_pen_guard", "BUG-9326", g_partner_pen_fix,
         "tribe: a partner's tame or egg order needs its village's animal or egg pen (a village without one crashed the host)");
// BUG-9306 (owner: "Firebombs did not work for BigTexas ... the chieftain will always be able to throw the bombs and he
// refused"): a Tribe chief's stage powers (the consequence abilities of the earlier stages, ability types 0x34..0x39:
// Fire Bomb, Summon Animals, ...) are CitizenAction 22 with an App::Property (uint32) holding the ability's index in the
// chief's own ability list, no target (Ability_Use 0xD1E930 -> DoAction(22, 0, prop)); docs/re/tribe.md#tribe-chief-powers.
// On a guest the press ran that DoAction on its own game's mirror of its chief, whose behaviour tree the mod skips
// (h_BTTick): nothing reached the host, nothing happened. On: the guest's game sends the power's type (CMD_CHIEF_POWER),
// the host checks the sender's own village's living native chief, the power's recharge and the chief's own refusal
// flag, and runs the game's own DoAction(22, 0, prop) on that chief: the game's power node (recharge, animation,
// effect) runs there and the mirrors show it. The game's unlock (the player's earlier-stage cards, 0xD1F400) is the
// guest's own game's check before the press. `coop.fix tribe.guest_powers off`: the press stays on the guest's mirror.
static bool g_guest_powers_fix = true;
COOP_FIX("tribe.guest_powers", "BUG-9306", g_guest_powers_fix,
         "tribe: a partner's Tribe chief uses its stage powers (Fire Bomb, Summon Animals, ...) through the host's game");
using AbilityUse_t = void(SK_CDECL*)(void*, int); // SporeCoop::Ability_Use 0xD1E930 cdecl(avatar, ability index)
static AbilityUse_t o_AbilityUse;
static void SK_CDECL h_AbilityUse(void* avatar, int index); // BUG-9306 (with chief_power_on_host)
using TameNode_t = int(SK_CDECL*)(void*, void*, void*, void*, void*, void*, void*, void*);
static TameNode_t o_TameNode; // BUG-9306 (tribe.pet_cap_per_village, with h_AbilityUse)
static int SK_CDECL h_TameNode(void* chief, void* a2, void* a3, void* a4, void* a5, void* a6, void* a7, void* a8);
static bool send_cmd(uint8_t kind, const std::vector<uint16_t>& ids, int action, const Target& tgt, const net::Vec3& pos)
{
    if (kind != CMD_REPAIR && kind != CMD_GIVE_UP && kind != CMD_LATE_EDITING && (ids.empty() || g_guest_orders_held))
        return false;
    net::Writer w;
    w.u8(kind);
    w.u8((uint8_t)std::min<size_t>(ids.size(), 64));
    for (size_t i = 0; i < ids.size() && i < 64; i++)
        w.u16(ids[i]);
    w.u32((uint32_t)action);
    write_target(w, tgt);
    w.f32(pos.x); w.f32(pos.y); w.f32(pos.z);
    if (kind == CMD_INSTRUMENT) w.u32(modes::current_world());
    if (!C.sess->send_reliable_to(0, net::MSG_TRIBE_CMD, w)) return false;
    g_cmds_sent++;
    char b[128];
    snprintf(b, sizeof b, "kind=%u n=%u action=%d target=%u/%u/%X (%.1f %.1f %.1f)", kind, (unsigned)ids.size(), action,
             tgt.kind, tgt.id, tgt.noun, tgt.pos.x, tgt.pos.y, tgt.pos.z);
    g_last_cmd = b;
    return true;
}

static std::vector<uint16_t> guest_village_ids(bool selected_only);
static bool own_rack_purchase(void* tribe, unsigned kind, void* tool)
{
    if (!g_own_player || !g_persp_host || tribe != g_own_village || kind > 9) return false;
    const double now = H->time_seconds();
    double& asked = g_rack_asked[kind];
    if (asked > 0 && now - asked >= 4.0) { asked = 0; return false; } // refused or lost: the host's state wins
    if (asked > 0) return true;                                        // waiting for the host's answer
    const auto ids = guest_village_ids(false);
    if (ids.empty()) return false;
    send_cmd(CMD_BUILD, {ids.front()}, (int)kind, {}, F<net::Vec3>(tool, 0x38));
    asked = now;
    ++g_native_tools;
    return true;
}
static void ring_order(int action, void* target, const std::vector<uint16_t>& ids); // BUG-0570

static int seat_of_village(void* t, void* home);          // BUG-9154 (below)
static bool party_gift(uint8_t from, int from_seat, int to_seat);
// cTribeInputStrategy::DoActionForObjects(vector<cSpatialObject*>*, action, target, prop) - every
// order on an object goes through it; on guests the order goes to the host instead
using DoActionForObjects_t = int(SK_THISCALL*)(void*, void*, int, void*, void*);
static DoActionForObjects_t o_DoActionForObjects;
static int SK_THISCALL h_DoActionForObjects(void* self, void* vec, int action, void* target, void* prop)
{
    if (local_play()) {
        g_away_orders++;
        return o_DoActionForObjects(self, vec, action, target, prop);
    }
    if (!is_guest() || game::mode_id() != modes::kTribe) {
        // BUG-9154: the host's own Gift on a partner's village moves the food (the game's gift is for other tribes)
        if (is_host() && active() && game::mode_id() == modes::kTribe && action == 9 && g_food_share && target &&
            founder_seats()) {
            const int to_seat = seat_of_village(target, player_tribe());
            if (to_seat > 0) {
                party_gift(0, 0, to_seat);
                return 0;
            }
        }
        if (is_host() && game::mode_id() == modes::kTribe) {
            char lb[96];
            snprintf(lb, sizeof lb, "action=%d n=%d obj=%p noun=%X", action,
                     vec ? (int)(F<void**>(vec, 4) - F<void**>(vec, 0)) : -1, target, target ? game::noun_id(target) : 0);
            g_last_local = lb;
            g_local_orders++;
        }
        return o_DoActionForObjects(self, vec, action, target, prop);
    }
    std::vector<uint16_t> ids;
    void** b = vec ? F<void**>(vec, 0) : nullptr;
    void** e = vec ? F<void**>(vec, 4) : nullptr;
    for (void** it = b; it && it < e; ++it) {
        auto f = g_gid_of.find((uint8_t*)*it - 0xC0);
        if (f != g_gid_of.end())
            ids.push_back(f->second);
    }
    net::Vec3 spot{};
    if (g_guest_orders_fix && action == 1 && prop && !IsBadReadPtr(prop, 0x14)) {
        // BUG-9303: a fishing order's spot is its Vector3 property (DoActionGeneric input 0x22: the cursor's surface
        // point); a value kept elsewhere (flags +0x10 & 0x30) is behind the first pointer
        const uint16_t flags = F<uint16_t>(prop, 0x10);
        const float* v = (flags & 0x30) ? F<const float*>(prop, 0) : (const float*)prop;
        if (v && !IsBadReadPtr(v, 12) && std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]) &&
            std::fabs(v[0]) < 1e6f && std::fabs(v[1]) < 1e6f && std::fabs(v[2]) < 1e6f)
            spot = {v[0], v[1], v[2]};
    }
    send_cmd(CMD_ACTION, ids, action, encode_target(target), spot);
    ring_order(action, target, ids); // BUG-0570
    char ob[48];
    snprintf(ob, sizeof ob, " obj=%p", target);
    g_last_cmd += ob;
    return ids.empty() ? 1 : 0;
}

// ---------------------------------------------------------------- BUG-0570
// The red circle under the enemy of an attack order is not drawn by the order: the Tribe HUD's ring update
// (TribeTargetRings_Update 0xCCC7C0, owner [TribeUI 0x169B2C8] +0x240) draws, every frame, a ring
// (TribeTargetRing_Draw 0xCCBE90) under the combat target (+0xE7C) of every selected player citizen and sweeps the
// rings nobody touched. +0xE7C is set by the citizen's AI attack node only, and a guest's mirrors run no AI: its
// order went to the host, its own game showed no ring. Now the guest's game draws the ring of its own attack
// order, as the HUD draws it, while one of the ordered members is selected and the target lives (120 s at most).
// `coop.fix tribe.target_ring off`: no ring on the guest (0.7.6).
static bool g_ring_fix = true;
COOP_FIX("tribe.target_ring", "BUG-0570", g_ring_fix, "tribe: the guest sees the red circle under the enemy it ordered an attack on");
static constexpr int kActionAttack = 7; // DoActionForAllSelected(7, target) of a right click on an enemy
static struct {
    void* target = nullptr;
    std::vector<uint16_t> ids;
    double since = 0;
    uint32_t serial = 0; // BUG-0951
} g_ring;
static uint32_t g_rings_drawn = 0;
// BUG-1055: the guest's own attack order (its ring) ends with its session and its world
LIFECYCLE_STATE("tribe.ring", lifecycle::kSession | lifecycle::kWorld, nullptr, [] {
    g_ring.target = nullptr;
    g_ring.ids.clear();
}, []() -> size_t { return g_ring.target ? 1 : 0; });
static uintptr_t a_RingDraw, a_TribeUI;
using RingsUpdate_t = void(SK_THISCALL*)(void*);
static RingsUpdate_t o_RingsUpdate;

static void ring_order(int action, void* target, const std::vector<uint16_t>& ids)
{
    if (action == kActionAttack && target && !ids.empty() && (is_citizen(target) || game::noun_id(target) == 0x18EB45E)) {
        g_ring.target = target;
        g_ring.ids = ids;
        g_ring.since = H->time_seconds();
        g_ring.serial = game::object_serial(target);
    } else
        g_ring.target = nullptr; // another order ends the attack
}

static void* g_ring_owner = nullptr; // the HUD's ring owner, as the game passes it (tests: ring_shown)
static uint32_t g_ring_owner_frame = 0;

static void SK_THISCALL h_RingsUpdate(void* owner)
{
    o_RingsUpdate(owner);
    g_ring_owner = owner;
    g_ring_owner_frame = H->frame_index ? (uint32_t)H->frame_index() : 0;
    void* t = g_ring.target;
    if (!t || !g_ring_fix || !a_RingDraw || !is_guest() || game::mode_id() != modes::kTribe)
        return;
    if (H->time_seconds() - g_ring.since > 120 || !kept_alive(t, g_ring.serial, 0) || game::is_destroyed(t) || game::is_dead(t) ||
        F<float>(t, 0x5E0) <= 0) {
        g_ring.target = nullptr;
        return;
    }
    void* by = nullptr;
    for (uint16_t id : g_ring.ids) {
        auto it = g_gm.find(id);
        if (it != g_gm.end() && mirror_ok(it->second) && F<uint8_t>(it->second.c, kSelectedOff)) { // (BUG-0955)
            by = it->second.c;
            break;
        }
    }
    if (!by)
        return; // the HUD rings the targets of selected members only
    uint8_t* sp = (uint8_t*)t + 0xC0;
    float* p = vcall<float*>(sp, 0x2C / 4);
    if (!p)
        return;
    float pos[3] = {p[0], p[1], p[2]};
    float radius = vcall<float>(sp, 0x74 / 4);
    thiscall<void>(a_RingDraw, owner, by, F<uint32_t>(t, 0x24), pos, radius, 0, (int)F<uint8_t>(sp, 0x77));
    g_rings_drawn++;
}

// tests: the HUD's ring map (the hash map at owner +0x2C0) holds a live ring (an effect) under creature t:
// TribeTargetRing_Find 0xCCBD80 (the draw's own lookup; it inserts an empty entry the next pass erases)
static bool ring_shown(void* t)
{
    uintptr_t find = H->sym("SporeCoop::TribeTargetRing_Find");
    // the owner the HUD's update ran on this or the last frame (the HUD of an older stage is gone)
    uint32_t now = H->frame_index ? (uint32_t)H->frame_index() : 0;
    if (!find || !g_ring_owner || !t || game::mode_id() != modes::kTribe || now - g_ring_owner_frame > 2)
        return false;
    uint32_t key = F<uint32_t>(t, 0x24);
    uint32_t* v = thiscall<uint32_t*>(find, (uint8_t*)g_ring_owner + 0x2C0, &key); // {effect id, IVisualEffect*, touched}
    return v && v[1] != 0;
}

// cTribeInputStrategy::WalkSelectedTo(const Vector3*)
using WalkSelected_t = int(SK_THISCALL*)(void*, const float*);
static WalkSelected_t o_WalkSelected;
static int SK_THISCALL h_WalkSelected(void* self, const float* pos)
{
    if (local_play()) {
        g_away_orders++;
        return o_WalkSelected(self, pos);
    }
    if (!is_guest() || game::mode_id() != modes::kTribe || !pos) {
        if (is_host() && game::mode_id() == modes::kTribe && pos) {
            char lb[96];
            snprintf(lb, sizeof lb, "walk to (%.1f %.1f %.1f)", pos[0], pos[1], pos[2]);
            g_last_local = lb;
            g_local_orders++;
        }
        return o_WalkSelected(self, pos);
    }
    std::vector<uint16_t> ids;
    for (auto& [id, m] : g_gm)
        if (m.c && F<uint8_t>(m.c, kSelectedOff) && m.owner == C.sess->my_id())
            ids.push_back(id);
    send_cmd(CMD_WALK, ids, 4, {}, {pos[0], pos[1], pos[2]});
    g_ring.target = nullptr; // a walk ends the attack (BUG-0570)
    char b[64];
    snprintf(b, sizeof b, " to (%.1f %.1f %.1f)", pos[0], pos[1], pos[2]);
    g_last_cmd += b;
    return 0;
}

static void coop_init();

// BUG-9002: identify which native path formed a village while following the host.
static bool g_founder_npc_budget = true;
COOP_FIX("tribe.founder_npc_budget", "BUG-9047", g_founder_npc_budget,
         "tribe: keep cooperative founders out of the native NPC objective budget");
using NounData_t = void*(SK_THISCALL*)(void*, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uint32_t);
static NounData_t o_NounData;
static uintptr_t g_form_count_return;
static uintptr_t g_spawn_count_return;
static bool g_founder_spawn_gate = true;
COOP_FIX("tribe.founder_spawn_gate", "BUG-9059", g_founder_spawn_gate,
         "tribe: exclude the partner village from native rival appearance conditions");
static unsigned g_form_calls, g_form_budget_filtered, g_form_budget_total;
static bool g_allied_consequence = true;
COOP_FIX("tribe.allied_consequence", "BUG-9066", g_allied_consequence,
         "tribe: count a guest-earned NPC alliance in the native graduation score");
using FactionFlag = bool(SK_THISCALL*)(void*, const uint32_t*);
static FactionFlag o_FactionFlag;
static uintptr_t g_consequence_flag_return;
static bool SK_THISCALL h_FactionFlag(void* profile, const uint32_t* faction)
{
    if (o_FactionFlag(profile, faction)) return true;
    if (!g_allied_consequence || (uintptr_t)__builtin_return_address(0) != g_consequence_flag_return ||
        !active() || !is_host() || !faction || !g_order_roster.guest().faction ||
        g_order_roster.contains_faction(*faction)) return false;
    // This caller is iterating live tribes and passed the current tribe's
    // political ID. Require the earned diplomatic result on both founders.
    // The game still weighs opinions, history, and its own role thresholds.
    void* manager = relationship_manager();
    static uintptr_t calculate = H->sym("Simulator::cRelationshipManager::CalculateRelationship");
    if (!manager || !calculate) return false;
    const float allied = F<float>(manager, 0x1C);
    if (!std::isfinite(allied) || allied <= 0) return false;
    auto allied_with = [&](uint32_t founder) {
        return thiscall<float>(calculate, manager, *faction, founder, 0) >= allied;
    };
    // BUG-9135: allied with every founder (two before)
    for (size_t seat = 0; seat < founder_seats(); ++seat)
        if (!allied_with(g_order_roster.entries[seat].faction)) return false;
    return true;
}
static void* SK_THISCALL h_NounData(void* self, uintptr_t create, uintptr_t clear,
                                  uintptr_t add, uintptr_t filter, uint32_t noun)
{
    void* data = o_NounData(self, create, clear, add, filter, noun);
    uintptr_t caller = (uintptr_t)__builtin_return_address(0);
    bool factory_count = caller == g_form_count_return && g_founder_npc_budget;
    bool spawn_count = caller == g_spawn_count_return && g_founder_spawn_gate;
    if ((!factory_count && !spawn_count) ||
        !active() || !is_host() || noun != kTribeNoun || !g_order_roster.guest().faction ||
        !skg::readable(data, 16)) return data;
    uintptr_t begin = F<uintptr_t>(data, 4), end = F<uintptr_t>(data, 8);
    if (!begin || end < begin || (end-begin)%4 || end-begin < 8 || end-begin > 4 * (64 + founders::kMaxSeats) ||
        !skg::readable((void*)begin, end-begin)) return data;
    // BUG-9135: every partner founder village present is left out of the count (seat 1 only before), each seat once
    std::bitset<founders::kMaxSeats> present; // (6E B: any seat count, not 32 bits)
    for (uintptr_t at = begin; at < end; at += 4) {
        void* tribe = *(void**)at;
        if (!tribe || !game::object_alive(tribe)) continue;
        const int seat = g_order_roster.seat_of_faction(F<uint32_t>(tribe, 0x30));
        if (seat >= 1 && seat < (int)founder_seats() && (size_t)seat < present.size()) present[(size_t)seat] = true;
    }
    const unsigned hidden = (unsigned)present.count();
    if (!hidden || hidden * 4 > end - begin - 4) return data;
    // Both verified callers consume only (end-begin)/4 immediately after
    // returning, for appearance conditions or NPC quota/species selection.
    // Supply a private count view; never remove a village from the native
    // noun manager or alter the shared vector used by other game systems.
    static thread_local uintptr_t count_view[4];
    memcpy(count_view, data, sizeof count_view);
    count_view[2] -= 4 * hidden;
    ++g_form_budget_filtered;
    g_form_budget_total = (unsigned)((end-begin)/4);
    return count_view;
}

using SpawnVillage = void*(SK_CDECL*)(const skg::Vector3*, int, int, int, bool, void*);
static SpawnVillage o_SpawnVillage;
// NpcTribeController_FormVillage (0xCC6440) is the same function as upstream's
// NpcTribeController_FormTribe: one hook (h_Form, below) does both sides' checks.
static void* SK_CDECL h_SpawnVillage(const skg::Vector3* pos, int archetype, int count, int food, bool flag, void* species)
{
    void* tribe = o_SpawnVillage(pos, archetype, count, food, flag, species);
    if (tribe && is_guest()) {
        uintptr_t caller = (uintptr_t)__builtin_return_address(0) - H->rebase(0);
        H->log(M, SK_INFO, "tribe: guest village created caller=%08X faction=%08X members=%d food=%d", (unsigned)caller,
               F<uint32_t>(tribe, 0x30), count, food);
    }
    return tribe;
}

// A fresh replacement needs the factory's planner/chief initialization, but
// its descendants must inherit the registered founder's political identity.
// Consume this synchronous request before SpawnTribe creates any descendants.
using SpawnTribe_t = void(SK_THISCALL*)(void*, const skg::Vector3*, int, int, bool);
static SpawnTribe_t o_SpawnTribe;
static uint32_t g_refound_faction;
static bool g_refound_ready;
static void SK_THISCALL h_SpawnTribe(void* tribe, const skg::Vector3* pos, int count, int food, bool flag)
{
    if (g_refound_faction) {
        uint32_t faction = g_refound_faction;
        g_refound_faction = 0;
        vcall<void>(tribe, 0x48 / 4, faction); // native cGameData::SetPoliticalID
    }
    o_SpawnTribe(tribe, pos, count, food, flag);
}

using TribeMessage_t = bool(SK_THISCALL*)(void*, uint32_t, void*);
static TribeMessage_t o_TribeMessage;
static bool SK_THISCALL h_TribeMessage(void* listener, uint32_t message, void* data);
using PlayCinematic_t = void*(SK_THISCALL*)(void*, const char*, int, int, int, int, int);
static PlayCinematic_t o_PlayCinematic;
static void* SK_THISCALL h_PlayCinematic(void* mgr, const char* name, int a, int b, int c, int d, int e);

using ToolLayout_t = void(SK_THISCALL*)(void*, int);
static ToolLayout_t o_ToolLayout;
static bool g_layout_profile_fix = true;
COOP_FIX("tribe.layout_profile", "BUG-9009", g_layout_profile_fix,
         "tribe: defer a structure layout after its tribe species has been cleared");
static uint32_t g_layout_deferred;
static void SK_THISCALL h_ToolLayout(void* tribe, int kind)
{
    // The native cleanup clears the profile while a hut can still retain its
    // tribe and request a layout. CE6AE0 reads the profile's dimensions directly.
    if (g_layout_profile_fix && !F<void*>(tribe, 0x18CC)) {
        if (++g_layout_deferred <= 8)
            H->log(M, SK_INFO, "tribe: deferred structure layout %d for cleared species (mode %08X)", kind, game::mode_id());
        return;
    }
    o_ToolLayout(tribe, kind);
}

// BUG-0475: a member's size is its own game's pick (cCreatureCitizen GetDesiredScale vt 0x80: a random
// size per member, the chief's bigger): the guest's mirror (bound to a local member or spawned) kept a
// size of its own (3.79 host, 4.47 guest). The members are one kind of the field replication (fields.h):
// the guest sets the host member's scale on its mirror. `coop.fix tribe.scale off`: own sizes (0.7.3.6).
static bool g_scale_fix = true;
COOP_FIX("tribe.scale", "BUG-0475", g_scale_fix, "tribe: a guest's mirror of a tribe member gets the host member's size");
// BUG-0652: which member leads its tribe (the tribe's cCommunity::mpLeader +0x11C: the chief, staff 0xB, chief
// size) is each game's own: after a mirror of the host's leader was made again (a load, a rejoin, the mirror
// respawned) the guest's game had made another member the leader (cTribe::SetChieftain(0): the first adult), an
// NPC tribe's musician (tool 6) there. That mirror kept the staff (tribe.leader_tool, BUG-0583: the warning
// "fields: tribe_member_tool N tool: applied 6.000, the game reads 11.000" in 55 lab runs), the host's leader
// mirror was a member with a staff too: the guest saw two chiefs and one musician less. The leader is a field of
// the members (2 = leads, 1 = not: values under 0.001 are not sent); the guest's game makes the mirror of the
// host's leader its tribe's leader with SetChieftain. In this kind (kid 2) it is applied before the tools (kid 5)
// in the same pass: the old leader takes the host's tool at once. `coop.fix tribe.leader_sync off`: own leaders.
static bool g_leader_sync_fix = true;
COOP_FIX("tribe.leader_sync", "BUG-0652", g_leader_sync_fix, "tribe: a guest's game makes the mirror of the host's tribe leader its leader (staff, chief size): no second chief, the old one takes its tool");
static float read_leader(void* c);
static void apply_leader(void* c, float v);
static const fields::Field kLeader{fields::F_LEADER, "leader", read_leader, apply_leader, 0.01f};
static const fields::Field kMemberFields[] = {fields::kScale, kLeader};

static void member_each(void (*cb)(uint16_t, void*, void*), void* u)
{
    // the tribes' own member lists now (a g_hm entry can be a member freed since the last cycle)
    for (void* t : all_tribes())
        for (void* c : members(t)) {
            auto it = g_hm.find(c);
            if (it != g_hm.end())
                cb(it->second.id, c, u);
        }
}

static void* member_mirror(uint16_t id)
{
    auto it = g_gm.find(id);
    return it != g_gm.end() && mirror_ok(it->second) ? it->second.c : nullptr; // (BUG-0955)
}

// ---- tools (BUG-0514, docs/re/tribe.md#tribe-tools-guest) ----
// A member's tool (+0x102C mSpecializedTool: 1..9 the racks' weapons and instruments, 9 heal, 0xB the chief's
// staff) is its own game's: the host's game runs the guest's members (a GrabTool order of a guest is done
// there), the guest's mirror never took the tool, so the guest saw its members walk to the rack and come
// back empty-handed (no weapon in hand, no heal order: InputAction 0x28 takes only members with tool 9).
// The held tool is a replicated field of the members (its own kind: its own switch); the guest sets it on
// its mirror with the game's SetSpecializedTool. `coop.fix tribe.tool_hold off`: mirrors keep their own.
constexpr uintptr_t kToolsOff = 0x36C;    // cTribe: vector<cTribeTool*> mTools
constexpr uintptr_t kHeldToolOff = 0x102C; // cCreatureCitizen: mSpecializedTool
// (a_SetChieftain: declared above; BUG-0652 and Lineages use the same address 0x00C8FEE0)
static uint16_t member_id(void* c);
static uintptr_t a_SetSpecializedTool, a_ToolModelReset, a_SetToolPurchased, a_ToolLayout, a_IsLeader;
static bool g_tool_hold_fix = true;
COOP_FIX("tribe.tool_hold", "BUG-0514", g_tool_hold_fix, "tribe: a guest's mirror of a member holds the tool the host's member took (weapon, instrument, heal)");
// BUG-0583: a citizen's abilities (vt 0xB0 count, vt 0xB4 get, 0xC24DB0 / 0xC24E40) are its species' plus 2 for a
// tool of type 1..6 or 1 for 9 / 0xB, plus 6 for its tribe's leader (0xC23430: owner +0x11C == it); the getter
// serves the leader 1 tool slot + 6, so a leader holding a tool of type 1..6 counts one ability more than it has:
// the last one is null and GetAbilityIndexByType (every citizen Update) faults on it every frame. The game never
// gives its leader such a tool (SetSpecializedTool(0) on it makes 0xB, the staff), the mirrors' tool field did: a
// guest whose tribe's leader is the mirror of a host member that took a weapon (after a rejoin: lab, guest faulted
// 1151 times, ECX = 1 at the fault = the leader branch). On: no tool of type 1..6 on this game's leader (it keeps
// its staff). Off: the host's tool as before.
static bool g_leader_tool_fix = true;
COOP_FIX("tribe.leader_tool", "BUG-0583", g_leader_tool_fix, "tribe: a guest's tribe leader never holds a weapon or instrument from the host's member (the game faulted every frame)");
static uint32_t g_tool_sets, g_leader_tools_kept;
static bool is_leader(void* c) { return a_IsLeader && is_citizen(c) && thiscall<bool>(a_IsLeader, c); }
// Lineages' MSG_TRIBE_EQUIPMENT sets the tool too: the same rule for it
static bool leader_keeps_staff(void* c, int tool)
{
    if (!g_leader_tool_fix || tool < 1 || tool > 6 || !is_leader(c))
        return false;
    if (g_leader_tools_kept++ < 5)
        H->log(M, SK_INFO, "tribe: this game's tribe leader keeps its staff (the host's member holds tool %d, BUG-0583)", tool);
    return true;
}
static float read_held_tool(void* c) { return is_citizen(c) ? (float)F<int>(c, kHeldToolOff) : 0.f; }
static void apply_held_tool(void* c, float v)
{
    int t = (int)std::lround(v);
    if (!is_citizen(c) || !a_SetSpecializedTool || t < 0 || t > 0x20)
        return;
    int cur = F<int>(c, kHeldToolOff);
    // SetSpecializedTool(0) on the tribe's leader makes it 0xB (the staff): leave the leader's staff
    if (cur == t || (t == 0 && cur == 0xB))
        return;
    if (g_leader_tool_fix && t >= 1 && t <= 6 && is_leader(c)) {
        if (g_leader_tools_kept++ < 5)
            H->log(M, SK_INFO, "tribe: this game's tribe leader keeps its staff (the host's member holds tool %d, BUG-0583)", t);
        return;
    }
    thiscall<void>(a_SetSpecializedTool, c, t);
    g_tool_sets++;
}
// BUG-0652 (above kMemberFields)
static uint32_t g_leaders_set;
static float read_leader(void* c) { return is_leader(c) ? 2.f : 1.f; }
static void apply_leader(void* c, float v)
{
    if (!g_leader_sync_fix || !a_SetChieftain || v < 1.5f || !is_citizen(c) || is_leader(c))
        return;
    void* tribe = F<void*>(c, 0x1014); // cCreatureCitizen: its tribe (+0x1010 its city: Civ, not here)
    if (F<void*>(c, 0x1010) || !tribe || !skg::readable(tribe, 0x120))
        return;
    void* old = F<void*>(tribe, 0x11C);
    thiscall<void>(a_SetChieftain, tribe, c);
    if (g_leaders_set++ < 5)
        H->log(M, SK_INFO, "tribe: member #%u leads its tribe here too, as in the host's game (the leader was %s, BUG-0652)",
               member_id(c), old ? ("#" + std::to_string(member_id(old))).c_str() : "none");
}
static const fields::Field kHeldTool{fields::F_TOOL, "tool", read_held_tool, apply_held_tool, 0.01f, 0.f, 32.f}; // (0: no tool, BUG-1043)
static const fields::Field kToolFields[] = {kHeldTool};

// BUG-0906: what a member holds in its hand (+0xFFC mCurrentHandheldItem: 0x11 the chief's staff, 1..4 / 0xD..0x10 /
// 0x12 the racks' weapons, instruments and the healer's rod, 0x13.. what it carries) is put there by the game's
// behaviours (the grab 0xDAB4A0, the idle and gather nodes: 0xC26470 / 0xC250A0), never by SetSpecializedTool, which
// only writes the tool type. A guest's mirrors run no behaviours: the mirror of the host's chief stood without its
// staff (the tool read 0xB on both games) and the mirrors of members with a weapon or an instrument were empty-handed
// (seen in the same_view_tribe key frames, lab 20261110-201619). The held item is a replicated field of the members
// (its own kind and switch): the guest attaches the host member's item with the game's own call. On the wire the
// item + 1 (values under 0.001 are not sent). `coop.fix tribe.held_item off`: the mirrors' hands as before.
constexpr uintptr_t kHeldItemOff = 0xFFC; // cCreatureCitizen: mCurrentHandheldItem
constexpr uintptr_t kHandOff = 0xFC4;     // ... the hand (an attachment slot) the item goes to
constexpr uint32_t kHandKeyBase = 0x2735300; // the attachment key of hand h (0xC250A0)
static uintptr_t a_SetHandheldItem, a_AttachmentOf;
static uintptr_t a_ClearPending; // BUG-0992
static bool g_held_item_fix = true;
COOP_FIX("tribe.held_item", "BUG-0906", g_held_item_fix, "tribe: a guest's mirror of a member holds what the host's member holds (the chief's staff, a weapon, an instrument)");
static uint32_t g_item_sets;
// the member's animated body exists (+0xB54: null once the game cleaned the citizen up)
static bool has_body(void* c) { return is_citizen(c) && F<void*>(c, 0xB54) != nullptr; }
static float read_held_item(void* c) { return has_body(c) ? (float)(F<int>(c, kHeldItemOff) + 1) : 1.f; }
// The item's model alone is not the look: how it is held is a timed modifier of kind 5 of the creature (the table at
// +0xB48, 8 entries of 0x44 bytes; data: the attachment's index, the handle of an animation, a "started" flag; added
// by the attach 0xC250A0 through 0xC240E0). Its tick 0xC11240 starts the taking of the item on its first run
// (attachment +0xC count up, 0xC0FCA0) and lives as long as its animation plays; its remove 0xC14A00 (count down,
// 0xC141D0) puts the item into the resting grip (the chief: the arm raised, the staff upright). In the host's game
// the animation is a short one (the change animation 0x2C39200, a behaviour's), the modifier ends with it. A
// mirror's animation is its idle loop, which never ends: the modifier stayed and the item was held as in the middle
// of taking it (the staff stuck out forward, the arm down; the same on the host when a test attached there, until
// the modifier was ended by hand). So a started kind 5 modifier that a mirror has had for kHoldMax s is ended with
// the game's own remove (as the detach 0xC241A0 does): the item settles into the grip.
constexpr uintptr_t kModifiersOff = 0xB48; // cCreatureBase: the timed modifiers' table (8 x 0x44)
constexpr double kHoldMax = 1.5;
static uintptr_t a_ModifierRemove;
static uint32_t g_item_holds_ended;
struct HoldSeen {
    uint32_t handle;
    double since;
};
static std::unordered_map<uint16_t, HoldSeen> g_hold_seen; // mirror id -> its started modifier, first seen
// the hand's started modifier of c: its handle (u16 serial | index << 16), 0 none; end: remove it
static uint32_t hold_modifier(void* c, bool end)
{
    uint8_t* tab = F<uint8_t*>(c, kModifiersOff);
    if (!a_ModifierRemove || !tab || !skg::readable(tab, 8 * 0x44))
        return 0;
    for (uint32_t i = 0; i < 8; i++) {
        uint8_t* e = tab + i * 0x44;
        if (*(int*)(e + 0x24) != 5 || *(int*)(e + 0x28) != 0 || *(void**)(e + 0x3C) != c || !*(int*)(e + 8))
            continue; // (not started: ended now it would leave the item without a grip)
        uint32_t h = (uint32_t) * (uint16_t*)(e + 0x20) | (i << 16) | 0x80000000u;
        if (end) {
            thiscall<void>(a_ModifierRemove, tab, h & 0x7FFFFFFFu);
            g_item_holds_ended++;
        }
        return h;
    }
    return 0;
}
static void set_hand(void* c, int item) { thiscall<void>(a_SetHandheldItem, c, item, -1); } // -1: its own hand (+0xFC4)
// BUG-0914: a member's staff or instrument is held in its hand while the animation it was taken in plays (the kind 5
// timed modifier the attach 0xC240E0 adds with that animation's handle; #tribe-held-item), else in the resting grip.
// The host's game takes the item inside its behaviour animations (a chief swinging its staff: `hold=1`); the guest's
// mirror plays the same animation (the relay) but its hand never takes the item again: the staff stayed upright. The
// host sends each start of a member's hold with the animation playing then (kind 11: u8 n, n x {u16 id, u32 anim}; anim 0:
// the hold ended, and a mirror's hold taken for it ends too); a
// guest attaches the item again on its mirror while it plays that animation (Citizen_SetHandheldItem, its own hand:
// the modifier is bound to the mirror's animation and ends with it, as on the host), and held_items_tick leaves such
// a hold to its animation (8 s at most). `coop.fix tribe.mirror_hold off`: nothing sent or done.
static bool g_mirror_hold_fix = true;
COOP_FIX("tribe.mirror_hold", "BUG-0914", g_mirror_hold_fix, "tribe: a guest's mirror swings its staff or instrument when the host's member does (it stood with the item in the resting grip)");
static uint32_t g_hold_sent, g_hold_rx, g_hold_bound;
constexpr double kHoldBoundMax = 8.0;
// BUG-0962: the host's hold is the truth for a mirror's hand too. A gesture's own event can take the item on the mirror
// where the host's member does not take it (lab, the chief's 0x04C6CB02: the mirror held its staff for 1.66 s, the
// host's member never; the same_view stills showed the staff in the hand on one game and upright on the other). Such a
// hold (not bound to a host's hold, none of the host's known for the member) ends after kHoldUnsent s instead of
// BUG-0906's 1.5 s; a hold the host's member also takes comes with the host's start 0.0-0.07 s after the mirror's own
// (lab) and is bound then. `coop.fix tribe.mirror_hold_only off`: 1.5 s as before.
static bool g_hold_only_fix = true;
COOP_FIX("tribe.mirror_hold_only", "BUG-0962", g_hold_only_fix,
         "tribe: a guest's mirror lets go of an item its own animation took when the host's member did not take it (the staff was in the hand on one game only)");
constexpr double kHoldUnsent = 0.35;
// BUG-0971: the change animation 0x02C39200 (Citizen's animated change 0xC255E0) is where a member takes an item into
// its hand (or another one): the host's member has it at the animation's event, the hold starts with it, and the
// mirror's item (the replicated field, a few frames later) is still 0 or the old one when the host's start comes:
// hold_try found no item and the mirror played the change empty-handed (lab: `coop.tribe holdtrace`, the start came
// 0.1-0.3 s after the host's hold began, the mirror's item 0 until it ended). The host sends the item with the start
// (kind 12: kind 11's entries + u8 item) and the mirror takes that item. `coop.fix tribe.hold_item off`: kind 11, the
// mirror's own item.
static bool g_hold_item_fix = true;
COOP_FIX("tribe.hold_item", "BUG-0971", g_hold_item_fix,
         "tribe: a guest's mirror takes the item the host's member takes in its change animation (it played the change with the hand empty)");
static uint32_t g_hold_item_sets;
// BUG-0968: a host's hold whose animation the mirror does not play could never bind (hold_try waits for the mirror to
// play it): lab, `coop.tribe holdtrace` of the guest's chief: the host went from its gesture 0x04C6CB02 straight into
// the change 0x02C39200 and held, the relay brought no start of it (or the mirror's gesture went on), and every start
// (again once a second) found the mirror in the gesture until the host's end; the same_view still showed the host's
// chief with the torch raised in its hand and the guest's copy in another pose without it. The host's start says what
// its member plays now: a mirror that plays another animation starts that one (at most once a second) and binds the
// hold to it. `coop.fix tribe.hold_anim off`: it waits for the relay as before.
static bool g_hold_anim_fix = true;
COOP_FIX("tribe.hold_anim", "BUG-0968", g_hold_anim_fix,
         "tribe: a guest's mirror plays the animation the host's member holds its item in when it played another one (the chief raised its torch on one game only)");
static uint32_t g_hold_anim_plays;
// BUG-0992: a start over a non-looping animation (a gesture 0x04C6CB02, 2-46 s) waits until that one ends, on the
// host too (its change began 1.1 s after its own start call). (a) The mirror's gesture began later than the host's, so
// it ended later: the host's change and its 0.35-0.43 s hold were over before the mirror's change began (0.7.13 final
// check, holdtrace `P 02C39200 04C6CB02`, `t` until `E`). Now a fresh host hold whose animation the mirror still does
// not play 0.2 s after hold_try started it is held in the animation the mirror plays (trace Q). (b) A relayed restart
// of the gesture the mirror plays waited as a pending track of the same id, and the attach bound the hold to that
// pending track (0xC240E0 looks there first): no hold for the host's 2.7-4.2 s. Now the pending tracks are ended
// first (the game's 0xA02B00, trace W) and the hold binds to the running one. docs/re/tribe.md#tribe-anim-queued-start.
// `coop.fix tribe.hold_queued off`: neither.
static bool g_hold_queued_fix = true;
COOP_FIX("tribe.hold_queued", "BUG-0992", g_hold_queued_fix,
         "tribe: a guest's mirror holds its item while the host's member does even when the mirror's own gesture still runs (a short hold in the change animation was missed)");
static uint32_t g_hold_queued;
static uint32_t g_hold_only_ended;
static void hold_try(GMember& g, double now);
// tests (BUG-0968 / BUG-0970): the last hold events of the guest's mirrors (`coop.tribe holdtrace [id]`)
struct HoldEv {
    double t;
    uint16_t id;
    char what; // S host start rx, E host end rx, T bound by hold_try, t hold_try miss (cur), Q bound in the mirror's current animation, W pending tracks ended (BUG-0992), O own hold seen, C own cut, M 1.5 s end, R relay played, H hand set by `coop.tribe hand` (tests), B a hold of that mirror's hand begins this frame (tests, 3 s after H)
    uint32_t a, b;
};
static HoldEv g_hold_ev[4096];
static uint32_t g_hold_ev_n;
static void hold_ev(uint16_t id, char what, uint32_t a, uint32_t b)
{
    g_hold_ev[g_hold_ev_n++ % 4096] = {H->time_seconds(), id, what, a, b};
}
// guest, a few times a second: the mirrors' items settle into the grip
// BUG-0993: the mirror's own holds are looked at every frame (they were looked at with the rest every 0.25 s: the
// cut came 0.5-0.85 s after the hold began, over 1.0 s at 26 fps with hitches); hold_try keeps the 0.25 s tick.
// `coop.fix tribe.hold_cut_frame off`: everything every 0.25 s as before.
static bool g_hold_cut_frame_fix = true;
COOP_FIX("tribe.hold_cut_frame", "BUG-0993", g_hold_cut_frame_fix,
         "tribe: a guest's mirror lets go of an item its own animation took 0.35 s after it took it at any frame rate (the 0.25 s tick made it 0.5-1.05 s)");
// tests (BUG-1105): for 3 s after `coop.tribe hand <id> <item>` the guest looks every frame (whatever the switches)
// at the mirror's hand: trace B on each frame a hold modifier begins (a new handle), the start of the hold a cut
// belongs to (the trace's O comes on held_items_tick's 0.25 s tick with tribe.hold_cut_frame off)
static uint16_t g_hand_probe_id;
static uint32_t g_hand_probe_handle;
static double g_hand_probe_until;
static void hand_probe_tick(double now)
{
    if (!g_hand_probe_id || now > g_hand_probe_until || now < g_hand_probe_until - 3.0) {
        g_hand_probe_id = 0;
        return;
    }
    void* c = member_mirror(g_hand_probe_id);
    uint32_t h = has_body(c) ? hold_modifier(c, false) : 0;
    if (h && h != g_hand_probe_handle)
        hold_ev(g_hand_probe_id, 'B', h, 0);
    g_hand_probe_handle = h;
}
static void held_items_tick(double now)
{
    hand_probe_tick(now);
    static double last;
    bool slow = !(now - last < 0.25 && now >= last);
    if (!slow && !g_hold_cut_frame_fix)
        return;
    if (slow)
        last = now;
    if (!g_held_item_fix) {
        g_hold_seen.clear();
        return;
    }
    for (auto& [id, m] : g_gm) {
        void* c = m.c;
        if (slow && m.hold_anim && g_mirror_hold_fix) // BUG-0914: a hold that came before the mirror had the item or the animation
            hold_try(m, now);
        uint32_t h = mirror_ok(m) && has_body(c) && F<int>(c, kHeldItemOff) ? hold_modifier(c, false) : 0; // (BUG-0955)
        auto it = g_hold_seen.find(id);
        if (!h) {
            if (it != g_hold_seen.end())
                g_hold_seen.erase(it);
        } else if (it == g_hold_seen.end() || it->second.handle != h || now < it->second.since) {
            g_hold_seen[id] = {h, now};
            uint32_t cur = 0;
            game::drawn_state(c, nullptr, &cur);
            hold_ev(id, 'O', cur, m.hold_bound);
        } else if (g_hold_only_fix && g_mirror_hold_fix && !m.hold_bound && !m.hold_anim &&
                 now - it->second.since >= kHoldUnsent) { // BUG-0962: no host hold for it
            hold_ev(id, 'C', 0, 0);
            hold_modifier(c, true);
            g_hold_seen.erase(it);
            g_hold_only_ended++;
        } else if (now - it->second.since >= kHoldMax) {
            uint32_t cur = 0;
            if (g_mirror_hold_fix && m.hold_bound && now - m.hold_at < kHoldBoundMax && game::drawn_state(c, nullptr, &cur) &&
                cur == m.hold_anim_bound)
                continue; // BUG-0914: taken in the host's animation, it ends with it
            m.hold_bound = false;
            hold_ev(id, 'M', 0, 0);
            hold_modifier(c, true);
            g_hold_seen.erase(it);
        }
    }
    if (g_hold_seen.size() > 512)
        g_hold_seen.clear();
}
static void apply_held_item(void* c, float v)
{
    int item = (int)std::lround(v) - 1, cur = has_body(c) ? F<int>(c, kHeldItemOff) : -1;
    if (cur < 0 || !a_SetHandheldItem || item < 0 || item > 0x17 || cur == item)
        return;
    set_hand(c, item);
    if (g_item_sets++ < 20)
        H->log(M, SK_INFO, "tribe: member #%u's hand: item %d -> %d as in the host's game (BUG-0906)", member_id(c), cur, item);
}
// tests: 1 when the game has a model attached to the member's hand (what is drawn), 0 none, -1 unknown
static int hand_model(void* c)
{
    if (!has_body(c) || !a_AttachmentOf)
        return -1;
    uint8_t* rec = thiscall<uint8_t*>(a_AttachmentOf, c, kHandKeyBase + F<uint32_t>(c, kHandOff));
    return rec && skg::readable(rec + 0x8C, 4) && *(void**)(rec + 0x8C) ? 1 : 0;
}
static const fields::Field kHeldItem{fields::F_HELD_ITEM, "item", read_held_item, apply_held_item, 0.01f};
static const fields::Field kItemFields[] = {kHeldItem};

// BUG-0912: the game sizes the item's model when it attaches it (0xC250A0: the scale of the model's transform = the
// height of the member's bounding box, spatial vt 0x68 [+0x14] - [+8], times the tuning float 0x1581334) and never
// again. The host's chief got its staff at its own size and was made 1.3x by the mod afterwards (chiefs_tick); its
// mirror gets the staff when it already has the host's 1.3x size: the staff was 1.3x bigger on the guest's screen
// (tribe_held_item's key frames, lab 20261110-214352). The size of the held model is a replicated field of the
// members (its own kind and switch): the guest sets the host's on its mirror's item, the way the attach does (the
// model's transform read, its scale set, written back). 1 stands for "no model". `coop.fix tribe.item_scale off`:
// the mirror's own item size.
static bool g_item_scale_fix = true;
COOP_FIX("tribe.item_scale", "BUG-0912", g_item_scale_fix, "tribe: what a guest's mirror of a member holds has the size it has in the host's game (the chief's staff was 1.3x bigger)");
struct ItemXf { // Math Transform as the game passes it to a model (0x38 bytes)
    uint16_t flags, count;
    float offset[3];
    float scale;
    float rot[9];
};
static void* hand_item_model(void* c)
{
    if (!has_body(c) || !a_AttachmentOf || !F<int>(c, kHeldItemOff))
        return nullptr;
    uint8_t* rec = thiscall<uint8_t*>(a_AttachmentOf, c, kHandKeyBase + F<uint32_t>(c, kHandOff));
    void* m = rec && skg::readable(rec + 0x8C, 4) ? *(void**)(rec + 0x8C) : nullptr;
    return m && skg::readable(m, 4) && skg::readable(*(void**)m, 0x48) ? m : nullptr;
}
static uint32_t g_item_scale_sets;
static float read_item_scale(void* c)
{
    void* m = hand_item_model(c);
    if (!m)
        return 1.f;
    ItemXf t{};
    vcall<void>(m, 0x20 / 4, &t); // the model's transform (as 0xC2553E)
    return std::isfinite(t.scale) && t.scale > 0.001f && t.scale < 1000.f ? t.scale : 1.f;
}
static void apply_item_scale(void* c, float v)
{
    void* m = hand_item_model(c);
    if (!m || !(v > 0.01f && v < 200.f))
        return;
    ItemXf t{};
    vcall<void>(m, 0x20 / 4, &t);
    t.scale = v;
    t.count++; // (as 0xC25556: the transform's change count)
    vcall<void>(m, 0x18 / 4, &t);
    g_item_scale_sets++;
}
static const fields::Field kItemScale{fields::F_ITEM_SCALE, "item_scale", read_item_scale, apply_item_scale, 0.02f};
static const fields::Field kItemScaleFields[] = {kItemScale};

// BUG-0935: a guest's roster showed every member card red with an empty bar while the host's were well. A member's
// hunger is cCreatureBase +0xBBC (mHunger, 0..100; +0xBB8 mHungerDelta, -0.28 a second; +0xB90 mHungerDelayTimer). Its
// update 0xC0D5A0 (cCreatureBase vt, every frame) adds delta x dt and, below 1, has the member starve: TakeDamage of its
// combatant (+0x5A8 vt 0x18) every frame. The member eats in its behaviour tree (0xC22C40: hunger up, AddHealth, the
// tribe's food bundles down). A guest's mirror runs no behaviour tree (h_BTTick), so it never ate: its hunger ran down to
// 0 in about 6 minutes and the game showed the member starving (the card red, the bar empty) and took health off it,
// which the snapshot put back. Hunger is a replicated field of the members (its own kind and switch), set with the
// game's clamped setter 0xC0BB30. `coop.fix tribe.mirror_hunger off`: the mirror's own hunger.
static bool g_hunger_fix = true;
COOP_FIX("tribe.mirror_hunger", "BUG-0935", g_hunger_fix, "tribe: a guest's mirror of a member is as hungry as the host's member (the roster's cards were red, starving, on the guest)");
static uintptr_t a_SetHunger;
static uint32_t g_hunger_sets;
constexpr uintptr_t kHungerOff = 0xBBC;
static float read_hunger(void* c) { return has_body(c) ? F<float>(c, kHungerOff) : 100.f; }
static void apply_hunger(void* c, float v)
{
    if (!has_body(c) || !a_SetHunger || !(v >= 0.f && v <= 100.f))
        return;
    if (g_hunger_sets++ < 10)
        H->log(M, SK_INFO, "tribe: member #%u's hunger %.1f -> %.1f as in the host's game (BUG-0935)", member_id(c),
               F<float>(c, kHungerOff), v);
    thiscall<void>(a_SetHunger, c, v);
}
static const fields::Field kHunger{fields::F_HUNGER, "hunger", read_hunger, apply_hunger, 0.02f, 0.f, 100.f}; // (0: starving, BUG-1043)
static const fields::Field kHungerFields[] = {kHunger};

static int tool_type(void* tool) { return vcall<int>(tool, 0x58 / 4); }

void for_each_player_tool(void (*fn)(void* tool, int type, const net::Vec3& pos, void* user), void* user)
{
    void* t = g_ok ? player_tribe() : nullptr;
    if (!t || IsBadReadPtr((uint8_t*)t + kToolsOff, 8))
        return;
    void** b = F<void**>(t, kToolsOff);
    void** e = F<void**>(t, kToolsOff + 4);
    if (!b || e < b || e - b > 64 || IsBadReadPtr(b, (e - b) * 4))
        return;
    std::vector<void*> v(b, e); // a copy: fn may make a tool (the vector grows)
    for (void* tool : v) {
        net::Vec3 p;
        if (tool && game::object_alive(tool) && game::object_position(tool, p))
            fn(tool, tool_type(tool), p, user);
    }
}

// the rotation of the model's up (+Z) onto the planet's up at p (the planet's centre is the origin)
static net::Quat upright(const net::Vec3& p)
{
    float l = std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z);
    if (l < 1.f)
        return {0, 0, 0, 1};
    float nx = p.x / l, ny = p.y / l, nz = p.z / l;
    net::Quat q{-ny, nx, 0.f, 1.f + nz};
    float ql = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (ql < 1e-4f)
        return {1, 0, 0, 0};
    return {q.x / ql, q.y / ql, q.z / ql, q.w / ql};
}

void* make_player_tool(int type, const net::Vec3& pos)
{
    void* t = g_ok ? player_tribe() : nullptr;
    if (!t || type < 1 || type > 10 || !a_ToolModelReset || !a_SetToolPurchased)
        return nullptr;
    // the palette's placement (0xD13C05): CreateTool (vt 0xB4), SetTribe (tool vt 0x64), 0xC9D2D0; the
    // finish (0xD10F90) puts it into a layout slot of the village and sets the purchased bit
    void* tool = vcall<void*>(t, 0xB4 / 4, type);
    if (!tool)
        return nullptr;
    vcall<void>(tool, 0x64 / 4, t);
    thiscall<void>(a_ToolModelReset, tool);
    void* sp = game::cast(tool, 0x1186577);
    if (sp) {
        float p[3] = {pos.x, pos.y, pos.z};
        net::Quat r = upright(pos);
        float q[4] = {r.x, r.y, r.z, r.w};
        vcall<void>(sp, 0x38 / 4, (const float*)p);
        vcall<void>(sp, 0x3C / 4, (const float*)q);
    }
    thiscall<void>(a_SetToolPurchased, t, type);
    return tool;
}

// ---- every tribe's tools (BUG-0523 / BUG-0524, docs/re/tribe.md#tribe-tools-all) ----
constexpr uintptr_t kToolDragOff = 0x34 + 0x72; // the tool's spatial (+0x34) +0x72: the palette is dragging it
static std::vector<void*> tribe_tools(void* t)
{
    std::vector<void*> v;
    if (!t || IsBadReadPtr((uint8_t*)t + kToolsOff, 8))
        return v;
    void** b = F<void**>(t, kToolsOff);
    void** e = F<void**>(t, kToolsOff + 4);
    if (!b || e < b || e - b > 64 || IsBadReadPtr(b, (e - b) * 4))
        return v;
    for (void** it = b; it < e; ++it)
        if (*it && game::object_alive(*it))
            v.push_back(*it);
    return v;
}
static bool tool_dragged(void* tool) { return F<uint8_t>(tool, kToolDragOff) != 0; }
static void* g_test_dragged; // tests: the tool `coop.tribe buy` drags

// this game's tribe of the host's index i (the host: its own list; a guest: the mapping of the last tribe state)
static void* tribe_of_index(int i)
{
    if (i < 0)
        return nullptr;
    if (is_host()) {
        auto ts = all_tribes();
        return i < (int)ts.size() && i < 32 ? ts[i] : nullptr;
    }
    void* t = i < (int)g_local_tribe_of.size() ? g_local_tribe_of[i] : nullptr;
    if (t && g_world_map_fix) { // BUG-0672: a tribe of this world only (the entry may be of a world that is gone)
        auto ts = all_tribes();
        if (std::find(ts.begin(), ts.end(), t) == ts.end()) {
            if (g_map_stale_skipped++ < 8)
                H->log(M, SK_WARN, "tribe: the host's tribe %d maps to %p, no tribe of this world: not used (BUG-0672)", i, t);
            return nullptr;
        }
    }
    return t;
}

void for_each_tool(bool all, ToolFn fn, void* user)
{
    if (!g_ok)
        return;
    void* pt = player_tribe();
    std::vector<void*> ts;
    if (all)
        ts = all_tribes();
    else if (pt)
        ts.push_back(pt);
    for (size_t ti = 0; ti < ts.size() && ti < 64; ti++) {
        void* t = ts[ti];
        int ix = -1;
        if (is_host())
            ix = all ? (ti < 32 ? (int)ti : -1) : -1;
        else
            for (size_t i = 0; i < g_local_tribe_of.size(); i++)
                if (g_local_tribe_of[i] == t) {
                    ix = (int)i;
                    break;
                }
        if (is_host() && !all) { // the player tribe's index in the host's table
            auto at = all_tribes();
            auto f = std::find(at.begin(), at.end(), t);
            ix = f != at.end() && f - at.begin() < 32 ? (int)(f - at.begin()) : -1;
        }
        for (void* tool : tribe_tools(t)) { // a copy: fn may make or remove a tool
            net::Vec3 p;
            if (tool_dragged(tool) || !game::object_position(tool, p))
                continue;
            fn(tool, tool_type(tool), ix, t == pt, p, user);
        }
    }
}

static void* make_tool_in(void* t, int type, const net::Vec3& pos)
{
    if (!t || type < 1 || type > 10 || !a_ToolModelReset || !a_SetToolPurchased)
        return nullptr;
    void* tool = vcall<void*>(t, 0xB4 / 4, type);
    if (!tool)
        return nullptr;
    vcall<void>(tool, 0x64 / 4, t);
    thiscall<void>(a_ToolModelReset, tool);
    void* sp = game::cast(tool, 0x1186577);
    if (sp) {
        float p[3] = {pos.x, pos.y, pos.z};
        net::Quat r = upright(pos);
        float q[4] = {r.x, r.y, r.z, r.w};
        vcall<void>(sp, 0x38 / 4, (const float*)p);
        vcall<void>(sp, 0x3C / 4, (const float*)q);
    }
    thiscall<void>(a_SetToolPurchased, t, type);
    return tool;
}

void* make_tool(int tribe, int type, const net::Vec3& pos)
{
    void* t = g_ok ? tribe_of_index(tribe) : nullptr;
    if (!t || net::dist(tribe_pos(t), pos) > 150.f) // a tool stands in its village (a stale mapping: not here)
        return nullptr;
    return make_tool_in(t, type, pos);
}

int has_tool_type(int tribe, int type)
{
    void* t = g_ok ? tribe_of_index(tribe) : nullptr;
    if (!t)
        return -1;
    for (void* tool : tribe_tools(t))
        if (tool_type(tool) == type)
            return 1;
    return 0;
}

bool remove_tool(void* tool)
{
    if (!g_ok || !tool)
        return false;
    for (void* t : all_tribes())
        for (void* x : tribe_tools(t))
            if (x == tool) {
                vcall<void>(t, 0xB8 / 4, tool);
                return true;
            }
    return false;
}

static uint32_t g_tools_bought;
bool buy_player_tool(int type, const net::Vec3& pos)
{
    void* pt = g_ok ? player_tribe() : nullptr;
    if (!pt || type < 1 || type > 10 || !std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z) ||
        !(net::dist(tribe_pos(pt), pos) <= 150.f)) // a guest's request: a place near the player tribe only
        return false;
    for (void* tool : tribe_tools(pt)) {
        net::Vec3 p;
        if (tool_type(tool) != type || !game::object_position(tool, p))
            continue;
        if (net::dist(p, pos) < 2.f)
            return false; // there already
        if (tool_dragged(tool))
            return false; // this game's player is placing one of the type now
    }
    // the palette's placement of a type the tribe has: the old one goes (0xD13C05: RemoveObject, RemoveTool)
    for (void* tool : tribe_tools(pt))
        if (tool_type(tool) == type)
            vcall<void>(pt, 0xB8 / 4, tool);
    void* tool = make_tool_in(pt, type, pos);
    if (tool)
        g_tools_bought++;
    return tool != nullptr;
}
// BUG-0505: what a member does in its game (docs/re/tribe.md#tribe-orders): the order record (ai+0x60C list,
// rec+0 action, +0x28 target, +0x38 has target), the behaviour node (ai+0x1D8) with its depth (ai+0x1DC) and
// the leaf node's memory (ai+0x1D0 + 4 * (0xF + 0x2B * (depth - 1)), the 6th argument of a node's enter /
// tick), the walk (spatial c+0xC0: goal mode +0x250, flags +0x270, goal = last of the list +0x1F4..+0x1F8
// minus 0x3C, or +0x208)
// BUG-0531: the food a member carries (its cGameBundleContainer at c+0x38: bundle vector +4..+8, amount at
// bundle +0x134), what the gather node's 0xCEE4E0 sums
static float carried(void* c)
{
    void** b = F<void**>(c, 0x3C);
    void** e = F<void**>(c, 0x40);
    float sum = 0;
    if (!b || e < b || e - b > 32 || !skg::readable(b, (e - b) * 4))
        return 0;
    for (void** it = b; it < e; ++it)
        if (*it && skg::readable(*it, 0x138))
            sum += *(float*)((uint8_t*)*it + 0x134);
    return sum;
}
static std::string ai_line(void* c)
{
    uint8_t* ai = F<uint8_t*>(c, 0xB4C);
    if (!ai || !skg::readable(ai, 0x620))
        return "no ai";
    char b[400];
    uint8_t* head = ai + 0x60C;
    uint8_t* first = *(uint8_t**)head;
    uint8_t* rec = first != head && skg::readable(first, 0x50) ? first + 8 : nullptr;
    uint32_t node = *(uint32_t*)(ai + 0x1D8);
    int depth = *(int*)(ai + 0x1DC);
    uint32_t mem[8] = {};
    if (depth >= 1 && depth < 16)
        memcpy(mem, ai + 0x1D0 + 4 * (0xF + 0x2B * (depth - 1)), sizeof mem);
    uint8_t* sp = (uint8_t*)c + 0xC0;
    int mode = *(int*)(sp + 0x250);
    uint8_t lf = *(uint8_t*)(sp + 0x270);
    uint8_t* lb = *(uint8_t**)(sp + 0x1F4);
    uint8_t* le = *(uint8_t**)(sp + 0x1F8);
    float* goal = (float*)(lb == le ? sp + 0x208 : le - 0x3C);
    if (!skg::readable(goal, 16))
        goal = (float*)(sp + 0x208);
    net::Vec3 p = game::position(c);
    snprintf(b, sizeof b,
             "rec=%d target=%p has=%d node=%08X depth=%d mem=%d %08X %.1f %.1f %.1f %08X %d %d walk mode=%d flags=%02X "
             "goal=(%.1f %.1f %.1f) r=%.1f pos=(%.1f %.1f %.1f) sel=%u",
             rec ? *(int*)rec : -1, rec ? *(void**)(rec + 0x28) : nullptr, rec ? (int)rec[0x38] : 0, node, depth, (int)mem[0],
             mem[1], *(float*)&mem[2], *(float*)&mem[3], *(float*)&mem[4], mem[5], (int)mem[6], (int)mem[7], mode, lf,
             goal[0], goal[1], goal[2], goal[3], p.x, p.y, p.z, F<uint8_t>(c, kSelectedOff));
    char e[200];
    snprintf(e, sizeof e, " carry=%.1f tool=%d", carried(c), F<int>(c, kHeldToolOff));
    std::string out = std::string(b) + e;
    { // BUG-0531 (diagnostics): the walk's waypoints left, the tree's ticks so far (host), the animation playing
        auto hm = g_hm.find(c);
        uint32_t an = 0;
        game::drawn_state(c, nullptr, &an);
        // (cCreatureCitizen::Update 0xC24A30 ticks the tree only with +0x135 set, the tree *ai set and no city +0x1010)
        snprintf(e, sizeof e, " path=%d bt=%u anim=%08X upd=%u tree=%d city=%d", lb && le >= lb ? (int)((le - lb) / 0x3C) : -1,
                 hm == g_hm.end() ? 0u : hm->second.bt_ticks, an, F<uint8_t>(c, 0x135), *(void**)ai != nullptr,
                 F<void*>(c, 0x1010) != nullptr);
        out += e;
    }
    // BUG-0531: the order's target object: alive in the object list, its noun and place, its distance
    if (void* t = rec ? *(void**)(rec + 0x28) : nullptr) {
        struct Q {
            void* t;
            uint32_t noun;
        } q{t, 0};
        game::for_each_object(
            [](void* o, uint32_t n, void* u) {
                if (o == ((Q*)u)->t) {
                    ((Q*)u)->noun = n;
                    return false;
                }
                return true;
            },
            &q);
        net::Vec3 tp{};
        bool has_pos = q.noun && game::object_alive(t) && game::object_position(t, tp);
        snprintf(e, sizeof e, " tgt_listed=%d tgt_noun=%08X tgt_alive=%d tgt_pos=(%.1f %.1f %.1f) tgt_d=%.1f", q.noun != 0, q.noun,
                 q.noun ? (int)game::object_alive(t) : -1, tp.x, tp.y, tp.z, has_pos ? net::dist(tp, p) : -1.f);
        out += e;
    }
    return out;
}
static bool save_filter(void* o, uint32_t noun); // BUG-0495 (below)
static void* SK_THISCALL h_Form(void* self, int arg); // BUG-0483 (below)
using Form_t = void*(SK_THISCALL*)(void*, int);
static Form_t o_Form;
static uintptr_t a_Form, a_NpcCtrl;
static void theme_hooks_install(); // BUG-0568 (the Tribe theme music relay, below)
static void party_hooks_install(); // BUG-0646 (the fire pit party music relay, below)
static void party_forget();
static void SK_THISCALL h_BabyBorn(void*, float, float, float); // BUG-0671 (below)
static void baby_tick(double now);
static void baby_forget();
static void on_world_effect_start(uint8_t from, uint32_t id, void* fx, const net::Vec3& pos); // BUG-0824 (below)
static void save_start();
static void save_end();
static void on_idle_anim(void* c, uint32_t anim);
static uintptr_t a_TribeGroundStamp; // BUG-0947 (village_stamps_tick)

// BUG-9153 (owner 2026-11-12, decision 2L: the Village page goes, a guest plays its village with the game's own
// controls): Spore has one player tribe per game (noun manager +0x70); on a guest's game it was the host's village, so
// the HUD's food counter, the villager cards, the hut's menu and the tutorial hints were the host's. Now a guest's game
// makes its own village the player tribe with the game's setter (SetPlayerTribe: the replacement retained, the former
// released; the host's village stays alive in the object lists) and puts the host's village back for saves, a stage
// or world change, the session's end, the host away (local play) and the mod's unload. The mod's own logic keeps
// meaning the host's village by player_tribe(). The hut's Add Baby on a guest goes to the host (CMD_BABY: food and the
// population cap checked there), never the guest's own game. `coop.fix tribe.own_player_village off`: as before.
COOP_FIX("tribe.own_player_village", "BUG-9153", g_own_player,
         "tribe: a guest's game shows its own village as the player's (food counter, villager cards, hut menu)");
static bool g_persp_saving;
static bool g_persp_cam_pending = true; // not a lab switch: state. BUG-9153: the first swap after a world load points the camera at the own village
static uint32_t g_persp_swaps, g_persp_restores, g_native_babies;
static uintptr_t a_SetPlayerTribe;
static bool persp_set(void* t)
{
    void* mgr = game::noun_manager();
    if (!a_SetPlayerTribe || !mgr || !t || !game::object_alive(t)) return false;
    thiscall<void>(a_SetPlayerTribe, mgr, t);
    return native_player_tribe() == t;
}
// BUG-9300 (a guest's report 2026-11-20, 67-dev: "The Pack list showed both party member's units"): the member cards
// (the roster on the right edge, docs/re/tribe.md#tribe-roster-cards) leave only through TribeStage_RemoveMemberCard,
// sent by the game when a member goes. The swap above changes the player tribe under the roster: the new player's
// members got cards and nothing took the old player's cards off, so a guest that swapped (and restored for saves and
// local play many times a session) showed the host's villagers' cards next to its own. Now a guest's roster holds the
// cards of the game's player tribe only: twice a second, when it has more cards than that tribe has members, every
// other tribe's members lose theirs; on a restore the village that stops being the player's loses its cards at once.
// The host too (live MSI 2026-11-21, a fresh Creature -> Tribe entry with per-player founding: the host's roster showed
// 2 cards of the guest's villagers next to its own 3; how they got there is not known, likely the founding's
// SpawnNpcTribe(.., 3 members, ..) telling the stage of new members): the same pass runs on every game in Tribe.
// `coop.fix tribe.swap_cards off`: the cards stay (0.7.14.1-lineages67).
static bool g_swap_cards = true;
COOP_FIX("tribe.swap_cards", "BUG-9300", g_swap_cards,
         "tribe: the member cards show only this game's player tribe's villagers (not a partner's village's too)");
static uint32_t g_swap_card_passes, g_swap_cards_off;
static double g_swap_cards_at = -10;
// the roster's card count (the game UI's citizen -> card map size, +0xA8), -1: no roster
static int roster_cards()
{
    static uintptr_t get = H->sym("SporeCoop::cTribeUI_Get");
    void* stage = get ? skg::cdecl_call<void*>(get) : nullptr;
    void* ui = stage && skg::readable(stage, 0x244) ? F<void*>(stage, 0x240) : nullptr;
    return ui && skg::readable(ui, 0xAC) ? (int)F<uint32_t>(ui, 0xA8) : -1;
}
static void cards_off_for(void* t)
{
    for (void* c : members(t))
        if (!roster_card_off(c)) return;
}
static void swap_cards_tick()
{
    if (!g_swap_cards || !active()) return; // (host and guest: the roster is the player tribe's on both)
    const double now = H->time_seconds();
    if (now - g_swap_cards_at < 0.5) return;
    g_swap_cards_at = now;
    void* keep = native_player_tribe();
    const int before = roster_cards();
    if (!keep || before < 0 || (size_t)before <= members(keep).size()) return;
    for (void* t : all_tribes())
        if (t != keep) cards_off_for(t);
    const int after = roster_cards();
    if (after >= before) return;
    g_swap_cards_off += (uint32_t)(before - after);
    if (++g_swap_card_passes <= 10 || g_swap_card_passes % 100 == 0)
        H->log(M, SK_INFO, "tribe: the member cards of villages that are not the player's went: %d -> %d (player tribe %u members, "
               "pass %u, BUG-9300)", before, after, (unsigned)members(keep).size(), g_swap_card_passes);
}
static void persp_restore(const char* why)
{
    if (!g_persp_host) return;
    void* host = g_persp_host;
    g_persp_host = nullptr;
    void* was = native_player_tribe();
    if (game::object_alive(host) && was != host && persp_set(host) && g_swap_cards && was && game::object_alive(was)) {
        const int before = roster_cards();
        cards_off_for(was); // BUG-9300: the own village's cards go with its player role
        const int after = roster_cards();
        if (before > after) g_swap_cards_off += (uint32_t)(before - after);
    }
    ++g_persp_restores;
    H->log(M, SK_INFO, "tribe: the host's village is the player's again (%s, BUG-9153)", why);
}
static void persp_update()
{
    swap_cards_tick(); // BUG-9300
    const bool want = g_own_player && !g_persp_saving && active() && is_guest() && !local_play() &&
                      g_own_village && game::object_alive(g_own_village);
    if (g_persp_host && (!want || !game::object_alive(g_persp_host) || native_player_tribe() != g_own_village))
        persp_restore(!want ? "not needed" : "changed");
    if (!want || g_persp_host) return;
    void* host = native_player_tribe();
    if (!host || host == g_own_village || !persp_set(g_own_village)) return;
    g_persp_host = host;
    ++g_persp_swaps;
    H->log(M, SK_INFO, "tribe: this game shows its own village as the player's (BUG-9153)");
    net::Vec3 home = tribe_pos(g_own_village);
    const float at[3] = {home.x, home.y, home.z};
    if (g_persp_cam_pending && std::isfinite(home.x) && gamefixes::tribe_camera_to(at)) g_persp_cam_pending = false;
}
// BUG-9299: a guest's birth was refused while a share's save was only queued (world::save_pending: 41 refusals in the
// 67-dev report, that save held by BUG-9298's vote) and while the host's own birth flag (TribalGame +0x3A3) was down,
// which the game clears while its own baby is on its way (likely, not proven: the host was buying babies then); one
// lumped message for every reason, and every quick click sent another order. On: a queued save does not refuse a birth
// or a rack (the purchase goes into that save); a save being written, a load or the host's birth flag down hold the
// birth up to kBirthHold s, tried again every kBirthRetry s (one held birth per player); each refusal names its reason;
// a guest sends at most one birth order per kBirthClickGap s. Off: refused at once with the old message, as before.
static bool g_guest_birth_gate = true;
COOP_FIX("tribe.guest_birth_gate", "BUG-9299", g_guest_birth_gate,
         "tribe: a guest's birth waits up to 20 s for a save or the host's own birth instead of a refusal; one reason per refusal; no double orders");
constexpr double kBirthHold = 20, kBirthRetry = 0.5, kBirthClickGap = 0.5;
static double g_birth_click_at = -1;
static uint32_t g_births_held, g_births_after_wait, g_births_wait_expired, g_birth_clicks_guarded;
// guest: may this Add Baby click send an order (not a second click of the same one)
static bool guest_birth_click()
{
    const double now = H->time_seconds();
    if (g_guest_birth_gate && now >= g_birth_click_at && now - g_birth_click_at < kBirthClickGap) {
        ++g_birth_clicks_guarded;
        return false;
    }
    g_birth_click_at = now;
    return true;
}

// TribeHutUI_HandleMessage (CDBEA0): the hut menu's buttons; 0x0625CD52 Add Baby buys a baby for the player tribe
using HutUI_t = bool(SK_THISCALL*)(void*, void*, void*);
static HutUI_t o_HutUI;
static void* g_hut_self; // BUG-9343: the HUD's handler object (its advance button is pressed through it)
static bool SK_THISCALL h_HutUI(void* self, void* window, void* msg)
{
    g_hut_self = self;
    if (msg && !IsBadReadPtr(msg, 0x10) && F<uint32_t>(msg, 8) == 0x287259F6 && F<uint32_t>(msg, 0xC) == 0x0625CD52 &&
        active() && is_guest() && !local_play() && village_orders()) {
        // (merge 0.7.14: only with a village of its own; in the shared tribe the game's own purchase goes on to
        // upstream's h_BabyBorn relay, BUG-0671, instead of being swallowed here)
        auto ids = guest_village_ids(false);
        if (!ids.empty() && guest_birth_click()) send_cmd(CMD_BABY, {ids.front()}, 0, {}, {}); // BUG-9299: one per click
        ++g_native_babies;
        return true; // the host buys it (its food and cap); the baby comes with its snapshots
    }
    return o_HutUI(self, window, msg);
}

// BUG-9158: Totem_AddSegment (0xC8DDA0) puts the new piece's model into slot <pieces> of the totem's model vector
// (+0x108 / +0x10C, 5 slots: the stage's 5 wins) without a bounds check; a 6th piece released whatever lay past the
// vector (0x131, 0x19) and crashed in Graphics::Model::Release (MSI 2026-11-12, twice, a test copy whose totem had more
// pieces than wins). A full totem now gets no further piece (the win itself counts as before).
static bool g_totem_guard = true;
COOP_FIX("tribe.totem_full", "BUG-9158", g_totem_guard, "tribe: a full totem gets no further piece instead of a crash");
static uint32_t g_totem_guarded;
typedef void(SK_THISCALL* AddSegment_t)(void*, int, const void*);
static AddSegment_t o_AddSegment;
// BUG-9318 (owner 2026-11-21: "our party member didn't see their totem gaining progress, only the host's tribe ... This
// plays into the party member also not seeing the totem addition cutscene"): the game's reward queue (0xCDAC90) adds
// a won village's piece to the PLAYER tribe's totem only, the host's village; a partner founder village had no totem
// at all (none made at its founding). Now the host gives every partner founder village a totem (the game's own
// Tribe_CreateTotem) and the same pieces as the host's totem (kind and colour, Totem_AddSegment), right after the
// host's piece and as a catch-up every 5 s (a loaded world); the save the win's share writes takes them to the guests.
// A guest's game plays the totem cutscene (TRG_Upgrade, the one the host's game plays after a piece) for its own
// village when that village's totem gained a piece. Off (`coop.fix tribe.partner_totems off`): only the host's totem
// (0.7.14.1-lineages67-dev). The party wipe (BUG-9155) drops the top piece from every founder totem: counts stay matched.
COOP_FIX("tribe.partner_totems", "BUG-9318", g_partner_totems,
         "tribe: every founder village's totem gets the party's win pieces (made by the game when a partner village has none)");
// The guest's cutscene part: off by default (2026-11-21, live MSI): TRG_Upgrade played by itself on a guest showed about
// 1 s of sky (once a spear's tip) and ended, never the village's totem: the native cinematic needs the context its
// caller (TribeHut_Upgrade 0xCDA4F0, the reward queue) sets up first. 2026-11-21 (fix/l47-tribe2): the guest now runs
// that hut upgrade itself (play_hut_upgrade: its actors bound); live, no sky any more, but a second of black and then
// the normal view of the guest's village with the input locked until the 8 s closer, no totem close-up and no
// caption: still off. `coop.fix tribe.partner_totem_cutscene on`: the guest runs it anyway (tests).
static bool g_totem_cutscene = false;
COOP_FIX("tribe.partner_totem_cutscene", "BUG-9318", g_totem_cutscene,
         "tribe: a partner's game plays TRG_Upgrade when its own village's totem gained a piece (off: its framing is wrong)");
static bool g_totem_syncing;
static uint32_t g_partner_pieces, g_partner_totems_made, g_partner_totem_fails, g_totem_cines;
static int g_totem_seen = -1;        // guest: its own village's totem pieces last seen (-1: not yet in this stage)
static int g_totem_rise;             // guest: seconds the count has been above g_totem_seen
static std::string g_totem_last;     // the last sync or cutscene, for `coop.tribe totems`
static void sync_partner_totems(const char* why); // after founder_village
static void* native_player_tribe();
static void SK_THISCALL h_AddSegment(void* totem, int kind, const void* color)
{
    if (g_totem_guard && totem && skg::readable((uint8_t*)totem + 0x108, 0x30)) {
        const uintptr_t pieces = (F<uintptr_t>(totem, 0x120) - F<uintptr_t>(totem, 0x11C)) / 4;
        const uintptr_t slots = (F<uintptr_t>(totem, 0x10C) - F<uintptr_t>(totem, 0x108)) / 4;
        if (slots > 0 && slots < 64 && pieces >= slots) {
            if (g_totem_guarded++ < 8)
                H->log(M, SK_WARN, "tribe: totem %p is full (%u pieces, %u slots): no further piece (BUG-9158)", totem,
                       (unsigned)pieces, (unsigned)slots);
            return;
        }
    }
    o_AddSegment(totem, kind, color);
    // BUG-9318: the party's win piece on the host's player totem goes onto every partner founder village's totem too
    // (not active(): the reward queue runs while the game comes back from the planner, before the mode reads Tribe)
    if (g_partner_totems && !g_totem_syncing && is_host() && g_ok && C.sess && C.sess->connected()) {
        void* home = native_player_tribe();
        if (home && F<void*>(home, 0x19D0) == totem)
            sync_partner_totems("the party's win");
    }
}

// ---- upstream SporeCoop BUG-1325 (0.7.15.4), ported 2026-12-03 (BUG-9384, decision 9A A): the end of Tribe's graduation.
// After the City Hall editor TribeStage_EnterUpdate (state 7) calls TribeStage_Graduate 0xCDD0F0 once: it destroys the
// player tribe's food mat (+0x260), takes the village down for Civ and plays TRG2CVG_ShowCityHall with no queue flag, so
// while another cinematic plays the manager drops it. Its end message submits the vehicle editor; without it the stage
// stays in Tribe with the advance button up, and the next advance runs Graduate again, which faulted in DestroyInstance
// on the null mat (upstream lab 20261119-120449: the first NPC tribe's TRG_PRE_FirstTribeAppears was playing).
// tribe.city_hall_cinematic: a cinematic playing when Graduate starts is ended first (the game's EndCinematic, as its OK
// does). The second layer (a graduation that runs again) is gamefixes' game.destroy_null (BUG-9381).
static bool g_city_hall_cine_fix = true;
COOP_FIX("tribe.city_hall_cinematic", "BUG-9384", g_city_hall_cine_fix,
         "tribe: the end of Tribe's City Hall cinematic plays even when another cinematic plays at that moment (upstream BUG-1325)");
constexpr uint32_t kShowCityHallId = 0x10792A72u; // registry id (FNV of the lower-case name) of TRG2CVG_ShowCityHall
using Graduate_t = void(__fastcall*)(void*);
static Graduate_t o_Graduate;
static uint32_t g_graduations, g_graduations_no_mat, g_cines_ended, g_city_hall_played, g_city_hall_missed;
static uint32_t g_grad_ended_id, g_grad_after_id;
static std::string g_grad_plant; // tests: a cinematic the next graduation starts first (as FirstTribeAppears did)

static void __fastcall h_Graduate(void* stage)
{
    g_graduations++;
    void* pt = native_player_tribe();
    bool mat = pt && skg::readable((uint8_t*)pt + 0x260, 4) && F<void*>(pt, 0x260);
    if (!mat && g_graduations_no_mat++ < 5)
        H->log(M, SK_WARN, "tribe: the end of Tribe runs again (graduation %u) and the player tribe has no food mat any "
                           "more: the City Hall editor came twice (upstream BUG-1325)", g_graduations);
    if (!g_grad_plant.empty()) { // tests (coop.tribe gradcine <name>): the race on demand
        uintptr_t get = H->sym("Simulator::cCinematicManager::Get"), play = H->sym("Simulator::cCinematicManager::PlayCinematic");
        void* cm = get ? skg::cdecl_call<void*>(get) : nullptr;
        if (cm && play)
            thiscall<int>(play, cm, g_grad_plant.c_str(), 1, 0, 0, 0, 0);
        H->log(M, SK_INFO, "tribe: tests: %s started right before the graduation (now %08X)", g_grad_plant.c_str(), world::cinematic_id());
        g_grad_plant.clear();
    }
    if (g_city_hall_cine_fix && world::cinematic_playing()) {
        g_grad_ended_id = world::cinematic_id();
        if (world::end_cinematic("when the end of Tribe starts (its City Hall cinematic would not play, upstream BUG-1325)"))
            g_cines_ended++;
    }
    o_Graduate(stage);
    g_grad_after_id = world::cinematic_id();
    if (g_grad_after_id == kShowCityHallId)
        g_city_hall_played++;
    else
        g_city_hall_missed++;
    if (g_graduations <= 10)
        H->log(M, g_grad_after_id == kShowCityHallId ? SK_INFO : SK_WARN,
               "tribe: the end of Tribe (graduation %u): the City Hall's cinematic %s (playing %08X)", g_graduations,
               g_grad_after_id == kShowCityHallId ? "plays" : "did not start: no vehicle editor will follow", g_grad_after_id);
}

static std::string graduation_cmd(const std::vector<std::string>& a)
{
    if (a.size() >= 2 && a[0] == "gradcine") {
        g_grad_plant = a[1];
        return "armed: the next graduation starts " + g_grad_plant + " first";
    }
    uintptr_t null_from = 0;
    unsigned nulls = gamefixes::destroy_nulls(&null_from);
    char b[400];
    snprintf(b, sizeof b,
             "graduation: hooked=%d runs=%u without_mat=%u other_cinematics_ended=%u (last %08X) city_hall_played=%u "
             "city_hall_missed=%u last_after=%08X planted=%s fix=%d null_destroys_skipped=%u (last from %08X)",
             (int)(o_Graduate != nullptr), g_graduations, g_graduations_no_mat, g_cines_ended, g_grad_ended_id,
             g_city_hall_played, g_city_hall_missed, g_grad_after_id, g_grad_plant.empty() ? "-" : g_grad_plant.c_str(),
             (int)g_city_hall_cine_fix, nulls, (unsigned)null_from);
    return b;
}

bool init(const SkHost* host, SkMod* mod, Ctx ctx)
{
    H = host;
    M = mod;
    C = std::move(ctx);
    fields::add_kind({fields::K_TRIBE_MEMBER, "tribe_member", &g_scale_fix, kMemberFields, 2, member_each, member_mirror,
                      [] { return active(); }});
    fields::add_kind({fields::K_TRIBE_TOOL, "tribe_member_tool", &g_tool_hold_fix, kToolFields, 1, member_each, member_mirror,
                      [] { return active(); }});
    fields::add_kind({fields::K_TRIBE_ITEM, "tribe_member_item", &g_held_item_fix, kItemFields, 1, member_each, member_mirror,
                      [] { return active(); }});
    fields::add_kind({fields::K_TRIBE_ITEM_SCALE, "tribe_member_item_scale", &g_item_scale_fix, kItemScaleFields, 1, member_each,
                      member_mirror, [] { return active(); }});
    fields::add_kind({fields::K_TRIBE_HUNGER, "tribe_member_hunger", &g_hunger_fix, kHungerFields, 1, member_each, member_mirror,
                      [] { return active(); }});
    a_SetHunger = H->sym("SporeCoop::Creature_SetHunger");
    a_TribeGroundStamp = H->sym("SporeCoop::cTribe_ApplyGroundStamp"); // BUG-0947
    game::set_idle_anim_listener(on_idle_anim); // BUG-0936
    a_SetHandheldItem = H->sym("SporeCoop::Citizen_SetHandheldItem");
    a_AttachmentOf = H->sym("SporeCoop::Creature_AttachmentOf");
    a_ModifierRemove = H->sym("SporeCoop::CreatureModifiers_Remove");
    a_ClearPending = H->sym("SporeCoop::AnimatedCreature_ClearPending"); // BUG-0992
    a_SetSpecializedTool = H->sym("Simulator::cCreatureCitizen::SetSpecializedTool");
    a_IsLeader = H->sym("SporeCoop::Citizen_IsLeader");
    a_SetChieftain = H->sym("SporeCoop::cTribe_SetChieftain");
    a_ToolModelReset = H->sym("SporeCoop::cTribeTool_PlacementReset");
    a_SetToolPurchased = H->sym("SporeCoop::cTribe_SetToolPurchased");
    a_ToolLayout = H->sym("SporeCoop::cTribe_ToolLayout");
    a_GetPlayerTribe = H->sym("Simulator::cGameNounManager::GetPlayerTribe");
    a_DoAction = H->sym("Simulator::cCreatureCitizen::DoAction");
    a_SetValueVector3 = H->sym("App::Property::SetValueVector3");
    a_BTTick = H->sym("Simulator::BehaviorTreeTick");
    a_DoActionForObjects = H->sym("Simulator::cTribeInputStrategy::DoActionForObjects");
    a_WalkSelected = H->sym("Simulator::cTribeInputStrategy::WalkSelectedTo");
    a_SetSelected = H->sym("Simulator::cCreatureCitizen::SetSelected");
    a_CreateCitizen = H->sym("Simulator::cTribe::CreateCitizen");
    a_AddMember = H->sym("Simulator::cTribe::AddMember");
    a_CitizenVt = H->sym("Simulator::cCreatureCitizen::vftable");
    a_TreeVt = H->sym("Simulator::cTreeData::vftable");
    a_SpawnNpcTribe = H->sym("Simulator::SpawnNpcTribe"); // BUG-0381 (optional)
    a_SetChieftain = H->sym("SporeCoop::Tribe_SetChieftain");
    a_SetLeader = H->sym("SporeCoop::Community_SetLeader");
    a_MaxPop = H->sym("SporeCoop::cTribe_MaxPopulation"); // BUG-0645 (optional)
    g_ok = a_GetPlayerTribe && a_DoAction && a_SetValueVector3 && a_BTTick && a_DoActionForObjects && a_WalkSelected &&
           a_SetSelected && a_CreateCitizen && a_AddMember && a_CitizenVt && a_TreeVt;
    if (!g_ok) {
        H->log(M, SK_WARN, "tribe: symbols missing, tribe co-op disabled");
        return false;
    }
    H->hook_create(M, (void*)a_BTTick, (void*)h_BTTick, (void**)&o_BTTick);
    if (uintptr_t a = H->sym("SporeCoop::Totem_AddSegment")) // BUG-9158
        H->hook_create(M, (void*)a, (void*)h_AddSegment, (void**)&o_AddSegment);
    if (uintptr_t key = H->sym("SporeCoop::AbilityBar_OnKey"))
        H->hook_create(M, (void*)key, (void*)h_AbilityKey, (void**)&o_AbilityKey);
    if (uintptr_t use = H->sym("SporeCoop::Ability_Use")) // BUG-9306 (tribe.guest_powers)
        H->hook_create(M, (void*)use, (void*)h_AbilityUse, (void**)&o_AbilityUse);
    if (uintptr_t tame = H->sym("SporeCoop::BT_TameAnimalsNode")) // BUG-9306 (tribe.pet_cap_per_village)
        H->hook_create(M, (void*)tame, (void*)h_TameNode, (void**)&o_TameNode);
    if (uintptr_t hut = H->sym("SporeCoop::Tribe_HutStateIs2")) // BUG-9153
        H->hook_create(M, (void*)hut, (void*)h_HutState, (void**)&o_HutState);
    a_SetPlayerTribe = H->sym("Simulator::cGameNounManager::SetPlayerTribe"); // BUG-9153
    if (uintptr_t ui = H->sym("SporeCoop::TribeHutUI_HandleMessage"))
        H->hook_create(M, (void*)ui, (void*)h_HutUI, (void**)&o_HutUI);
    if (uintptr_t owned = H->sym("SporeCoop::Tribe_IsPlayerOwned"))
        H->hook_create(M, (void*)owned, (void*)h_TribePlayerOwned, (void**)&o_TribePlayerOwned);
    if (uintptr_t capacity = H->sym("SporeCoop::Tribe_MaxPopulation"))
        H->hook_create(M, (void*)capacity, (void*)h_MaxPopulation, (void**)&o_MaxPopulation);
    H->hook_create(M, (void*)a_SetSelected, (void*)h_SetSelected, (void**)&o_SetSelected);
    H->hook_create(M, (void*)a_DoActionForObjects, (void*)h_DoActionForObjects, (void**)&o_DoActionForObjects);
    H->hook_create(M, (void*)a_WalkSelected, (void*)h_WalkSelected, (void**)&o_WalkSelected);
    if (a_SpawnNpcTribe)
        H->hook_create(M, (void*)a_SpawnNpcTribe, (void*)h_SpawnVillage, (void**)&o_SpawnVillage);
    if (uintptr_t spawn = H->sym("SporeCoop::Tribe_Spawn"))
        g_refound_ready = H->hook_create(M, (void*)spawn, (void*)h_SpawnTribe, (void**)&o_SpawnTribe) == 0;
    g_form_count_return = H->sym("SporeCoop::FormVillage_TribeCountReturn");
    g_spawn_count_return = H->sym("SporeCoop::NpcTribeUpdate_TribeCountReturn");
    g_earned_result_return = H->sym("SporeCoop::Tribe_CompletedGoalResultReturn");
    a_GrantEarnedTools = H->sym("SporeCoop::Tribe_GrantEarnedTools");
    if (uintptr_t result = H->sym("SporeCoop::Tribe_QueueEarnedResult"); result && g_earned_result_return && a_GrantEarnedTools)
        g_six_hook_ready = H->hook_create(M, (void*)result, (void*)h_QueueResult, (void**)&o_QueueResult) == 0;
    g_consequence_flag_return = H->sym("SporeCoop::TribeConsequence_FactionFlagReturn");
    if (uintptr_t flag = H->sym("SporeCoop::Planet_FactionFlag"); flag && g_consequence_flag_return)
        H->hook_create(M, (void*)flag, (void*)h_FactionFlag, (void**)&o_FactionFlag);
    if (uintptr_t get = H->sym("Simulator::cGameNounManager::GetData"); get && (g_form_count_return || g_spawn_count_return))
        H->hook_create(M, (void*)get, (void*)h_NounData, (void**)&o_NounData);
    if (uintptr_t handle = H->sym("SporeCoop::TribalGame_HandleMessage"))
        H->hook_create(M, (void*)handle, (void*)h_TribeMessage, (void**)&o_TribeMessage);
    // (merge 0.7.14: the BUG-9183 support log's PlayCinematic hook is not installed: upstream's world.cpp hooks the
    // same function (BUG-0626) and is initialised first, so a second hook_create would fail; h_PlayCinematic below
    // stays for a move of its log into world.cpp's hook)
    if (uintptr_t layout = H->sym("SporeCoop::Tribe_UpdateToolLayout"))
        H->hook_create(M, (void*)layout, (void*)h_ToolLayout, (void**)&o_ToolLayout);
    a_RingDraw = H->sym("SporeCoop::TribeTargetRing_Draw"); // BUG-0570 (optional)
    a_TribeUI = H->sym("SporeCoop::TribeUI_ptr");
    if (uintptr_t a = H->sym("SporeCoop::TribeTargetRings_Update"))
        H->hook_create(M, (void*)a, (void*)h_RingsUpdate, (void**)&o_RingsUpdate);
    a_BTTerminate = H->sym("SporeCoop::Citizen_BTTerminate"); // BUG-0667 (optional)
    if (uintptr_t a = H->sym("SporeCoop::cTribe_ReleaseSlot")) // BUG-0667 (optional)
        H->hook_create(M, (void*)a, (void*)h_ReleaseSlot, (void**)&o_ReleaseSlot);
    if (uintptr_t a = H->sym("Simulator::cCreatureCitizen::SetTribe")) // BUG-0667 (optional)
        H->hook_create(M, (void*)a, (void*)h_SetTribe, (void**)&o_SetTribe);
    if (uintptr_t a = H->sym("SporeCoop::cCreatureCitizen_Teardown")) // BUG-0667 (optional)
        H->hook_create(M, (void*)a, (void*)h_CitizenTeardown, (void**)&o_CitizenTeardown);
    a_Form = H->sym("SporeCoop::NpcTribeController_FormTribe"); // BUG-0483 (optional)
    if (!a_Form) // the same function under the Lineages name (BUG-9002)
        a_Form = H->sym("SporeCoop::NpcTribeController_FormVillage");
    a_NpcCtrl = H->sym("Simulator::cNpcTribeController::Get");
    if (a_Form)
        H->hook_create(M, (void*)a_Form, (void*)h_Form, (void**)&o_Form);
    theme_hooks_install(); // BUG-0568 (optional)
    party_hooks_install(); // BUG-0646 (optional)
    if (uintptr_t a = H->sym("SporeCoop::TribeStage_BabyBorn")) // BUG-0671 (optional)
        H->hook_create(M, (void*)a, (void*)h_BabyBorn, (void**)&o_BabyBorn);
    effects::set_world_start_observer(on_world_effect_start); // BUG-0824
    coop_init();
    savestrip::add_filter(save_filter); // BUG-0495
    savestrip::add_save_hooks(save_start, save_end);
    if (uintptr_t a = H->sym("SporeCoop::TribeStage_Graduate")) // upstream BUG-1325 (optional)
        H->hook_create(M, (void*)a, (void*)h_Graduate, (void**)&o_Graduate);
    return true;
}

// ---------------- host: snapshots + orders ----------------
// BUG-0340 (second part, the owner's request): at a player's arrival in Tribe and after a rejoin each
// player's chief gets its own spot: a chief closer to another than the sum of their sizes + 1 m goes to
// its ring spot round the village. Only then (not on later chief changes: no jump in a fight).
// `coop.fix tribe.place_chiefs off`: chiefs stay where the game put them.
static bool g_place_fix = true;
COOP_FIX("tribe.place_chiefs", "BUG-0340", g_place_fix, "tribe: at arrival and after a rejoin every player's chief too close to another gets its own spot round the village");
// (Lineages had backported this as BUG-9091 with chief_arrival::Movement; upstream's version is kept.)
// BUG-0610: place_chiefs looked at every chief for 60 s after an arrival, also one that walked past another chief: a
// member walking at 6-9 m/s on its player's order was teleported 9-22 m onto its spot (both games saw the jump). Only a
// chief that stands is put on its spot now (as spread_chiefs). Off: 0.7.8 (walking chiefs too).
static bool g_place_still_fix = true;
COOP_FIX("tribe.place_still", "BUG-0610", g_place_still_fix, "tribe: the arrival's chief placing leaves a walking chief alone (it was teleported up to 22 m)");
static uint32_t g_place_walking = 0; // chiefs left alone because they walked
static double g_place_due = 0, g_place_until = 0;
static uint32_t g_placed;
static std::unordered_set<void*> g_placed_now; // chiefs placed in this arrival's window
static std::unordered_map<void*, net::Vec3> g_place_first; // BUG-0610: where each chief stood at its first look
static void arrival_place_due(double now)
{
    g_placed_now.clear();
    g_place_first.clear();
    g_place_due = now + 3.0;   // the split and the chiefs settle first
    g_place_until = now + 60.0; // a player still loading: the guests' games come in later
}
constexpr size_t kEntry = 2 + 1 + 1 + 1 + 12 + 12 + 16 + 4; // one member in a tribe state chunk
constexpr uint32_t kStateTrailer = 0x54435354u; // BUG-0365: a chunk's trailer, magic + the host's ms
constexpr size_t kTrailerSize = 8;

// BUG-0381: an NPC tribe the host's game formed during play (cNpcTribeController, 0xCC6440: "a new
// tribe has appeared") is formed by the host's game only: the guests' games never formed it (2 of 5
// tribes on every guest for minutes in a 4-player campaign) and the host's members of it had no
// tribe to be mirrored into on a guest (sync-check "t: 27 missing on the guest"). The host appends
// each tribe's species and archetype to its state chunks (after the clock trailer); a guest makes a
// host NPC tribe it has no tribe for (Simulator::SpawnNpcTribe at the host's tribe position, no
// members: the mirrors are spawned into it as for any tribe). Off: the guest has only the tribes its
// own game formed.
static bool g_npc_tribes_fix = true;
COOP_FIX("tribe.npc_tribes", "BUG-0381", g_npc_tribes_fix,
         "tribe: a guest makes the host's NPC tribes its own game did not form (their members were missing)");
constexpr uint32_t kTribeInfoTag = 0x49425254u; // "TRBI": the tribe table's species / archetype after the trailer
constexpr size_t kTribeInfo = 12 + 1;           // species key (instance, type, group) + archetype (0xFF: none)
// W4 (BUG-9271, 2026-11-19): the village table went into every chunk of MSG_TRIBE_STATE: about 21 villages filled a
// packet (16 players and 5 native tribes, the galaxy's default planet). Above what leaves room for 4 members it goes on
// its own (MSG_TRIBE_VILLAGES, in parts) and the chunks carry kVillagesApart where its count was.
constexpr uint8_t kVillagesApart = 0xFF;
static bool g_villages_apart = true, g_villages_apart_test = false;
COOP_FIX("tribe.villages_apart", "BUG-9271", g_villages_apart,
         "tribe: a village table too big for the state packets goes in its own message (more than about 21 villages)");
struct VFood { uint8_t index; uint32_t species; float amount; };
struct VillageTable {
    uint16_t cycle = 0;
    uint8_t total = 0, parts = 0, flags = 0;
    std::vector<bool> got;
    std::vector<std::pair<net::Vec3, bool>> htribes;
    std::vector<VFood> food;
    bool separate_food = false;
    std::vector<std::array<uint8_t, kTribeInfo>> info;
    std::vector<uint16_t> chiefs;
    bool complete = false;
};
static VillageTable g_vt, g_vt_ready; // guest: the table being received, the last complete one
static uint32_t g_vt_sent = 0, g_vt_got = 0, g_vt_used = 0;
constexpr uintptr_t kTribeArchetypeOff = 0x550; // cTribe: the archetype SpawnNpcTribe stores (< 0x20)
static uint32_t g_npc_tribes_made, g_npc_tribes_failed;
static TribeInfo tribe_info(void* t)
{
    TribeInfo i;
    uint32_t a = F<uint32_t>(t, kTribeArchetypeOff);
    i.arch = a < 0x20 ? (uint8_t)a : 0xFF;
    for (void* c : members(t)) { // a citizen is a cCreatureBase: its species key at +0xB28 (game::species_key)
        game::Key k = game::species_key(c);
        if (k.instance) {
            i.key = k;
            break;
        }
    }
    return i;
}

// the only partner of a two-player session whose creature is seat 1's founder or one of its outfits (the two-founder
// binding; with tribe.multi_founders on it is seat 1's player for diagnostics only)
static uint8_t village_commander()
{
    if (C.sess->players().size() == 2)
        for (const auto& p : C.sess->players())
            if (p.id && founder_model(1, creations::player_key(p.id, creations::kCreature).instance))
                return p.id;
    return 0xFE; // no matching guest in this session
}

// ---- founder seats (BUG-9135, docs/re/tribe.md#tribe-multi-founders) ----
// Seats are g_order_roster's: 0 the host's village (the native player tribe), 1.. the partners' villages. A player is
// bound to a seat by their persistent identity (Founder::player, identity.h); a seat of an older save without one
// belongs to the connected partner whose creature is its founder or one of its outfits (the creature match the
// two-founder co-op always used), and learns that partner's identity once (bind_founder_identities).

// the founder seats in play: 0 without a partner village, all of the roster's (two with tribe.multi_founders off)
static size_t founder_seats()
{
    if (!g_order_roster.guest().faction) return 0;
    return g_multi_founders ? std::min(g_order_roster.seats(), founders::kMaxSeats) : 2;
}

// party::LegacyMatch: `player`'s creature is seat `seat`'s founder or one of its outfits
static bool founder_creature_match(int seat, uint8_t player)
{
    return seat >= 0 && seat < (int)founders::kMaxSeats &&
           founder_model((size_t)seat, creations::player_key(player, creations::kCreature).instance);
}

// the founder seat `player` commands: 0 the host, 1.. a partner's village, -1 none
static int seat_of_player(uint8_t player)
{
    if (player >= 0xFE || !founder_seats()) return -1;
    if (!g_multi_founders) return player == 0 ? 0 : player == village_commander() ? 1 : -1;
    const int seat = party::founder_seat_of(g_order_roster, player, founder_creature_match);
    return seat >= 0 && seat < (int)founder_seats() ? seat : -1;
}

// the connected player commanding founder seat `seat` (0: the host), 0xFE: nobody (offline, unknown)
static uint8_t player_of_seat(int seat)
{
    if (seat < 0 || seat >= (int)founder_seats()) return 0xFE;
    if (seat == 0) return 0;
    if (!g_multi_founders) return seat == 1 ? village_commander() : 0xFE;
    const uint8_t player = party::founder_player_of(g_order_roster, seat, founder_creature_match);
    return player >= 0xFE ? 0xFE : player;
}

// `t` is the village registered for partner seat `seat` next to the host's village `home`
static bool seat_village_match(void* t, void* home, int seat)
{
    return seat >= 1 && seat < (int)founder_seats() && t && home && t != home &&
           F<uint32_t>(home, 0x30) == g_order_roster.home().faction &&
           F<uint32_t>(t, 0x30) == g_order_roster.entries[seat].faction && founder_model((size_t)seat, tribe_info(t).key.instance);
}

// the founder seat of village `t`: 0 the host's village, 1.. a registered partner village, -1 none
static int seat_of_village(void* t, void* home)
{
    if (!t || !home || !founder_seats()) return -1;
    if (t == home) return F<uint32_t>(home, 0x30) == g_order_roster.home().faction ? 0 : -1;
    const int seat = g_order_roster.seat_of_faction(F<uint32_t>(t, 0x30));
    return seat_village_match(t, home, seat) ? seat : -1;
}

static bool registered_guest_village(void* t, void* home) { return seat_of_village(t, home) >= 1; }

// the live village of founder seat `seat` (0: the host's), null: none (not loaded, captured, no partner founded yet)
static void* founder_village(int seat)
{
    void* home = player_tribe();
    if (!home || !founder_seats() || F<uint32_t>(home, 0x30) != g_order_roster.home().faction) return nullptr;
    if (seat == 0) return home;
    if (seat < 0 || seat >= (int)founder_seats()) return nullptr;
    for (void* t : all_tribes()) if (seat_village_match(t, home, seat)) return t;
    return nullptr;
}

// BUG-9318: each partner founder village's totem gets the host's totem's pieces it lacks (made when missing); only
// when its pieces are the start of the host's (a totem with other pieces is left alone and logged)
static void sync_partner_totems(const char* why)
{
    void* home = founder_village(0);
    void* ht = home ? F<void*>(home, 0x19D0) : nullptr;
    if (!ht || !game::object_alive(ht) || !skg::readable((uint8_t*)ht + 0x108, 0x30)) return;
    const uintptr_t hk = F<uintptr_t>(ht, 0x11C), hc = F<uintptr_t>(ht, 0x130);
    const size_t hn = (F<uintptr_t>(ht, 0x120) - hk) / 4;
    if (!hn || hn > 8 || (F<uintptr_t>(ht, 0x134) - hc) / 12 != hn || !skg::readable((void*)hk, hn * 4) ||
        !skg::readable((void*)hc, hn * 12))
        return;
    static uintptr_t create = H->sym("SporeCoop::Tribe_CreateTotem");
    static uint32_t mismatch_logged;
    g_totem_syncing = true;
    for (size_t seat = 1; seat < founder_seats() && seat < founders::kMaxSeats; ++seat) {
        void* v = founder_village((int)seat);
        if (!v || v == home) continue;
        void* t = F<void*>(v, 0x19D0);
        if (!t) {
            if (!create || !thiscall<bool>(create, v) || !(t = F<void*>(v, 0x19D0))) {
                if (g_partner_totem_fails++ < 4)
                    H->log(M, SK_WARN, "tribe: seat %u's village %p has no totem and the game made none (BUG-9318)",
                           (unsigned)seat, v);
                continue;
            }
            g_partner_totems_made++;
            H->log(M, SK_INFO, "tribe: seat %u's village got a totem %p (BUG-9318)", (unsigned)seat, t);
        }
        if (!game::object_alive(t) || !skg::readable((uint8_t*)t + 0x108, 0x30)) continue;
        const uintptr_t k = F<uintptr_t>(t, 0x11C);
        size_t n = (F<uintptr_t>(t, 0x120) - k) / 4;
        if (n >= hn) continue;
        bool prefix = n == 0 || skg::readable((void*)k, n * 4); // an empty totem's vector may have no storage yet
        for (size_t i = 0; prefix && i < n; ++i) prefix = ((const int*)k)[i] == ((const int*)hk)[i];
        if (!prefix) {
            if (mismatch_logged++ < 4)
                H->log(M, SK_WARN, "tribe: seat %u's totem has other pieces than the host's (%u vs %u): left alone (BUG-9318)",
                       (unsigned)seat, (unsigned)n, (unsigned)hn);
            continue;
        }
        const size_t before = n;
        for (; n < hn; ++n) {
            const uintptr_t slots = (F<uintptr_t>(t, 0x10C) - F<uintptr_t>(t, 0x108)) / 4;
            if (!slots || slots >= 64 || n >= slots) break; // BUG-9158: never past the model slots
            o_AddSegment(t, ((const int*)hk)[n], (const void*)(hc + n * 12));
            g_partner_pieces++;
        }
        if (n == before) continue; // a new totem's model slots come a moment later: the catch-up adds the pieces
        char b[200];
        snprintf(b, sizeof b, "seat %u's village totem %u -> %u pieces (%s)", (unsigned)seat, (unsigned)before,
                 (unsigned)n, why);
        g_totem_last = b;
        H->log(M, SK_INFO, "tribe: %s (BUG-9318)", b);
    }
    g_totem_syncing = false;
}

// BUG-9318: the totem cutscene the way the host's reward plays it: the game's own hut upgrade
// (SporeCoop::TribeHut_Upgrade 0xCDA4F0, thiscall(TribalGame_Get())), which plays TRG_Upgrade and gives it its actors
// (the members near the hut in a formation, the village, the hut, the food mat and one more object of the village, by
// the actor names 0xE44AEA33 / 0x268AB814 / 0xE4206FE9 / 0xFF7F9A4C) for GetPlayerTribe(): on a guest its OWN village
// (tribe.own_player_village). It also sets that village's level from the goal progress (the host's, wsync) and the
// HUD's cap, as wsync.tribe_level does. Outside the frame only.
static std::string play_hut_upgrade()
{
    uintptr_t upgrade = H->sym("SporeCoop::TribeHut_Upgrade"), get = H->sym("SporeCoop::TribalGame_Get");
    void* ui = get ? skg::cdecl_call<void*>(get) : nullptr;
    void* v = native_player_tribe();
    if (!upgrade || !ui || !active() || game::mode_id() != modes::kTribe || world::cinematic_id() || !v ||
        !game::object_alive(v) || !F<void*>(v, 0x368))
        return "the hut upgrade cutscene did not run (no symbol, TribalGame, village or hut here, or a cinematic plays)";
    thiscall<void>(upgrade, ui);
    char b[120];
    snprintf(b, sizeof b, "the hut upgrade ran for village %08X (cinematic now %08X)", F<uint32_t>(v, 0x30),
             world::cinematic_id());
    return b;
}

// BUG-9318: host: the catch-up of the partner totems (a loaded world, a piece added while a check refused); guest: its
// own village's totem cutscene when the totem gained a piece (the win's save came in), once per piece
static void partner_totems_tick()
{
    static double next;
    const double now = H->time_seconds();
    if (!C.sess || !C.sess->connected()) g_totem_seen = -1, g_totem_rise = 0; // (a reload keeps it: the win's share)
    if (!g_partner_totems || !active() || now < next) return;
    next = now + (is_host() ? 5.0 : 1.0);
    if (world::save_busy() || world::load_queued() || world::cinematic_id()) return;
    if (is_host()) {
        H->run_outside_frame(+[](void*) { if (active() && is_host()) sync_partner_totems("catch-up"); }, nullptr);
        return;
    }
    if (local_play() || coop_ui::cover_up()) return; // (the cutscene under our loading cover was not seen, 2026-11-21)
    void* v = native_player_tribe(); // a guest's game shows its own village as the player's (tribe.own_player_village)
    if (!v || !game::object_alive(v)) return;
    void* t = F<void*>(v, 0x19D0);
    int n = 0;
    if (t) {
        if (!game::object_alive(t) || !skg::readable((uint8_t*)t + 0x11C, 8)) return;
        n = (int)((F<uintptr_t>(t, 0x120) - F<uintptr_t>(t, 0x11C)) / 4);
    } else if (g_totem_seen > 0) {
        return; // no totem object right now (a reload building the village): not a lost piece
    }
    if (g_totem_seen < 0 || n <= g_totem_seen) {
        g_totem_seen = n;
        g_totem_rise = 0;
        return;
    }
    if (++g_totem_rise < 3) return; // settled for 3 s after the win's reload
    g_totem_seen = n;
    g_totem_rise = 0;
    if (!g_totem_cutscene) {
        g_totem_last = "this village's totem has " + std::to_string(n) + " pieces (no cutscene: tribe.partner_totem_cutscene off)";
        return;
    }
    g_totem_cines++;
    char b[160];
    snprintf(b, sizeof b, "this village's totem has %d pieces: the totem cutscene (the hut upgrade's TRG_Upgrade) plays here", n);
    g_totem_last = b;
    H->log(M, SK_INFO, "tribe: %s (BUG-9318)", b);
    H->run_outside_frame( // the game's own hut upgrade gives TRG_Upgrade its actors (alone it framed only the sky)
        +[](void*) { H->log(M, SK_INFO, "tribe: %s (BUG-9318)", play_hut_upgrade().c_str()); }, nullptr);
}

// ---- BUG-9326 (owner decision 8A A, 2026-11-21): every partner founder village gets its own pens ----
// The game makes a village's animal pen (+0x19C4), egg pen (+0x19C8) and the pen's herd (+0x19CC) with
// cTribe_CreatePens (0xC90080) in the player tribe's creation (0xC99F50, right before its totem) and in the tame step
// (0xDB5E10) when the herd is missing; SpawnNpcTribe never calls it, so a partner founder village had none and a
// partner's tame (25) or egg (13) order crashed the host (tribe.partner_pen_guard refuses those without pens). On: the
// host makes a partner village's pens with that same call at its founding (before the save that carries the village)
// and as a catch-up every 5 s (a world saved before this); a guest's game makes its own village's pens the same way while
// its copy has none (the host's come with the next share). They are the village's own fields, kept by the tribe
// serializer (mpDomesticatedAnimalsPen, mpEggPen, mpDomesticatedAnimalsHerd). Off (`coop.fix tribe.partner_pens off`):
// no pens for partner villages (0.7.14.1-lineages67-dev; the guard refuses their tame and egg orders).
static bool g_partner_pens = true;
COOP_FIX("tribe.partner_pens", "BUG-9326", g_partner_pens,
         "tribe: every partner founder village gets its own animal pen and egg pen, made by the game like the host's");
static uint32_t g_pens_made, g_pen_fails;
static bool intact_village(void* t);
static std::string g_pens_last; // the last village that got pens, for `coop.tribe pens`

static bool village_has_pens(void* v)
{
    return v && skg::readable((uint8_t*)v + 0x19C4, 12) && F<void*>(v, 0x19C4) && F<void*>(v, 0x19C8);
}

// outside the frame: village `v` (founder seat `seat`, -1 a guest's own) gets the game's pens when it has none; true:
// it has both now
static bool make_village_pens(void* v, int seat, const char* why)
{
    if (!v || !game::object_alive(v) || !skg::readable((uint8_t*)v + 0x2D4, 4) || !skg::readable((uint8_t*)v + 0x19C4, 12))
        return false;
    if (village_has_pens(v)) return true;
    static const uintptr_t make = H->sym("SporeCoop::cTribe_CreatePens");
    // the game's call needs the village's layout props (+0x2D4) and makes nothing while a pen herd (+0x19CC) exists;
    // without the props' pen site it places the pens behind the hut (+0x368)
    const char* no = !make ? "no symbol" : !F<void*>(v, 0x2D4) ? "no layout props (+0x2D4)" : !F<void*>(v, 0x368) ? "no hut"
                   : F<void*>(v, 0x19CC) ? "a pen herd without pens (+0x19CC)" : nullptr;
    if (!no) {
        thiscall<bool>(make, v);
        if (!village_has_pens(v)) no = "the game made none";
    }
    if (no) {
        if (g_pen_fails++ < 4)
            H->log(M, SK_WARN, "tribe: seat %d's village %p gets no pens: %s (BUG-9326)", seat, v, no);
        return false;
    }
    g_pens_made++;
    char b[200];
    snprintf(b, sizeof b, "seat %d's village %08X got an animal pen %p, an egg pen %p and a pen herd %p (%s)", seat,
             F<uint32_t>(v, 0x30), F<void*>(v, 0x19C4), F<void*>(v, 0x19C8), F<void*>(v, 0x19CC), why);
    g_pens_last = b;
    H->log(M, SK_INFO, "tribe: %s (BUG-9326)", b);
    return true;
}

static void partner_pens_tick()
{
    static double next;
    const double now = H->time_seconds();
    if (!g_partner_pens || !active() || now < next) return;
    next = now + 5.0;
    if (world::save_busy() || world::load_queued() || world::cinematic_id()) return;
    H->run_outside_frame(+[](void*) {
        if (!g_partner_pens || !active() || world::save_busy() || world::load_queued()) return;
        if (is_host()) {
            void* home = founder_village(0);
            for (size_t seat = 1; seat < founder_seats() && seat < founders::kMaxSeats; ++seat)
                if (void* v = founder_village((int)seat); v && v != home && intact_village(v))
                    make_village_pens(v, (int)seat, "catch-up");
        } else if (!local_play() && g_own_village && game::object_alive(g_own_village) && intact_village(g_own_village)) {
            make_village_pens(g_own_village, -1, "this game's own village");
        }
    }, nullptr);
}

// ---- outfit votes: one per partner seat (the two-founder co-op had one, for seat 1) ----
static bool vote_pending(const OutfitVote& vote)
{
    if (!vote.token || vote.world != modes::current_world()) return false;
    for (const auto& p : C.sess->players()) if (p.id == vote.owner) return true;
    return false;
}

void begin_outfit_vote()
{
    if (!active() || !is_host() || !village_orders()) return;
    for (int seat = 1; seat < (int)founder_seats(); ++seat) {
        const uint8_t guest = player_of_seat(seat);
        if (!guest || guest >= 0xFE) continue;
        auto& vote = g_votes[seat];
        vote = {modes::current_world(), ++g_outfit_serial, creations::player_key(guest, creations::kCreature).instance, 0, guest};
        if (!vote.token) vote.token = ++g_outfit_serial;
        net::Writer w;
        w.u8(0); w.u32(vote.world); w.u32(vote.token); w.u32(vote.previous); w.u32(0);
        if (!C.sess->send_reliable_to(guest, net::MSG_TRIBE_OUTFIT, w)) vote = {};
    }
}

void finish_own_outfit(bool saved)
{
    if (is_guest() && g_outfit.world == modes::current_world() && g_outfit.token) {
        g_outfit.ready = true; g_outfit.saved = saved;
    }
}

void cancel_outfit_vote() { g_outfit = {}; g_votes = {}; }

bool outfits_pending()
{
    if (!is_host()) return false;
    for (const auto& vote : g_votes) if (vote_pending(vote)) return true;
    return false;
}

static void receive_outfit(uint8_t from, net::Reader& r)
{
    unsigned kind = r.u8();
    uint32_t world = r.u32(), token = r.u32(), previous = r.u32(), model = r.u32();
    if (!r.ok() || r.left() || !world || world != modes::current_world() || !token || !previous) return;
    const uint32_t mode = game::mode_id(); // BUG-9298: also while this guest is in an editor of this world
    const bool here = active() || (g_outfit_vote_timeout && g_ok && (mode == modes::kEditor || mode == modes::kEdit));
    if (kind == 0 && from == 0 && is_guest() && here && !model) {
        g_outfit = {world, token, previous, 0, C.sess->my_id()};
    } else if (kind == 1 && is_host()) {
        for (auto& vote : g_votes) // the sender's own vote (the vote's owner is its seat's player)
            if (from == vote.owner && vote.token == token && vote.world == world && vote.previous == previous && model) {
                vote.model = model; vote.ready = true;
                break;
            }
    } else if (kind == 2 && from == 0 && is_guest() && g_outfit.token == token &&
               g_outfit.world == world && g_outfit.previous == previous && g_outfit.model == model && model) {
        creations::confirm_tribal_outfit();
        g_outfit = {};
    }
}

static bool g_founder_survival = true;
COOP_FIX("tribe.founder_survival", "BUG-9007", g_founder_survival,
         "tribe: a surviving founding village prevents the host population rewind");
static uint32_t g_founder_rewinds_held;
// BUG-9147: the rewind was held only with a partner online; a host playing alone while the partners' villages live on
// (an offline player's village is the AI's) got the native game over for everyone's world (the MSI 2026-11-12: a save
// whose host village was already empty). Now it is held with nobody else online too, and a host village with no living
// member (and no knockout under way) gets one villager back at its home 2 s later (the party goes on, as after a party
// wipe, BUG-9155). Off: a partner must be online; an empty village stays empty.
static bool g_alone_survival = true;
COOP_FIX("tribe.founder_survival_alone", "BUG-9147", g_alone_survival,
         "tribe: the population rewind is held while a partner founder village lives, also alone; an empty host village gets a villager back");
static double g_home_respawn_at = -1;
static bool g_wipe_all_due; // nobody's founder village had a living member: the party wipe (owner decision 1U) instead
static uint32_t g_home_respawns, g_wipes_all, g_wipes_all_held;
// the game posts the event again after the wipe's reload (seen on the MSI: every 20 s, a party wipe each time): one party
// wipe per kWipeAllGap s, the later events are only held
static double g_last_wipe_all_at = -1e9;
constexpr double kWipeAllGap = 300;
// BUG-9183: since a guest's game shows its own village as the player's (BUG-9153), its game posts the population event
// when that village is wiped out and showed the native game over ("Alas! Your population has fallen below the minimum")
// while the party played on (the MSI 2026-11-13, log: "population event ... host=0"). The host decides what a wiped
// village costs (the rescue, the party wipe, a villager back: BUG-9147, BUG-9155), so a connected guest's game never
// runs the event. Off: the guest's game runs it.
static bool g_guest_pop_hold = true;
COOP_FIX("tribe.guest_pop_hold", "BUG-9183", g_guest_pop_hold,
         "tribe: a guest's game holds the population event (the host decides a wiped village's loss)");
static uint32_t g_guest_pops_held;

// BUG-9183 (support log): the host showed the population game over (FBCD6489) with no population event through
// h_TribeMessage before it (TITAN 2026-11-13 14:18): which code starts a Tribe cinematic (TRG_*), and from where
static void* SK_THISCALL h_PlayCinematic(void* mgr, const char* name, int a, int b, int c, int d, int e)
{
    // every cinematic in the Tribe stage, not only TRG_*: the game over's own one (FBCD6489, a hashed name, no code
    // constant; TRG_PRE_PopDestroyed is pushed at CD8B01 only) may come by another name (BUG-9184, 2026-11-14)
    static unsigned logs = 0;
    if (name && !IsBadReadPtr(name, 4) && (!strncmp(name, "TRG_", 4) || game::mode_id() == modes::kTribe) && logs++ < 200)
        H->log(M, SK_INFO, "tribe: cinematic %s started from %08X (host=%d)", name,
               (unsigned)((uintptr_t)__builtin_return_address(0) - H->rebase(0)), (int)is_host());
    return o_PlayCinematic(mgr, name, a, b, c, d, e);
}

static bool SK_THISCALL h_TribeMessage(void* listener, uint32_t message, void* data)
{
    // The event's native body also changes the camera and loss state before it
    // starts TRG_PRE_PopDestroyed. Keep the whole event out of a surviving duo.
    // BUG-9135: any partner village that survives (seat 1 of exactly two players before)
    static unsigned s_pop_logs = 0;
    const bool pop_log = message == 0x05C80207 && s_pop_logs++ < 20;
    if (pop_log) { // support log (BUG-9147): why a rewind was or was not held (data: [+8] the citizen that died, ~)
        founders::Roster roster;
        void* home = player_tribe();
        const bool rr = founders::read(world::current_game_key(), roster);
        uint32_t d[4] = {};
        if (data && skg::readable(data, 16)) memcpy(d, data, 16);
        H->log(M, SK_INFO, "tribe: the population event (05C80207): survival=%d active=%d host=%d players=%u home=%p "
               "roster=%d (%zu seats) home faction %08X roster's %08X data %p [%08X %08X %08X %08X]", (int)g_founder_survival,
               (int)active(), (int)is_host(), C.sess ? (unsigned)C.sess->players().size() : 0u, home, (int)rr,
               rr ? roster.seats() : (size_t)0, home ? F<uint32_t>(home, 0x30) : 0u, rr ? roster.home().faction : 0u, data,
               d[0], d[1], d[2], d[3]);
        for (void* t : all_tribes()) { // which village the event names, if any
            const uint32_t tp = (uint32_t)(uintptr_t)t;
            if (tp == d[0] || tp == d[1] || tp == d[2] || tp == d[3] || t == data)
                H->log(M, SK_INFO, "tribe: the population event names village %08X (%p)%s", F<uint32_t>(t, 0x30), t,
                       t == home ? " (the host's)" : "");
        }
    }
    if (message == 0x05C80207 && g_guest_pop_hold && active() && is_guest()) {
        if (g_guest_pops_held++ < 20) H->log(M, SK_INFO, "tribe: the population event on a guest: held, the host decides (BUG-9183)");
        return false;
    }
    if (message == 0x05C80207 && g_founder_survival && active() && is_host() &&
        (g_multi_founders ? C.sess->players().size() >= (g_alone_survival ? 1u : 2u) : C.sess->players().size() == 2)) {
        founders::Roster roster;
        void* home = player_tribe();
        if (home && founders::read(world::current_game_key(), roster) && F<uint32_t>(home, 0x30) == roster.home().faction) {
            const size_t seats = g_multi_founders ? roster.seats() : 2;
            for (void* t : all_tribes()) {
                const int seat = roster.seat_of_faction(F<uint32_t>(t, 0x30));
                if (pop_log && t != home && seat >= 1 && seat < (int)seats) { // support log (BUG-9147)
                    int alive = 0;
                    for (void* c : members(t)) alive += game::health(c) > 0 && !F<uint8_t>(c, 0xB5E);
                    H->log(M, SK_INFO, "tribe: population event: seat %d village %08X defeated=%d species %08X (roster %08X) "
                           "living %d", seat, F<uint32_t>(t, 0x30), (int)F<uint8_t>(t, 0x556), tribe_info(t).key.instance,
                           roster.entries[seat].species, alive);
                }
                if (t == home || seat < 1 || seat >= (int)seats || F<uint8_t>(t, 0x556) ||
                    (tribe_info(t).key.instance != roster.entries[seat].species &&
                     !g_outfits.contains((size_t)seat, tribe_info(t).key.instance))) continue;
                for (void* c : members(t)) {
                    if (game::health(c) <= 0 || F<uint8_t>(c, 0xB5E)) continue;
                    g_founder_rewinds_held++;
                    if (C.notice) C.notice("Your partner's village survives. The shared world continues.");
                    if (g_alone_survival && !rescue_pending()) { // BUG-9147: nobody left at home: one comes back
                        bool anyone = false;
                        for (void* m : members(home)) anyone |= game::health(m) > 0;
                        if (!anyone) g_home_respawn_at = H->time_seconds() + 2;
                    }
                    return false;
                }
            }
            // BUG-9147 (owner decision 1U: "a players whole tribe causes the loss of progression for both players"):
            // no founder village has a living member either: the party wipe and a villager back at every empty founder
            // village, not the native rewind (a reload of the last save for everyone)
            if (g_alone_survival && g_multi_founders && roster.seats() >= 2 && !rescue_pending()) {
                g_wipe_all_due = true;
                g_home_respawn_at = H->time_seconds() + 2;
                g_founder_rewinds_held++;
                return false;
            }
        }
    }
    return o_TribeMessage(listener, message, data);
}

// BUG-0569: a guest saw its village's members stand still while the host's fought, gathered, danced and built.
// The behaviour tree of a guest's mirror does not run (h_BTTick: the host's member decides), and the animations of
// the members' actions are started by those trees (SporeCoop::CreaturePlayAnim: fights, gathering, the grab, the
// social dances; game.cpp's behaviour animation listener). The mirrors played only what their locomotion picks
// (idle, walk). As for the animals (npc.anims, BUG-0464): the host reports every behaviour animation of a member
// it tracks and sends them once a cycle to the guests (MSG_NPC_ANIM kind 2: u8 n, n x {u16 member id, u32 anim, u8 how,
// u8 a, u32 b}); once a second the animation each member plays now when its tree started it (kind 3: u8 n, n x
// {u16 id, u32 anim}) for a mirror made later or a lost message. A guest plays the same call on the mirror.
// Older guests ignore both kinds (npc.cpp reads kinds 0 and 1 only). `coop.fix tribe.mirror_anims off`: nothing
// sent, nothing played (0.7.7).
static bool g_mirror_anims_fix = true;
COOP_FIX("tribe.mirror_anims", "BUG-0569", g_mirror_anims_fix,
         "tribe: a guest sees the members of every village fight, gather, dance and build as on the host");
struct MemberAnim {
    uint16_t id;
    uint32_t anim;
    uint8_t how, a;
    int32_t b;
};
static std::vector<MemberAnim> g_member_anim_out;
static uint32_t g_anim_relay_sent, g_anim_relay_played, g_anim_relay_failed, g_anim_relay_rx, g_anim_snap_played;
static double g_member_snap_at;

void on_behaviour_anim(void* c, uint32_t anim, int how, int a, int b)
{
    if (!g_ok || !is_host() || game::mode_id() != modes::kTribe)
        return;
    auto it = g_hm.find(c);
    if (it == g_hm.end())
        return;
    it->second.bhv_anim = anim; // (also with the fix off: `coop.tribe anims` shows it to the tests)
    if (g_mirror_anims_fix && g_member_anim_out.size() < 256)
        g_member_anim_out.push_back({it->second.id, anim, (uint8_t)how, (uint8_t)(a & 0xFF), (int32_t)b});
}

// BUG-0946 (docs/re/tribe.md#tribe-member-toss): a blow of 60 hp and more throws a member up (about 5 m, over 3 m for
// 1.3-1.5 s, on the host's game, the fight node's reaction); a guest's mirror keeps its own height (the two games'
// grounds differ: drive.own_height BUG-0329, tribe.mirror_ground BUG-0444) and stayed on its ground. As the animal
// proxies (npc.air, BUG-0550): once a cycle the host sends every member it runs that is off its ground for a reason
// its game knows (drive::body_airborne: not grounded and more than 0.15 m off GetHeightAt; not dead) with its height
// over the host's ground (MSG_NPC_ANIM kind 9: u8 n, n x {u16 member id, f32 agl}); a guest places that mirror at that
// height over its own ground (drive::air_place: not walked, not grounded, held through animation starts) while the
// news is fresh (0.35 s), and lets its game land it after. Older guests ignore the kind (npc.cpp passes 2..8 on).
// `coop.fix tribe.mirror_air off`: nothing sent or placed (the mirror on its ground).
static bool g_mirror_air_fix = true;
COOP_FIX("tribe.mirror_air", "BUG-0946", g_mirror_air_fix, "tribe: a member thrown up by a blow (or otherwise off its ground) on the host is in the air on the guests' screens too");
static uint32_t g_air_sent, g_air_rx, g_air_placed;
constexpr double kMirrorAirFresh = 0.35;
constexpr float kMirrorAirMin = 0.5f; // m over the host's ground: off it whatever the grounded byte says
// BUG-1082 (docs/re/tribe.md#tribe-member-hang): the campaign's raids failed the sync-check on members the host's game
// held up for 15-28 s (the airborne node 0x0485FD10, 5-15 m, speed 0; an NPC village member 114 m up) while the
// guests' mirrors stood on their ground, 11.9 and 113.9 m apart. Three limits of tribe.mirror_air let a mirror down:
// a height over drive::g_agl_max (30 m: the 114 m member was never placed), the 0.35 s freshness (a 4-player host at
// 18-20 fps with 200-360 ms hitches sends the list every 0.12 s of its own frames, i.e. 0.25-0.4 s apart; one late
// list and the mirror walked on its ground until the next), and 64 members per list (a cycle's others not sent).
// tribe.mirror_hang: any height (kMirrorHangMax), the list kept for kMirrorHangHold s, lists of 64 as often as
// needed, and a member that was in the last list and is on its ground now is sent once with height 0 (a landing:
// the guest walks it at once, not after the hold; guests before it read 0 as "on the ground" too). Off: 0.7.13.
static bool g_mirror_hang_fix = true;
COOP_FIX("tribe.mirror_hang", "BUG-1082", g_mirror_hang_fix,
         "tribe: a member the host's game holds up in the air (any height, any frame rate) is up on the guests' screens too");
constexpr double kMirrorHangHold = 1.0;
constexpr float kMirrorHangMax = 2000.f;
static std::unordered_set<uint16_t> g_air_last; // the ids of the last list (their landing is sent)
static uint32_t g_air_landed;
static void send_member_air()
{
    if (!g_mirror_air_fix)
        return;
    std::vector<std::pair<uint16_t, float>> v;
    std::unordered_set<uint16_t> up;
    for (auto& [c, m] : g_hm) {
        if ((!g_mirror_hang_fix && v.size() >= 64) || !kept_alive(c, m.serial, 0x18EB4B7u) || game::is_dead(c))
            continue;
        // (a thrown member can keep the grounded byte +0x137 for part of its flight: its height over the ground counts)
        float agl = drive::over_ground(game::position(c));
        if (agl > kMirrorAirMin || drive::body_airborne(c)) {
            v.push_back({m.id, agl});
            up.insert(m.id);
        }
    }
    if (g_mirror_hang_fix) {
        for (uint16_t id : g_air_last)
            if (!up.count(id)) { // landed (or gone: a guest ignores an unknown id)
                v.push_back({id, 0.f});
                g_air_landed++;
            }
        g_air_last.swap(up);
    }
    for (size_t at = 0; at < v.size(); at += 64) {
        size_t n = std::min<size_t>(64, v.size() - at);
        net::Writer w;
        w.u8(9);
        w.u8((uint8_t)n);
        for (size_t i = at; i < at + n; i++) {
            w.u16(v[i].first);
            w.f32(v[i].second);
        }
        C.sess->send_unreliable_to_guests(net::MSG_NPC_ANIM, w); // 6I A
    }
    g_air_sent += (uint32_t)v.size();
}

// BUG-0936: same-view pairs differed in the pose of members at rest (one stands, the other sits or crouches at the
// fire), BUG-0914 in what a staff does. Probe (lane 4, tribe fixture, 5 min, both games' current animation of every
// player member once a second): 72 % of the pairs the same; the rest mostly the guest's mirror still in a relayed
// behaviour animation (the idle variants 0x02C39001..3, a gesture 0x04C6CB02) while the host's member, whose tree had
// cut it short, walked or stood in its idle (0x04866DAB / 0x04866D8E / 0x02481DE5): the relay starts animations and
// a mirror keeps one until it ends (no tree to cut it); the snapshot (kind 3) sends only behaviour animations. And
// the host's own idle choices (its idle refresh, Creature_IdleRefresh 0xC148B0) are never relayed. Now the host
// notes each member's idle refresh plays and once a second sends, for every member whose current animation is not
// its behaviour animation, that animation with whether its idle refresh chose it (MSG_NPC_ANIM kind 10: u8 n, n x
// {u16 id, u32 anim, u8 1 idle choice | 2 another start}); a guest whose mirror plays something else (not within 1.5 s
// of a relayed start, at most every 2 s) ends it: the idle refresh (forced) for an idle choice, so its own game picks
// idle or walk as its locomotion has it, or the host's animation played for another start. `coop.fix
// tribe.mirror_idle off`: nothing sent or done (a relayed animation plays to its end).
static bool g_mirror_idle_fix = true;
COOP_FIX("tribe.mirror_idle", "BUG-0936", g_mirror_idle_fix, "tribe: a guest's mirror stops a member's animation when the host's member has gone back to its idle or walk (members at rest had other poses)");
static uint32_t g_idle_sent, g_idle_refreshed, g_idle_played;
// BUG-0972: the idle fix left a mirror alone whose animation was not the last relayed start (taken for its own idle or
// walk). A relayed restart of a gesture the mirror still played waited behind it as a pending track (BUG-0992); the
// next relayed start (the change 0x02C39200) played, and after it the waiting gesture came back: the guest's copy of
// the host's chief swung its staff for 37 s while the host's stood (lab probe: the chief's animation the same on both
// games in 59 % of the samples, 257 of the others host idle 0x02481DE5 / mirror gesture 0x04C6CB02; the same_view
// stills showed it standing on one game and in a gesture or a step on the other). Now a mirror in any animation that
// is not its locomotion's idle or walk, while the host's member is in its idle or walk, has its waiting starts ended
// (AnimatedCreature_ClearPending) and its idle refreshed. `coop.fix tribe.mirror_stale_anim off`: as before.
static bool g_stale_anim_fix = true;
COOP_FIX("tribe.mirror_stale_anim", "BUG-0972", g_stale_anim_fix,
         "tribe: a guest's mirror stops a gesture that came back after another animation when the host's member stands or walks (the chief swung its staff on one game only)");
static uint32_t g_stale_cut;
// BUG-1071: a member whose behaviour tree itself started its locomotion's idle or walk (bhv_anim one of those ids, as
// the host's chief after the save's load, before any guest joined: nothing relayed) went to the guests as "plays its
// behaviour animation" (kind 3), not as its idle (kind 10). Kind 3 starts that idle on the mirror like a relayed start:
// over a gesture it waits behind it (a pending track, #tribe-anim-queued-start) and the stale-gesture cut (BUG-0972)
// never ran: the mirror stayed in a gesture for 9 s while the host's chief stood. Now a member in its locomotion's idle
// or walk is always reported as its idle (kind 10, how 1). `coop.fix tribe.mirror_idle_loco off`: as before.
static bool g_idle_loco_fix = true;
COOP_FIX("tribe.mirror_idle_loco", "BUG-1071", g_idle_loco_fix,
         "tribe: a guest's mirror leaves a gesture when the host's member stands in an idle its behaviour started (right after the session start)");
// BUG-1069: the moment (kind 14) went only for a member whose current animation its behaviour tree started while the
// host tracked it (bhv_anim). The host's chief of the save stood in its long staff gesture 0x04C6CB02 started at the
// load, before the session (bhv_anim 0, t 16-22 s): the guest's mirror played it from its own start (t 0.6-6 s) and
// never got the host's moment: the staff forward in the hand on the host, another pose (or still the resting grip) on
// the guest in same_view_tribe's stills. The host's own track of that gesture can also loop (+0xA0 -1.0) for 30 s+
// while the mirror played single passes that ended and came back. Now the moment of any current animation but the
// locomotion's idle / walk goes too, loops included, with the track's loop setting and passes (kind 15); the guest
// sets them only when its mirror plays the same id. `coop.fix tribe.mirror_phase_any off`: as before.
static bool g_phase_any_fix = true;
COOP_FIX("tribe.mirror_phase_any", "BUG-1069", g_phase_any_fix,
         "tribe: a guest's copy of a member is at the host's moment also of a gesture that began before the session (the chief's staff held another way)");
// BUG-1069: a relayed restart of the animation a host's hold was bound to under 0.5 s before is not played (the mirror
// keeps the running instance and the hold). `coop.fix tribe.hold_restart off`: played, the hold lost until the resend.
static bool g_hold_restart_fix = true;
COOP_FIX("tribe.hold_restart", "BUG-1069", g_hold_restart_fix,
         "tribe: a guest's copy of a member keeps the item in its hand when the host's member restarts its gesture with it");
static bool loco_anim(uint32_t a)
{
    return a == 0x02481DE5u || a == 0x04866D8Eu || a == 0x04866DABu || a == 0x04866DD4u;
}
// BUG-0988: the guest's copy of a member plays the host's behaviour animation from when the relay's start reached it
// (one network delay and up to a cycle later): the same gesture at another moment of it, the chief's staff at another
// angle in the same_view stills (0.1-0.3 s in the hold lab). Once a second the host sends where in its behaviour
// animation each member is (MSG_NPC_ANIM kind 14: u8 n, n x {u16 id, u32 anim, f32 time in it, s}); a guest whose mirror
// plays the same animation (not a loop) more than 0.1 s from that time plus half the round trip sets its track's time
// there (the track's +0xA8). `coop.fix tribe.mirror_phase off`: nothing sent or set.
static bool g_mirror_phase_fix = true;
COOP_FIX("tribe.mirror_phase", "BUG-0988", g_mirror_phase_fix,
         "tribe: a guest's copy of a member is at the same moment of a gesture as the host's member (the chief's staff pointed another way)");
static uint32_t g_phase_sent, g_phase_rx, g_phase_set, g_phase_unlooped;
// BUG-1072: the host's chief in the same main animation at the same moment on both games still stood another way (bent /
// upright, the staff at another angle). Probes of every playing track (lab lane 7, docs/re/tribe.md#tribe-chief-tracks):
// besides the main track the chief plays a second looping track (0x05EF4EE1, a ~2 s loop, also 0x0354559B) whose time
// was 1-31 s apart on the two games (each game started it itself), and its locomotion idle 0x02481DE5 (left out of
// kind 15) 0.4-6.8 s apart. Now the host also sends, once a second, the time / loop setting / passes of every member's
// other playing tracks and of its idle (MSG_NPC_ANIM kind 16, the format of kind 15), and a guest whose mirror plays a
// track of that id gives it the host's. `coop.fix tribe.mirror_phase_tracks off`: only the main track (kind 15).
static bool g_phase_tracks_fix = true;
COOP_FIX("tribe.mirror_phase_tracks", "BUG-1072", g_phase_tracks_fix,
         "tribe: a guest's copy of a member plays its other animation layers (the chief's posture loop, its idle) at the host's moment");
static uint32_t g_tracks_sent, g_tracks_rx, g_tracks_set;
static double g_phase_last_off;
static void on_idle_anim(void* c, uint32_t anim)
{
    if (!g_ok || !is_host())
        return;
    auto it = g_hm.find(c);
    if (it != g_hm.end())
        it->second.idle_anim = anim;
}
static uint32_t hold_modifier(void* c, bool end);
static void send_member_holds()
{
    std::vector<std::pair<uint16_t, uint32_t>> v, ends;
    std::vector<uint8_t> items; // BUG-0971: v's items
    static double again_at; // once a second every hold again (a mirror that played the animation later, a lost start)
    double now = H->time_seconds();
    bool again = now - again_at >= 1.0 || now < again_at;
    if (again)
        again_at = now;
    for (auto& [c, m] : g_hm) {
        uint32_t h = kept_alive(c, m.serial, 0x18EB4B7u) && F<int>(c, kHeldItemOff) ? hold_modifier(c, false) : 0;
        uint32_t cur = 0;
        if (h && (h != m.hold || again) && v.size() < 64 && game::drawn_state(c, nullptr, &cur) && cur) {
            v.push_back({m.id, cur});
            int it = F<int>(c, kHeldItemOff);
            items.push_back((uint8_t)(it > 0 && it <= 0x17 ? it : 0));
        }
        else if (!h && m.hold && ends.size() < 64)
            ends.push_back({m.id, 0}); // the hold ended (the item back in the resting grip)
        m.hold = h;
    }
    if (!g_mirror_hold_fix)
        return;
    for (int reliable = 0; reliable < 2; reliable++) { // (an end must not be lost: the mirror would hold on for 8 s)
        auto& list = reliable ? ends : v;
        if (list.empty())
            continue;
        net::Writer w;
        bool with_item = !reliable && g_hold_item_fix; // (BUG-0971: starts carry the item)
        w.u8(with_item ? 12 : 11);
        w.u8((uint8_t)list.size());
        for (size_t k = 0; k < list.size(); k++) {
            w.u16(list[k].first);
            w.u32(list[k].second);
            if (with_item)
                w.u8(items[k]);
        }
        if (reliable) {
            for (auto& p : C.sess->players())
                if (p.id != 0)
                    C.sess->send_reliable_to(p.id, net::MSG_NPC_ANIM, w);
        } else
            C.sess->send_unreliable_to_guests(net::MSG_NPC_ANIM, w); // 6I A
        g_hold_sent += (uint32_t)list.size();
    }
}
// BUG-0992: the attach (0xC240E0) binds the hold modifier to the track of the current animation's id, looking in the
// animation state's pending tracks (+0xF4C, 16 indices) before the playing ones (+0xF0C): a start of the same id waiting
// behind the running one (a relayed restart of a gesture) got the hold, whose tick (0xC11240) ends it while that track
// does not play. When a pending track has the current id, the pending tracks are cleared with the game's own call
// (0xA02B00, as CreaturePlayAnim does for its `a`): the mirror goes on in the running instance, the hold binds to it.
static bool clear_pending_same(void* c, uint32_t cur)
{
    uint8_t* ac = has_body(c) ? F<uint8_t*>(c, 0xB54) : nullptr;
    uint8_t* st = ac && skg::readable(ac + 0x184, 4) ? *(uint8_t**)(ac + 0x184) : nullptr;
    if (!st || !cur || !a_ClearPending || !skg::readable(st, 0xFAC))
        return false;
    bool same = false;
    for (int i = 0; i < 16 && !same; i++) {
        uint32_t k = *(uint32_t*)(st + 0xF4C + i * 4);
        if (k > 0xF || k == *(uint32_t*)(st + 0xFA8))
            continue;
        uint8_t* tr = st + 8 + k * 0xF0;
        same = *(uint32_t*)tr && *(uint32_t*)(tr + 0xD8) == cur;
    }
    if (same) {
        thiscall<void>(a_ClearPending, ac);
        g_hold_queued++;
    }
    return same;
}
// BUG-0988: the main animation track of a creature, as GetCurrentAnimation (0xA05090) finds it (0x9FF690): the
// animation state (AnimatedCreature +0x184), the main index +0xFA4 into the playing list +0xF0C, tracks of 0xF0 bytes
// from +8; a track's id +0xD8, its time in the animation +0xA8 (double, s), +0xA0 -1.0 when it loops
static uint8_t* main_track(void* c)
{
    uint8_t* ac = has_body(c) ? F<uint8_t*>(c, 0xB54) : nullptr;
    uint8_t* st = ac && skg::readable(ac + 0x184, 4) ? *(uint8_t**)(ac + 0x184) : nullptr;
    if (!st || !skg::readable(st, 0xFAC))
        return nullptr;
    uint32_t i = *(uint32_t*)(st + 0xFA4);
    if (i > 0xF)
        return nullptr;
    uint32_t k = *(uint32_t*)(st + 0xF0C + i * 4);
    if (k > 0xF)
        return nullptr;
    uint8_t* tr = st + 8 + k * 0xF0;
    return *(uint32_t*)tr ? tr : nullptr;
}
static bool track_loops(uint8_t* tr) { return *(float*)(tr + 0xA0) == -1.0f; }
// BUG-1072: every playing track of a creature (the playing list +0xF0C, 16 indices; the main one is +0xF0C[+0xFA4]):
// fn(track, is_main); a track's first dword is 0 when it holds no animation
template <typename Fn>
static void playing_tracks(void* c, Fn fn)
{
    uint8_t* ac = has_body(c) ? F<uint8_t*>(c, 0xB54) : nullptr;
    uint8_t* st = ac && skg::readable(ac + 0x184, 4) ? *(uint8_t**)(ac + 0x184) : nullptr;
    if (!st || !skg::readable(st, 0xFAC))
        return;
    uint32_t mi = *(uint32_t*)(st + 0xFA4);
    for (uint32_t i = 0; i < 16; i++) {
        uint32_t k = *(uint32_t*)(st + 0xF0C + i * 4);
        if (k > 0xF)
            continue;
        uint8_t* tr = st + 8 + k * 0xF0;
        if (*(uint32_t*)tr && *(uint32_t*)(tr + 0xD8))
            fn(tr, i == mi);
    }
}
// guest: the mirror takes its item in the host's animation when it plays it (kind 11, or right after the relay played it)
static void hold_try(GMember& g, double now)
{
    if (!g.hold_anim || now - g.hold_at > 3.0 || !mirror_ok(g) || !has_body(g.c) || !a_SetHandheldItem)
        return;
    int item = F<int>(g.c, kHeldItemOff);
    bool other_item = g_hold_item_fix && g.hold_item > 0 && item != g.hold_item; // BUG-0971
    if (other_item)
        item = g.hold_item;
    uint32_t cur = 0;
    if (g_hold_anim_fix && item > 0 && game::drawn_state(g.c, nullptr, &cur) && cur != g.hold_anim && now - g.hold_at < 0.5 &&
        now - g.hold_play_at >= 1.0 && !game::is_dead(g.c)) { // BUG-0968: the host's member plays it now
        g.hold_play_at = now;
        if (game::play_behaviour_anim(g.c, g.hold_anim, 0, 1, -1)) {
            g.relayed_anim = g.hold_anim;
            g.anim_rx_at = now; // (as a relayed start: the idle fix leaves it alone for 1.5 s)
            g_hold_anim_plays++;
            hold_ev(member_id(g.c), 'P', g.hold_anim, cur);
        }
    }
    bool queued = false;
    if (item > 0 && game::drawn_state(g.c, nullptr, &cur) && cur && cur != g.hold_anim && g_hold_anim_fix &&
        g_hold_queued_fix && now - g.hold_at < 1.0 && now - g.hold_play_at >= 0.2 && now - g.hold_play_at < 1.0 &&
        !game::is_dead(g.c)) { // BUG-0992: the started animation waits behind the mirror's current one
        queued = true;
        g_hold_queued++;
        hold_ev(member_id(g.c), 'Q', g.hold_anim, cur);
    }
    if (item <= 0 || !game::drawn_state(g.c, nullptr, &cur) || (cur != g.hold_anim && !queued)) {
        hold_ev(member_id(g.c), 't', g.hold_anim, item <= 0 ? 0xFFFFFFFFu : cur);
        return;
    }
    hold_ev(member_id(g.c), 'T', cur, (hold_modifier(g.c, false) ? 1 : 0) | (other_item ? 2 : 0) | (uint32_t)item << 8);
    if (other_item || !hold_modifier(g.c, false)) {
        if (other_item)
            g_hold_item_sets++;
        // (the attach adds the hold modifier with the animation playing now; it also sizes the model again by the
        // mirror's own size: the size it had, the host's (tribe.item_scale, BUG-0912), is put back at once)
        float sc = read_item_scale(g.c);
        if (g_hold_queued_fix && clear_pending_same(g.c, cur))
            hold_ev(member_id(g.c), 'W', cur, 0); // BUG-0992
        set_hand(g.c, item);
        if (g_item_scale_fix && sc != 1.f)
            apply_item_scale(g.c, sc);
    }
    g.hold_bound = true;
    g.hold_at = now; // (bound: held_items_tick lets it end with the animation)
    g.hold_anim_bound = queued ? cur : g.hold_anim;
    g.hold_anim = 0;
    g_hold_bound++;
}

static void send_member_anims(double now)
{
    send_member_holds(); // BUG-0914
    if (!g_mirror_anims_fix) {
        g_member_anim_out.clear();
        return;
    }
    const size_t per = (net::kMaxPacket - 64) / 12;
    for (size_t i = 0; i < g_member_anim_out.size(); i += per) {
        size_t n = std::min(per, g_member_anim_out.size() - i);
        net::Writer w;
        w.u8(2); // started now
        w.u8((uint8_t)n);
        for (size_t j = 0; j < n; j++) {
            const MemberAnim& e = g_member_anim_out[i + j];
            w.u16(e.id); w.u32(e.anim); w.u8(e.how); w.u8(e.a); w.u32((uint32_t)e.b);
        }
        for (auto& p : C.sess->players())
            if (p.id != 0)
                C.sess->send_unreliable_to(p.id, net::MSG_NPC_ANIM, w);
        g_anim_relay_sent += (uint32_t)n;
    }
    g_member_anim_out.clear();
    if (now - g_member_snap_at < 1.0)
        return;
    g_member_snap_at = now;
    std::vector<std::pair<uint16_t, uint32_t>> v;
    struct IdleNow {
        uint16_t id;
        uint32_t anim;
        uint8_t how;
    };
    std::vector<IdleNow> idle; // BUG-0936
    for (auto& [c, m] : g_hm) {
        uint32_t cur = 0;
        // (BUG-1071: with the fix the animation is read for a member with no behaviour start yet too, bhv_anim 0: it
        // was never reported at all)
        bool drawn = (m.bhv_anim || g_idle_loco_fix) && game::object_alive(c) && game::drawn_state(c, nullptr, &cur);
        if (m.bhv_anim && drawn && cur && cur == m.bhv_anim && !(g_idle_loco_fix && g_mirror_idle_fix && loco_anim(cur)))
            v.push_back({m.id, cur});
        else if (g_mirror_idle_fix && cur && idle.size() < 255 && !game::is_dead(c))
            idle.push_back({m.id, cur, (uint8_t)(cur == m.idle_anim ? 1 : 2)});
    }
    if (!idle.empty()) {
        net::Writer w;
        w.u8(10);
        w.u8((uint8_t)idle.size());
        for (auto& e : idle) {
            w.u16(e.id);
            w.u32(e.anim);
            w.u8(e.how);
        }
        for (auto& p : C.sess->players())
            if (p.id != 0)
                C.sess->send_unreliable_to(p.id, net::MSG_NPC_ANIM, w);
        g_idle_sent += (uint32_t)idle.size();
    }
    if (g_mirror_phase_fix) { // BUG-0988: where in its behaviour animation each member is now
        // ph: kind 14 (the behaviour's start, not a loop: as 0.7.13); ph2: kind 15, BUG-1069, every member's current
        // animation but the locomotion's idle / walk, loops too, with the track's +0xA0 / +0xB0 (a guest with
        // tribe.mirror_phase_any off ignores kind 15: the twin works from its join)
        std::vector<std::tuple<uint16_t, uint32_t, float>> ph;
        struct Ph2 {
            uint16_t id;
            uint32_t anim;
            float t, a0;
            uint16_t b0;
        };
        std::vector<Ph2> ph2;
        for (auto& [c, m] : g_hm) {
            uint8_t* tr;
            uint32_t cur = 0;
            if (!game::object_alive(c) || !game::drawn_state(c, nullptr, &cur) || !cur || !(tr = main_track(c)) ||
                *(uint32_t*)(tr + 0xD8) != cur)
                continue;
            if (ph.size() < 120 && m.bhv_anim && cur == m.bhv_anim && !track_loops(tr))
                ph.emplace_back(m.id, cur, (float)*(double*)(tr + 0xA8));
            if (g_phase_any_fix && ph2.size() < 64 && !loco_anim(cur)) // (64 x 16 bytes in one packet)
                ph2.push_back({m.id, cur, (float)*(double*)(tr + 0xA8), *(float*)(tr + 0xA0),
                               (uint16_t)std::clamp(*(int*)(tr + 0xB0), 0, 0xFFFF)});
        }
        if (!ph.empty()) {
            net::Writer w;
            w.u8(14);
            w.u8((uint8_t)ph.size());
            for (auto& [id, an, t] : ph) {
                w.u16(id);
                w.u32(an);
                w.f32(t);
            }
            for (auto& p : C.sess->players())
                if (p.id != 0)
                    C.sess->send_unreliable_to(p.id, net::MSG_NPC_ANIM, w);
            g_phase_sent += (uint32_t)ph.size();
        }
        if (!ph2.empty()) {
            net::Writer w;
            w.u8(15);
            w.u8((uint8_t)ph2.size());
            for (auto& e : ph2) {
                w.u16(e.id);
                w.u32(e.anim);
                w.f32(e.t);
                w.f32(e.a0);
                w.u16(e.b0);
            }
            for (auto& p : C.sess->players())
                if (p.id != 0)
                    C.sess->send_unreliable_to(p.id, net::MSG_NPC_ANIM, w);
            g_phase_sent += (uint32_t)ph2.size();
        }
        if (g_phase_tracks_fix) { // BUG-1072: kind 16, the other playing tracks and the idle (the format of kind 15)
            std::vector<Ph2> ph3;
            for (auto& [c, m] : g_hm) {
                if (!game::object_alive(c) || game::is_dead(c))
                    continue;
                playing_tracks(c, [&](uint8_t* tr, bool main) {
                    uint32_t an = *(uint32_t*)(tr + 0xD8);
                    // (the main one goes with kind 15 / 14, but the idle; a walk's time follows its speed)
                    if (main ? an != 0x02481DE5u : *(int*)(tr + 0xC0) == 3) // (3: fading out)
                        return;
                    if (ph3.size() < 255)
                        ph3.push_back({m.id, an, (float)*(double*)(tr + 0xA8), *(float*)(tr + 0xA0),
                                       (uint16_t)std::clamp(*(int*)(tr + 0xB0), 0, 0xFFFF)});
                });
            }
            const size_t per = 64; // (64 x 16 bytes in one packet)
            for (size_t i = 0; i < ph3.size(); i += per) {
                size_t n = std::min(per, ph3.size() - i);
                net::Writer w;
                w.u8(16);
                w.u8((uint8_t)n);
                for (size_t j = i; j < i + n; j++) {
                    w.u16(ph3[j].id);
                    w.u32(ph3[j].anim);
                    w.f32(ph3[j].t);
                    w.f32(ph3[j].a0);
                    w.u16(ph3[j].b0);
                }
                for (auto& p : C.sess->players())
                    if (p.id != 0)
                        C.sess->send_unreliable_to(p.id, net::MSG_NPC_ANIM, w);
            }
            g_tracks_sent += (uint32_t)ph3.size();
        }
    }
    const size_t per2 = (net::kMaxPacket - 64) / 6;
    for (size_t i = 0; i < v.size(); i += per2) {
        size_t n = std::min(per2, v.size() - i);
        net::Writer w;
        w.u8(3); // what plays now
        w.u8((uint8_t)n);
        for (size_t j = 0; j < n; j++) {
            w.u16(v[i + j].first);
            w.u32(v[i + j].second);
        }
        for (auto& p : C.sess->players())
            if (p.id != 0)
                C.sess->send_unreliable_to(p.id, net::MSG_NPC_ANIM, w);
    }
}

// BUG-0568: "no music in the guest's Tribe game". The Tribe stage's music of the action (the hunt / fight theme,
// procedural sound 0xAD1A17D, and the other themes of the behaviours 0xDB1060 / 0xDB7120 / 0xDBAAF0 / 0xDBB7D0) is
// started by the player tribe's members' behaviour trees through the stage's theme music manager (TribeStage +0x1C8,
// 24 slots of {track, distance}: SporeCoop::TribeTheme_Play / _Move / _Stop). A guest's members are mirrors without a
// behaviour tree (h_BTTick): its game never started one (lab: the host's game 7 plays of 0xAD1A17D in a 40 s fight, the
// guest's none, out/lab/20261105-115203). The stage's own sounds (ambience, the mode's group) were the same on both.
// The host relays its theme plays, their moves (at most every 0.3 s a slot) and stops to the guests (MSG_NPC_ANIM kind 4
// {u8 host slot, u32 sound, vec3}, kind 6 {u8 slot} reliable, kind 5 {u8 slot, vec3} unreliable); a guest plays them on its
// own theme manager (the game's call: the guest's own volume, position and music settings). Older guests ignore the
// kinds. `coop.fix tribe.theme_music off`: nothing sent or played (0.7.7).
static bool g_theme_fix = true;
COOP_FIX("tribe.theme_music", "BUG-0568", g_theme_fix, "tribe: a guest hears the stage's hunt and fight music of its tribe as the host does");
using ThemePlay_t = int(SK_THISCALL*)(void*, uint32_t, float, float, float);
using ThemeMove_t = void(SK_THISCALL*)(void*, int, float, float, float);
using ThemeStop_t = void(SK_THISCALL*)(void*, int);
static ThemePlay_t o_ThemePlay;
static ThemeMove_t o_ThemeMove;
static ThemeStop_t o_ThemeStop;
static bool g_theme_relaying; // guest: our own call of the game's functions
CALL_GUARD("tribe.theme_relaying", g_theme_relaying); // BUG-1047
static double g_theme_moved_at[24];
static int g_theme_local[24]; // guest: host slot -> this game's slot (0 none)
static uint32_t g_theme_sent, g_theme_rx, g_theme_played;

static void theme_send(uint8_t kind, const net::Writer& w)
{
    for (auto& p : C.sess->players())
        if (p.id != 0) {
            if (kind == 5)
                C.sess->send_unreliable_to(p.id, net::MSG_NPC_ANIM, w);
            else
                C.sess->send_reliable_to(p.id, net::MSG_NPC_ANIM, w);
        }
    g_theme_sent++;
}
static bool theme_host() { return g_ok && g_theme_fix && C.sess && is_host() && game::mode_id() == modes::kTribe; }
static int SK_THISCALL h_ThemePlay(void* mgr, uint32_t sound, float x, float y, float z)
{
    int slot = o_ThemePlay(mgr, sound, x, y, z);
    if (slot > 0 && slot < 24 && !g_theme_relaying && theme_host()) {
        net::Writer w;
        w.u8(4); w.u8((uint8_t)slot); w.u32(sound); w.f32(x); w.f32(y); w.f32(z);
        theme_send(4, w);
        g_theme_moved_at[slot] = H->time_seconds();
    }
    return slot;
}
static void SK_THISCALL h_ThemeMove(void* mgr, int slot, float x, float y, float z)
{
    o_ThemeMove(mgr, slot, x, y, z);
    if (slot > 0 && slot < 24 && !g_theme_relaying && theme_host()) {
        double now = H->time_seconds();
        if (now - g_theme_moved_at[slot] < 0.3)
            return;
        g_theme_moved_at[slot] = now;
        net::Writer w;
        w.u8(5); w.u8((uint8_t)slot); w.f32(x); w.f32(y); w.f32(z);
        theme_send(5, w);
    }
}
static void SK_THISCALL h_ThemeStop(void* mgr, int slot)
{
    o_ThemeStop(mgr, slot);
    if (slot > 0 && slot < 24 && !g_theme_relaying && theme_host()) {
        net::Writer w;
        w.u8(6); w.u8((uint8_t)slot);
        theme_send(6, w);
    }
}
static void theme_hooks_install()
{
    uintptr_t p = H->sym("SporeCoop::TribeTheme_Play"), m = H->sym("SporeCoop::TribeTheme_Move"),
              st = H->sym("SporeCoop::TribeTheme_Stop");
    if (!p || !m || !st)
        return;
    H->hook_create(M, (void*)p, (void*)h_ThemePlay, (void**)&o_ThemePlay);
    H->hook_create(M, (void*)m, (void*)h_ThemeMove, (void**)&o_ThemeMove);
    H->hook_create(M, (void*)st, (void*)h_ThemeStop, (void**)&o_ThemeStop);
}
static void* theme_mgr()
{
    static uintptr_t a_Stage = H->sym("SporeCoop::cTribeUI_Get");
    void* stage = a_Stage ? skg::cdecl_call<void*>(a_Stage) : nullptr;
    return stage && skg::readable((uint8_t*)stage + 0x1C8, 4) ? F<void*>(stage, 0x1C8) : nullptr;
}
static void theme_forget() { memset(g_theme_local, 0, sizeof g_theme_local); }
static void on_theme(uint8_t kind, net::Reader& r)
{
    uint8_t slot = r.u8();
    float x = 0, y = 0, z = 0;
    uint32_t sound = kind == 4 ? r.u32() : 0;
    if (kind != 6) {
        x = r.f32(); y = r.f32(); z = r.f32();
    }
    if (!r.ok() || slot == 0 || slot >= 24)
        return;
    g_theme_rx++;
    void* mgr = theme_mgr();
    if (!g_theme_fix || !mgr || !o_ThemePlay)
        return;
    callguard::Hold theme_relaying(g_theme_relaying);
    int& local = g_theme_local[slot];
    if (kind == 4) {
        if (local)
            o_ThemeStop(mgr, local);
        local = o_ThemePlay(mgr, sound, x, y, z);
        if (local)
            g_theme_played++;
    } else if (kind == 5 && local) {
        o_ThemeMove(mgr, local, x, y, z);
    } else if (kind == 6 && local) {
        o_ThemeStop(mgr, local);
        local = 0;
    }
}

// BUG-0646: "the guest does not hear the music of the dance around the fire". The fire pit party (CitizenAction 12 Party
// on the own fire pit, the game behaviour cTribeGameBehaviorParty, vtable 0x147BEB0) plays its music straight through
// Audio::PlayProceduralAudio(0x19DC06DF, a new track, the fire pit's position) from its tick 0xD793F0 once every
// partying member stands at its slot, and stops it (Audio::StopAudio) in its exit 0xD78F80; not through the theme
// manager, so the BUG-0568 relay never saw it. The behaviour runs on the host's game only (a guest's party order goes to
// the host; its members are mirrors): lab 20261107-102952, the host's game played 0x19DC06DF (caller 0xD79E81), the
// guest's none. The host relays the play and the stop (MSG_NPC_ANIM kind 7 {u32 host track, u32 sound, vec3}, kind 8
// {u32 host track}, reliable); a guest plays the same sound on a track of its own (the game's call: its own volume and
// settings) unless its own game plays the party music itself. Older guests ignore the kinds.
// `coop.fix tribe.party_music off`: nothing sent or played.
static bool g_party_fix = true;
COOP_FIX("tribe.party_music", "BUG-0646", g_party_fix, "tribe: a guest hears the music of the dance at its tribe's fire pit as the host does");
static constexpr uint32_t kPartyMusic = 0x19DC06DF;
using PlayProc_t = void(SK_CDECL*)(uint32_t, uint32_t, float, float, float);
using StopAudio_t = void(SK_CDECL*)(uint32_t, int);
static PlayProc_t o_PlayProc;
static StopAudio_t o_StopAudio;
static uintptr_t a_AudioGet;
static bool g_party_relaying;            // guest: our own call of the game's functions
CALL_GUARD("tribe.party_relaying", g_party_relaying); // BUG-1047
static uint32_t g_party_host_track;      // host: the party music's track now (0 none)
static uint32_t g_party_rx_track, g_party_local; // guest: the host's track and this game's track for it
static uint32_t g_party_own;             // guest: a party music track its own game plays
static uint32_t g_party_sent, g_party_rx, g_party_played, g_party_stopped;

static bool party_host() { return g_ok && g_party_fix && C.sess && is_host() && game::mode_id() == modes::kTribe; }
// BUG-0890: "the fire-dance music plays on on the guest". The host sent the stop only while its own game was in Tribe and
// a guest dropped every MSG_NPC_ANIM while its game was not in Tribe (an editor, a load), so a stop that came then was
// lost and the guest's track played on until its next world change. Now the host sends the stop of a track it relayed
// whatever its mode, and a guest takes a stop (kind 8) in any mode. `coop.fix tribe.party_stop off`: the old checks.
static bool g_party_stop_fix = true;
COOP_FIX("tribe.party_stop", "BUG-0890", g_party_stop_fix, "tribe: the end of the dance music reaches the guest also when the host or the guest is not in Tribe at that moment");
static uint32_t g_party_stops_outside; // stops sent or taken outside Tribe (tests)
static void party_send(uint8_t kind, uint32_t track, uint32_t sound, float x, float y, float z)
{
    net::Writer w;
    w.u8(kind); w.u32(track);
    if (kind == 7) {
        w.u32(sound); w.f32(x); w.f32(y); w.f32(z);
    }
    for (auto& p : C.sess->players())
        if (p.id != 0)
            C.sess->send_reliable_to(p.id, net::MSG_NPC_ANIM, w);
    g_party_sent++;
}
static void SK_CDECL h_PlayProc(uint32_t sound, uint32_t track, float x, float y, float z)
{
    o_PlayProc(sound, track, x, y, z);
    if (sound != kPartyMusic || g_party_relaying || !g_ok)
        return;
    if (party_host()) {
        g_party_host_track = track;
        party_send(7, track, sound, x, y, z);
    } else if (is_guest()) {
        g_party_own = track;
    }
}
static void SK_CDECL h_StopAudio(uint32_t track, int how)
{
    o_StopAudio(track, how);
    if (!track || g_party_relaying || !g_ok)
        return;
    if (track == g_party_host_track) {
        g_party_host_track = 0;
        if (party_host())
            party_send(8, track, 0, 0, 0, 0);
        else if (g_party_stop_fix && g_party_fix && C.sess && is_host()) { // BUG-0890: relayed before, stopped outside Tribe
            party_send(8, track, 0, 0, 0, 0);
            g_party_stops_outside++;
        }
    } else if (track == g_party_own) {
        g_party_own = 0;
    }
}
static void party_hooks_install()
{
    uintptr_t p = H->sym("Audio::PlayProceduralAudio"), s = H->sym("Audio::StopAudio");
    a_AudioGet = H->sym("Audio::AudioSystem::Get");
    if (!p || !s || !a_AudioGet)
        return;
    H->hook_create(M, (void*)p, (void*)h_PlayProc, (void**)&o_PlayProc);
    H->hook_create(M, (void*)s, (void*)h_StopAudio, (void**)&o_StopAudio);
}
static void party_stop_local()
{
    if (g_party_local && o_StopAudio) {
        {
            callguard::Hold party_relaying(g_party_relaying);
            o_StopAudio(g_party_local, 0);
        }
        g_party_stopped++;
    }
    g_party_local = g_party_rx_track = 0;
}
static void party_forget()
{
    party_stop_local(); // (the audio system outlives the world: a track left playing would play on)
    g_party_host_track = g_party_own = 0;
}
static void on_party(uint8_t kind, net::Reader& r)
{
    uint32_t track = r.u32(), sound = 0;
    float x = 0, y = 0, z = 0;
    if (kind == 7) {
        sound = r.u32(); x = r.f32(); y = r.f32(); z = r.f32();
    }
    if (!r.ok() || !track)
        return;
    g_party_rx++;
    if (!g_party_fix || !o_PlayProc)
        return;
    if (kind == 8) {
        if (track == g_party_rx_track)
            party_stop_local();
        return;
    }
    if (sound != kPartyMusic || g_party_own) // only the party music; its own game plays it already
        return;
    party_stop_local();
    void* as = skg::cdecl_call<void*>(a_AudioGet);
    if (!as)
        return;
    uint32_t mine = thiscall<uint32_t>(F<uintptr_t>(F<void*>(as, 0), 0x20), as); // a new track (AudioSystem vt 0x20)
    if (!mine)
        return;
    {
        callguard::Hold party_relaying(g_party_relaying);
        o_PlayProc(sound, mine, x, y, z);
    }
    g_party_local = mine;
    g_party_rx_track = track;
    g_party_played++;
}

// BUG-0960: when every member of the player tribe is knocked out the game-over caption ("Alas! Your population has
// fallen below the minimum ...") comes on the host only and stands the host's game (busy=cinematic,input_lock,paused)
// until its player answers it; the guest's game showed nothing and played on against the paused host (its orders and
// the mirrors' moves waited for a game that stood). Now the host tells the guests while its caption is up
// (MSG_NPC_ANIM kind 20 {u8 up}, reliable, again every 3 s while up) and a guest's game stands too (the game's own
// cGameTimeManager::Pause with the reason of the game's own UI modals 0x4BF38A7, docs/re/tribe.md#tribe-game-time-pauses) with a co-op note, until the
// host's caption is gone (its OK reloads the tribe for everybody), the host's news stops for 10 s, or the stage or the
// session ends. The guest's own caption is not shown: its OK would reload its own save (BUG-0685).
// Old (`coop.fix tribe.gameover_wait off`): the guest plays on.
static bool g_gameover_wait_fix = true;
COOP_FIX("tribe.gameover_wait", "BUG-0960", g_gameover_wait_fix,
         "tribe: a guest's game waits (paused, with a note) while the host's game-over caption is up");
constexpr uint8_t kGameOverKind = 20;
constexpr uint32_t kGameOverPause = 0x4BF38A7u; // (the game's UI-modal / hint reason; counted: balanced with ours)
static bool g_go_host_up;       // host: its caption is up (last sent)
static double g_go_host_sent = -100;
static bool g_go_paused;        // guest: its game stands for the host's caption (one Pause of ours)
static double g_go_news = -100; // guest: the host's last "up"
static uint32_t g_go_sent, g_go_pauses, g_go_resumes;
static bool player_tribe_out(void* t);
// BUG-1081: the players' own hut destroyed in the host's game brings the game's other defeat caption ("Oh, the humanity!
// Your tribal hut has been destroyed! ...", its OK reloads the host's save) and stands the host's game the same way;
// the guests played on. The same wait above covers it: the host's "up" also starts when its player tribe's hut
// (cTribe +0x368 mpHut) is dead (its combatant +0x120 state +0x34 == 2, as cTribe::HutIsDead 0xC90730 reads it).
// Old (`coop.fix tribe.hut_defeat_wait off`): only the tribe knocked out holds the guests.
static bool g_hut_defeat_wait_fix = true;
COOP_FIX("tribe.hut_defeat_wait", "BUG-1081", g_hut_defeat_wait_fix,
         "tribe: a guest's game waits while the host's 'Your tribal hut has been destroyed' caption is up, too");
// BUG-1086: any other stand of the host's game in Tribe (the pause menu, P, the Sporepedia, My Collections, a tutorial
// box or modal: cGameTimeManager +0x48 bit 0 for 1 s) left the guest playing on without a word: its orders went to the
// host's stood game and its members stood until the host went on. The same wait: the host sends its pause
// (MSG_NPC_ANIM kind 21 {u8 up}: a new kind, which a 0.7.13 guest ignores, so it is never told "the tribe is out"),
// the guest's game stands with the note "<host> paused the game" and goes on with the host. A game over (kind 20)
// replaces the pause. Old (`coop.fix tribe.host_pause_wait off`): the guest plays on.
static bool g_host_pause_wait_fix = true;
COOP_FIX("tribe.host_pause_wait", "BUG-1086", g_host_pause_wait_fix,
         "tribe: a guest's game waits (paused, with a note) while the host's game is paused (pause menu, Sporepedia, a modal)");
constexpr uint8_t kHostPauseKind = 21;
enum GameOverWhy : uint8_t { kGoTribeOut = 1, kGoHutDown = 2, kGoHostPaused = 3 };
static double g_hp_since;     // host: its game time stands since (0: it runs)
static double g_hp_note_at;   // guest: when to show the host's pause note (0: shown, or none due)
static uint32_t g_hp_ups;     // host: pauses told
static uint8_t g_go_why;       // host: why its caption is up (last sent); guest: the host's last reason
static uint32_t g_go_hut_ups;  // host: waits started for the hut's defeat

static bool player_hut_down(void* t)
{
    void* h = t && skg::readable(t, 0x36C) ? F<void*>(t, 0x368) : nullptr;
    return h && skg::readable(h, 0x158) && F<int>(h, 0x120 + 0x34) == 2;
}

// host: why the player's game is over (0: it is not), the shared condition of the wait
static uint8_t gameover_why(void* t)
{
    if (player_tribe_out(t))
        return kGoTribeOut;
    if (g_hut_defeat_wait_fix && player_hut_down(t))
        return kGoHutDown;
    return 0;
}

static void* time_manager()
{
    static uintptr_t get = H->sym("Simulator::cGameTimeManager::Get");
    return get ? skg::cdecl_call<void*>(get) : nullptr;
}

// the guest's note while its game stands for the host's (by the host's last reason)
static std::string gameover_note()
{
    std::string host = C.sess ? C.sess->name_of(0) : std::string("the host");
    if (g_go_why == kGoHostPaused)
        return host + " paused the game: yours waits, your orders run when " + host + " goes on";
    return std::string(g_go_why == kGoHutDown ? "The tribal hut is destroyed" : "The tribe is out") + ": waiting for " + host +
           " (host) to answer the caption";
}

static void gameover_pause(bool on, const char* why)
{
    static uintptr_t pause = H->sym("Simulator::cGameTimeManager::Pause"),
                     resume = H->sym("Simulator::cGameTimeManager::Resume");
    void* tm = time_manager();
    if (on == g_go_paused || !tm || !pause || !resume)
        return;
    thiscall<int>(on ? pause : resume, tm, kGameOverPause);
    g_go_paused = on;
    (on ? g_go_pauses : g_go_resumes)++;
    H->log(M, SK_INFO, "tribe: the host's %s is %s: this game %s (%s, %s)", g_go_why == kGoHostPaused ? "pause" : "game-over caption",
           on ? "up" : "gone", on ? "waits" : "goes on", g_go_why == kGoHostPaused ? "BUG-1086" : "BUG-0960", why);
    if (!C.feed || !C.sess)
        return;
    if (g_go_why == kGoHostPaused) { // the pause's note only once it held 1.5 s (a join's or a reload's short stand: none)
        if (on)
            g_hp_note_at = H->time_seconds() + 1.5;
        else if (!g_hp_note_at) // (told: so is the end)
            C.feed(C.sess->name_of(0) + " (host) goes on: so does your game");
        if (!on)
            g_hp_note_at = 0;
        return;
    }
    g_hp_note_at = 0;
    C.feed(on ? gameover_note() : C.sess->name_of(0) + " (host) answered: the game goes on");
}

// host, every send cycle: its caption is up (the input lock and the stood time in Tribe, entered with the player
// tribe out: a knocked-out chief may stand up again under the caption, BUG-0922)
static void gameover_host_tick(double now)
{
    if (!g_gameover_wait_fix || !C.sess)
        return;
    bool paused = world::time_paused();
    bool lock = coop_ui::input_lock_now() > 0 && paused;
    // a game over holds its reason while the lock stands (a knocked-out chief may stand up under it, BUG-0922)
    bool over = g_go_host_up && g_go_why != kGoHostPaused;
    uint8_t why = over ? (lock ? g_go_why : 0) : lock ? gameover_why(player_tribe()) : 0;
    g_hp_since = paused ? (g_hp_since ? g_hp_since : now) : 0;
    if (!why && g_host_pause_wait_fix && paused && now - g_hp_since >= 1.0) // BUG-1086 (not a frame's stand)
        why = kGoHostPaused;
    bool up = why != 0;
    if (up == g_go_host_up && why == g_go_why && (!up || now - g_go_host_sent < 3.0))
        return;
    if (up && !g_go_host_up && why == kGoHutDown)
        g_go_hut_ups++;
    if (why == kGoHostPaused && g_go_why != kGoHostPaused)
        g_hp_ups++;
    uint8_t was = g_go_host_up ? g_go_why : 0;
    g_go_host_up = up;
    g_go_why = why;
    g_go_host_sent = now;
    auto send = [](uint8_t kind, uint8_t v) {
        net::Writer w;
        w.u8(kind);
        w.u8(v);
        for (auto& p : C.sess->players())
            if (p.id != 0)
                C.sess->send_reliable_to(p.id, net::MSG_NPC_ANIM, w);
        g_go_sent++;
    };
    // the game over: kind 20 {0 gone, else the reason (BUG-1081; a 0.7.13 guest reads any non-zero as up)}; the pause:
    // kind 21 {up} (BUG-1086). A change between them ends the other one first.
    if (was && was != kGoHostPaused && why == kGoHostPaused)
        send(kGameOverKind, 0);
    if (was == kGoHostPaused && why != kGoHostPaused)
        send(kHostPauseKind, 0);
    if (why == kGoHostPaused)
        send(kHostPauseKind, 1);
    else if (why || (was && was != kGoHostPaused))
        send(kGameOverKind, why);
}

// guest, every tick (any mode): the wait ends with the stage, the session or the host's news
static void gameover_guest_tick(double now)
{
    if (!g_go_paused)
        return;
    if (g_hp_note_at && now >= g_hp_note_at && g_go_why == kGoHostPaused && C.feed) { // BUG-1086
        g_hp_note_at = 0;
        C.feed(gameover_note());
    }
    if (!C.sess || !C.sess->connected() || game::mode_id() != modes::kTribe)
        gameover_pause(false, "the stage or the session ended");
    else if (now - g_go_news > 10.0)
        gameover_pause(false, "no news from the host for 10 s");
}

// BUG-1101: in campaign_tribe_noclick (0.7.14 final check) two guests' game time stood (`busy=paused`: no cinematic, no
// input lock, no box, no wait of ours) from a village caption's forced end (BUG-0983) to the end of Tribe (30 / 16
// min): their world froze, proxies hung in the air. Which pause the game left counted was not caught (the runs that
// followed, with every Pause / Resume logged, never left one; docs/re/tribe.md#tribe-caption-pause-leak). ✔ (Ghidra)
// one way the game can leave one: the cinematic manager's own pause (+0x160, a script's "pause" step) is cleared
// without a Resume when the next cinematic starts (0xAD8A90), so a pause step taken while no cinematic plays stays
// counted for good. A safety net instead of the unknown cause: a guest's game time that stands 20 s in Tribe with
// only the reasons a caption or a modal of the game counts (0x4BF38A5 / 0x600C4AE the cinematic's, 0x4BF38A7 the UI
// modal one) while nothing holds it (no cinematic, input lock, modal window, the host's wait) is released: the
// cinematic's own pause through its "resume" message, the rest by Resume, logged with the reasons. The player's own
// stands (P 0x4BF38A8, the pause menu 0x4BF38A4, an editor) are never touched; a released reason whose owner resumes
// it later is paused back to 0 (a count under 0 would swallow the reason's next pause).
// Old (`coop.fix tribe.guest_pause_net off`): the guest's game stands until the stage ends.
static bool g_pause_net_fix = true;
COOP_FIX("tribe.guest_pause_net", "BUG-1101", g_pause_net_fix,
         "tribe: a guest's game time left standing 20 s by a caption's pause that nothing holds is released (logged)");
constexpr double kPauseNetWait = 20.0;
static double g_net_since, g_net_checked, g_net_ran_at;
static uint32_t g_net_releases, g_net_rebalanced;
static std::map<uint32_t, int> g_net_released; // reason -> counts the net resumed (paused back if they go under 0)
static bool net_reason(uint32_t r) { return r == 0x4BF38A5u || r == 0x600C4AEu || r == 0x4BF38A7u; }
static std::string reasons_text(const std::vector<std::pair<uint32_t, int>>& rs)
{
    std::string t;
    char b[32];
    for (auto& [r, c] : rs) {
        snprintf(b, sizeof b, " %08X=%d", r, c);
        t += b;
    }
    return t.empty() ? " none" : t;
}

static void pause_net_release(void*)
{
    if (game::mode_id() != modes::kTribe || world::cinematic_playing() || g_go_paused)
        return;
    std::string before = reasons_text(world::pause_reasons()), how;
    if (world::cinematic_pause_slot() && world::cinematic_pause_resume())
        how = " the cinematic's own pause by its resume;";
    for (auto& [r, c] : world::pause_reasons())
        if (net_reason(r) && c > 0) {
            for (int k = 0; k < c; k++)
                world::time_pause(r, false);
            g_net_released[r] += c;
            char b[48];
            snprintf(b, sizeof b, " %08X x%d by Resume;", r, c);
            how += b;
        }
    g_net_releases++;
    H->log(M, SK_WARN, "tribe: this game's time stood %.0f s with nothing holding it (reasons:%s): released%s now%s, paused=%d "
           "(BUG-1101, %u)", kPauseNetWait, before.c_str(), how.empty() ? " nothing" : how.c_str(),
           reasons_text(world::pause_reasons()).c_str(), (int)world::time_paused(), g_net_releases);
}

// guest, every tick (cheap: once a second)
static void pause_net_tick(double now)
{
    if (now - g_net_checked < 1.0)
        return;
    g_net_checked = now;
    if (game::mode_id() != modes::kTribe) {
        g_net_since = g_net_ran_at = 0;
        g_net_released.clear();
        return;
    }
    auto rs = world::pause_reasons();
    for (auto it = g_net_released.begin(); it != g_net_released.end();) { // the owner's late Resume: back to 0
        int c = 0;
        for (auto& [r, n] : rs)
            if (r == it->first)
                c = n;
        int k = c < 0 ? std::min(-c, it->second) : 0;
        for (int i = 0; i < k; i++)
            world::time_pause(it->first, true);
        if (k) {
            it->second -= k;
            g_net_rebalanced += k;
            H->log(M, SK_INFO, "tribe: the pause %08X released by the net was resumed by its owner too: counted back to 0 "
                   "(BUG-1101)", it->first);
        }
        it = it->second > 0 ? std::next(it) : g_net_released.erase(it);
    }
    bool paused = world::time_paused();
    if (!paused)
        g_net_ran_at = now; // (the stage's own entry stand, BUG-0313, comes before the game ever ran)
    bool held = world::cinematic_playing() || coop_ui::input_lock_now() > 0 || coop_ui::game_modal_up() || g_go_paused;
    bool own = false; // a reason of the player's (P, the pause menu), an editor's, the stage card's ...
    for (auto& [r, c] : rs)
        own |= c > 0 && !net_reason(r);
    if (!g_pause_net_fix || !paused || held || own || !g_net_ran_at || !is_guest()) {
        g_net_since = 0;
        return;
    }
    if (!g_net_since)
        g_net_since = now;
    if (now - g_net_since < kPauseNetWait)
        return;
    g_net_since = 0;
    H->run_outside_frame(pause_net_release, nullptr);
}

// guest: MSG_NPC_ANIM kinds 2 / 3 (npc.cpp passes them on after the kind byte)
void on_member_anims(uint8_t kind, net::Reader& r)
{
    if (kind == kGameOverKind || kind == kHostPauseKind) { // BUG-0960, BUG-1086 (the host's pause)
        uint8_t why = r.u8();
        if (kind == kHostPauseKind && why)
            why = kGoHostPaused;
        bool up = why != 0;
        if (!r.ok() || !g_ok || !is_guest())
            return;
        bool fix = kind == kGameOverKind ? g_gameover_wait_fix : g_host_pause_wait_fix;
        if (!up && kind == kHostPauseKind && g_go_paused && g_go_why != kGoHostPaused)
            return; // the pause's end does not end a game over's wait
        if (up) {
            g_go_news = H->time_seconds();
            if (g_go_paused && why != g_go_why && fix && C.feed) { // the reason changed while waiting
                g_go_why = why;
                g_hp_note_at = why == kGoHostPaused ? H->time_seconds() + 1.5 : 0;
                if (why != kGoHostPaused)
                    C.feed(gameover_note());
            }
            g_go_why = why;
        }
        if (fix && (!up || game::mode_id() == modes::kTribe))
            gameover_pause(up, "the host's news");
        else if (!fix && !up)
            gameover_pause(false, "the host's news");
        return;
    }
    if (kind == 8 && g_party_stop_fix && g_ok && is_guest() && game::mode_id() != modes::kTribe) { // BUG-0890
        g_party_stops_outside++;
        on_party(kind, r);
        return;
    }
    if (!g_ok || !is_guest() || game::mode_id() != modes::kTribe)
        return;
    if (kind >= 4 && kind <= 6) { // BUG-0568: the theme music
        on_theme(kind, r);
        return;
    }
    if (kind == 7 || kind == 8) { // BUG-0646: the fire pit party music
        on_party(kind, r);
        return;
    }
    double now = H->time_seconds();
    if (kind == 11 || kind == 12) { // BUG-0914: a host member took its item in this animation (12: and which, BUG-0971)
        uint8_t n = r.u8();
        for (int i = 0; i < n && r.ok(); i++) {
            uint16_t id = r.u16();
            uint32_t anim = r.u32();
            int item = kind == 12 ? r.u8() : 0;
            if (!r.ok())
                break;
            g_hold_rx++;
            auto it = g_gm.find(id);
            if (!g_mirror_hold_fix || it == g_gm.end())
                continue;
            hold_ev(id, anim ? 'S' : 'E', anim, 0);
            if (!anim) { // the host's member put the item back into the grip: so does a mirror that took it for it
                GMember& g = it->second;
                g.hold_anim = 0;
                g.hold_end_at = now;
                if (g.hold_bound && mirror_ok(g) && has_body(g.c))
                    hold_modifier(g.c, true);
                g.hold_bound = false;
                continue;
            }
            if (now - it->second.hold_end_at < 0.4)
                continue; // (an unreliable start sent before the end, arriving after it)
            it->second.hold_anim = anim;
            it->second.hold_at = now;
            it->second.hold_item = item;
            hold_try(it->second, now);
        }
        return;
    }
    if (kind == 16) { // BUG-1072: the members' other playing tracks and idle (u16 id, u32 anim, f32 t, f32 +0xA0, u16 +0xB0)
        if (!g_phase_tracks_fix)
            return;
        uint8_t n = r.u8();
        int rtt = C.sess ? C.sess->rtt_of(0) : -1;
        double d = rtt >= 0 && rtt < 1000 ? rtt / 2000.0 : 0.05;
        for (int i = 0; i < n && r.ok(); i++) {
            uint16_t id = r.u16();
            uint32_t anim = r.u32();
            float t = r.f32(), a0 = r.f32();
            int b0 = r.u16();
            if (!r.ok())
                break;
            g_tracks_rx++;
            auto it = g_gm.find(id);
            if (it == g_gm.end() || !mirror_ok(it->second) || !std::isfinite(t) || t < 0 || !std::isfinite(a0) ||
                game::is_dead(it->second.c))
                continue;
            uint8_t* tr = nullptr;
            playing_tracks(it->second.c, [&](uint8_t* x, bool) {
                if (!tr && *(uint32_t*)(x + 0xD8) == anim && *(int*)(x + 0xC0) != 3)
                    tr = x;
            });
            if (!tr)
                continue;
            *(float*)(tr + 0xA0) = a0;
            *(int*)(tr + 0xB0) = b0;
            double& tm = *(double*)(tr + 0xA8), want = t + d;
            if (std::fabs(tm - want) > 0.1) {
                tm = want;
                g_tracks_set++;
            }
        }
        return;
    }
    if (kind == 14 || kind == 15) { // BUG-0988: where in its behaviour animation each host member is (15: BUG-1069,
        // in any animation but the locomotion's, with the track's pass setting: u16 id, u32 anim, f32 t, f32 +0xA0, u16 +0xB0)
        if (kind == 15 && !g_phase_any_fix)
            return;
        uint8_t n = r.u8();
        int rtt = C.sess ? C.sess->rtt_of(0) : -1;
        double d = rtt >= 0 && rtt < 1000 ? rtt / 2000.0 : 0.05;
        for (int i = 0; i < n && r.ok(); i++) {
            uint16_t id = r.u16();
            uint32_t anim = r.u32();
            float t = r.f32();
            float a0 = kind == 15 ? r.f32() : 1.0f;
            int b0 = kind == 15 ? r.u16() : 0;
            if (!r.ok())
                break;
            g_phase_rx++;
            auto it = g_gm.find(id);
            if (!g_mirror_phase_fix || it == g_gm.end() || !mirror_ok(it->second) || !std::isfinite(t) || t < 0 ||
                !std::isfinite(a0))
                continue;
            uint8_t* tr = main_track(it->second.c);
            if (!tr || *(uint32_t*)(tr + 0xD8) != anim)
                continue;
            if (kind == 14 && track_loops(tr))
                continue;
            if (kind == 15 && (*(float*)(tr + 0xA0) != a0 || *(int*)(tr + 0xB0) != b0)) {
                // BUG-1069: the host's track of it loops (+0xA0 -1.0) or plays once (1.0) and has made +0xB0 passes;
                // the mirror's start of the same id was made the other way (lab probe: the host's chief in a looping
                // staff gesture for 30 s+, its mirror in single passes that ended and came back; or the mirror looping
                // 8 s after the host's single pass ended): the mirror's track gets the host's
                *(float*)(tr + 0xA0) = a0;
                *(int*)(tr + 0xB0) = b0;
                g_phase_unlooped++;
            }
            double& tm = *(double*)(tr + 0xA8), want = t + d;
            // (BUG-1069: any difference with kind 15: the chief's looping staff gesture ran 30 s+ on the host)
            if (std::fabs(tm - want) > 0.1 && (kind == 15 || std::fabs(tm - want) < 5.0)) {
                g_phase_last_off = tm - want;
                tm = want;
                g_phase_set++;
            }
        }
        return;
    }
    if (kind == 10) { // BUG-0936: what the host's members play now that is no behaviour animation
        uint8_t n = r.u8();
        for (int i = 0; i < n && r.ok(); i++) {
            uint16_t id = r.u16();
            uint32_t anim = r.u32();
            uint8_t how = r.u8();
            if (!r.ok())
                break;
            auto it = g_gm.find(id);
            if (!g_mirror_idle_fix || it == g_gm.end() || !mirror_ok(it->second) || game::is_dead(it->second.c))
                continue;
            GMember& g = it->second;
            uint32_t cur = 0;
            if (now - g.anim_fix_at < 2.0 || now - g.anim_rx_at < 1.5 || !game::drawn_state(g.c, nullptr, &cur) || cur == anim)
                continue;
            // the locomotion's own idle / walk (Creature_ChooseIdleAnim, docs/re/creature.md): started by the animation
            // system's gait, not by the idle refresh, on the host too; never played as a main animation on a mirror
            if (anim == 0x02481DE5u || anim == 0x04866D8Eu || anim == 0x04866DABu || anim == 0x04866DD4u)
                how = 1;
            bool stale = false;
            if (how == 1 && cur != g.relayed_anim) {
                if (!g_stale_anim_fix || cur == 0x02481DE5u || cur == 0x04866D8Eu || cur == 0x04866DABu || cur == 0x04866DD4u)
                    continue; // (its own idle or walk: its locomotion's choice, which may lag the host's by a step)
                stale = true; // BUG-0972: an earlier relayed start that waited behind another animation
            }
            g.anim_fix_at = now;
            hold_ev(id, stale ? 'Z' : 'I', anim, cur); // (tests: the mirror's animation ended for the host's idle / other start)
            if (how == 1) {
                if (stale && a_ClearPending) { // (the waiting starts go too, or the next one comes back the same way)
                    uint8_t* ac = has_body(g.c) ? F<uint8_t*>(g.c, 0xB54) : nullptr;
                    if (ac)
                        thiscall<void>(a_ClearPending, ac);
                    g_stale_cut++;
                }
                game::idle_refresh(g.c, true);
                g_idle_refreshed++;
            } else if (game::play_behaviour_anim(g.c, anim, 0, 1, -1)) {
                g.relayed_anim = anim;
                g_idle_played++;
            }
        }
        return;
    }
    if (kind == 9) { // BUG-0946: the members off their ground on the host
        uint8_t n = r.u8();
        for (int i = 0; i < n && r.ok(); i++) {
            uint16_t id = r.u16();
            float agl = r.f32();
            if (!r.ok())
                break;
            g_air_rx++;
            auto it = g_gm.find(id);
            if (it != g_gm.end() && std::isfinite(agl)) {
                it->second.air_agl = agl;
                it->second.air_at = now;
            }
        }
        return;
    }
    uint8_t n = r.u8();
    for (int i = 0; i < n && r.ok(); i++) {
        uint16_t id = r.u16();
        uint32_t anim = r.u32();
        uint8_t how = 0, a = 1;
        int32_t b = -1;
        if (kind == 2) {
            how = r.u8();
            a = r.u8();
            b = (int32_t)r.u32();
        }
        if (!r.ok())
            break;
        g_anim_relay_rx++;
        if (!g_mirror_anims_fix)
            continue;
        auto it = g_gm.find(id);
        void* c = it == g_gm.end() ? nullptr : it->second.c;
        if (!c || !mirror_ok(it->second) || game::is_dead(c)) // (BUG-0955)
            continue;
        GMember& g = it->second;
        if (kind == 3) { // only when the mirror plays another one, at most every 2 s, not right after a start
            uint32_t cur = 0;
            if (now - g.anim_fix_at < 2.0 || now - g.anim_rx_at < 1.5 || !game::drawn_state(c, nullptr, &cur) || cur == anim)
                continue;
            g.anim_fix_at = now;
            if (game::play_behaviour_anim(c, anim, 0, 1, -1)) {
                g_anim_snap_played++;
                g.relayed_anim = anim; // (BUG-0936)
                hold_try(g, now);      // (BUG-0914)
            }
            continue;
        }
        g.anim_rx_at = now;
        if (g_hold_anim_fix && now - g.hold_play_at < 0.5 && g.relayed_anim == anim) {
            uint32_t cur = 0;
            if (game::drawn_state(c, nullptr, &cur) && cur == anim) {
                // BUG-0968: hold_try started it for the host's hold just now (the start and the relay came together);
                // started again, the hold bound to the first start ended and the item never came back (lab trace:
                // P, T, R at one moment, then no hold for the host's 2.7 s)
                hold_ev(id, 'D', anim, cur);
                continue;
            }
        }
        if (g_hold_restart_fix && g_mirror_hold_fix && g.hold_bound && g.hold_anim_bound == anim && now - g.hold_at < 0.5) {
            uint32_t cur = 0;
            if (game::drawn_state(c, nullptr, &cur) && cur == anim) {
                // BUG-1069: the host's hold just bound to the mirror's running instance (S, T); the relayed restart of
                // that animation (the host's member restarted it with the hold) would end the bound instance and the
                // hold with it until the next resend (lab: S T R, the hand empty 1.1 s). The mirror goes on in it; its
                // moment comes with the phase (kind 14 / 15).
                hold_ev(id, 'D', anim, cur);
                continue;
            }
        }
        bool played = game::play_behaviour_anim(c, anim, how, a, b);
        {
            uint32_t now_cur = 0;
            game::drawn_state(c, nullptr, &now_cur);
            hold_ev(id, played ? 'R' : 'r', anim, now_cur); // (tests: what the mirror plays right after)
        }
        if (played) {
            g_anim_relay_played++;
            g.relayed_anim = anim; // (BUG-0936)
            hold_try(g, now);      // (BUG-0914: the hold came before the animation)
        } else
            g_anim_relay_failed++;
    }
}

// tests (BUG-0759): `coop.tribe setvel <id> <vx> <vy> <vz> <s>` holds a host member's velocity field (cLocomotiveObject
// mVelocity) at that value for s seconds, as the game left the chief's in campaign_tc2 (119.7 m/s while it slept)
struct TestVel {
    net::Vec3 v;
    double until;
};
static std::unordered_map<void*, TestVel> g_test_vel;
static void test_vel_tick(double now)
{
    for (auto it = g_test_vel.begin(); it != g_test_vel.end();) {
        if (now > it->second.until || !game::object_alive(it->first)) {
            it = g_test_vel.erase(it);
            continue;
        }
        auto& f = F<float[3]>(it->first, 0xC0 + 0x1C8);
        f[0] = it->second.v.x; f[1] = it->second.v.y; f[2] = it->second.v.z;
        ++it;
    }
}

// tests (BUG-1082): `coop.tribe hang <id> <m> <s>` holds a host member <m> m over its ground (not grounded, no velocity)
// for s seconds after every physics update (game::test_hang), as the host's game held members in the campaign's raids
// (the airborne node 0x0485FD10 at 5-15 m with speed 0, an NPC village member 114 m up: docs/re/tribe.md#tribe-member-hang)

// BUG-0841 (evidence): members the host's game moved from one tribe to another (none seen: the game adds only new
// citizens to a tribe, docs/re/tribe.md#tribe-member-moves); unowned: into the player tribe with owner 0xFE
static uint32_t g_member_moves, g_member_moves_unowned;
static void host_tick(double now)
{
    test_vel_tick(now);
    if (now - g_last_send < 0.12)
        return;
    g_last_send = now;
    gameover_host_tick(now); // BUG-0960
    baby_tick(now); // BUG-0671
    void* pt = player_tribe();
    if (pt && g_restore_village_orders) {
        founders::Roster saved;
        std::string error;
        if (founders::read(world::current_game_key(), saved) && F<uint32_t>(pt, 0x30) == saved.home().faction &&
            founders::read_outfits(world::current_game_key(), g_outfits, error))
            g_order_roster = saved;
        g_restore_village_orders = false;
    }
    auto tribes = all_tribes();
    std::vector<uint8_t> players;
    for (auto& p : C.sess->players())
        players.push_back(p.id);
    std::sort(players.begin(), players.end());
    if (players != g_split_for && pt) {
        arrival_place_due(now); // BUG-0340: a player arrived or rejoined
        // the players changed: split the player tribe again, in member order
        g_split_for = players;
        g_player_members_seen = 0;
        for (void* c : members(pt)) {
            auto it = g_hm.find(c);
            if (it != g_hm.end())
                it->second.owner = players[g_player_members_seen++ % players.size()];
        }
    }
    std::unordered_set<void*> alive;
    struct Entry {
        uint16_t id;
        uint8_t tribe, owner, age;
        void* c;
        bool body = false; // BUG-0620
    };
    std::vector<Entry> entries;
    const bool village_orders = g_order_roster.guest().faction != 0;
    // BUG-9135: the members of each partner village belong to that seat's player (seat 1's only before)
    std::array<uint8_t, founders::kMaxSeats> seat_player;
    seat_player.fill(0xFE);
    for (int seat = 1; village_orders && seat < (int)founder_seats(); ++seat) seat_player[seat] = player_of_seat(seat);
    std::vector<int> village_seat(std::min<size_t>(tribes.size(), 32), -1);
    for (size_t ti = 0; ti < village_seat.size(); ti++)
        village_seat[ti] = tribes[ti] == pt ? 0 : village_orders ? seat_of_village(tribes[ti], pt) : -1;
    for (size_t ti = 0; ti < tribes.size() && ti < 32; ti++) {
        bool player = tribes[ti] == pt;
        const uint8_t village_owner = player ? 0 : (village_seat[ti] >= 1 ? seat_player[village_seat[ti]] : 0xFE);
        for (void* c : members(tribes[ti])) {
            alive.insert(c);
            auto it = g_hm.find(c);
            // BUG-0951: another citizen the game built at a freed member's address is a new member (a new id, its owner)
            if (it != g_hm.end() && g_kept_refs_fix && it->second.serial && it->second.serial != game::object_serial(c)) {
                g_kept_stale++;
                g_hm_by_id.erase(it->second.id);
                g_hm.erase(it);
                it = g_hm.end();
            }
            if (it == g_hm.end()) {
                // the player tribe is split between the players in turns; others belong to nobody
                uint8_t owner = player && !players.empty() ? players[g_player_members_seen++ % players.size()] : 0xFE;
                auto bf = g_born_for.find(c); // BUG-0671: a member a guest bought is that guest's
                if (bf != g_born_for.end()) {
                    if (player && net::is_player(*C.sess, bf->second))
                        owner = bf->second;
                    g_born_for.erase(bf);
                }
                // BUG-0154: never a live id, never 0
                it = g_hm.emplace(c, HMember{net::alloc_id(g_next_id, g_hm_by_id), owner}).first;
                it->second.serial = game::object_serial(c);
                g_hm_by_id[it->second.id] = c;
            }
            if (it->second.tribe && it->second.tribe != tribes[ti]) { // BUG-0841: a known member in another tribe now
                g_member_moves++;
                if (player && it->second.owner == 0xFE)
                    g_member_moves_unowned++;
            }
            it->second.tribe = tribes[ti];
            it->second.body_since = 0;
            if (village_orders || !player)
                it->second.owner = village_owner;
            entries.push_back({it->second.id, (uint8_t)ti, it->second.owner, F<uint8_t>(c, kAgeOff), c});
        }
    }
    for (auto& [c, hm] : g_hm) { // BUG-0620: the bodies of members that left their list dead
        if (!g_member_body_fix || alive.count(c) || !kept_alive(c, hm.serial, 0x18EB4B7u) || !game::is_dead(c)) // (BUG-0951)
            continue;
        auto ti = std::find(tribes.begin(), tribes.end(), hm.tribe);
        if (ti == tribes.end() || ti - tribes.begin() >= 32)
            continue;
        if (hm.body_since == 0)
            hm.body_since = now;
        if (now - hm.body_since > kBodyMax)
            continue;
        alive.insert(c);
        g_bodies_sent++;
        entries.push_back({hm.id, (uint8_t)(ti - tribes.begin()), hm.owner, F<uint8_t>(c, kAgeOff), c, true});
    }
    for (auto it = g_hm.begin(); it != g_hm.end();) {
        if (!alive.count(it->first)) {
            g_hm_by_id.erase(it->second.id);
            it = g_hm.erase(it);
        } else
            ++it;
    }
    // chunks that fit one packet; every chunk carries the tribe table. A chunk larger than a packet
    // is dropped by the connection: with 24 members per chunk (fixed until 2026-10-23) the first
    // chunk (the player tribe first) never arrived once the planet had 24 citizens, and the guest
    // removed those mirrors at the end of every cycle (play_tribe.py: the guest's tribe emptied)
    g_cycle++;
    size_t nt = std::min<size_t>(tribes.size(), 32);
    struct Food { uint32_t species = 0; double amount = 0; };
    std::vector<Food> food(nt);
    size_t food_bytes = 0;
    if (village_orders) {
        g_seat_food = unknown_food();
        for (size_t i = 0; i < nt; ++i) {
            void* t = tribes[i];
            if (village_seat[i] < 0) continue; // the host's village and every partner village (BUG-9135)
            auto species = tribe_info(t).key.instance;
            if (species && shared::tribe_food(t, food[i].amount)) {
                food[i].species = species;
                food_bytes += 8;
                g_seat_food[village_seat[i]] = (float)food[i].amount;
            }
        }
    }
    const size_t rescue_seats = std::max<size_t>(2, founder_seats()); // two: the TRRV trailer as before
    std::vector<TribeInfo> infos; // BUG-0381
    if (g_npc_tribes_fix)
        for (size_t ti = 0; ti < nt; ti++)
            infos.push_back(tribes[ti] == pt ? TribeInfo{} : tribe_info(tribes[ti]));
    size_t head = 2 + 1 + 1 + 1 + nt * 13 + food_bytes + 1 + kTrailerSize + (infos.empty() ? 0 : 4 + 1 + nt * kTribeInfo);
    if (village_orders) head += tribe_seats::rescue_bytes(rescue_seats);
    if (g_native_chiefs_fix) head += 5 + nt * 2;
    // W4 (BUG-9271): the table on its own when the chunks would carry fewer than 4 members beside it
    const bool apart = g_villages_apart && nt && (g_villages_apart_test || head + 4 * kEntry > net::kMaxPacket - 64);
    if (apart) {
        const size_t per_v = 13 + 8 + (infos.empty() ? 0 : kTribeInfo) + (g_native_chiefs_fix ? 2 : 0);
        const size_t per_part = std::max<size_t>(1, (net::kMaxPacket - 64 - 10) / per_v);
        const size_t parts = (nt + per_part - 1) / per_part;
        for (size_t part = 0; part < parts; part++) {
            const size_t first = part * per_part, count = std::min(nt - first, per_part);
            net::Writer w;
            w.u16(g_cycle);
            w.u8((uint8_t)part);
            w.u8((uint8_t)parts);
            w.u8((uint8_t)nt);
            w.u8((uint8_t)first);
            w.u8((uint8_t)count);
            w.u8((uint8_t)((infos.empty() ? 0 : 1) | (g_native_chiefs_fix ? 2 : 0)));
            for (size_t ti = first; ti < first + count; ti++) {
                net::Vec3 p = tribe_pos(tribes[ti]);
                w.f32(p.x); w.f32(p.y); w.f32(p.z);
                const bool home = tribes[ti] == pt;
                w.u8((home ? 1 : 0) | (food[ti].species ? 2 : 0) | (home && village_orders ? 4 : 0));
                if (food[ti].species) {
                    w.u32(food[ti].species);
                    w.f32((float)food[ti].amount);
                }
            }
            if (!infos.empty())
                for (size_t ti = first; ti < first + count; ti++) {
                    w.u32(infos[ti].key.instance); w.u32(infos[ti].key.type); w.u32(infos[ti].key.group);
                    w.u8(infos[ti].arch);
                }
            if (g_native_chiefs_fix)
                for (size_t ti = first; ti < first + count; ti++) {
                    void* chief = F<void*>(tribes[ti], kNativeLeaderOff);
                    auto found = g_hm.find(chief);
                    w.u16(found != g_hm.end() && F<void*>(chief, kOwnerTribeOff) == tribes[ti] ? found->second.id : 0);
                }
            C.sess->send_unreliable_to_guests(net::MSG_TRIBE_VILLAGES, w);
            g_vt_sent++;
        }
        head = 2 + 1 + 1 + 1 + 1 + kTrailerSize;
        if (village_orders) head += tribe_seats::rescue_bytes(rescue_seats);
    }
    // 2026-11-18 review: every chunk carries the whole village table, so about 21 villages (16 players and 5 native
    // tribes) are what one packet takes. Above that the subtraction wrapped (one oversized chunk, dropped by the
    // connection: no Tribe state at all) and the u8 chunk count wrapped past 255. Said once; the table needs its own
    // message before a Tribe planet takes more players (docs/13-alpha-review-2026-11-18.md W4).
    const size_t budget = net::kMaxPacket - 64;
    static bool s_said_villages = false;
    if (head + kEntry > budget) {
        if (!s_said_villages)
            H->log(M, SK_ERROR, "tribe state: %zu villages do not fit one packet (%zu of %zu bytes before any member): "
                   "NOT SENT; a Tribe planet takes about 21 villages today", nt, head, budget);
        s_said_villages = true;
        return;
    }
    size_t per = std::max<size_t>(1, (budget - head) / kEntry);
    size_t chunks = std::max<size_t>(1, (entries.size() + per - 1) / per);
    if (chunks > 255) { // (the count is a byte)
        if (!s_said_villages)
            H->log(M, SK_ERROR, "tribe state: %zu members in %zu chunks of %zu: only the first 255 chunks are sent",
                   entries.size(), chunks, per);
        s_said_villages = true;
        chunks = 255;
    }
    for (size_t k = 0; k < chunks; k++) {
        net::Writer w;
        w.u16(g_cycle);
        w.u8((uint8_t)k);
        w.u8((uint8_t)chunks);
        w.u8(apart ? kVillagesApart : (uint8_t)std::min<size_t>(tribes.size(), 32));
        for (size_t ti = 0; !apart && ti < tribes.size() && ti < 32; ti++) {
            net::Vec3 p = tribe_pos(tribes[ti]);
            w.f32(p.x); w.f32(p.y); w.f32(p.z);
            bool home = tribes[ti] == pt;
            w.u8((home ? 1 : 0) | (food[ti].species ? 2 : 0) | (home && village_orders ? 4 : 0));
            if (food[ti].species) {
                w.u32(food[ti].species);
                w.f32((float)food[ti].amount);
            }
        }
        size_t from = k * per, to = std::min(entries.size(), from + per);
        w.u8((uint8_t)(to - from));
        for (size_t i = from; i < to; i++) {
            const Entry& e = entries[i];
            net::Vec3 p = game::position(e.c), v = game::velocity(e.c);
            net::Quat q = game::orientation(e.c);
            w.u16(e.id); w.u8(e.tribe); w.u8(e.owner); w.u8((uint8_t)(e.age | (e.body ? kBodyBit : 0)));
            w.f32(p.x); w.f32(p.y); w.f32(p.z);
            w.f32(v.x); w.f32(v.y); w.f32(v.z);
            w.f32(q.x); w.f32(q.y); w.f32(q.z); w.f32(q.w);
            w.f32(e.body ? 0.f : game::health(e.c)); // (a body: dead, BUG-0620)
        }
        w.u32(kStateTrailer); // BUG-0365: the host's clock (guests before 0.7.3.4 stop reading before it)
        w.u32((uint32_t)(now * 1000.0));
        if (!infos.empty() && !apart) { // BUG-0381: after the trailer (guests before it stop reading at the trailer)
            w.u32(kTribeInfoTag);
            w.u8((uint8_t)infos.size());
            for (auto& i : infos) {
                w.u32(i.key.instance); w.u32(i.key.type); w.u32(i.key.group);
                w.u8(i.arch);
            }
        }
        if (g_native_chiefs_fix && !apart) {
            w.u32(kNativeChiefsTag);
            w.u8((uint8_t)nt);
            for (size_t ti = 0; ti < nt; ++ti) {
                void* chief = F<void*>(tribes[ti], kNativeLeaderOff);
                auto found = g_hm.find(chief);
                w.u16(found != g_hm.end() && F<void*>(chief, kOwnerTribeOff) == tribes[ti] ? found->second.id : 0);
            }
        }
        if (village_orders) {
            // by founder seat: TRRV for two seats (as before), TRRS for 3+ (BUG-9135, tribe_seats.h)
            tribe_seats::Rescues rescues{};
            for (size_t seat = 0; seat < rescue_seats && seat < rescues.size(); ++seat) {
                const auto& rescue = g_founder_rescues[seat];
                rescues[seat] = {rescue.until > 0 ? rescue.member : (uint16_t)0, // BUG-9118: up to 30 s
                                 (uint16_t)std::clamp(std::ceil((rescue.until - now) * 10), 0.0, (double)tribe_seats::kMaxRescueTenths)};
            }
            tribe_seats::write_rescues(w, rescues, rescue_seats);
        }
        for (auto& p : C.sess->players())
            if (p.id != 0)
                for (auto& i : infos) // the host's own creation among them: its records first (creations.h)
                    if (i.key.instance)
                        creations::host_species_out(p.id, {i.key.instance, i.key.type, i.key.group});
        C.sess->send_unreliable_to_guests(net::MSG_TRIBE_STATE, w); // 6I A: the galaxy's copies when it can
    }
    send_member_anims(now); // BUG-0569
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
static uint32_t g_fruit_orders_moved;
static constexpr uint32_t kFruitNoun = 0x2C9CC91;
static void* fruit_instead(const net::Vec3& pos)
{
    void* best = nullptr;
    float bd = 12.f;
    for_each_tree([&](void* t, const net::Vec3& p) {
        float d = net::dist(p, pos);
        if (d < bd && F<uint64_t>(t, 0x48) != 0) {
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
static bool g_cmd_listed_fix = true;
COOP_FIX("tribe.cmd_listed", "BUG-1053", g_cmd_listed_fix,
         "tribe: the host never runs a guest's order on a member or target its game removed since the last table cycle");
static uint32_t g_cmd_gone;
// host: c of g_hm is the member the table made it for and in the game's list now
static bool hm_live(void* c)
{
    auto it = c ? g_hm.find(c) : g_hm.end();
    if (it == g_hm.end())
        return false;
    if (!g_cmd_listed_fix || game::alive(game::LiveRef{c, it->second.serial, 0x18EB4B7u})) // (kCitizenNoun)
        return true;
    g_cmd_gone++;
    return false;
}

static void* resolve_target(const Target& t)
{
    if (t.kind == 1) {
        auto it = g_hm_by_id.find(t.id);
        if (it == g_hm_by_id.end())
            return nullptr;
        return !g_cmd_listed_fix || hm_live(it->second) ? it->second : nullptr; // (BUG-1053)
    }
    if (t.kind == 2 && t.noun)
        return game::find_object(t.noun, t.pos, 8.f);
    if (t.kind == 3)
        return find_tree(t.pos, 1.f);
    return nullptr;
}

static bool gift_cost(int& cost)
{
    uintptr_t tuning = H->sym("SporeCoop::TribeTuning_ptr");
    uintptr_t fallback = H->sym("SporeCoop::TribeGiftCost_default");
    uintptr_t get = H->sym("App::Property::GetFloat");
    if (!tuning || !fallback || !get) return false;
    float value = *(const float*)fallback;
    if (void* list = *(void**)tuning) skg::cdecl_call<bool>(get, list, 0xFD444753u, &value);
    if (!std::isfinite(value) || value < 1 || value > 1000000) return false;
    cost = (int)value;
    return true;
}

// host: members of `from` change hands (a gift); owners travel with the snapshots
static void give_on_host(uint8_t from, uint8_t to, const std::vector<uint16_t>& ids)
{
    if (g_order_roster.guest().faction) return;
    void* pt = player_tribe();
    int n = 0;
    for (uint16_t id : ids) {
        auto it = g_hm_by_id.find(id);
        auto hm = it == g_hm_by_id.end() ? g_hm.end() : g_hm.find(it->second);
        if (hm == g_hm.end() || hm->second.owner != from || (g_cmd_listed_fix && !hm_live(hm->first)) || // (BUG-1053)
            F<void*>(hm->first, kOwnerTribeOff) != pt)
            continue;
        hm->second.owner = to;
        n++;
    }
    g_gifts += n;
    if (n && C.notice)
        C.notice(C.sess->name_of(from) + " gave " + std::to_string(n) + (n == 1 ? " tribe member to " : " tribe members to ") +
                 C.sess->name_of(to));
}

// ---- BUG-9154: the party's food (owner decision 2P) ----
// A quarter of every delivery into a present player's village goes to the other present players' villages, split
// evenly, each at least 1 food (party_food.h); the gatherer keeps three quarters. The host sees deliveries as rises of a
// founder village's native food store (its own villagers' gathering, hunting, fishing, raids), checked 4 times a
// second against a baseline the mod's own changes move with them (shares, gifts, purchases charge on their own and
// read as a fall). A gift with the game's own Gift (social stance, right-click a party member's village) moves the
// game's gift price from the giver's village to theirs at once, both told. `coop.fix tribe.food_share off`: as before
// (no share; gifts to party villages refused).
COOP_FIX("tribe.food_share", "BUG-9154", g_food_share,
         "tribe: a quarter of each delivery split among the partners (at least 1 each), food gifts between party villages");
static std::array<void*, founders::kMaxSeats> g_share_village{};
static std::array<double, founders::kMaxSeats> g_share_base{};
static uint32_t g_share_world, g_shares, g_party_gifts;
static double g_share_given, g_share_created;
static bool intact_village(void* t);
static bool tell_buyer(uint8_t from, const char* reason);
static void notice_to(uint8_t player, const std::string& text)
{
    if (player == 0) { notify::show(text, "info"); return; } // the host only (C.notice goes to every player)
    if (player >= 0xFE || !net::is_player(*C.sess, player)) return;
    net::Writer w;
    w.str8(text);
    C.sess->send_reliable_to(player, net::MSG_NOTICE, w);
}
static void share_moved(void* village, double delta) // a change of ours: not a delivery
{
    for (size_t seat = 0; seat < g_share_village.size(); ++seat)
        if (g_share_village[seat] == village) g_share_base[seat] += delta;
}
static void food_share_tick(double now)
{
    static double at;
    if (now - at < 0.25) return;
    at = now;
    const size_t seats = founder_seats();
    if (!g_food_share || seats < 2) return;
    if (g_share_world != modes::current_world()) {
        g_share_world = modes::current_world();
        g_share_village.fill(nullptr);
    }
    std::array<double, founders::kMaxSeats> food{};
    std::vector<int> here;
    for (size_t seat = 0; seat < seats && seat < food.size(); ++seat) {
        void* v = founder_village((int)seat);
        double f = 0;
        if (!v || !intact_village(v) || player_of_seat((int)seat) >= 0xFE || !shared::tribe_food(v, f)) {
            g_share_village[seat] = nullptr;
            continue;
        }
        if (g_share_village[seat] != v) { // a village new to the share: its food so far is not a delivery
            g_share_village[seat] = v;
            g_share_base[seat] = f;
            continue;
        }
        food[seat] = f;
        here.push_back((int)seat);
    }
    for (int seat : here) {
        const double gathered = food[seat] - g_share_base[seat];
        if (gathered < party_food::kDelivery) {
            if (gathered < 0) g_share_base[seat] = food[seat]; // eaten or spent
            continue;
        }
        int partners = 0; // BUG-9281: the gatherer's own party's villages only
        for (int p : here)
            if (p != seat && food_partners(seat, p)) ++partners;
        const auto s = party_food::split(gathered, partners);
        if (partners <= 0 || s.each <= 0) { g_share_base[seat] = food[seat]; continue; }
        food[seat] = g_share_base[seat] + s.keep;
        shared::mirror_village_food(g_share_village[seat], food[seat]);
        g_share_base[seat] = food[seat];
        for (int p : here) if (p != seat && food_partners(seat, p)) {
            food[p] += s.each;
            shared::mirror_village_food(g_share_village[p], food[p]);
            g_share_base[p] += s.each;
        }
        ++g_shares;
        g_share_given += s.each * partners;
        g_share_created += party_food::created(gathered, partners);
    }
}
// a gift of food from seat `from_seat`'s village to seat `to_seat`'s (asked by player `from`)
static bool party_gift(uint8_t from, int from_seat, int to_seat)
{
    void* giver = founder_village(from_seat);
    void* to = founder_village(to_seat);
    int price = 0;
    double gf = 0, tf = 0;
    if (!giver || !to || giver == to || !gift_cost(price) || !shared::tribe_food(giver, gf) || !shared::tribe_food(to, tf))
        return from ? tell_buyer(from, "That gift could not be given just now.") : false;
    if (!food_partners(from_seat, to_seat)) { // BUG-9281: another party's village takes the game's own gift instead
        if (from) return tell_buyer(from, "That village is not your party's.");
        return false;
    }
    if (!party_food::can_gift(gf, price)) {
        const std::string text = "Your village needs " + std::to_string(price) + " food for a gift.";
        if (from) return tell_buyer(from, text.c_str());
        notice_to(0, text);
        return false;
    }
    shared::mirror_village_food(giver, gf - price);
    shared::mirror_village_food(to, tf + price);
    share_moved(giver, -price);
    share_moved(to, price);
    ++g_party_gifts;
    ++g_cmds_done;
    const uint8_t to_player = player_of_seat(to_seat);
    const std::string giver_name = C.sess->name_of(from);
    notice_to(to_player, giver_name + " gave your village " + std::to_string(price) + " food.");
    notice_to(from, "You gave " + (to_player < 0xFE ? C.sess->name_of(to_player) : std::string("your partner")) +
                        "'s village " + std::to_string(price) + " food.");
    H->log(M, SK_INFO, "tribe: party gift of %d food, seat %d -> seat %d (BUG-9154)", price, from_seat, to_seat);
    return true;
}

// BUG-0671: "a member the guest buys is made in the guest's game only and removed again". A click on the own hut
// (food 10, the game's own price) makes a baby some seconds later: the stage's message 0x63BBC42 (from data, no code
// sends it) reaches SporeCoop::TribeStage_BabyBorn (0xCD74A0), which spawns the member (cTribe vt 0x98), plays its cry and
// fills the HUD. A guest's game makes a baby of its own there, which the mirror reconcile removes (the host never has
// it). The host got one only because the world effects relay (effects.other_stages) replays the guest's hut effect in
// the host's game, whose message makes the host's baby too (lab: with the relay off the guest paid 10 food and the host
// had no new member, 20261107-104533); its owner was the next in the turn split, not the buyer.
// With tribe.guest_baby a guest's game makes no baby of its own while it mirrors the host's tribe: it sends the place
// (MSG_TRIBE_CMD kind CMD_BABY) and the host's game makes the member, the buyer's, and the guest gets its mirror. The
// host takes a baby its own game makes within kBabyPair s at that place (the relayed effect's) as that one instead of a
// second, and makes it itself (the same function) when none comes. The food was paid in the guest's game (the shared
// food). `coop.fix tribe.guest_baby off`: the guest's game makes its own baby (0.7.9).
static bool g_guest_baby_fix = true;
COOP_FIX("tribe.guest_baby", "BUG-0671", g_guest_baby_fix, "tribe: a tribe member the guest buys at its hut is born in the host's game and is the guest's");
static constexpr double kBabyPair = 4.0;
static constexpr float kBabyNear = 6.0f;
struct BabyAsk {
    uint8_t from;
    net::Vec3 pos;
    double t;
};
struct BabyMade {
    void* c;
    net::Vec3 pos;
    double t;
    uint32_t serial = 0; // BUG-0951
    uint8_t buyer = 0xFF; // BUG-0824: the guest whose relayed purchase it is (0xFF: not known)
};
static std::vector<BabyAsk> g_baby_asks;   // host: guests' babies its game did not make yet
static std::vector<BabyMade> g_baby_made;  // host: babies its own game made lately that no guest claimed
static uint32_t g_babies_sent, g_babies_made, g_babies_paired, g_babies_local;
static uintptr_t g_baby_from; // the last caller (tests: which path made it)
static bool baby_near(const net::Vec3& a, const net::Vec3& b)
{
    float dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
    return dx * dx + dy * dy + dz * dz < kBabyNear * kBabyNear;
}
static void baby_give(void* c, uint8_t from)
{
    auto it = g_hm.find(c);
    if (it != g_hm.end())
        it->second.owner = from;
    else
        g_born_for[c] = from;
}
// host: the new members of the player tribe that one call of the game's function made
static std::vector<void*> baby_call(void* stage, const net::Vec3& p)
{
    std::vector<void*> out;
    void* pt = player_tribe();
    auto before = pt ? members(pt) : std::vector<void*>{};
    o_BabyBorn(stage, p.x, p.y, p.z);
    if (pt)
        for (void* c : members(pt))
            if (std::find(before.begin(), before.end(), c) == before.end())
                out.push_back(c);
    return out;
}
// BUG-0824: "a member the host buys is given to the guest". Every game makes a baby for every purchase: the hut
// effect 0xDB6F2233 a click on the own hut starts here is relayed to the partners (effects.other_stages), and its data
// sends the stage's message 0x63BBC42 5.2 s later in each game that plays it (lab 20261112-084158: 5.16-5.20 s after
// the start, the own and the relayed one alike). Before, the host took any baby its game made within 4 s of a guest's
// ask (CMD_BABY) as that guest's, its own purchase too, and a guest asked for a baby for the host's relayed effect as if
// it were its own purchase: every member the host bought went to the guest (lab 20261112-083858). Now each game notes
// whose hut effect started (effects' observer: its own or the player that relayed it) and gives a baby of the message
// the oldest such purchase: the host's own is the host's, a guest's relayed one is that guest's (and pairs only with
// that guest's ask), and a guest asks only for its own. A baby without a noted purchase goes the old way.
// `coop.fix tribe.baby_pair off`: the 0.7.12 pairing.
static bool g_baby_pair_fix = true;
COOP_FIX("tribe.baby_pair", "BUG-0824", g_baby_pair_fix, "tribe: a member a player buys at the hut is that player's, the host's own purchase too; a guest asks only for its own");
static constexpr uint32_t kHutBuyFx = 0xDB6F2233u; // the effect a click on the own hut starts (lab 20261112-084158)
static constexpr double kBuyKeep = 12.0;           // the baby comes 5.2 s after the effect
static constexpr float kBuyNear = 25.0f;           // the baby is born ~10 m from the effect's place
struct Buy {
    uint8_t from;
    net::Vec3 pos;
    double t;
    void* fx; // only to tell a second report of the same effect (never used as an object)
};
static std::vector<Buy> g_buys; // the purchases (hut effects) of this world whose baby did not come yet, oldest first
static uint32_t g_buys_seen, g_buys_own, g_buys_other, g_buys_none;
static void on_world_effect_start(uint8_t from, uint32_t id, void* fx, const net::Vec3& pos)
{
    if (id != kHutBuyFx || !g_ok || game::mode_id() != modes::kTribe)
        return;
    double now = H->time_seconds();
    g_buys.erase(std::remove_if(g_buys.begin(), g_buys.end(), [&](const Buy& b) { return now - b.t > kBuyKeep; }), g_buys.end());
    for (auto& b : g_buys)
        if (b.fx == fx && now - b.t < 1.0) // the same effect reported by a second creator hook (lab 20261112-084503)
            return;
    if (g_buys.size() >= 16)
        g_buys.erase(g_buys.begin());
    g_buys.push_back({from, pos, now, fx});
    g_buys_seen++;
}
// the purchase a baby born at p belongs to (the oldest one near), taken from the list; false: none noted
static bool take_buy(const net::Vec3& p, uint8_t* from)
{
    double now = H->time_seconds();
    for (auto it = g_buys.begin(); it != g_buys.end(); ++it) {
        float dx = it->pos.x - p.x, dy = it->pos.y - p.y, dz = it->pos.z - p.z;
        if (now - it->t <= kBuyKeep && dx * dx + dy * dy + dz * dz < kBuyNear * kBuyNear) {
            *from = it->from;
            g_buys.erase(it);
            return true;
        }
    }
    return false;
}
static std::string g_baby_last; // tests: how the last baby went
static void SK_THISCALL h_BabyBorn(void* stage, float x, float y, float z)
{
    g_baby_from = (uintptr_t)__builtin_return_address(0);
    static uintptr_t a_msg_ret = H->sym("SporeCoop::TribeStage_BabyBornMsg_Ret");
    // BUG-0824: whose purchase this baby is (only a baby of the hut's message; the stage's first baby is nobody's)
    uint8_t buyer = 0xFF;
    bool bought = g_ok && g_baby_pair_fix && g_guest_baby_fix && a_msg_ret && g_baby_from == a_msg_ret && C.sess &&
                  take_buy(net::Vec3{x, y, z}, &buyer);
    if (g_baby_pair_fix && g_ok && a_msg_ret && g_baby_from == a_msg_ret && !bought)
        g_buys_none++;
    {
        char b[96];
        snprintf(b, sizeof b, "at (%.1f %.1f %.1f) buyer=%d", x, y, z, bought ? (int)buyer : -1);
        g_baby_last = b;
    }
    bool on = g_ok && g_guest_baby_fix && game::mode_id() == modes::kTribe && stage;
    if (on && is_guest() && !local_play() && !g_gm.empty()) {
        if (bought && buyer != C.sess->my_id()) { // BUG-0824: another player's purchase: the host makes it
            g_buys_other++;
            return;
        }
        net::Writer w;
        w.u8(CMD_BABY); w.u8(0); w.u32(0);
        write_target(w, Target{});
        w.f32(x); w.f32(y); w.f32(z);
        C.sess->send_reliable_to(0, net::MSG_TRIBE_CMD, w);
        g_babies_sent++;
        g_cmds_sent++;
        return;
    }
    g_babies_local++;
    if (!(on && is_host())) {
        o_BabyBorn(stage, x, y, z);
        return;
    }
    net::Vec3 p{x, y, z};
    double now = H->time_seconds();
    if (bought && buyer == C.sess->my_id()) { // BUG-0824: the host's own purchase is the host's
        for (void* c : baby_call(stage, p))
            baby_give(c, buyer);
        g_buys_own++;
        return;
    }
    if (bought) { // BUG-0824: the relayed effect of guest `buyer`: its member; its ask (before or after) pairs with it
        g_buys_other++;
        for (void* c : baby_call(stage, p)) {
            baby_give(c, buyer);
            auto a = std::find_if(g_baby_asks.begin(), g_baby_asks.end(), [&](const BabyAsk& k) { return k.from == buyer; });
            if (a != g_baby_asks.end()) {
                g_baby_asks.erase(a);
                g_babies_paired++;
            } else
                g_baby_made.push_back({c, p, now, game::object_serial(c), buyer});
        }
        return;
    }
    for (void* c : baby_call(stage, p)) {
        auto a = std::find_if(g_baby_asks.begin(), g_baby_asks.end(), [&](const BabyAsk& k) { return baby_near(k.pos, p); });
        if (a != g_baby_asks.end()) { // the guest's baby, made here by its relayed effect
            baby_give(c, a->from);
            g_baby_asks.erase(a);
            g_babies_paired++;
        } else {
            g_baby_made.push_back({c, p, now, game::object_serial(c)});
        }
    }
}
static void baby_on_host(uint8_t from, const net::Vec3& pos)
{
    if (!o_BabyBorn || !std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z) || std::fabs(pos.x) > 1e6 ||
        std::fabs(pos.y) > 1e6 || std::fabs(pos.z) > 1e6 || g_baby_asks.size() >= 16) {
        g_cmds_rejected++;
        return;
    }
    auto m = std::find_if(g_baby_made.begin(), g_baby_made.end(), [&](const BabyMade& k) {
        return g_baby_pair_fix && k.buyer != 0xFF ? k.buyer == from : baby_near(k.pos, pos); // BUG-0824: only that guest's own purchase
    });
    if (m != g_baby_made.end()) { // the host's game made it already (the relayed effect came first)
        if (kept_alive(m->c, m->serial, 0x18EB4B7u)) // (BUG-0951; kCitizenNoun)
            baby_give(m->c, from);
        g_baby_made.erase(m);
        g_babies_paired++;
        return;
    }
    g_baby_asks.push_back({from, pos, H->time_seconds()});
}
static void baby_tick(double now)
{
    g_baby_made.erase(std::remove_if(g_baby_made.begin(), g_baby_made.end(), [&](const BabyMade& k) { return now - k.t > kBabyPair; }),
                      g_baby_made.end());
    for (size_t i = 0; i < g_baby_asks.size();) {
        if (now - g_baby_asks[i].t < kBabyPair) {
            i++;
            continue;
        }
        BabyAsk k = g_baby_asks[i];
        g_baby_asks.erase(g_baby_asks.begin() + i);
        static uintptr_t a_Stage = H->sym("SporeCoop::cTribeUI_Get");
        void* stage = a_Stage ? skg::cdecl_call<void*>(a_Stage) : nullptr;
        if (!stage || !player_tribe() || !net::is_player(*C.sess, k.from))
            continue;
        for (void* c : baby_call(stage, k.pos)) { // none came: the host's game makes it (null at the cap: none)
            baby_give(c, k.from);
            g_babies_made++;
        }
    }
}
static void baby_forget()
{
    g_buys.clear(); // BUG-0824
    g_born_for.clear();
    g_baby_asks.clear();
    g_baby_made.clear();
}

static void conquer_on_host(uint8_t from, const net::Vec3& p); // BUG-0879 (below)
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
static uint32_t g_guest_missions;
// the village (cTribe) of an order's target: the tribe itself, a hut (+0x230), a tool (+0x1F8), a member (+0x1014)
static void* target_village(void* o)
{
    if (!o || !game::object_alive(o))
        return nullptr;
    uint32_t noun = game::noun_id(o);
    void* t = noun == kTribeNoun        ? o
              : noun == 0x1E4DAAEu      ? F<void*>(o, 0x230)       // cTribeHut (docs/re/tribe.md "Raids on buildings")
              : noun == 0x18C8F0Cu      ? F<void*>(o, 0x1F8)       // cTribeTool
              : noun == 0x18EB4B7u      ? F<void*>(o, kOwnerTribeOff) // cCreatureCitizen
                                        : nullptr;
    if (!t || t == player_tribe())
        return nullptr;
    auto ts = all_tribes();
    return std::find(ts.begin(), ts.end(), t) != ts.end() ? t : nullptr;
}

constexpr uint8_t CMD_CHIEF_POWER = 16; // BUG-9306 (a number apart from the CMD_ enum's, which other kinds extend)
constexpr int kChiefPowerAction = 22;   // CitizenAction 22: a chief's stage power (ModAPI leaves it unnamed)
constexpr uint32_t kChiefPowerFirst = 0x34, kChiefPowerLast = 0x39; // ability types of a leader's six powers
static uint32_t g_powers_sent, g_powers_run, g_powers_refused;
static std::string g_power_last; // the last power command, as the host or the guest saw it (coop.tribe powers)
static const char* g_reject_why = nullptr; // BUG-9303: the reason of the current refusal, where a check names one
static uint32_t g_rejects_logged, g_rejects_quiet;
static void* g_village_chief[founders::kMaxSeats]; // BUG-9303 (host): seat -> its village's native chief (chiefs_tick)
static uint8_t g_village_chief_owner[founders::kMaxSeats];

// a citizen's ability `idx` (vt 0xB0 count, vt 0xB4 GetAbility; null past the list)
static uint8_t* citizen_ability(void* c, int idx)
{
    if (!is_citizen(c) || idx < 0 || idx >= vcall<int>(c, 0xB0 / 4))
        return nullptr;
    uint8_t* ab = vcall<uint8_t*>(c, 0xB4 / 4, idx);
    return ab && !IsBadReadPtr(ab, 0x140) ? ab : nullptr;
}
static int citizen_ability_index(void* c, uint32_t type)
{
    const int n = is_citizen(c) ? vcall<int>(c, 0xB0 / 4) : 0;
    for (int i = 0; i < n && i < 64; i++)
        if (uint8_t* ab = citizen_ability(c, i); ab && F<uint32_t>(ab, 8) == type)
            return i;
    return -1;
}
// the ability's recharge as the bar's status reads it (0xD1E8D0): the slot's ready float (+0xC28 [idx * 16 + 4]) under
// 1 and the ability's bit in +0xBF8 set
static bool chief_power_recharging(void* c, int idx)
{
    uint8_t* slots = F<uint8_t*>(c, 0xC28);
    if (idx < 0 || idx >= 0x58 || !slots || IsBadReadPtr(slots + idx * 16, 8)) return false;
    return F<float>(slots + idx * 16, 4) != 1.0f && (F<uint32_t>(c, 0xBF8 + (idx >> 5) * 4) & (1u << (idx & 31))) != 0;
}
// BUG-9306 (live 2026-11-21): what a power did on the chief that ran it, logged 0.5 s, 2 s and 8 s after the press (host:
// a partner's power and the host's own, to compare): the action record and behaviour node (ai_line), the power's
// recharge (+0xC28 [idx * 16 + 4] progress, 1 = ready; +0xBF8 bit), the "ability in use" word +0xE8C (the recharge
// start 0xC19800 does nothing unless it is -1) and the energy +0xE58 against the power's cost (ability +0x104)
struct PowerWatch {
    void* chief;
    uint32_t serial, type;
    int idx, step;
    double t0;
    uint8_t from;
};
static std::vector<PowerWatch> g_power_watch;
static std::string power_state(void* c, int idx)
{
    uint8_t* slots = F<uint8_t*>(c, 0xC28);
    uint8_t* ab = citizen_ability(c, idx);
    const float progress = slots && idx >= 0 && !IsBadReadPtr(slots + idx * 16, 8) ? F<float>(slots + idx * 16, 4) : -1.f;
    const bool bit = idx >= 0 && idx < 0x58 && (F<uint32_t>(c, 0xBF8 + (idx >> 5) * 4) & (1u << (idx & 31)));
    char b[200];
    snprintf(b, sizeof b, "progress=%.2f bit=%d in_use=%d energy=%.1f cost=%.1f ", progress, (int)bit, F<int>(c, 0xE8C),
             F<float>(c, 0xE58), ab ? F<float>(ab, 0x104) : -1.f);
    return b + ai_line(c);
}
static void power_watch(void* chief, uint32_t type, int idx, uint8_t from)
{
    if (g_power_watch.size() < 8)
        g_power_watch.push_back({chief, game::object_serial(chief), type, idx, 0, H->time_seconds(), from});
}
static void power_watch_tick(double now)
{
    static const double at[3] = {0.5, 2.0, 8.0};
    for (size_t i = 0; i < g_power_watch.size();) {
        PowerWatch& w = g_power_watch[i];
        if (!kept_alive(w.chief, w.serial, 0)) {
            g_power_watch.erase(g_power_watch.begin() + i);
            continue;
        }
        if (now - w.t0 >= at[w.step]) {
            H->log(M, SK_INFO, "tribe: power 0x%X of %s's chief %p after %.1f s: %s (BUG-9306)", w.type,
                   C.sess->name_of(w.from).c_str(), w.chief, now - w.t0, power_state(w.chief, w.idx).c_str());
            if (++w.step >= 3) {
                g_power_watch.erase(g_power_watch.begin() + i);
                continue;
            }
        }
        ++i;
    }
}

// decision 7Q A ("Own powers", BUG-9306): a partner's chief powers follow the stage cards its own play earned (cards.h),
// not the host's history wsync gives every guest. Guest: the bar's unlock words (player properties 0x5FF7BAF /
// 0x5FF7BB6, which 0xD1F400 reads once both exist) are written from the own cards (the shared ones for a stage without
// a record). Host: a partner's power is refused when its own cards did not earn it (no record: as before, any power).
// `coop.fix tribe.partner_cards off`: the shared (host's) cards decide on both games.
static bool g_partner_cards_fix = true;
COOP_FIX("tribe.partner_cards", "BUG-9306", g_partner_cards_fix,
         "tribe: a partner's chief powers follow its own earlier-stage cards (7Q A), not the host's");
static uint32_t g_own_bits_applied = 0xFFFFFFFFu; // guest: the unlock word last written from the own cards
static void partner_cards_guest_tick()
{
    if (!g_partner_cards_fix || !is_guest() || local_play() || game::mode_id() != modes::kTribe) return;
    const cards::Own o = cards::own();
    if (!(o.mask & 3)) return; // no own cell / creature card: the shared ones stand
    static uintptr_t set_prop = H->sym("SporeCoop::Player_SetProperty");
    void* nm = game::noun_manager();
    void* player = nm ? F<void*>(nm, 0x74) : nullptr;
    uint32_t eff[cards::kStages];
    cards::effective(o, eff);
    const uint32_t bits = cards::tribe_power_bits(eff);
    if (!set_prop || !player || bits == g_own_bits_applied) return;
    thiscall<void>(set_prop, player, 0x5FF7BAFu, (int)bits);
    thiscall<void>(set_prop, player, 0x5FF7BB6u, 0);
    g_own_bits_applied = bits;
    H->log(M, SK_INFO, "tribe: this game's chief powers follow its own cards: cell %08X creature %08X -> unlock word %08X (7Q A)",
           eff[0], eff[1], bits);
}

// BUG-9366: the HUD's ability bar (SporeCoop::AbilityBar_ptr) holds ability indices of the avatar it was built for
// (SporeCoop::AbilityBar_Rebuild, at the HUD's start: in Tribe the player tribe's chief). A guest's player tribe becomes
// its own village after that, with a chief of its own creature: another ability list (the host's chief had power 0x34
// at index 8, the guest's own at 7), and the bar's two power buttons then named the abilities one index on (Refreshing
// Storm for Traps): powers the player has not earned, "Play the Creature Stage to discover how unlock this ability!",
// while the powers it has earned had no button (seen 2026-11-24, a party's crossing into Tribe on a galaxy planet). On:
// the bar is built again whenever the player tribe's chief or the place of its powers in its list changes. Off: the
// bar of the HUD's start (69-dev).
static bool g_power_bar_fix = true;
COOP_FIX("tribe.power_bar", "BUG-9366", g_power_bar_fix,
         "tribe: the chief's power buttons are built again when the player tribe's chief changes (a guest's own village)");
static void* g_tbar_chief;
static int g_tbar_index = -2, g_tbar_count = -1;
static bool g_tbar_queued;
static unsigned g_tbar_rebuilds;
static void power_bar_task(void*)
{
    g_tbar_queued = false;
    static uintptr_t rebuild = H->sym("SporeCoop::AbilityBar_Rebuild"), ptr = H->sym("SporeCoop::AbilityBar_ptr");
    if (!rebuild || !ptr || game::mode_id() != modes::kTribe) return;
    uint8_t* bar = *(uint8_t**)ptr;
    if (!bar || !skg::readable(bar, 0xD8)) return;
    skg::cdecl_call<void>(rebuild);
    g_tbar_rebuilds++;
    H->log(M, SK_INFO, "tribe: the power bar is built again for chief %p (its powers from ability %d of %d, BUG-9366)",
           g_tbar_chief, g_tbar_index, g_tbar_count);
}
static void power_bar_tick()
{
    if (game::mode_id() != modes::kTribe) {
        g_tbar_chief = nullptr;
        g_tbar_index = -2;
        return;
    }
    if (!g_power_bar_fix || g_tbar_queued) return;
    void* t = native_player_tribe();
    void* chief = t ? F<void*>(t, kNativeLeaderOff) : nullptr;
    if (!is_citizen(chief)) return;
    const int idx = citizen_ability_index(chief, kChiefPowerFirst);
    const int n = skg::vcall<int>(chief, 0xB0 / 4);
    if (chief == g_tbar_chief && idx == g_tbar_index && n == g_tbar_count) return;
    g_tbar_chief = chief;
    g_tbar_index = idx;
    g_tbar_count = n;
    g_tbar_queued = true;
    H->run_outside_frame(power_bar_task, nullptr);
}

// host: partner `from` (seat `seat`) wants its chief (`member`, its id in the guest's game) to use power `type`
static bool chief_power_on_host(uint8_t from, int seat, uint16_t member, uint32_t type)
{
    static uintptr_t set_u32 = H->sym("App::Property::SetValueUInt32");
    auto refuse = [&](const char* why) {
        g_reject_why = why;
        ++g_powers_refused;
        char b[200];
        snprintf(b, sizeof b, "host: %s's chief power 0x%X refused: %s", C.sess->name_of(from).c_str(), type, why);
        g_power_last = b;
        return false;
    };
    if (type < kChiefPowerFirst || type > kChiefPowerLast) return refuse("not a chief power");
    if (!set_u32 || !a_DoAction) return refuse("symbols missing");
    void* village = founder_village(seat);
    void* chief = village ? F<void*>(village, kNativeLeaderOff) : nullptr;
    if (!chief || !is_citizen(chief) || !game::object_alive(chief)) return refuse("the village has no living chief");
    auto it = g_hm_by_id.find(member);
    if (it == g_hm_by_id.end() || it->second != chief) return refuse("the pressed member is not the village's chief now");
    if (game::health(chief) <= 0 || F<uint8_t>(chief, 0xB5E) || founder_downed(chief)) return refuse("the chief is down");
    if (void* ai = F<void*>(chief, 0xB4C); ai && !IsBadReadPtr(ai, 0x1D0) && (F<uint32_t>(ai, 0x1CC) & 0x10000))
        return refuse("the chief refuses orders now (its AI flag 0x10000, bar status 0xB)");
    const int idx = citizen_ability_index(chief, type);
    if (idx < 0) return refuse("the chief has no such ability");
    if (chief_power_recharging(chief, idx)) return refuse("the power is recharging");
    const char* cards_note = "shared cards";
    if (g_partner_cards_fix && seat >= 1 && seat < (int)founders::kMaxSeats) { // 7Q A: the partner's own cards
        const cards::Own own = cards::of_identity(g_order_roster.entries[seat].player);
        if (own.mask & 3) {
            uint32_t eff[cards::kStages];
            cards::effective(own, eff);
            if (!(cards::tribe_power_bits(eff) & (1u << (type - 0x20))))
                return refuse("the partner's own cards did not earn this power (tribe.partner_cards)");
            cards_note = "its own cards";
        } else
            cards_note = "no record of its own cards: shared cards";
    }
    // the bar's energy check (AbilityBar_Status 1): the chief's energy +0xE58 below the power's cost (ability +0x104)
    if (uint8_t* ab = citizen_ability(chief, idx); ab && F<float>(ab, 0x104) > 0 && F<float>(chief, 0xE58) < F<float>(ab, 0x104))
        return refuse("the chief has too little energy for it (bar status 1)");
    // the property Ability_Use builds (0x671B70: flags +0x10 and type +0x12 zero, then SetValueUInt32); DoAction copies it
    alignas(8) uint8_t prop[0x40] = {};
    uint32_t value = (uint32_t)idx;
    thiscall<void*>(set_u32, (void*)prop, (const uint32_t*)&value);
    void* rec = thiscall<void*>(a_DoAction, chief, kChiefPowerAction, (void*)nullptr, (void*)prop);
    ++g_powers_run;
    char b[200];
    snprintf(b, sizeof b, "host: %s's chief %u uses power 0x%X (ability %d, %s) rec=%p", C.sess->name_of(from).c_str(), member,
             type, idx, cards_note, rec);
    g_power_last = b;
    H->log(M, SK_INFO, "tribe: %s; before: %s (BUG-9306)", b, power_state(chief, idx).c_str());
    power_watch(chief, type, idx, from);
    return true;
}

// BUG-9306, decision 7W A (owner 2026-11-21: each player's village gets its own cap of 4 tamed animals, like solo
// play). The taming node of chief power 0x39 (SporeCoop::BT_TameAnimalsNode 0xDB9310, cdecl(chief, ..., state)) tames
// at most App_GetPropInt(0x217997F4, 4) minus the size of the TribalGame's ONE pet list (+0x94..+0x98, intrusive
// pointers) and push_backs each new pet there (0xE1C7D0); a partner's chief runs it in the host's game, so every
// village shared the host's 4 (docs/re/tribe.md#tribe-partner-totems). On: while the node runs for a chief, the list
// holds only the pets with that chief's political id (the others are moved aside, no reference changed, and pushed back
// with the game's own push_back after it, one extra reference released), so the node counts that village's pets only.
// The node's candidates are every adult, non-epic, living (+0xB5E clear) animal in reach, pets included: live
// (2026-11-21) a partner's press re-tamed one of the host's pets (its political id changed, the list held it twice).
// So during the call every animal already in the list carries the dead flag +0xB5E (its own value put back right
// after, in the same call: no frame passes) and is no candidate. Off: one cap for the whole party (the host's list
// as the game counts it, the prop 0x217997F4) and a pet can be tamed again by another village.
// 2026-11-21 (fix/l47-final-tribe): the node runs every frame the chief is in it (137 calls for one press), but only its
// taming step reads the list and the dead flags. The split and the flags are now made for that step only (the step
// word +4 of the node state, the 6th argument, equal to the jump table index of the taming block): the other steps and
// frames see the list and every pet as the game keeps them. The index is read from the node's own jump (FF 24 85 <table>
// at +0x13, the taming block at +0xE5, tools/qa_win/dis.py); a node that does not match keeps the every-call behaviour.
static bool g_pet_cap_fix = true;
COOP_FIX("tribe.pet_cap_per_village", "BUG-9306", g_pet_cap_fix,
         "tribe: each village's chief can tame up to 4 animals of its own (chief power 0x39), decision 7W A");
static uint32_t g_pet_cap_split, g_pet_cap_restored; // node calls that hid other villages' pets / pets put back
static uint32_t g_pet_cap_calls, g_pet_cap_steps;    // node calls on the host / calls in its taming step
static int g_tame_step = -2;                          // the taming step's index (-1: not found, -2: not read yet)
static int tame_step_index()
{
    const uintptr_t tame = H->sym("SporeCoop::BT_TameAnimalsNode");
    const uint8_t* j = tame ? (const uint8_t*)tame + 0x13 : nullptr; // jmp dword ptr [4*eax + table]
    if (!j || !skg::readable(j, 7) || j[0] != 0xFF || j[1] != 0x24 || j[2] != 0x85) return -1;
    const uint32_t* table = *(const uint32_t* const*)(j + 3);
    if (!skg::readable(table, 7 * 4)) return -1;
    for (int i = 0; i < 7; ++i) // cmp eax, 6; ja: seven steps
        if (table[i] == (uint32_t)(tame + 0xE5)) return i;
    return -1;
}
static int SK_CDECL h_TameNode(void* chief, void* a2, void* a3, void* a4, void* a5, void* a6, void* a7, void* a8)
{
    static uintptr_t get = H->sym("SporeCoop::TribalGame_Get");
    static uintptr_t push = H->sym("SporeCoop::TribalGame_PetsPushBack");
    if (g_pet_cap_fix && active() && is_host()) {
        if (g_tame_step == -2) {
            g_tame_step = tame_step_index();
            H->log(M, g_tame_step >= 0 ? SK_INFO : SK_WARN, "tribe: power 0x39's taming step is %d (%s, BUG-9306)", g_tame_step,
                   g_tame_step >= 0 ? "the pet cap acts in that step only" : "node not recognised: the pet cap acts on every call");
        }
        ++g_pet_cap_calls;
        if (g_tame_step >= 0 && !(a6 && skg::readable((uint8_t*)a6 + 4, 4) && F<int>(a6, 4) == g_tame_step))
            return o_TameNode(chief, a2, a3, a4, a5, a6, a7, a8);
        ++g_pet_cap_steps;
    }
    void* tg = g_pet_cap_fix && active() && is_host() && get && push && is_citizen(chief) ?
        skg::cdecl_call<void*>(get) : nullptr;
    if (!tg || !skg::readable((uint8_t*)tg + 0x94, 8)) return o_TameNode(chief, a2, a3, a4, a5, a6, a7, a8);
    void** begin = F<void**>(tg, 0x94);
    void** end = F<void**>(tg, 0x98);
    if (!begin || end <= begin || end - begin > 64 || !skg::readable(begin, (end - begin) * sizeof(void*)))
        return o_TameNode(chief, a2, a3, a4, a5, a6, a7, a8);
    const uint32_t own = game::political_id(chief);
    std::vector<void*> others;
    std::vector<std::pair<void*, uint8_t>> flagged; // pets kept out of the candidates, with their own +0xB5E
    void** out = begin;
    for (void** p = begin; p < end; ++p) {
        if (*p && skg::readable((uint8_t*)*p + 0xB5E, 1) &&
            std::none_of(flagged.begin(), flagged.end(), [p](const auto& f) { return f.first == *p; }))
            flagged.push_back({*p, F<uint8_t>(*p, 0xB5E)});
        if (*p && game::political_id(*p) != own) others.push_back(*p);
        else *out++ = *p;
    }
    for (const auto& f : flagged) F<uint8_t>(f.first, 0xB5E) = 1;
    if (!others.empty()) {
        F<void**>(tg, 0x98) = out; // the list now holds this village's pets only (the others are kept here)
        ++g_pet_cap_split;
    }
    const int r = o_TameNode(chief, a2, a3, a4, a5, a6, a7, a8);
    for (const auto& f : flagged) F<uint8_t>(f.first, 0xB5E) = f.second;
    for (void* pet : others) { // back into the game's list: push_back takes a reference, the one we held goes
        thiscall<void>(push, (uint8_t*)tg + 0x94, &pet);
        vcall<void>(pet, 1);
        ++g_pet_cap_restored;
    }
    return r;
}

// guest: the press of a chief's stage power (the bar's one use path: AbilityBar_Use -> 0xD48AB0 -> Ability_Use) goes to
// the host; any other ability, and the host's own presses, stay the game's
static void SK_CDECL h_AbilityUse(void* avatar, int index)
{
    if (g_guest_powers_fix && active() && is_guest() && !local_play() && village_orders() &&
        game::mode_id() == modes::kTribe && is_citizen(avatar)) {
        uint8_t* ab = citizen_ability(avatar, index);
        const uint32_t type = ab ? F<uint32_t>(ab, 8) : 0;
        if (type >= kChiefPowerFirst && type <= kChiefPowerLast) {
            auto it = g_gid_of.find(avatar);
            const bool sent = it != g_gid_of.end() && send_cmd(CMD_CHIEF_POWER, {it->second}, (int)type, {}, game::position(avatar));
            if (sent) ++g_powers_sent;
            char b[160];
            snprintf(b, sizeof b, "guest: chief %u power 0x%X (ability %d) %s", it != g_gid_of.end() ? it->second : 0, type, index,
                     sent ? "sent to the host" : "not sent (no member id for the chief, or orders held)");
            g_power_last = b;
            H->log(M, SK_INFO, "tribe: %s (BUG-9306)", b);
            return;
        }
    }
    // host: its own chief's power, watched as a partner's is (to compare the two in the log)
    uint8_t* own = is_host() && active() && game::mode_id() == modes::kTribe && is_citizen(avatar) ? citizen_ability(avatar, index) : nullptr;
    const uint32_t own_type = own ? F<uint32_t>(own, 8) : 0;
    if (own_type >= kChiefPowerFirst && own_type <= kChiefPowerLast)
        H->log(M, SK_INFO, "tribe: the host's chief %p uses power 0x%X (ability %d); before: %s (BUG-9306)", avatar, own_type, index,
               power_state(avatar, index).c_str());
    o_AbilityUse(avatar, index);
    if (own_type >= kChiefPowerFirst && own_type <= kChiefPowerLast)
        power_watch(avatar, own_type, index, 0);
}

static void host_command_run(uint8_t from, net::Reader& r, bool resumed);
// BUG-9303: every refused command is logged (at most one line a second, the rest counted into the next line)
static void host_command(uint8_t from, net::Reader& r, bool resumed = false)
{
    net::Reader head = r; // the command's head for the log (a copy: the run reads r)
    const uint32_t before = g_cmds_rejected;
    g_reject_why = nullptr;
    host_command_run(from, r, resumed);
    if (!g_guest_orders_fix || g_cmds_rejected == before) return;
    static double last_at = -100;
    const double now = H->time_seconds();
    if (now - last_at < 1.0) { ++g_rejects_quiet; return; }
    last_at = now;
    uint8_t kind = head.u8(), n = head.u8();
    uint16_t first = 0;
    for (int i = 0; i < n && head.ok(); i++) { uint16_t id = head.u16(); if (!i) first = id; }
    const int action = (int)head.u32();
    const Target tgt = read_target(head);
    ++g_rejects_logged;
    H->log(M, SK_INFO, "tribe: refused %s's command kind=%u action=%d members=%u (first %u) target=%u/%u/%X (%.1f %.1f %.1f): "
           "%s (+%u refusals not logged; %u in all, BUG-9303)", C.sess->name_of(from).c_str(), kind, action, n, first, tgt.kind,
           tgt.id, tgt.noun, tgt.pos.x, tgt.pos.y, tgt.pos.z, g_reject_why ? g_reject_why : "a target or member check",
           g_rejects_quiet, g_cmds_rejected);
    g_rejects_quiet = 0;
}

static void host_command_run(uint8_t from, net::Reader& r, bool resumed)
{
    uint8_t kind = r.u8(), n = r.u8();
    std::vector<uint16_t> ids;
    for (int i = 0; i < n && r.ok(); i++)
        ids.push_back(r.u16());
    int action = (int)r.u32();
    Target tgt = read_target(r);
    net::Vec3 pos;
    pos.x = r.f32(); pos.y = r.f32(); pos.z = r.f32();
    if (!r.ok())
        return;
    if (kind == CMD_CONQUER) { // BUG-0879
        if (g_away_conquest_fix && from != 0 && game::mode_id() == modes::kTribe)
            conquer_on_host(from, pos);
        else
            g_cmds_rejected++;
        return;
    }
    if (kind == CMD_BABY && ids.empty()) { // BUG-0671: a guest's purchase in the shared tribe (the birth place)
        if (g_guest_baby_fix && from != 0 && game::mode_id() == modes::kTribe)
            baby_on_host(from, pos);
        else
            g_cmds_rejected++;
        return;
    }
    if (kind == CMD_LATE_EDITING) { // BUG-9159: a partner without a creature makes one in the editor (or is done)
        const double now = H->time_seconds();
        if (from < 0xFE)
            g_late_editing_until[from] = action == 1 ? now + kLateEditingMax : action == 2 ? now + kLateEditingSaved : 0;
        H->log(M, SK_INFO, "tribe: %s %s (BUG-9159)", C.sess->name_of(from).c_str(),
               action == 1 ? "makes a creature in the editor: their village waits for it"
                           : action == 2 ? "saved a creature: their village follows it" : "left the editor without a creature");
        return;
    }
    const bool village_orders = g_order_roster.guest().faction != 0;
    // BUG-9135: the sender's founder seat and its village (seat 1, the only partner, before)
    const int sender_seat = village_orders ? seat_of_player(from) : -1;
    const bool commander = from < 0xFE && sender_seat >= 1;
    if (kind != CMD_INSTRUMENT && from == g_pending_performance.from)
        g_pending_performance = {}; // a newer player order supersedes the queued performance
    if (kind == CMD_INSTRUMENT) {
        uint32_t world = r.u32();
        // Target kind4 carries the opaque native session token, not an object address.
        if (!r.ok() || r.left() || world != modes::current_world() || !world || !village_orders ||
            !g_performance_fix || ids.size() != 1 || tgt.kind != 4 ||
            !queue_instrument(from, ids.front(), (unsigned)action, tgt.noun)) ++g_cmds_rejected;
        else ++g_cmds_done;
        return;
    }
    if (kind == CMD_ACTION && action == 26 && tgt.kind == 1 && !resumed)
        g_perform_dispatch = {g_perform_dispatch.sequence + 1, tgt.id, n};
    void* forage_target = nullptr;
    if (kind == CMD_BUILD) {
        if (!village_orders || ids.size() != 1 || !commander ||
            !buy_guest_tool(from, sender_seat, ids[0], action, pos)) g_cmds_rejected++;
        return;
    }
    if (kind == CMD_BABY) {
        if (!village_orders || ids.size() != 1 || !commander ||
            !buy_guest_baby(from, sender_seat, ids[0])) g_cmds_rejected++;
        return;
    }
    if (kind == CMD_REBUILD) { // the action word: the seat to rebuild + 1, 0 = not given (tribe_seats.h)
        if (!village_orders || ids.size() != 1 || !commander ||
            !queue_partner_rebuild(from, ids[0], action)) g_cmds_rejected++;
        return;
    }
    if (kind == CMD_GIVE_UP) { // BUG-9118: a partner founder gives up its rescue (the action word: its seat + 1, or 0)
        int claimed = -1;
        const bool seat_ok = !g_multi_founders || (tribe_seats::action_seat(action, claimed) && (claimed < 0 || claimed == sender_seat));
        if (from < 0xFE && seat_ok && sender_seat >= 1 && g_founder_rescues[sender_seat].until)
            g_founder_rescues[sender_seat].gave_up = true;
        return;
    }
    if (kind == CMD_REPAIR) {
        if (!village_orders || g_repair_served || !commander) return;
        g_repair_served = true;
        std::string err;
        bool queued = world::share_with(from, err, true);
        if (C.notice) C.notice(queued ? "An extra guest village was detected. Reloading the host's saved planet on the guest." :
                              "Could not repair the guest's village roster: " + err);
        return;
    }
    if (kind == CMD_FORAGE) {
        if (!village_orders || !commander) { g_cmds_rejected++; return; }
        void* fruit = nullptr;
        float nearest = 300.f;
        if (void* t = founder_village(sender_seat)) { // the sender's own village (BUG-9135)
            const net::Vec3 site = tribe_pos(t);
            for_each_tree([&](void* tree, const net::Vec3& p) {
                float d = net::dist(site, p);
                if (d < nearest && F<uint32_t>(tree, 0x48)) { nearest = d; fruit = tree; }
            });
        }
        if (!fruit) {
            g_cmds_rejected++;
            if (C.notice) C.notice("No fruit tree within 300 metres of the guest village.");
            return;
        }
        kind = CMD_ACTION;
        action = 2;
        tgt = encode_target(fruit);
        forage_target = fruit;
    }
    const bool gather = kind == CMD_ACTION && action == 2 && tgt.kind == 3 && tgt.noun == kTreeNoun;
    const bool attack = kind == CMD_ACTION && action == 7 && tgt.kind == 1;
    const bool raid = kind == CMD_ACTION && action == 15 && tgt.kind == 2 && (tgt.noun == kHutNoun || tgt.noun == kToolNoun);
    const bool equip = kind == CMD_ACTION && action == 3 && tgt.kind == 2 && tgt.noun == kToolNoun;
    const bool heal = g_heal_orders && kind == CMD_ACTION && action == 5 && tgt.kind == 1;
    const bool eat = g_eat_orders && kind == CMD_ACTION && action == 0 && tgt.kind == 2 && tgt.noun == 0x629BAFE;
    const bool gift = g_gift_orders && kind == CMD_ACTION && action == 9 && tgt.kind == 2 && tgt.noun == kTribeNoun;
    const bool perform = g_performance_fix && kind == CMD_ACTION && action == 26 && tgt.kind == 1;
    const bool hunt = g_hunt_party_orders && kind == CMD_ACTION && action == 10 && tgt.kind == 2 && tgt.noun == 0x18EB45E;
    const bool party = g_hunt_party_orders && kind == CMD_ACTION && action == 12 && tgt.kind == 2 && tgt.noun == 0x18C8F0C;
    // BUG-9303 (tribe.guest_orders): the rest of the game's own orders (DoActionGeneric 0xCD0C20's input actions)
    const bool more = g_guest_orders_fix && kind == CMD_ACTION;
    const bool fish = more && action == 1 && tgt.kind == 0;                                        // the spot: `pos`
    const bool loot = more && (action == 27 || action == 13 || action == 14) && tgt.kind == 2;    // meat, egg, bundle
    const bool raid_food = more && action == 8 && tgt.kind == 2 && tgt.noun == kTribeNoun;        // another village
    const bool repair = more && action == 24 && tgt.kind == 2 && (tgt.noun == kToolNoun || tgt.noun == kHutNoun);
    const bool tame = more && (action == 20 || action == 25) && tgt.kind == 2 && tgt.noun == 0x18EB45E; // an animal
    const bool fruit = more && action == 2 && tgt.kind == 2 && tgt.noun == kFruitNoun;            // a loose fruit
    if (kind == CMD_CHIEF_POWER) { // BUG-9306: a partner's chief uses its stage power (tribe.guest_powers)
        if (!g_guest_powers_fix || !village_orders || !commander || ids.size() != 1 ||
            !chief_power_on_host(from, sender_seat, ids[0], (uint32_t)action)) {
            if (!g_reject_why)
                g_reject_why = !g_guest_powers_fix ? "tribe.guest_powers is off" : "not a partner village's commander";
            g_cmds_rejected++;
        } else
            g_cmds_done++;
        return;
    }
    if (village_orders && ((kind != CMD_WALK && !gather && !attack && !raid && !equip && !heal && !eat && !gift && !perform &&
                            !hunt && !party && !fish && !loot && !raid_food && !repair && !tame && !fruit) || !commander ||
                           !std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z))) {
        g_reject_why = !commander ? "the sender commands no partner village" : "an order the host does not run for a partner village";
        g_cmds_rejected++;
        return;
    }
    if (kind == CMD_GIVE) {
        if (action >= 0 && action <= 0xFF && net::is_player(*C.sess, (uint8_t)action))
            give_on_host(from, (uint8_t)action, ids);
        else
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
    if (village_orders && (!std::isfinite(tgt.pos.x) || !std::isfinite(tgt.pos.y) || !std::isfinite(tgt.pos.z))) {
        g_cmds_rejected++;
        return;
    }
    void* target = forage_target ? forage_target : (kind == CMD_ACTION ? resolve_target(tgt) : nullptr);
    // BUG-9326: an egg order (13) collects from an egg pen (the egg node 0xDB1720 takes its target as an ornament and
    // reads its owner village's egg food +0x2C0): the sender's own village's pen is the one target of a party member's
    // faction allowed (tribe.partner_pens)
    void* own_village = g_partner_pens && loot && action == 13 && sender_seat >= 1 ? founder_village(sender_seat) : nullptr;
    const bool own_egg_pen = own_village && target && target == F<void*>(own_village, 0x19C8);
    if (village_orders && (loot || tame) && (!target || !game::object_alive(target) || is_citizen(target) ||
        (!own_egg_pen && g_order_roster.contains_faction(F<uint32_t>(target, 0x30))) ||
        (tame && (game::health(target) <= 0 || F<uint8_t>(target, 0xB5E))))) {
        g_reject_why = "the target is gone, a member or a party member's"; // BUG-9303
        g_cmds_rejected++;
        return;
    }
    if (village_orders && raid_food) { // BUG-9303: another, living, unconquered village (a party member's is a gift)
        auto tribes = all_tribes();
        if (!target || std::find(tribes.begin(), tribes.end(), target) == tribes.end() ||
            g_order_roster.contains_faction(F<uint32_t>(target, 0x30)) || F<uint8_t>(target, 0x556)) {
            g_reject_why = "the food raid's village is gone, conquered or a founder's";
            g_cmds_rejected++;
            return;
        }
    }
    if (village_orders && repair && (!target || !game::object_alive(target) || sender_seat < 1 ||
        F<uint32_t>(target, 0x30) != g_order_roster.entries[sender_seat].faction)) { // BUG-9303: the sender's own building
        g_reject_why = "the repair's building is gone or not the sender village's";
        g_cmds_rejected++;
        return;
    }
    if (village_orders && fish && (!std::isfinite(pos.x) || (pos.x == 0 && pos.y == 0 && pos.z == 0))) {
        g_reject_why = "a fishing order without its spot"; // BUG-9303
        g_cmds_rejected++;
        return;
    }
    if (village_orders && equip && (!target || !game::object_alive(target) || game::noun_id(target) != kToolNoun ||
        F<float>(target, 0x158) <= 0 || sender_seat < 1 || F<uint32_t>(target, 0x30) != g_order_roster.entries[sender_seat].faction ||
        F<uint32_t>(target, 0x1FC) < 1 || F<uint32_t>(target, 0x1FC) > 9)) {
        g_cmds_rejected++;
        return;
    }
    if (village_orders && raid && (!target || !game::object_alive(target) || game::noun_id(target) != tgt.noun ||
        F<float>(target, 0x158) <= 0 || g_order_roster.contains_faction(F<uint32_t>(target, 0x30)))) {
        g_cmds_rejected++;
        return;
    }
    if (village_orders && (attack || perform) && (!target || !is_citizen(target) || !game::object_alive(target) ||
        game::health(target) <= 0 || F<uint8_t>(target, 0xB5E) ||
        g_order_roster.contains_faction(F<uint32_t>(target, 0x30)))) {
        g_cmds_rejected++;
        return;
    }
    if (village_orders && gather && (!target || !F<uint32_t>(target, 0x48))) {
        g_cmds_rejected++;
        return;
    }
    if (village_orders && heal && (!target || !is_citizen(target) || !game::object_alive(target) ||
        game::health(target) <= 0 || F<uint8_t>(target, 0xB5E) || founder_downed(target) ||
        game::health(target) >= game::max_health(target) ||
        !g_order_roster.contains_faction(F<uint32_t>(target, 0x30)))) {
        g_cmds_rejected++;
        return;
    }
    if (village_orders && eat && (!target || !game::object_alive(target) || game::noun_id(target) != 0x629BAFE)) {
        g_cmds_rejected++;
        return;
    }
    if (village_orders && party && (!target || !game::object_alive(target) || game::noun_id(target) != 0x18C8F0C)) {
        g_cmds_rejected++;
        return;
    }
    if (village_orders && hunt && (!target || !game::object_alive(target) || is_citizen(target) ||
                                   game::health(target) <= 0 || F<uint8_t>(target, 0xB5E))) { // an animal, alive
        g_cmds_rejected++;
        return;
    }
    int gift_price = 0;
    if (village_orders && gift && g_food_share && target && sender_seat >= 0) { // BUG-9154: a party member's village
        const int to_seat = seat_of_village(target, player_tribe());
        if (to_seat >= 0 && to_seat != sender_seat) {
            if (!party_gift(from, sender_seat, to_seat)) g_cmds_rejected++;
            return;
        }
    }
    if (village_orders && gift) {
        auto tribes = all_tribes();
        if (!target || std::find(tribes.begin(), tribes.end(), target) == tribes.end() ||
            g_order_roster.contains_faction(F<uint32_t>(target, 0x30)) || F<uint8_t>(target, 0x556) ||
            !F<void*>(target, 0x260) || !F<void*>(target, 0x368) ||
            F<float>(F<void*>(target, 0x368), 0x158) <= 0 || !gift_cost(gift_price)) {
            g_cmds_rejected++;
            return;
        }
    }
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
        g_last_cmd += tgt.kind == 1 && g_hm_by_id.count(tgt.id) ? " rejected: the target is gone (BUG-1053)" : " rejected: no such target here";
        return; // the object is gone on the host
    }
    if (village_orders && perform && !resumed && release_completed_performers(from)) {
        g_perform_dispatch.deferred = true;
        // Cancellation replans on the following simulation ticks. Reissuing
        // action26 in this frame would reinstate the action before it exits.
        g_pending_performance = {ids, tgt, modes::current_world(), from, H->time_seconds() + .15};
        return;
    }
    int ran = 0;
    for (uint16_t id : ids) {
        auto it = g_hm_by_id.find(id);
        if (it == g_hm_by_id.end()) {
            g_cmds_rejected++;
            continue;
        }
        void* c = it->second;
        if (founder_downed(c)) { g_cmds_rejected++; continue; }
        auto hm = g_hm.find(c);
        // (BUG-1053 liveness; the tribe check is the village-aware one below, BUG-9135)
        if (hm == g_hm.end() || hm->second.owner != from ||
            (g_cmd_listed_fix ? !hm_live(c) : !game::object_alive(c))) {
            g_cmds_rejected++;
            continue;
        }
        void* actual_tribe = F<void*>(c, kOwnerTribeOff);
        if (village_orders ? seat_of_village(actual_tribe, pt) != sender_seat : actual_tribe != pt) { // the sender's village
            g_cmds_rejected++;
            continue;
        }
        if (village_orders && equip && (F<void*>(target, 0x1F8) != actual_tribe ||
            F<uint32_t>(c, kAgeOff) != 1 || F<void*>(actual_tribe, kNativeLeaderOff) == c)) {
            g_cmds_rejected++;
            continue;
        }
        if (village_orders && heal && (game::health(c) <= 0 || F<uint8_t>(c, 0xB5E) ||
            F<uint32_t>(c, kAgeOff) != 1 || F<int>(c, 0x102C) != 9 || c == target)) {
            g_cmds_rejected++;
            continue;
        }
        if (village_orders && eat && (game::health(c) <= 0 || F<uint8_t>(c, 0xB5E) ||
            F<uint32_t>(c, kAgeOff) != 1 || F<void*>(actual_tribe, 0x260) != target ||
            F<void*>(target, 0x10C) != actual_tribe || vcall<int>(actual_tribe, 0xA4 / 4) <= 0)) {
            g_cmds_rejected++;
            continue;
        }
        if (village_orders && gift && (game::health(c) <= 0 || F<uint8_t>(c, 0xB5E) ||
            F<uint32_t>(c, kAgeOff) != 1 || vcall<int>(actual_tribe, 0xA4 / 4) < gift_price)) {
            g_cmds_rejected++;
            continue;
        }
        if (village_orders && perform && (game::health(c) <= 0 || F<uint8_t>(c, 0xB5E) ||
            F<uint32_t>(c, kAgeOff) != 1 || (F<int>(c, 0x102C) != 11 &&
            (F<int>(c, 0x102C) < 4 || F<int>(c, 0x102C) > 6)))) {
            ++g_cmds_rejected;
            continue;
        }
        if (village_orders && (fish || loot || raid_food || repair || tame || fruit) && // BUG-9303: adults, standing
            (game::health(c) <= 0 || F<uint8_t>(c, 0xB5E) || F<uint32_t>(c, kAgeOff) != 1)) {
            g_reject_why = "the member is a baby or down";
            g_cmds_rejected++;
            continue;
        }
        if (village_orders && g_partner_pen_fix && kind == CMD_ACTION && (action == 25 || action == 13)) { // BUG-9326
            void* home = F<void*>(c, kOwnerTribeOff);
            const uintptr_t pen = action == 25 ? 0x19C4 : 0x19C8;
            if (!home || !skg::readable((uint8_t*)home + pen, 4) || !F<void*>(home, pen)) {
                g_reject_why = action == 25 ? "the member's village has no animal pen (BUG-9326)" : "the member's village has no egg pen (BUG-9326)";
                g_cmds_rejected++;
                continue;
            }
            if (action == 13 && target != F<void*>(home, 0x19C8)) { // the egg node faults on any other target (BUG-9326)
                g_reject_why = "an egg order's target is not the member's own egg pen (BUG-9326)";
                g_cmds_rejected++;
                continue;
            }
        }
        if (kind == CMD_WALK) {
            void* rec = thiscall<void*>(a_DoAction, c, 4, (void*)nullptr, (void*)nullptr);
            float p[3] = {pos.x, pos.y, pos.z};
            if (rec)
                thiscall<void>(a_SetValueVector3, (uint8_t*)rec + 0x39, (const float*)p);
        } else {
            if (village_orders && (raid || gift || perform)) register_campaign_target(F<uint32_t>(target, 0x30));
            void* record = thiscall<void*>(a_DoAction, c, action, target, (void*)nullptr);
            if (fish && record) { // BUG-9303: the fishing spot, the order's Vector3 property (as a walk's)
                float p[3] = {pos.x, pos.y, pos.z};
                thiscall<void>(a_SetValueVector3, (uint8_t*)record + 0x39, (const float*)p);
            }
            if (perform) {
                ++g_perform_dispatch.dispatched;
                if (record) ++g_perform_dispatch.records;
            }
        }
        g_cmds_done++;
        ran++;
    }
    // BUG-1068: the village's goal mission, as the host's own raid or gift click makes it
    if (ran && g_guest_mission_fix && kind == CMD_ACTION && (action == 15 || action == 9) && from != C.sess->my_id())
        if (void* v = target_village(target); v && wsync::goal_target(v)) {
            g_guest_missions++;
            g_last_cmd += " (the village's goal mission: BUG-1068)";
        }
}

// ---------------- guest: mirrors ----------------
// The game-over caption ("Alas! Your population has fallen below the minimum...") comes when no
// member of the player tribe has health left. A member added while it is up has no species fields
// (+0xB20, +0xB54) and the OK (bounce back) faulted at 0xC0DAE3 on it, then the game froze
// (BUG-0172). No member is added to the player tribe then. `coop.tribe fix gameover 0`: the old way.
static bool g_fix_gameover = true;
COOP_FIX("tribe.gameover", "BUG-0172", g_fix_gameover, "tribe: no member is added during the game-over caption");
static uint32_t g_spawns_blocked;
// BUG-0288: a guest's player tribe holds mirrors only. When every mirror had played its death (the
// host's tribe knocked out) the guard above refused every new mirror for good, also after the host
// bounced back and the dead mirrors were removed (an empty tribe has no member with health): the
// guests missed the host's whole new tribe (4-player campaign, "t: 16 missing on the guest"). The
// game-over caption comes on the host only (the guest's game shows none, its input lock stays 0):
// on a guest the guard holds only while its own game has a caption or cinematic up (the input lock).
// `coop.fix tribe.mirror_out off`: the guard as before.
static bool g_fix_mirror_out = true;
COOP_FIX("tribe.mirror_out", "BUG-0288", g_fix_mirror_out,
         "tribe: a guest mirrors the host's members after a game over (its own tribe is not out)");
static uint32_t g_mirror_out_passed;
static bool player_tribe_out(void* t)
{
    if (!g_fix_gameover || !t || t != player_tribe())
        return false;
    if (g_fix_mirror_out && is_guest() && coop_ui::input_lock_now() <= 0) {
        bool none = true;
        for (void* c : members(t))
            if (game::health(c) > 0)
                none = false;
        if (none)
            g_mirror_out_passed++;
        return false;
    }
    for (void* c : members(t))
        if (game::health(c) > 0)
            return false;
    return true;
}

// BUG-0685: why the last spawn_member returned null (the mirror log names it)
static const char* g_spawn_fail = "";
// BUG-0857: "a baby stays a baby on the guest". A guest's mirror of a baby member grows up by the game's own timer of
// that mirror, from its spawn: a mirror spawned (or bound) after the host's baby was born (a guest joining or rejoining
// mid-growth) grew up that much later, and the host's age in the snapshot was used only at a spawn. Now a bound mirror
// still a baby (+0xB34 0) whose host member is an adult grows up at once through the citizen's own GrowUp
// (vt 0x78 0xC248C0: age 1, the adult's scale, model and AI flags, the HUD's selectable member).
// `coop.fix tribe.mirror_grow off`: the mirror grows by its own timer only.
static bool g_mirror_grow_fix = true;
COOP_FIX("tribe.mirror_grow", "BUG-0857", g_mirror_grow_fix, "tribe: a guest's mirror of a baby member grows up when the host's member does, also when it was made later than the host's baby");
static uint32_t g_mirrors_grown;

static void* spawn_member(void* t, uint8_t age)
{
    if (player_tribe_out(t)) {
        g_spawns_blocked++;
        g_spawn_fail = "the player tribe is out (tribe.gameover guard: no member with health, input lock up)";
        return nullptr;
    }
    // SpawnMember (vt 0x98) returns null at the population cap: then create + add directly
    void* c = vcall<void*>(t, 0x98 / 4, (int)age);
    if (!c) {
        c = thiscall<void*>(a_CreateCitizen, t, (int)age);
        if (c)
            thiscall<void>(a_AddMember, t, c, 1);
        else
            g_spawn_fail = "the game made no citizen (SpawnMember and CreateCitizen null)";
    }
    return c;
}

// BUG-0667: a detached body's tribe back into its +0x1014 for its teardown, when that tribe is still one of the world's
static void restore_body_tribe(void* c, void* t)
{
    if (!g_body_teardown_fix || !t || F<void*>(c, kOwnerTribeOff))
        return;
    auto tribes = all_tribes();
    if (std::find(tribes.begin(), tribes.end(), t) == tribes.end())
        return;
    F<void*>(c, kOwnerTribeOff) = t;
    g_teardown_restored++;
}

// BUG-0844: c is a live citizen and a live tribe of the world has it in its member vector: that tribe (else null)
static void* tribe_holding(void* c)
{
    if (!game::listed(c, 0x18EB4B7u)) // (kCitizenNoun)
        return nullptr;
    for (void* t : all_tribes()) {
        void** b = F<void**>(t, kMembersOff);
        void** e = F<void**>(t, kMembersOff + 4);
        for (void** it = b; it && it < e && it - b < 1024; ++it)
            if (*it == c)
                return t;
    }
    return nullptr;
}
static void remove_member(void* c)
{
    game::air_hold(c, false); // BUG-0946: no hold on a citizen the game frees later
    if (g_member_lifetime_fix && !g_detached.count(c)) {
        void* lt = tribe_holding(c);
        if (!lt) {
            g_remove_refused++;
            MIRROR_LOG("tribe: %p is no member of a live tribe (freed, or another object there): forgotten, not removed (BUG-0844)", c);
            return;
        }
        vcall<void>(lt, 0x9C / 4, c, 1); // RemoveMember(c, destroy) on the tribe that holds it
        return;
    }
    void* t = F<void*>(c, kOwnerTribeOff);
    if (t)
        vcall<void>(t, 0x9C / 4, c, 1); // RemoveMember(c, destroy)
    else if (auto it = g_detached.find(c); it != g_detached.end()) { // BUG-0620: a body out of its tribe: the object
        void* bt = it->second;
        g_detached.erase(it);
        restore_body_tribe(c, bt); // BUG-0667
        game::destroy_instance(c);
    }
}

// BUG-0495: the objects the mod makes on a guest (the members it spawns as mirrors of the host's, and the
// NPC tribes it makes for the host's with SpawnNpcTribe, BUG-0381) are the host's world, not the guest's:
// they never go into the guest's saves (CLAUDE.md 2). A savestrip filter writes a null reference for them,
// and while the save is written they leave the lists that hold them (a tribe's member vector +0x340 and
// selectable vector +0x354, citizen+0xC0) so no null is read back there on load (BUG-0470's rule). A made
// tribe goes out with its hut (+0x368), its tools (+0x36C, +0x380) and its food mat. Members of the guest's
// own game bound as mirrors stay (they came with the loaded world). `coop.fix tribe.save_strip off`: saved
// like the game's own (0.7.4).
static bool g_fix_save_strip = true;
COOP_FIX("tribe.save_strip", "BUG-0495", g_fix_save_strip, "saves: a Tribe guest's mirrors of the host's members and tribes are kept out of its saves");
constexpr uint32_t kCitizenNoun = 0x18EB4B7, kFoodMatNoun = 0x629BAFE; // kHutNoun, kToolNoun: layout (top)
static std::unordered_map<void*, uint32_t> g_ours_c, g_ours_t; // spawned mirrors / made tribes -> serial
static std::unordered_set<void*> g_strip_now;                  // this save's objects of ours
static uint32_t g_save_stripped, g_save_saves;
static void note_ours(std::unordered_map<void*, uint32_t>& m, void* o)
{
    if (m.size() > 512) // (old worlds' pointers)
        for (auto it = m.begin(); it != m.end();)
            it = game::object_alive(it->first) && game::object_serial(it->first) == it->second ? std::next(it) : m.erase(it);
    m[o] = game::object_serial(o);
}
static bool ours_in(const std::unordered_map<void*, uint32_t>& m, void* o)
{
    auto it = m.find(o);
    return it != m.end() && game::object_alive(o) && game::object_serial(o) == it->second;
}
struct TookT {
    void* t;
    uintptr_t off;
    void* p;
};
static std::vector<TookT> g_took_t;
// the food mat of a tribe: the noun 0x629BAFE object that holds the tribe's pointer (offset found at runtime)
static uintptr_t g_mat_off;
static bool mat_of(void* o, void* t)
{
    if (IsBadReadPtr(o, 0x400))
        return false;
    if (g_mat_off)
        return F<void*>(o, g_mat_off) == t;
    for (uintptr_t off = 0x24; off < 0x400; off += 4)
        if (F<void*>(o, off) == t) {
            g_mat_off = off;
            H->log(M, SK_INFO, "tribe: a food mat holds its tribe at +0x%X (BUG-0495)", (unsigned)off);
            return true;
        }
    return false;
}
static void save_start()
{
    g_persp_saving = true; // BUG-9153: a save keeps the host's village as the player's
    persp_restore("save");
    g_strip_now.clear();
    if (!g_fix_save_strip || !is_guest() || game::mode_id() != modes::kTribe)
        return;
    std::vector<void*> made;
    for (void* t : all_tribes()) {
        bool whole = t != player_tribe() && ours_in(g_ours_t, t);
        if (whole) {
            made.push_back(t);
            g_strip_now.insert(t);
            if (void* hut = F<void*>(t, 0x368))
                g_strip_now.insert(hut);
            for (uintptr_t off : {(uintptr_t)0x36C, (uintptr_t)0x380}) {
                void** b = F<void**>(t, off);
                void** e = F<void**>(t, off + 4);
                for (void** it = b; it && it < e && e - b < 64; ++it)
                    if (*it)
                        g_strip_now.insert(*it);
            }
        }
        for (uintptr_t off : {kMembersOff, (uintptr_t)0x354}) {
            void**& b = F<void**>(t, off);
            void**& e = F<void**>(t, off + 4);
            if (!b || e < b || e - b > 256)
                continue;
            void** w = b;
            for (void** it = b; it != e; ++it) {
                void* c = *it ? (off == kMembersOff ? *it : (uint8_t*)*it - 0xC0) : nullptr;
                if (c && (whole || ours_in(g_ours_c, c))) {
                    g_took_t.push_back({t, off, *it});
                    g_strip_now.insert(c);
                } else
                    *w++ = *it;
            }
            for (void** it = w; it != e; ++it)
                *it = nullptr;
            e = w;
        }
    }
    if (!made.empty()) {
        struct U {
            std::vector<void*>* made;
        } u{&made};
        game::for_each_object(
            [](void* o, uint32_t noun, void* p) {
                if (noun == kFoodMatNoun)
                    for (void* t : *((U*)p)->made)
                        if (mat_of(o, t))
                            g_strip_now.insert(o);
                return true;
            },
            &u);
    }
    if (!g_strip_now.empty()) {
        g_save_saves++;
        H->log(M, SK_INFO, "tribe: %u objects of ours (%u made tribes) leave this save (tribe.save_strip)",
               (unsigned)g_strip_now.size(), (unsigned)made.size());
    }
}
static void save_end()
{
    g_persp_saving = false; // BUG-9153: the next tick shows the own village again
    for (auto& t : g_took_t) { // back at the end of the list (the capacity is the one they left)
        void**& e = F<void**>(t.t, t.off + 4);
        if (game::object_alive(t.t) && e < F<void**>(t.t, t.off + 8))
            *e++ = t.p;
    }
    g_took_t.clear();
    g_strip_now.clear();
}
static bool save_filter(void* o, uint32_t noun)
{
    if (!g_fix_save_strip || g_strip_now.empty() ||
        (noun != kCitizenNoun && noun != kTribeNoun && noun != kHutNoun && noun != kToolNoun && noun != kFoodMatNoun) ||
        !g_strip_now.count(o))
        return false;
    g_save_stripped++;
    return true;
}

// BUG-0741: the host's NPC tribe controller (FormTribe 0xCC6440) destroys the tribe spawn marker (cGameplayMarker noun
// 0x36BE27E, +0x108 == 0x57F09E5E) it formed a tribe at (cGameNounManager::DestroyInstance); a guest's copy of that
// tribe (make_npc_tribes) never goes through FormTribe, so the guest kept the marker (the detector's unpaired
// gameplay marker): a guest controller that ever formed tribes (tribe.guest_tribes off, a host handover) could form
// one on a site already used. With the fix the guest destroys its marker nearest the copy, within 30 m.
static bool g_marker_fix = true;
COOP_FIX("tribe.copy_marker", "BUG-0741", g_marker_fix,
         "tribe: a guest's copy of the host's new NPC tribe uses up the tribe spawn marker there, as the host's controller did");
static uint32_t g_markers_used;
static net::Vec3 marker_pos(void* o)
{
    const float* q = (const float*)((uint8_t*)o + 0x1A8); // mNounPosition (docs/re/creature.md#creature-gameplay-markers)
    return {q[0], q[1], q[2]};
}
static void use_marker_at(const net::Vec3& at)
{
    if (!g_marker_fix)
        return;
    struct Best {
        net::Vec3 at;
        void* o = nullptr;
        float d = 30.f;
    } best{at};
    game::for_each_object(
        [](void* o, uint32_t noun, void* u) {
            auto* b = (Best*)u;
            if (noun == 0x36BE27E && F<uint32_t>(o, 0x108) == 0x57F09E5E) {
                float d = net::dist(marker_pos(o), b->at);
                if (d < b->d) {
                    b->d = d;
                    b->o = o;
                }
            }
            return true;
        },
        &best);
    if (!best.o)
        return;
    net::Vec3 mp = marker_pos(best.o);
    game::destroy_instance(best.o);
    g_markers_used++;
    H->log(M, SK_INFO, "tribe: the copy of the host's NPC tribe used up the tribe spawn marker at (%.0f %.0f %.0f), %.1f m off",
           mp.x, mp.y, mp.z, best.d);
}

// BUG-0381 (tribe.npc_tribes): a guest makes each host NPC tribe that has no tribe of this game
// within the mapping's 40 m (guest_state). `p`: the tribe table after the trailer (tag, count,
// count x kTribeInfo). One try per host tribe every 5 s (an unknown species is asked for first).
static std::map<std::pair<int, int>, double> g_npc_tribe_tried; // host tribe position (2 m grid) -> last try
static std::map<std::pair<int, int>, void*> g_npc_tribe_made;   // ... -> the tribe made for it here
static void make_npc_tribes(const uint8_t* p, size_t len, const std::vector<std::pair<net::Vec3, bool>>& htribes,
                            const std::vector<void*>& locals)
{
    uint32_t tag;
    memcpy(&tag, p, 4);
    if (!g_npc_tribes_fix || !a_SpawnNpcTribe || tag != kTribeInfoTag || p[4] != htribes.size() || len < 5)
        return;
    double now = H->time_seconds();
    for (size_t i = 0; i < htribes.size() && i < g_local_tribe_of.size(); i++) {
        if (htribes[i].second || g_local_tribe_of[i])
            continue;
        const uint8_t* e = p + 5 + i * kTribeInfo;
        game::Key k;
        memcpy(&k.instance, e, 4);
        memcpy(&k.type, e + 4, 4);
        memcpy(&k.group, e + 8, 4);
        uint8_t arch = e[12];
        if (!k.instance)
            continue; // no member yet: nothing to mirror
        const net::Vec3& hp = htribes[i].first;
        auto cell = std::make_pair((int)std::floor(hp.x / 2), (int)std::floor(hp.z / 2));
        auto made = g_npc_tribe_made.find(cell);
        if (made != g_npc_tribe_made.end()) { // made before (the game may have put it more than 40 m off)
            if (std::find(locals.begin(), locals.end(), made->second) != locals.end()) {
                g_local_tribe_of[i] = made->second;
                continue;
            }
            g_npc_tribe_made.erase(made); // gone (a raid, a load): may be made again
        }
        if (g_npc_tribes_made >= 64)
            continue; // a bound against a loop of tribes made and lost
        auto tried = g_npc_tribe_tried.find(cell);
        if (tried != g_npc_tribe_tried.end() && now - tried->second < 5.0)
            continue;
        g_npc_tribe_tried[cell] = now;
        creations::Key lk = creations::local_species({k.instance, k.type, k.group});
        void* species = game::species_by_key({lk.instance, lk.type, lk.group});
        if (!species) { // a species of the host's world this game lacks: the host sends it
            creations::want_species({k.instance, k.type, k.group});
            g_npc_tribes_failed++;
            continue;
        }
        skg::Vector3 pos{hp.x, hp.y, hp.z};
        // cdecl cTribe* SpawnNpcTribe(const Vector3& pos, int archetype, int members, int food, bool, cSpeciesProfile*)
        void* t = skg::cdecl_call<void*>(a_SpawnNpcTribe, &pos, arch == 0xFF ? 0 : (int)arch, 0, 0, 0, species);
        if (!t) {
            g_npc_tribes_failed++;
            continue;
        }
        g_npc_tribes_made++;
        g_local_tribe_of[i] = t;
        note_ours(g_ours_t, t); // BUG-0495
        g_npc_tribe_made[cell] = t;
        use_marker_at(hp); // BUG-0741
        net::Vec3 lp = tribe_pos(t);
        H->log(M, SK_INFO,
               "tribe: the host's NPC tribe %u at (%.0f %.0f %.0f) is not in this game: made it (species %08X, archetype %d) at "
               "%.1f m",
               (unsigned)i, hp.x, hp.y, hp.z, k.instance, arch == 0xFF ? -1 : (int)arch, net::dist(lp, hp));
    }
    if (g_npc_tribe_tried.size() > 256)
        g_npc_tribe_tried.clear();
    if (g_npc_tribe_made.size() > 64)
        g_npc_tribe_made.clear();
}

// BUG-9301 (a guest's report 2026-11-20, 67-dev: "Host was not their species on their side"): a guest's mirror is made
// by its local tribe's SpawnMember / CreateCitizen (spawn_member), so it wears that local tribe's species, and nothing on
// a guest ever changed a tribe's species: the host's new outfit (a native editor result on the host's game) never
// reached the guest's copy of the host's village, and a guest's own outfitter result the game applied to its player
// tribe (the host's village while the swap was undone) stayed there. The host's tribe table (TRBI, after each state
// chunk's trailer) already carries each host tribe's species (its first member's). Now a guest compares each mapped
// local tribe with it (creations::local_species, as tribe.npc_tribes) and, outside the frame, gives a tribe that
// differs (the same for 2 s: a village's mapping by position settles) the host's species: its species slots
// (Tribe_SetSpeciesProfile, the slots of the wrong species, slot 0 always: future mirrors) and its members
// (cCreatureAnimal::SetSpecies, the game's own call after an editor, age kept).
// Not during the guest's own outfit vote (the host's checkpoint brings the result) nor local play. One try per tribe
// every 3 s; a species this game lacks is asked from the host first. `coop.fix tribe.mirror_species off`: as before.
static bool g_mirror_species = true;
COOP_FIX("tribe.mirror_species", "BUG-9301", g_mirror_species,
         "tribe: a guest's copies of the host's villages wear the host's species and outfit (not this game's)");
static uint32_t g_species_fixed, g_species_members, g_species_wanted;
static std::string g_species_last; // `coop.tribe species`: the last change
static std::vector<uint32_t> g_species_host; // guest: the host's species of each host tribe (the last TRBI)
struct SpeciesSeen { uint32_t want = 0; double since = 0, tried = -10; };
static std::unordered_map<void*, SpeciesSeen> g_species_seen; // a local tribe -> the host's species it lacks, since when
static bool species_off(void* t, uint32_t a, uint32_t b) // a member or slot 0 of t wears neither a nor b
{
    auto wrong = [&](uint32_t k) { return k && k != a && k != b; };
    void* s0 = skg::readable((uint8_t*)t + 0x18CC, 4) ? F<void*>(t, 0x18CC) : nullptr;
    if (s0 && skg::readable((uint8_t*)s0 + 0x504, 4) && wrong(F<uint32_t>(s0, 0x504))) return true;
    for (void* c : members(t))
        if (!g_detached.count(c) && wrong(game::species_key(c).instance)) return true;
    return false;
}
struct SpeciesJob { void* t; uint32_t serial; game::Key want; uint32_t host; };
static void species_apply(void* u)
{
    SpeciesJob j = *(SpeciesJob*)u;
    delete (SpeciesJob*)u;
    static uintptr_t set_tribe = H->sym("SporeCoop::Tribe_SetSpeciesProfile"),
                     set_member = H->sym("Simulator::cCreatureAnimal::SetSpecies");
    if (!g_mirror_species || !set_tribe || !set_member || !active() || !is_guest() || local_play()) return;
    auto tribes = all_tribes();
    if (std::find(tribes.begin(), tribes.end(), j.t) == tribes.end() || game::object_serial(j.t) != j.serial) return;
    void* profile = game::species_by_key(j.want);
    if (!profile || !species_off(j.t, j.want.instance, j.host)) return;
    std::unordered_set<uint32_t> wrong;
    unsigned n = 0, slots = 0;
    for (void* c : members(j.t)) {
        const uint32_t k = game::species_key(c).instance;
        if (g_detached.count(c) || !k || k == j.want.instance || k == j.host) continue;
        wrong.insert(k);
        thiscall<bool>(set_member, c, profile, F<int>(c, kAgeOff), true);
        n++;
    }
    for (int i = 0; i < 14; ++i) {
        void* old = F<void*>(j.t, 0x18CC + 4 * i);
        const uint32_t k = old && skg::readable((uint8_t*)old + 0x504, 4) ? F<uint32_t>(old, 0x504) : 0;
        if (k && k != j.want.instance && k != j.host && (i == 0 || wrong.count(k))) {
            if (i == 0) wrong.insert(k);
            thiscall<void>(set_tribe, j.t, profile, i);
            slots++;
        }
    }
    g_species_fixed++;
    g_species_members += n;
    char b[200];
    snprintf(b, sizeof b, "tribe %p: %u members and %u slots to %08X (host %08X; wore %u other species)", j.t, n, slots,
             j.want.instance, j.host, (unsigned)wrong.size());
    g_species_last = b;
    H->log(M, SK_INFO, "tribe: the host's species for a village here: %s (BUG-9301)", b);
}
// `p`: the tribe table after the trailer (as make_npc_tribes)
static void mirror_species_check(const uint8_t* p, size_t len, size_t ntribes)
{
    uint32_t tag;
    memcpy(&tag, p, 4);
    if (tag != kTribeInfoTag || len < 5 || p[4] != ntribes || len < 5 + ntribes * kTribeInfo) return;
    g_species_host.assign(ntribes, 0); // (`coop.tribe species`: the host's key and this game's for it, by host index)
    for (size_t i = 0; i < ntribes; i++) memcpy(&g_species_host[i], p + 5 + i * kTribeInfo, 4);
    if (!g_mirror_species || !is_guest() || local_play() || (g_outfit.token && g_outfit.world == modes::current_world()) ||
        world::load_queued() || world::save_busy() || world::cinematic_playing())
        return;
    const double now = H->time_seconds();
    for (size_t i = 0; i < ntribes && i < g_local_tribe_of.size(); i++) {
        void* t = g_local_tribe_of[i];
        if (!t) continue;
        const uint8_t* e = p + 5 + i * kTribeInfo;
        game::Key k;
        memcpy(&k.instance, e, 4);
        memcpy(&k.type, e + 4, 4);
        memcpy(&k.group, e + 8, 4);
        if (!k.instance) continue; // no member on the host yet
        creations::Key lk = creations::local_species({k.instance, k.type, k.group});
        game::Key want{lk.instance ? lk.instance : k.instance, lk.instance ? lk.type : k.type, lk.instance ? lk.group : k.group};
        if (!species_off(t, want.instance, k.instance)) { g_species_seen.erase(t); continue; }
        SpeciesSeen& seen = g_species_seen[t];
        if (seen.want != want.instance) seen = {want.instance, now, -10}; // (a new difference: mapped the same for 2 s first)
        if (now - seen.since < 2.0 || now - seen.tried < 3.0) continue;
        seen.tried = now;
        if (!game::species_by_key(want)) { // a species this game lacks: the host sends it, the next try applies it
            creations::want_species({k.instance, k.type, k.group});
            g_species_wanted++;
            continue;
        }
        H->run_outside_frame(species_apply, new SpeciesJob{t, game::object_serial(t), want, k.instance});
    }
    if (g_species_seen.size() > 64) g_species_seen.clear();
}

static std::vector<uint16_t> guest_village_ids(bool selected_only = false);

// BUG-0483: a whole village (tribe, hut, tools, food mat, members) stood in a guest's game only (the
// detector's Tribe:guest_only:tribe and the rest, after the live Creature -> Tribe change of campaign_ct).
// Two ways a guest's game keeps a tribe the host's has not:
// * the guest's own cNpcTribeController forms one (its vt 0x24, 0xCC6440: the nearest spawn marker, the
//   next species of its list, SpawnNpcTribe; docs/re/tribe.md#tribe-npc-forming): the host forms its own at
//   its own time and place and the guests make each of the host's (tribe.npc_tribes), so a guest's own
//   forming only adds a village nobody else has. On a guest in a session it does not run.
// * the host's game no longer has the tribe the guest's was mapped to (a tribe gone on the host, or one the
//   guest's game had in its world and the host's not): its members were never touched (the end of a cycle
//   removes only the unknown members of mapped tribes). After 5 s unmapped in complete cycles they go too.
// `coop.fix tribe.guest_tribes off`: the guest's game forms and keeps its own tribes (0.7.4).
static bool g_guest_tribes_fix = true;
COOP_FIX("tribe.guest_tribes", "BUG-0483", g_guest_tribes_fix,
         "tribe: a guest's game forms no NPC tribe of its own, and empties tribes the host no longer has");
static uint32_t g_forms_blocked, g_forms_run, g_unmapped_removed;
static std::unordered_map<void*, double> g_unmapped_since;

// BUG-0571: "villages are founded much faster than in the single-player game". The host's NPC tribe controller
// (0xCC6A90, the update of cNpcTribeController) forms the planet's third tribe when its goal history is empty
// (TribeStage +0x40, mGoalProgressHistory: no village allied or conquered yet) as soon as the player tribe's food
// (its vt 0xA4) is over the property 0x4C87E711 (default 100), and then the fourth and the fifth at once (with 3 or 4
// tribes it forms every second until its list is used up): measured the same alone and in a session (2 s after the
// food passed 100, lab 20261105-113252 / 20261105-113623). In a session that food is the whole party's: every player's
// members gather into the one player tribe, and the co-op's own rewards add to it (an epic killed together 80, a
// partner's heal 5), so the threshold came after a fraction of a single player's time (3.8 min in the player's
// session, food under 100 for most of it was the party's). The host's game alone decides (a guest's controller
// forms none, tribe.guest_tribes): it now forms the third tribe on food only when the food is over the threshold
// times the players in the session, the pace of one player's tribe. A goal done still forms it at once, as alone.
// `coop.fix tribe.form_pace off`: the game's own threshold for the party (0.7.7).
static bool g_form_pace_fix = true;
COOP_FIX("tribe.form_pace", "BUG-0571", g_form_pace_fix,
         "tribe: new villages appear when the party's food reaches what one player's tribe needs alone, times the players");
static uint32_t g_forms_paced;
static double g_pace_checked = -10;
static bool g_pace_hold;
static std::string g_pace_last; // tests: the last decision
static bool pace_holds(double now)
{
    if (!g_form_pace_fix || !is_host() || game::mode_id() != modes::kTribe || !C.sess)
        return false;
    if (now - g_pace_checked < 1.0) // (the controller calls again every frame while it is held: decided once a second)
        return g_pace_hold;
    g_pace_checked = now;
    g_pace_hold = false;
    size_t players = C.sess->players().size();
    static uintptr_t a_Stage = H->sym("SporeCoop::cTribeUI_Get"), a_PropInt = H->sym("SporeCoop::App_GetPropInt"),
                     a_Props = H->sym("SporeCoop::TribeProps_ptr");
    void* pt = player_tribe();
    void* stage = a_Stage ? skg::cdecl_call<void*>(a_Stage) : nullptr;
    if (players < 2 || !pt || !stage || !skg::readable((uint8_t*)stage + 0x40, 8))
        return false;
    if (F<void*>(stage, 0x40) != F<void*>(stage, 0x44)) // a goal done: the game's own rule
        return false;
    // Lineages village mode: the partner founders' villages are player villages, not NPC ones (as in h_NounData's
    // count view), so they are not counted (BUG-9135: every partner seat's; seat 1's before)
    struct Count {
        size_t tribes = 0;
        std::array<uint32_t, founders::kMaxSeats> skip{};
    } count;
    for (size_t seat = 1; seat < founder_seats(); ++seat) count.skip[seat] = g_order_roster.entries[seat].faction;
    game::for_each_object(
        [](void* o, uint32_t noun, void* u) {
            auto* c = (Count*)u;
            if (noun != kTribeNoun) return true;
            const uint32_t faction = F<uint32_t>(o, 0x30);
            if (!faction || std::find(c->skip.begin(), c->skip.end(), faction) == c->skip.end())
                ++c->tribes;
            return true;
        },
        &count);
    size_t tribes = count.tribes;
    if (tribes != 2) // (1: the first neighbour after 25 s; 3 / 4 / 5: the game's rule, the threshold is passed)
        return false;
    int threshold = 100;
    void* props = a_Props ? *(void**)a_Props : nullptr;
    if (a_PropInt && props)
        threshold = skg::cdecl_call<int>(a_PropInt, props, 0x4C87E711u, 100);
    int food = vcall<int>(pt, 0xA4 / 4);
    g_pace_hold = food <= threshold * (int)players;
    char b[128];
    snprintf(b, sizeof b, "food %d, threshold %d x %u players: %s", food, threshold, (unsigned)players,
             g_pace_hold ? "held" : "forms");
    g_pace_last = b;
    return g_pace_hold;
}

// ---- upstream SporeCoop BUG-1233, BUG-1238, BUG-1392 (0.7.15 .. 0.7.16), ported 2026-12-01 (BUG-9382, decision 9A A).
// More players mean more NPC villages: a 3-4 player Tribe campaign reaches the end of the controller's species list
// (upstream saw 454 caught faults and a host crash in a 4-player campaign).
struct FormSpecies {
    int tribes = -1, slots = -1, species = -1; // tribe nouns, its property list's count, the species list's size
    bool past = false;                         // the next species would be read past the list's end
};
// BUG-1233: NpcTribeController_FormTribe 0xCC6440 takes the next tribe's species from the controller's list
// (+0xD0..+0xD4) at index min(size, tribes - 1) (0xCC6521: `cmp size, tribes - 1; jl` keeps the size), not
// min(size - 1, tribes - 1): with as many tribes as species or more, it reads the dword after the list's end and
// passes it + 0x504 to IBakeManager vt 0x1C (0x406EF0 reads [key + 8]). Its only guard before is the property list
// (TribeProps_ptr, key at +0xFC): tribes x 2 <= its count. The list is built per pair of that property list, only for
// the archetypes the species manager has a species for (0xCC6160), or from the saved keys (+0x7C, 0xCC7140), so it can
// hold fewer than count / 2. The game's update (0xCC6A90) calls FormTribe once a second with 3-4 tribes (5 after three
// goals): from then on every call read garbage. Seen in a 4-player campaign (final check 20261117-154911): 454 faults
// the game's handler caught (one a second from the fourth village's fall on), the frame cut off on three test
// commands, and the fourth crashed the host. `coop.fix tribe.form_species off`: the game's own read (0.7.14).
static bool g_form_species_fix = true;
COOP_FIX("tribe.form_species", "BUG-1233", g_form_species_fix,
         "tribe: the NPC tribe controller forms no village once its list of species for new villages is used up (it "
         "read past the list and the game could crash)");
static uint32_t g_forms_past;
static std::string g_form_species_last;

static bool form_species_state(void* ctrl, FormSpecies& s)
{
    s = FormSpecies{};
    static uintptr_t a_Props = H->sym("SporeCoop::TribeProps_ptr"), a_Arr = H->sym("App::Property::GetArrayUInt32"),
                     a_Mgr = H->sym("Simulator::cGameNounManager::Get"),
                     a_Data = H->sym("Simulator::cGameNounManager::GetData"),
                     a_Cb1 = H->sym("SporeCoop::MissionNouns_Cb1"), a_Cb2 = H->sym("SporeCoop::MissionNouns_Cb2"),
                     a_Cb3 = H->sym("SporeCoop::TribeNouns_Cb3"), a_Cb4 = H->sym("SporeCoop::TribeNouns_Cb4");
    if (!ctrl || !skg::readable((uint8_t*)ctrl + 0xD0, 0x30) || !a_Props || !a_Arr || !a_Mgr || !a_Data || !a_Cb1 ||
        !a_Cb2 || !a_Cb3 || !a_Cb4)
        return false;
    // the tribe nouns as FormTribe counts them (0xCC6478: GetData with the same callbacks, (+8 - +4) / 4)
    void* nm = skg::cdecl_call<void*>(a_Mgr);
    void* list = nm ? skg::thiscall<void*>(a_Data, nm, a_Cb1, a_Cb2, a_Cb3, a_Cb4, kTribeNoun) : nullptr;
    if (!skg::readable(list, 12))
        return false;
    s.tribes = (int)((F<uintptr_t>(list, 8) - F<uintptr_t>(list, 4)) / 4);
    void* props = *(void**)a_Props;
    int n = 0;
    void* data = nullptr;
    if (!props || !skg::cdecl_call<char>(a_Arr, props, F<uint32_t>(ctrl, 0xFC), &n, &data))
        return false;
    s.slots = n;
    void** lb = F<void**>(ctrl, 0xD0);
    void** le = F<void**>(ctrl, 0xD4);
    s.species = le >= lb ? (int)(le - lb) : -1;
    // FormTribe reads the list only past its property-list guard and with a non-empty list (0xCC650C)
    s.past = s.species > 0 && s.tribes * 2 <= s.slots && s.tribes - 1 >= s.species;
    char b[160];
    snprintf(b, sizeof b, "tribes %d, property list %d (x2 needed %d), species list %d: %s", s.tribes, s.slots,
             s.tribes * 2, s.species, s.past ? "the next species would be read past the list" : "in the list");
    g_form_species_last = b;
    return true;
}

static double g_species_checked = -10;
static bool g_species_hold;
static bool species_holds(void* ctrl, double now)
{
    if (!g_form_species_fix || !a_NpcCtrl)
        return false;
    // the update calls again every frame while it is held (its timer is reset only inside FormTribe): decided once a
    // second; a test command (coop.tribe form) decides now
    if (now - g_species_checked < 1.0 && now >= g_species_checked)
        return g_species_hold;
    g_species_checked = now;
    FormSpecies s;
    g_species_hold = form_species_state(ctrl, s) && s.past;
    // BUG-1238: a list shorter than the villages the property list allows, said once per list (triage)
    static int logged_species = -1, logged_slots = -1;
    if (s.species >= 0 && s.slots > 0 && s.species * 2 < s.slots &&
        (s.species != logged_species || s.slots != logged_slots)) {
        logged_species = s.species;
        logged_slots = s.slots;
        H->log(M, SK_INFO, "tribe: the NPC tribe controller has %d species for %d NPC villages (property list %d)",
               s.species, s.slots / 2, s.slots);
    }
    return g_species_hold;
}
static void form_species_recheck() { g_species_checked = -10; }

// BUG-1392 (lab 20261121-003202 tribe_form_species): the decision above is kept for a second, and the game's own update
// calls FormTribe one second (of game time: the timer 0x157E940 FormTribe sets to 1.0, counted down by the frames' dt)
// after the last call. A call that formed a village kept its "in the list" answer, made with one tribe fewer: when the
// next call came 0.998 s of our clock later, it took that answer and the game read past the list once (the host's fault
// at 0x406EFF, FormTribe+0x119, the same signature as BUG-1233). Now a call that reached the game's FormTribe drops the
// answer: the next call decides with the tribes it has (a held call does not reach it: the update's every-frame calls
// still use the second's answer). `coop.fix tribe.form_species_fresh off`: the answer kept for its second (0.7.14).
static bool g_form_species_fresh_fix = true;
COOP_FIX("tribe.form_species_fresh", "BUG-1392", g_form_species_fresh_fix,
         "tribe: the check that stops the NPC tribe controller reading past its list of species is made again after each "
         "village it forms (the next call less than a second later could still read past it and the game could crash)");
static uint32_t g_forms_fresh; // tests: answers dropped after a call that reached FormTribe
static void form_species_formed()
{
    if (g_form_species_fresh_fix) {
        g_forms_fresh++;
        form_species_recheck();
    }
}

// BUG-1238: with the list used up (BUG-1233) no village formed any more, and on a planet whose list is shorter than its
// property list allows (the final check's campaign planet: 4 species, 5 NPC villages) the stage's fifth goal never
// came: the campaign stood at "no village left to raid (goal bar 4 of 5)". The index min(size, tribes - 1) is one past
// what the code obviously means (min(size - 1, tribes - 1): the last species for every tribe after the list; the game's
// own list repeats a species now and then: two archetypes picked the same one, lab 20261118-004440), so the
// call now sees the list as long as the tribes, its last species repeated: the next village takes the list's last species,
// with the archetype of its own pair of the property list, as many villages as the property list allows. Only for the
// call: the game's list (and the keys it saves, +0x7C) stays as the game built it. Room for the pointers: the list's
// capacity, else the game's own EASTL insert (0xB96750, as 0xCC7140 grows it). Not on a guest
// (tribe.guest_tribes: the host's villages come as copies). `coop.fix tribe.form_last_species off`: no village (BUG-1233).
static bool g_last_species_fix = true;
COOP_FIX("tribe.form_last_species", "BUG-1238", g_last_species_fix,
         "tribe: once the list of species for new villages is used up, the next village takes its last species (the "
         "stage's last villages never came and the goal bar could not be filled)");
static uint32_t g_forms_last;
static void* form_last_species(void* ctrl, int arg, int size, int tribes)
{
    static uintptr_t a_Insert = H->sym("SporeCoop::EASTL_VectorPtr_InsertValue");
    auto* vec = (uint8_t*)ctrl + 0xD0;
    void** lb = F<void**>(ctrl, 0xD0);
    if (size <= 0 || tribes <= size || tribes > 64 || !lb || F<void**>(ctrl, 0xD4) != lb + size || !skg::readable(lb, size * 4u))
        return nullptr;
    void* last = lb[size - 1];
    // the list as long as the tribes, its last species repeated: FormTribe's index tribes - 1 is then that last one
    for (int n = size; n < tribes; n++) {
        void** le = F<void**>(ctrl, 0xD4);
        if (le < F<void**>(ctrl, 0xD8)) {
            *le = last;
            F<void**>(ctrl, 0xD4) = le + 1;
        } else if (a_Insert) {
            skg::thiscall<void>(a_Insert, vec, (void*)le, (void*)&last); // the game's own grow (new storage, the old freed)
        }
        if (F<void**>(ctrl, 0xD4) != F<void**>(ctrl, 0xD0) + n + 1) { // (no room and no insert: as BUG-1233, nothing)
            F<void**>(ctrl, 0xD4) = F<void**>(ctrl, 0xD0) + size;
            return nullptr;
        }
    }
    g_forms_last++;
    g_forms_run++;
    void* r = o_Form(ctrl, arg);
    form_species_formed(); // BUG-1392
    // back to the game's size (FormTribe neither grows nor moves the list; the slots past it keep the repeated species)
    F<void**>(ctrl, 0xD4) = F<void**>(ctrl, 0xD0) + size;
    if (g_forms_last <= 5)
        H->log(M, SK_INFO, "tribe: the NPC tribe controller's list of species is used up (%s): the village took its last "
                           "species (tribe.form_last_species)", g_form_species_last.c_str());
    return r;
}

static void* SK_THISCALL h_Form(void* self, int arg)
{
    if (is_host())
        ++g_form_calls; // Lineages diagnostics (BUG-9002)
    // Lineages two-village mode (BUG-9002): a guest following the host forms no village of its own
    if (g_guest_order_mode && is_guest() && game::mode_id() == modes::kTribe && !local_play()) {
        ++g_form_skipped;
        return nullptr;
    }
    if (g_guest_tribes_fix && g_npc_tribes_fix && is_guest() && game::mode_id() == modes::kTribe) {
        if (g_forms_blocked++ < 5)
            H->log(M, SK_INFO, "tribe: this game's NPC tribe controller would form a tribe: not on a guest (tribe.guest_tribes)");
        return nullptr;
    }
    if (species_holds(self, H->time_seconds())) { // upstream BUG-1233 / BUG-1238
        FormSpecies s;
        if (g_last_species_fix && form_species_state(self, s) && s.past && s.species > 0) {
            form_species_recheck(); // the next call decides again (this one forms: the update waits a second now)
            return form_last_species(self, arg, s.species, s.tribes);
        }
        if (g_forms_past++ % 600 == 0)
            H->log(M, SK_INFO, "tribe: the NPC tribe controller would read its next species past its list: no village "
                               "formed (%s) (tribe.form_species)", g_form_species_last.c_str());
        return nullptr;
    }
    if (pace_holds(H->time_seconds())) {
        if (g_forms_paced++ % 600 == 0)
            H->log(M, SK_INFO, "tribe: the NPC tribe controller would form the third tribe: %s (tribe.form_pace)", g_pace_last.c_str());
        return nullptr;
    }
    g_forms_run++;
    void* r = o_Form(self, arg);
    form_species_formed(); // upstream BUG-1392: the tribes may have changed
    return r;
}
static void unmapped_tick(const std::vector<void*>& locals, void* pt, double now)
{
    if (!g_guest_tribes_fix)
        return;
    std::unordered_map<void*, double> keep;
    for (void* t : locals) {
        if (t == pt || std::find(g_local_tribe_of.begin(), g_local_tribe_of.end(), t) != g_local_tribe_of.end())
            continue;
        auto it = g_unmapped_since.find(t);
        double since = it == g_unmapped_since.end() ? now : it->second;
        keep[t] = since;
        if (now - since < 5.0)
            continue;
        auto ms = members(t);
        if (!ms.empty()) {
            net::Vec3 p = tribe_pos(t);
            H->log(M, SK_INFO, "tribe: a tribe of this game at (%.0f %.0f %.0f) the host has not: its %u members go (tribe.guest_tribes)",
                   p.x, p.y, p.z, (unsigned)ms.size());
        }
        for (void* c : ms) {
            g_gid_of.erase(c);
            remove_member(c);
            g_unmapped_removed++;
        }
    }
    g_unmapped_since.swap(keep);
}

// W2 (BUG-0564, realign.villages): a village of this guest's game the host's whole-planet list has not on two
// lists in a row (realign.cpp) goes with the game's own removal, cGameNounManager::DestroyInstance of the tribe
// (the Civ raid's last step, docs/re/civ.md#civ-tribe-raids: its hut, tools, food mat and bundles go with it).
// BUG-0483 emptied such a tribe of its members only: the tribe, its hut and its map mark stayed. Never the
// player tribe, never a tribe the member sync maps to a host tribe now, never while a cinematic
// plays (an actor of it); the members go first through RemoveMember as unmapped_tick does.
int remove_village(void* t)
{
    if (!t || !is_guest() || game::mode_id() != modes::kTribe || t == player_tribe())
        return 0;
    if (std::find(g_local_tribe_of.begin(), g_local_tribe_of.end(), t) != g_local_tribe_of.end())
        return 0;
    if (game::cinematic_playing())
        return -1;
    for (auto it = g_npc_tribe_made.begin(); it != g_npc_tribe_made.end();) // made for a host tribe gone since
        it = it->second == t ? g_npc_tribe_made.erase(it) : std::next(it);
    for (void* c : members(t)) {
        g_gid_of.erase(c);
        remove_member(c);
        g_unmapped_removed++;
    }
    g_unmapped_since.erase(t);
    g_ours_t.erase(t);
    wsync::village_gone(t); // BUG-0942: the game's goal card of this village
    game::destroy_creature(t); // (not an animal: DestroyInstance at once)
    return 1;
}

// BUG-0777: a hut the host's game saw fall falls in this guest's game too, through the game's own blow (the hut's
// combatant TakeDamage vt 0x18, its remaining health and a little more, the attacker a member of the player tribe):
// the game's own defeat follows (the death message, the village's conquered flag +0x556, the goal mission's end).
// 1 dealt, 0 nothing to do, -1 not now (a cinematic plays).
static int fell_hut_by(void* hut, int owner);
int fell_hut(void* hut)
{
    if (!is_guest())
        return 0;
    return fell_hut_by(hut, -1);
}
static int fell_hut_by(void* hut, int owner) // owner >= 0: the attacker a member of that player if there is one
{
    if (!hut || game::mode_id() != modes::kTribe || !skg::readable(hut, 0x160))
        return 0;
    if (F<int>(hut, 0x120 + 0x34) == 2)
        return 0;
    if (game::cinematic_playing())
        return -1;
    void* pt = player_tribe();
    void* att = nullptr;
    if (pt)
        for (void* c : members(pt))
            if (is_citizen(c) && !game::is_dead(c) && (!att || (owner >= 0 && owner_of(c) == owner))) {
                att = c;
                if (owner < 0 || owner_of(c) == owner)
                    break;
            }
    static const float zero[3] = {0, 0, 0}; // the hit direction must not be null
    float hp = F<float>(hut, 0x120 + 0x38);
    vcall<int>((uint8_t*)hut + 0x120, 0x18 / 4, hp + 10.f, 0xFFFFFFFFu, 0, zero, att ? (uint8_t*)att + 0x5A8 : nullptr);
    H->log(M, SK_INFO, "tribe: a hut falls here (health %.1f, attacker %p of player %d): state %d (BUG-0777 / BUG-0879)", hp, att,
           att ? (int)owner_of(att) : -1, F<int>(hut, 0x120 + 0x34));
    return 1;
}

// BUG-0777: a village the host's game conquered: its hut falls here (fell_hut); a village without a standing hut
// gets the game's own conquered flag (cTribe_SetConquered: +0x556, its view effect, its food bundles go), which the
// goal mission's update (0xC2F750) reads to end the mission. 1 done, 0 nothing to do, -1 not now.
int conquer_village(void* t)
{
    if (!t || !is_guest() || game::mode_id() != modes::kTribe || t == player_tribe() || !skg::readable(t, 0x557))
        return 0;
    if (F<uint8_t>(t, 0x556))
        return 0;
    void* hut = skg::readable(t, 0x36C) ? F<void*>(t, 0x368) : nullptr;
    if (hut && skg::readable(hut, 0x160) && F<int>(hut, 0x120 + 0x34) != 2)
        return fell_hut(hut);
    static uintptr_t a_SetConquered = H->sym("SporeCoop::cTribe_SetConquered");
    if (!a_SetConquered)
        return 0;
    if (game::cinematic_playing())
        return -1;
    thiscall<void>(a_SetConquered, t, 1);
    H->log(M, SK_INFO, "tribe: the village %p the host's game conquered is conquered here (hut %p) (BUG-0777)", t, hut);
    return 1;
}

// BUG-0879: guest, the conquered flag of every NPC village as last seen; a village this game conquers while the host
// is away goes to the host
static std::unordered_map<void*, uint8_t> g_conq_seen;
static void away_conquest_tick(double now)
{
    static double next;
    if (now < next || !is_guest())
        return;
    next = now + 0.5;
    void* pt = player_tribe();
    std::unordered_map<void*, uint8_t> seen;
    for (void* t : all_tribes()) {
        if (t == pt || !skg::readable(t, 0x557))
            continue;
        uint8_t f = F<uint8_t>(t, 0x556);
        auto it = g_conq_seen.find(t);
        if (f && it != g_conq_seen.end() && !it->second && g_away_conquest_fix && local_play()) {
            net::Vec3 p = tribe_pos(t);
            net::Writer w;
            w.u8(CMD_CONQUER);
            w.u8(0);
            w.u32(0);
            write_target(w, Target{});
            w.f32(p.x); w.f32(p.y); w.f32(p.z);
            C.sess->send_reliable_to(0, net::MSG_TRIBE_CMD, w);
            g_conquests_sent++;
            H->log(M, SK_INFO, "tribe: this game conquered the village at (%.0f %.0f %.0f) while the host is away: sent to the host (BUG-0879)",
                   p.x, p.y, p.z);
            if (C.feed)
                C.feed("your conquest waits: " + C.sess->name_of(0) + " (host) is away, it is made when the host is back");
        }
        seen[t] = f;
    }
    g_conq_seen.swap(seen);
}

// BUG-0879: host, a guest's game conquered the NPC village at p while this game was away: its hut falls here
static void conquer_on_host(uint8_t from, const net::Vec3& p)
{
    void* pt = player_tribe();
    void* best = nullptr;
    float bd = 40.f;
    for (void* t : all_tribes()) {
        float d = net::dist(tribe_pos(t), p);
        if (t != pt && d < bd && skg::readable(t, 0x557)) {
            bd = d;
            best = t;
        }
    }
    void* hut = best && skg::readable(best, 0x36C) ? F<void*>(best, 0x368) : nullptr;
    int r = best && !F<uint8_t>(best, 0x556) ? fell_hut_by(hut, from) : 0;
    if (r > 0) {
        g_conquests_done++;
        H->log(M, SK_INFO, "tribe: player %u conquered the village at (%.0f %.0f %.0f) while this game was away: conquered here (BUG-0879)",
               (unsigned)from, p.x, p.y, p.z);
    } else {
        g_conquests_refused++;
        H->log(M, SK_INFO, "tribe: player %u's conquest of the village at (%.0f %.0f %.0f) not made here: %s (BUG-0879)", (unsigned)from,
               p.x, p.y, p.z, !best ? "no village there" : F<uint8_t>(best, 0x556) ? "already conquered" : r < 0 ? "a cinematic plays" : "no standing hut");
    }
}

// W4 (BUG-9271): a part of the host's village table (MSG_TRIBE_VILLAGES); complete, it stands for the table the
// state's chunks no longer carry
static void guest_villages(net::Reader& r)
{
    const uint16_t cycle = r.u16();
    const uint8_t part = r.u8(), parts = r.u8(), total = r.u8(), first = r.u8(), count = r.u8(), flags = r.u8();
    if (!r.ok() || !parts || part >= parts || !total || total > 32 || first + count > total || (flags & ~3))
        return;
    if (g_vt.got.empty() || g_vt.cycle != cycle || g_vt.total != total || g_vt.parts != parts || g_vt.flags != flags) {
        g_vt = {};
        g_vt.cycle = cycle;
        g_vt.total = total;
        g_vt.parts = parts;
        g_vt.flags = flags;
        g_vt.got.assign(parts, false);
        g_vt.htribes.assign(total, {});
        g_vt.info.assign(total, {});
        g_vt.chiefs.assign(total, 0);
    }
    if (g_vt.got[part])
        return;
    std::vector<VFood> food;
    bool sep = false;
    for (int i = 0; i < count && r.ok(); i++) {
        net::Vec3 p;
        p.x = r.f32(); p.y = r.f32(); p.z = r.f32();
        const uint8_t f = r.u8();
        if (f & ~7 || ((f & 4) && !(f & 1)))
            return;
        g_vt.htribes[first + i] = {p, (f & 1) != 0};
        sep |= (f & 4) != 0;
        if (f & 2) {
            VFood v{(uint8_t)(first + i), r.u32(), r.f32()};
            if (!v.species || !std::isfinite(v.amount) || v.amount < 0 || v.amount > 1000000)
                return;
            food.push_back(v);
        }
    }
    if (flags & 1)
        for (int i = 0; i < count && r.ok(); i++) {
            const uint32_t k[3] = {r.u32(), r.u32(), r.u32()};
            auto& e = g_vt.info[first + i];
            memcpy(e.data(), k, 12);
            e[12] = r.u8();
        }
    if (flags & 2)
        for (int i = 0; i < count && r.ok(); i++)
            g_vt.chiefs[first + i] = r.u16();
    if (!r.ok())
        return;
    g_vt.separate_food |= sep;
    g_vt.food.insert(g_vt.food.end(), food.begin(), food.end());
    g_vt.got[part] = true;
    g_vt_got++;
    if (std::all_of(g_vt.got.begin(), g_vt.got.end(), [](bool b) { return b; }) &&
        g_vt.food.size() <= tribe_seats::max_food_entries(g_multi_founders) && (g_vt.separate_food || g_vt.food.empty())) {
        g_vt.complete = true;
        g_vt_ready = g_vt;
    }
}

static void guest_state(net::Reader& r)
{
    uint16_t cycle = r.u16();
    uint8_t chunk = r.u8(), chunks = r.u8(), nt = r.u8();
    const bool apart = nt == kVillagesApart; // W4: the table came in MSG_TRIBE_VILLAGES (its last complete one)
    if (apart && (!g_vt_ready.complete || (uint16_t)(cycle - g_vt_ready.cycle) > 20))
        return;
    if (apart)
        nt = 0;
    if (!r.ok() || nt > 32 || !net::cycle_chunk_ok(chunk, chunks))
        return;
    bool started = false;
    if (!g_cyc.begin(cycle, g_cycle_order_fix, &started))
        return; // a late chunk of an older cycle
    if (started)
        g_cycle_ids.clear();
    std::vector<std::pair<net::Vec3, bool>> htribes;
    std::vector<VFood> food;
    bool separate_food = false;
    for (int i = 0; i < nt && r.ok(); i++) {
        net::Vec3 p;
        p.x = r.f32(); p.y = r.f32(); p.z = r.f32();
        uint8_t flags = r.u8();
        if (flags & ~7 || ((flags & 4) && !(flags & 1))) return;
        htribes.push_back({p, (flags & 1) != 0});
        separate_food |= (flags & 4) != 0;
        if (flags & 2) {
            VFood f{(uint8_t)i, r.u32(), r.f32()};
            if (!f.species || !std::isfinite(f.amount) || f.amount < 0 || f.amount > 1000000 ||
                food.size() >= tribe_seats::max_food_entries(g_multi_founders)) return; // every founder village's (BUG-9135)
            food.push_back(f);
        }
    }
    if (apart) {
        htribes = g_vt_ready.htribes;
        food = g_vt_ready.food;
        separate_food = g_vt_ready.separate_food;
        g_vt_used++;
    }
    if (!r.ok() || (!separate_food && !food.empty()))
        return;
    // host tribe index -> local tribe (the player tribe directly, others by position)
    auto locals = all_tribes();
    void* pt = player_tribe();
    g_local_tribe_of.assign(htribes.size(), nullptr);
    for (size_t i = 0; i < htribes.size(); i++) {
        if (htribes[i].second) {
            g_local_tribe_of[i] = pt;
            continue;
        }
        float best = 40.f;
        for (void* t : locals) {
            float d = net::dist(tribe_pos(t), htribes[i].first);
            if (t != pt && d < best) {
                best = d;
                g_local_tribe_of[i] = t;
            }
        }
    }
    double now = H->time_seconds();
    uint8_t n = r.u8();
    // BUG-0365: the host's clock after the entries (none from a host before 0.7.3.4)
    bool timed = false;
    uint32_t host_ms = 0;
    // BUG-0381: the tribe table's species / archetype after the trailer (a host with tribe.npc_tribes)
    size_t extra = r.ok() && r.left() >= n * kEntry + kTrailerSize ? r.left() - n * kEntry - kTrailerSize : 0;
    g_remote_rescues = {};
    { // by founder seat: TRRV (two seats), TRRS (3+, BUG-9135; tribe_seats.h)
        tribe_seats::Rescues rescues;
        const size_t used = tribe_seats::read_rescues(r.cur() + r.left() - extra, extra, rescues, g_multi_founders);
        extra -= used;
        for (size_t seat = 0; used && seat < g_remote_rescues.size(); ++seat) {
            const auto& rescue = rescues[seat];
            if (rescue.member && rescue.tenths <= tribe_seats::kMaxRescueTenths) // BUG-9118: up to 30 s
                g_remote_rescues[seat] = {rescue.member, now + rescue.tenths / 10.0};
        }
    }
    std::vector<uint16_t> native_chiefs;
    const size_t chiefs_bytes = 5 + htribes.size() * 2;
    if (extra >= chiefs_bytes) {
        net::Reader tail(r.cur() + n * kEntry + kTrailerSize + extra - chiefs_bytes, chiefs_bytes);
        if (tail.u32() == kNativeChiefsTag) {
            if (tail.u8() != htribes.size()) return;
            for (size_t i = 0; i < htribes.size(); ++i) native_chiefs.push_back(tail.u16());
            extra -= chiefs_bytes;
        }
    }
    bool info = extra >= 5 && extra == 5 + (size_t)r.cur()[n * kEntry + kTrailerSize + 4] * kTribeInfo;
    if (r.ok() && r.left() >= n * kEntry + kTrailerSize && (!extra || info)) {
        const uint8_t* t = r.cur() + n * kEntry;
        uint32_t magic;
        memcpy(&magic, t, 4);
        memcpy(&host_ms, t + 4, 4);
        timed = magic == kStateTrailer;
    }
    if (info && timed) {
        make_npc_tribes(r.cur() + n * kEntry + kTrailerSize, extra, htribes, locals);
        mirror_species_check(r.cur() + n * kEntry + kTrailerSize, extra, htribes.size()); // BUG-9301
    }
    if (apart && (g_vt_ready.flags & 2) && g_vt_ready.chiefs.size() == htribes.size())
        native_chiefs = g_vt_ready.chiefs;
    if (apart && timed && (g_vt_ready.flags & 1)) { // the species info as the chunk's own block would carry it
        std::vector<uint8_t> blk(5 + htribes.size() * kTribeInfo);
        const uint32_t tag = kTribeInfoTag;
        memcpy(blk.data(), &tag, 4);
        blk[4] = (uint8_t)htribes.size();
        for (size_t i = 0; i < htribes.size() && i < g_vt_ready.info.size(); i++)
            memcpy(blk.data() + 5 + i * kTribeInfo, g_vt_ready.info[i].data(), kTribeInfo);
        make_npc_tribes(blk.data(), blk.size(), htribes, locals);
    }
    g_mirror_timed += timed;
    for (int i = 0; i < n && r.ok(); i++) {
        uint16_t id = r.u16();
        GMember m;
        m.tribe = r.u8(); m.owner = r.u8(); m.age = r.u8();
        m.body = (m.age & kBodyBit) != 0; // BUG-0620
        m.age &= (uint8_t)~kBodyBit;
        m.pos.x = r.f32(); m.pos.y = r.f32(); m.pos.z = r.f32();
        m.vel.x = r.f32(); m.vel.y = r.f32(); m.vel.z = r.f32();
        m.rot.x = r.f32(); m.rot.y = r.f32(); m.rot.z = r.f32(); m.rot.w = r.f32();
        m.hp = r.f32();
        if (!r.ok() || m.age > 1)
            return;
        g_cycle_ids.insert(id);
        auto& g = g_gm[id];
        g.id = id;
        void* c = g.c;
        g.tribe = m.tribe; g.owner = m.owner; g.age = m.age; g.body = m.body;
        g.pos = m.pos; g.vel = game::finite_vel(m.vel); g.rot = m.rot; g.hp = m.hp; g.seen = now; // BUG-0894
        if (g_test_lift != 0.f) { // tests (BUG-0329): the host's member as if its ground were higher
            float r = std::sqrt(g.pos.x * g.pos.x + g.pos.y * g.pos.y + g.pos.z * g.pos.z);
            if (r > 1.f) {
                float k = (r + g_test_lift) / r;
                g.pos = {g.pos.x * k, g.pos.y * k, g.pos.z * k};
            }
        }
        if (timed) {
            net::PlayerState ps{};
            ps.time_ms = host_ms;
            ps.flags = net::PF_IN_WORLD;
            ps.pos = g.pos;
            ps.rot = g.rot;
            ps.vel = g.vel;
            g.buf.delay = g_test_delay;
            // BUG-0974: the lead does not read `delay`: a planted delay holds the lead target back by itself
            g.buf.test_lag = g_test_delay != kMirrorDelay && g_test_lag_fix ? g_test_delay : 0;
            g.buf.lead = true; // BUG-0425 (drive.lead)
            g.buf.smooth_max = kMirrorSmoothMax; // BUG-0619 (drive.lead_smooth)
            g.buf.push(ps, now);
        }
        if (c && !mirror_ok(g)) { // (BUG-0844: also another object at its address)
            MIRROR_LOG("tribe: mirror #%u: its object is gone (not removed by the mod, BUG-0685)", id);
            if (g_member_lifetime_fix && game::object_alive(c))
                g_mirror_stale++;
            g_gid_of.erase(c);
            game::air_hold(c, false); // (BUG-0946)
            g.air = false;
            g.c = c = nullptr;
        }
        // (Lineages tribe.growth, BUG-9021, grew mirrors the same way; upstream's guarded call is kept, and
        // tribe.growth still gates the same-age binding below)
        if (c && g_mirror_grow_fix && m.age == 1 && !m.body && F<uint8_t>(c, kAgeOff) == 0 && !game::is_dead(c)) {
            vcall<void>(c, 0x78 / 4); // BUG-0857: the citizen's own GrowUp (vt 0x78, plain ret)
            g_mirrors_grown++;
            MIRROR_LOG("tribe: mirror #%u grew up with the host's member (BUG-0857)", id);
        }
        if (c || (m.body && !g_join_body_fix)) // (no new mirror for a body before BUG-0665)
            continue;
        auto not_made = [&g, id](const char* why) {
            if (g.not_made != why)
                MIRROR_LOG("tribe: mirror #%u is not made: %s (BUG-0685)", id, why);
            g.not_made = why;
        };
        void* t = m.tribe < g_local_tribe_of.size() ? g_local_tribe_of[m.tribe] : nullptr;
        if (!t) {
            not_made("its tribe has no tribe of this game");
            continue;
        }
        // bind to the nearest unbound local member of that tribe, else spawn one
        float best = 6.f;
        for (void* lc : members(t)) {
            if (g_gid_of.count(lc))
                continue;
            if (g_growth_fix && F<uint32_t>(lc, kAgeOff) != m.age)
                continue;
            float d = net::dist(game::position(lc), m.pos);
            if (d < best) {
                best = d;
                c = lc;
            }
        }
        if (!c) {
            g_spawn_fail = "";
            c = spawn_member(t, m.age);
            if (!c) {
                not_made(g_spawn_fail);
                continue;
            }
            note_ours(g_ours_c, c); // BUG-0495
            // BUG-0444: the host's position (g.pos: with the tests' lift), onto this game's ground where that lies
            // higher (BUG-0329)
            game::teleport(c, g_mirror_ground_fix ? drive::out_of_ground(g.pos, true) : g.pos, m.rot);
            g_spawned++;
        }
        if (m.body) { // BUG-0665: guest_tick lays it down as a body
            g_join_bodies++;
            MIRROR_LOG("tribe: mirror #%u is made for a body of the host's (BUG-0665)", id);
        }
        if (g.not_made)
            MIRROR_LOG("tribe: mirror #%u is made again (BUG-0685)", id);
        g.not_made = nullptr;
        g.c = c;
        g.serial = game::object_serial(c); // BUG-0844
        g_gid_of[c] = id;
    }
    if (!r.ok()) // a cut chunk does not count: the cycle stays incomplete, nothing is removed
        return;
    g_cyc.add(chunk);
    if (chunk + 1 < chunks)
        return;
    if (!g_cyc.complete(chunks)) { // a chunk of this cycle was lost or comes late: keep everything
        g_incomplete++;
        return;
    }
    // Apply both stores and audit local villages from one complete cycle. Ignore late cycles.
    const bool new_complete_cycle = g_food_cycle < 0 || (int16_t)(cycle - g_food_cycle) > 0;
    if (new_complete_cycle) {
        g_food_cycle = cycle;
        g_guest_order_mode = separate_food;
        bool extra = separate_food && !local_play() && htribes.size() < 32 &&
                     std::none_of(g_local_tribe_of.begin(), g_local_tribe_of.end(), [](void* t) { return !t; }) &&
                     std::any_of(locals.begin(), locals.end(), [](void* t) {
                         return std::find(g_local_tribe_of.begin(), g_local_tribe_of.end(), t) == g_local_tribe_of.end();
                     });
        if (!extra) {
            g_extra_since = -1;
            g_guest_orders_held = false;
        } else if (g_extra_since < 0) {
            g_extra_since = now;
        } else if (now - g_extra_since >= 6 && !g_guest_orders_held && !guest_village_ids().empty()) {
            g_guest_orders_held = true;
            if (!g_repair_requested) {
                g_repair_requested = true;
                send_cmd(CMD_REPAIR, {}, 0, {}, {});
            }
            if (C.feed) C.feed("Village orders paused until the guest and host have the same villages.");
        }
        g_home_food = g_guest_food = -1;
        // BUG-9135: the own village is the one of this player's members (several partner villages); the only partner
        // village of two founders is the own one as before
        int own_index = -1;
        if (g_multi_founders)
            for (const auto& [id, m] : g_gm)
                if (m.owner == C.sess->my_id() && g_cycle_ids.count(id)) { own_index = m.tribe; break; }
        for (const auto& f : food) {
            void* t = g_local_tribe_of[f.index];
            if (!t) continue;
            auto local = tribe_info(t).key;
            if (local.instance == f.species || local.instance == creations::local_species({f.species, local.type, local.group}).instance) {
                shared::mirror_village_food(t, f.amount);
                if (htribes[f.index].second) g_home_food = f.amount;
                else if (!g_multi_founders || (int)f.index == own_index || (own_index < 0 && food.size() <= 2)) g_guest_food = f.amount;
            }
        }
    }
    // The guest's tribes are mirrors. Remove members no longer present on the host.
    for (auto it = g_gm.begin(); it != g_gm.end();) {
        if (!g_cycle_ids.count(it->first)) {
            if (mirror_ok(it->second)) { // (BUG-0844)
                MIRROR_LOG("tribe: mirror #%u goes: the host's snapshot has it no more%s (BUG-0685)", it->first,
                           g_detached.count(it->second.c) ? " (a body)" : "");
                remove_member(it->second.c);
                g_removed++;
            }
            g_gid_of.erase(it->second.c);
            it = g_gm.erase(it);
        } else
            ++it;
    }
    for (void* t : g_local_tribe_of)
        if (t)
            for (void* lc : members(t))
                if (!g_gid_of.count(lc)) {
                    MIRROR_LOG("tribe: a member of this game the host has not goes (leader %d, BUG-0685)", (int)is_leader(lc));
                    remove_member(lc);
                    g_removed++;
                }
    if (new_complete_cycle && timed && g_native_chiefs_fix && a_SetChieftain && a_SetLeader &&
        native_chiefs.size() == g_local_tribe_of.size()) {
        for (size_t i = 0; i < native_chiefs.size(); ++i) {
            void* t = g_local_tribe_of[i];
            if (!t || std::find(locals.begin(), locals.end(), t) == locals.end())
                continue; // a newly created tribe is checked against the next live list
            void* chief = nullptr;
            if (native_chiefs[i]) {
                auto found = g_gm.find(native_chiefs[i]);
                if (found == g_gm.end() || !g_cycle_ids.count(found->first) || found->second.tribe != i)
                    continue;
                chief = found->second.c;
                auto live = members(t);
                if (!chief || std::find(live.begin(), live.end(), chief) == live.end() ||
                    F<void*>(chief, kOwnerTribeOff) != t)
                    continue;
            }
            if (F<void*>(t, kNativeLeaderOff) != chief) {
                if (chief) thiscall<void>(a_SetChieftain, t, chief);
                else thiscall<void>(a_SetLeader, t, nullptr); // SetChieftain(0) elects a new chief
            }
        }
    }
    unmapped_tick(locals, pt, now); // BUG-0483
}

// BUG-0173: a member knocked out on the host (health 0, the game's dead flag +0xB5E, behaviour
// node 0x05CA7FA7, it stays in the tribe until it respawns: the chieftain, NPC tribes) stood on the
// guest with its last health. The mirror's behaviour tree does not run on a guest, so the mod plays
// the death itself (Die + the death animation, game::play_death). When the host's member has health
// again, the dead mirror is replaced by a fresh one (the next snapshot binds or spawns it).
// `coop.tribe fix ko 0`: the code before (tests).
static bool g_fix_ko = true;
COOP_FIX("tribe.ko", "BUG-0173", g_fix_ko, "tribe: a guest's mirror of a member without health plays the death");
static uint32_t g_ko_shown, g_ko_replaced;

// BUG-0365: a mirror of a walking member was driven by drive::step towards the latest snapshot moved on
// by its arrival age: a MoveTo 0.25 s ahead every 0.1 s and SetPosition pulls. It walked at 9 m/s (~ the
// MoveTo given after SetDesiredSpeed resets the speed): while the host's member speeds up or slows down
// (1-5 m/s, every start and end of a walk) it reached the point ahead within a frame or two, stopped and
// walked again (the drawn step off the target's in 14-29 % of those frames), set off 0.5-1.6 m late and
// caught up at 15-24 m/s. The snapshots carried no sender time, so network jitter went straight into the
// target (the BUG-0122 class; over a mobile network 0.1 s windows matched the path in 71-80 %).
// * tribe.mirror_time: the host sends its clock with every chunk (an 8-byte trailer older guests ignore);
//   each mirror keeps a net::SnapshotBuffer (as the Creature puppets) and is driven towards the state
//   kMirrorDelay s back, walking at the interpolated path's velocity. Off (or from an older host): the
//   latest state + vel * age.
// * tribe.mirror_walk: while the member moves and the mirror is within kMirrorWalkMax of its path, the
//   shared drive::walk_place (driver.h, BUG-0360) walks it and places it on the path every frame (at its
//   own ground height, BUG-0329; the speed set after the MoveTo). Off: drive::step as in 0.7.3.3.
static void mirror_target(GMember& g, double now, net::Vec3& pos, net::Quat& rot, net::Vec3& vel, double& age)
{
    net::PlayerState s, back;
    if (g_mirror_time_fix && !g.buf.empty() && g.buf.sample(now, s)) {
        pos = s.pos;
        rot = s.rot;
        // the velocity of the interpolated path over the last kPathDt, not the newer state's: from a
        // standing state to a walking one the path moves slower than the walking state says, and the
        // game walks the mirror at this speed between two placings (it showed as stop-and-go)
        vel = s.vel;
        // BUG-0619 (drive.lead_smooth): the smoothed target's own velocity (its offset closing a late state's step
        // included): walked at the raw path's speed the mirror fell 0.5-1.4 m behind a closing target and surged
        // after it at 7-8 m/s when the closing ended (tribe_walk_mobile 20261106-140306 #3: uneven 16 %)
        g.lead_sp = -1;
        if (g.buf.lead_off() != g.jittery) { // (diagnostics: the lead switched off / on by the link's jitter)
            g.jittery = g.buf.lead_off();
            static unsigned said = 0; // (BUG-0650: 400 lines; 12 did not cover one test run)
            if (said++ < 400)
                H->log(M, SK_INFO, "tribe: mirror #%u lead %s (one-way latency %.0f ms, BUG-0619)", g.id,
                       g.jittery ? "off" : "on", g.buf.jitter() * 1000.0);
        }
        if (g.buf.smooth_velocity(vel)) {
            // the walk's speed rises at most kMirrorWalkAcc to the target's (it never goes under the lead's own):
            // set at once, the game's walk of the next frame grew by up to 0.4 m on top of the placing (1-1.3 m frames)
            float want = drive::speed(vel), raw = drive::speed(s.vel);
            double dt = now - g.walk_t;
            float w = (g.walk_t <= 0 || dt > 0.5) ? raw : g.walk_sp + kMirrorWalkAcc * (float)std::min(std::max(dt, 0.0), 0.1);
            w = want < raw ? want : std::min({std::max(w, raw), want, raw + kMirrorWalkOver});
            g.walk_sp = w;
            g.lead_sp = raw;
            g.walk_t = now;
            if (want > 0.01f) {
                float k = w / want;
                vel = {vel.x * k, vel.y * k, vel.z * k};
            }
            age = 0;
            return;
        }
        if (g.buf.sample(now - kPathDt, back)) {
            float k = (float)(1.0 / kPathDt);
            vel = {(s.pos.x - back.pos.x) * k, (s.pos.y - back.pos.y) * k, (s.pos.z - back.pos.z) * k};
            // never faster than the member walks: a late state over a bad network corrects the path by
            // 0.3-0.9 m at once, and walked at that path speed (13 m/s seen) the mirror surged ~1 m in a
            // frame on top of the placing's catch-up
            float ps = drive::speed(vel), ss = drive::speed(s.vel);
            if (ss > 0.3f && ps > ss) {
                float c = ss / ps;
                vel = {vel.x * c, vel.y * c, vel.z * c};
            }
        }
        age = 0;
        return;
    }
    pos = g.pos;
    rot = g.rot;
    vel = g.vel;
    age = now - g.seen;
    g.lead_sp = -1;
}

// BUG-0444: this game's time is paused (cGameTimeManager +0x48 bit 0: after a cold join for 10-40 s, the pause
// menu): no citizen update runs, so nothing but the mod moves or grounds the mirrors
static bool game_time_paused()
{
    static uintptr_t get = H->sym("Simulator::cGameTimeManager::Get");
    uint8_t* tm = get ? skg::cdecl_call<uint8_t*>(get) : nullptr;
    return tm && !IsBadReadPtr(tm + 0x48, 1) && (tm[0x48] & 1);
}

// drive::step at the mirror's own height (BUG-0329) and, with tribe.mirror_ground, out of this game's ground
// (onto it from above too while the game is paused: nothing else brings it down)
static void mirror_step(GMember& g, const net::Vec3& pos, const net::Quat& rot, const net::Vec3& vel, double now, double age)
{
    const uint32_t gr = g.ds.grounded;
    if (g_mirror_ground_fix && game_time_paused()) {
        float a = (float)std::min(std::max(age, 0.0), 0.5);
        net::Vec3 t = drive::onto_ground(
            drive::at_own_height(net::Vec3{pos.x + vel.x * a, pos.y + vel.y * a, pos.z + vel.z * a}, game::position(g.c)));
        drive::step(g.c, t, rot, vel, g.ds, now, 0, true, 8.f, false, false, false, true);
    } else
        drive::step(g.c, pos, rot, vel, g.ds, now, age, true, 8.f, false, false, true, g_mirror_ground_fix);
    if (g.ds.grounded == gr)
        return;
    g_mirror_grounded++;
    if (g.ds.grounded <= 3) // (diagnostics: the fix at work, the first times per mirror)
        H->log(M, SK_INFO, "tribe: mirror %u (owner %u) was %.2f m under this game's ground: put onto it (tribe.mirror_ground)",
               (unsigned)g.id, (unsigned)g.owner, -g.ds.grounded_from);
}

static void mirror_drive(GMember& g, double now)
{
    net::Vec3 pos, vel;
    net::Quat rot;
    double age;
    mirror_target(g, now, pos, rot, vel, age);
    float a = (float)std::min(std::max(age, 0.0), 0.5);
    g.aim = drive::at_own_height(net::Vec3{pos.x + vel.x * a, pos.y + vel.y * a, pos.z + vel.z * a}, game::position(g.c));
    float sp = drive::speed(vel);
    g.aim_speed = sp;
    // BUG-0444: never aimed under this game's ground (walk_place's ground takes 3 m only), nor over it while the
    // game is paused (walked down a slope it stayed at its height, 3 m over the ground)
    if (g_mirror_ground_fix)
        g.aim = game_time_paused() ? drive::onto_ground(g.aim) : drive::out_of_ground(g.aim, true);
    if (g_mirror_walk_fix && sp > 0.3f && net::dist(game::position(g.c), g.aim) < kMirrorWalkMax) {
        drive::WalkPlace o;
        o.own_height = !g_mirror_ground_fix; // (the aim is at its own height already)
        o.speed_after_goal = true;
        o.max_dt = 0.4; // a slow guest keeps up with its members (driver.h)
        o.ground = g_mirror_ground_fix; // BUG-0444
        // BUG-0425; BUG-0619: not while the smoothed target closes the error itself (catch_prop on top measured the
        // catch-up from the game's walk and drew walk + catch-up, 0.9-1.25 m frames), nor without the lead (0.7.8)
        o.catch_prop = g.lead_sp < 0 && !(net::g_lead_smooth_fix && g.buf.lead_off());
        // BUG-0651 (drive.lead_keep): while the late lead catches up (the target and the walk at up to 2x the body's speed)
        // a frame draws at most 2 x the body's own speed + catch_up (WalkPlace::lead_speed, BUG-0619's bound): without it
        // the game's walk at 13-17 m/s plus catch_prop's closing drew 1.0-1.4 m frames (tribe_walk_player 20261107-102038
        // #3); with catch_prop off instead a 6-9 m error (BUG-0674) took 0.6 s to close
        // (and always: a mirror held by its game and moved by keep_lost's marked teleports, BUG-0386, caught up in 0.91 m
        // frames at 12.8 m/s, tribe_walk_player 20261107-111106 #2)
        if (net::g_lead_keep_fix && g.lead_sp < 0)
            o.lead_speed = std::max(sp / g.buf.late_rate(), 0.5f);
        o.keep_lost = g_mirror_keep_fix; // BUG-0386
        drive::walk_place(g.c, g.aim, rot, vel, g.ds, now, o);
        // tests (BUG-0386): the game's walk and a placing without the teleport mark are undone, the mirror crawls 0.04 m
        // a frame towards its aim (what the guest's game did to the held mirror); a marked teleport (keep_lost's held) is
        // kept, the hold goes on from there
        if (now < g.test_undo_until) {
            if (g.ds.held)
                g.test_undo_at = g.ds.placed_to;
            else {
                net::Vec3 d = g.test_undo_at, to = g.aim;
                float e = net::dist(d, to), k = e > 0.04f ? 0.04f / e : 1.f;
                g.test_undo_at = {d.x + (to.x - d.x) * k, d.y + (to.y - d.y) * k, d.z + (to.z - d.z) * k};
                game::place(g.c, g.test_undo_at, rot);
            }
        }
        g_mirror_walks++;
        // BUG-0386 (diagnostics): a walked mirror held over 2 m off its aim for 1 s: what is around it, once per 10 s
        if (g.ds.last_err > 2.f) {
            if (g.held_since <= 0)
                g.held_since = now;
            if (now - g.held_since > 1.0 && now - g.held_said > 10.0) {
                g.held_said = now;
                H->log(M, SK_INFO, "tribe: mirror #%u held %.1f m off its aim for %.1f s (place lost %u, held %d, %.1f m/s); "
                       "objects within 3 m: %s (BUG-0386)", g.id, g.ds.last_err, now - g.held_since, (unsigned)g.ds.place_lost,
                       (int)g.ds.held, sp, game::objects_near(game::position(g.c), 3.f, g.c).c_str());
            }
        } else
            g.held_since = 0;
        return;
    }
    drive::walk_end(g.c, g.aim, g.ds, now);
    mirror_step(g, pos, rot, vel, now, age);
}

static bool party_gift_input(unsigned message, uintptr_t, int x, int y); // BUG-9154 (below)
// BUG-1084 (docs/re/tribe.md#tribe-away-tree-end): while the host is away the guest's game runs its mirrors' trees
// (tribe.away); when the host is back they are skipped again (h_BTTick), frozen in whatever node they were, and the
// world-object sync then changes what the mirror holds (a carried bundle the host's game has not is removed,
// wobj.bundle_carried). At the host's next away the frozen node went on with its bundle gone: the food delivery node
// 0x04623E0C (state 3, 0xC25BB0) found the member's container empty and called Citizen_HoldBundle 0xC23460 with null
// (caught faults at 0xC23469, campaign_tribe_end). tribe.away_tree_end: in the frame the host is back every mirror's
// running tree is ended (Citizen_BTTerminate: the nodes' exits run while what they hold is still there, its tribe
// set), so the next away starts the trees afresh. Off: the trees stay frozen mid-node (0.7.13).
static bool g_away_tree_end_fix = true;
COOP_FIX("tribe.away_tree_end", "BUG-1084", g_away_tree_end_fix,
         "tribe: a guest's member busy with food when the host comes back does not fault at the host's next away");
static uint32_t g_away_trees_ended;
static void away_tree_end_tick()
{
    static bool was_local;
    bool local = local_play();
    bool back = was_local && !local;
    was_local = local;
    if (back) { // (tests: the held trees go with the host's return)
        g_bt_frozen.clear();
        g_bt_freeze_at.clear();
    }
    if (!back || !g_away_tree_end_fix || !a_BTTerminate || game::mode_id() != modes::kTribe)
        return;
    uint32_t n = 0;
    for (auto& [id, g] : g_gm) {
        if (!mirror_ok(g) || g_detached.count(g.c) || g_bt_local.count(g.c) || !F<void*>(g.c, 0x1014))
            continue;
        uint8_t* ai = F<uint8_t*>(g.c, 0xB4C);
        if (!ai || !skg::readable(ai, 0x620) || *(int*)(ai + 0x1D0) == -1) // (no tree running)
            continue;
        skg::cdecl_call<void>(a_BTTerminate, g.c);
        n++;
    }
    g_away_trees_ended += n;
    H->log(M, SK_INFO, "tribe: the host is back: %u mirror trees left running by the away play ended (BUG-1084)", n);
}

static void guest_tick(double now)
{
    static double own_village_at;
    partner_cards_guest_tick(); // 7Q A
    power_bar_tick();           // BUG-9366
    if (g_persp_host) { // BUG-9154: the right press on a party member's hut
        mouse::install(H->game_window());
        mouse::set_tribe_input(party_gift_input);
    }
    if (now - own_village_at > 0.5) { // BUG-9152
        own_village_at = now;
        g_own_village = local_play() ? nullptr : own_village_now();
    }
    if (local_play())
        return; // the last states would hold the members for 3 s
    for (auto& [id, g] : g_gm) {
        if (!mirror_ok(g) || now - g.seen > 3.0) // (BUG-0844)
            continue;
        g.ds.drawn = game::position(g.c); // coop.track (BUG-0365): where the game drew it this frame
        if (g_fix_ko && g.hp <= 0) {
            if (g.air) { // (BUG-0946)
                g.air = false;
                game::air_hold(g.c, false);
            }
            if (!game::is_dead(g.c)) {
                game::set_health(g.c, 0);
                game::play_death(g.c);
                g_ko_shown++;
            }
            if (g.body && g_member_body_fix)
                detach_body(g.c);
            mirror_step(g, g.pos, g.rot, g.vel, now, now - g.seen);
            continue;
        }
        if (g_fix_ko && game::is_dead(g.c)) { // back on its feet on the host
            MIRROR_LOG("tribe: mirror #%u goes: dead here, back on its feet on the host (made again, BUG-0685)", id);
            g_gid_of.erase(g.c);
            remove_member(g.c);
            g.c = nullptr;
            g_ko_replaced++;
            continue;
        }
        if (g_mirror_air_fix && now - g.air_at < (g_mirror_hang_fix ? kMirrorHangHold : kMirrorAirFresh) &&
            g.air_agl > drive::kAirOver && g.air_agl < (g_mirror_hang_fix ? kMirrorHangMax : drive::g_agl_max)) {
            // BUG-0946: at the host's height over this game's ground (BUG-1082: any height, held 1 s, a landing ends it)
            net::Vec3 pos, vel;
            net::Quat rot;
            double age;
            mirror_target(g, now, pos, rot, vel, age);
            float r = std::sqrt(pos.x * pos.x + pos.y * pos.y + pos.z * pos.z), gr = game::ground_radius(pos);
            if (r > 1.f && gr > 0) {
                float k = (gr + g.air_agl) / r;
                g.aim = {pos.x * k, pos.y * k, pos.z * k};
                drive::air_place(g.c, g.aim, rot, vel, g.ds, now);
                g.air = true;
                g_air_placed++;
            }
        } else {
            if (g.air) { // (its game lands it)
                g.air = false;
                game::air_hold(g.c, false);
            }
            mirror_drive(g, now);
        }
        float hp = game::health(g.c);
        if (std::fabs(hp - g.hp) > 0.01f && g.hp > 0)
            game::set_health(g.c, g.hp);
    }
}

// ---------------- co-op mechanics (docs/re/tribe.md, co-op features) ----------------
// pincer: members of two players hitting the same tribe within 10 s deal 50% more damage
// chief: every player has a chief (its lowest-id adult member, bigger, "★" tag); members near their
//        chief hit 20% harder; a chief about to die next to a partner's member keeps 30% health
// duet: performances of both players for the same tribe fill the social mini-game faster
// healers: a full heal of a partner's member brings 5 food
// epic: now and then an epic creature comes to the village; killed by both players: 80 food
constexpr double kPincerWindow = 10.0;
static uintptr_t a_CitizenTD, a_HealTick, a_PatientOf, a_AddFood, a_FoodFx, a_SessionGet, a_CreateHerd,
    a_HerdEnable, a_CreatureCreate;
static std::unordered_map<void*, std::unordered_map<uint8_t, double>> g_pincer; // enemy tribe -> owner -> time
static std::unordered_map<void*, double> g_pincer_told;
static std::unordered_map<uint8_t, void*> g_chief;                              // owner -> chief citizen
static std::unordered_map<void*, float> g_chief_scale;                          // chief -> its own scale
// BUG-0422: the departed player's chief (a pointer into this game) and its pincer hits stayed under its id
PLAYER_STATE("tribe", [](uint8_t id) { g_chief.erase(id); for (auto& [t, m] : g_pincer) m.erase(id); },
             [](uint8_t id) -> size_t {
                 size_t n = g_chief.count(id);
                 for (auto& [t, m] : g_pincer)
                     n += m.count(id);
                 return n;
             });
static std::unordered_map<void*, double> g_chief_saved;                         // chief -> last rescue
// BUG-1052: the chief aura's rescue left the saved chief 30 % of +0x5D4 (combatant +0x2C, 1.0: BUG-0745), i.e. 0.3 hit
// points, so it fell at the next blow. Now 30 % of cCombatant::GetMaxHitPoints (game::max_health).
// `coop.fix tribe.rescue_max off`: the field +0x5D4 (0.7.13)
static bool g_fix_rescue_max = true;
COOP_FIX("tribe.rescue_max", "BUG-1052", g_fix_rescue_max, "tribe: a chief saved by a partner's member keeps 30 % of its real maximum health");
static uint32_t g_pincer_hits, g_aura_hits, g_chief_rescues, g_duet_ticks, g_heals, g_epics, g_epic_kills;
static void* g_epic;
static uint32_t g_epic_serial; // BUG-0951
static void* g_epic_herd; // the herd g_epic lives in (ours: quieted when the epic is gone)
static std::unordered_set<uint8_t> g_epic_hitters;
// BUG-0146: only the players' members count as hitters (an NPC tribe's member is owner 0xFE).
// BUG-0121: the epic's herd is reused and quieted, a live epic never goes into a save.
// `coop.tribe fix epic_players|epic_herd 0`: the old behaviour (tests).
static bool g_fix_epic_players = true, g_fix_epic_herd = true;
COOP_FIX("tribe.epic_players", "BUG-0146", g_fix_epic_players, "tribe: only players' members count as epic hitters");
COOP_FIX("tribe.epic_herd", "BUG-0121", g_fix_epic_herd, "tribe: the epic's herd is reused and quieted, a live epic is not saved");
static uint32_t g_epic_herd_reused, g_epic_saved_out;
constexpr uint32_t kEpicArchetype = 0xFC811218u;
static double g_epic_next, g_last_duet, g_duet_told;

struct Performance {
    uint16_t member = 0, round = 0, rounds = 0;
    uint32_t token = 0;
    uint8_t phase = 0, request = 0, ready = 0;
    float progress = 0;
};
static std::vector<Performance> g_performances;
static uint32_t g_performance_sequence, g_performance_received;
static double g_performance_sent, g_performance_seen;
static std::unordered_set<uint32_t> g_performance_rewarded;
static bool g_performance_campaign_fix = true;
COOP_FIX("tribe.performance_campaign", "BUG-9038", g_performance_campaign_fix,
         "tribe: share native-earned performance relationships with the linked campaign");

static void* native_performance(void* c, uint32_t& token, bool include_finished = false)
{
    if (!is_citizen(c) || !game::object_alive(c) || game::health(c) <= 0 || F<uint8_t>(c, 0xB5E)) return nullptr;
    void* ai = F<void*>(c, 0xB4C);
    if (!ai || !skg::readable(ai, 0x604) || F<uint32_t>(ai, 0x1D8) != 0xB46E8803u) return nullptr;
    void* block = F<void*>(ai, 0x600);
    if (!block || !skg::readable(block, 0x1AC) || !a_SessionGet) return nullptr;
    token = F<uint32_t>(block, 0x1A8);
    void* session = skg::cdecl_call<void*>(a_SessionGet, token);
    return session && skg::readable(session, 0x1E4) && F<uint32_t>(session, 4) < (include_finished ? 7u : 6u) &&
        F<void*>(session, 8) == F<void*>(c, kOwnerTribeOff) ? session : nullptr;
}

static bool g_performance_repeat_fix = true;
COOP_FIX("tribe.performance_repeat", "BUG-9037", g_performance_repeat_fix,
         "tribe: release completed native performances before starting another guest performance");
static bool release_completed_performers(uint8_t from)
{
    const int seat = from < 0xFE ? seat_of_player(from) : -1; // the performer's seat (BUG-9135)
    if (!g_performance_repeat_fix || seat < 1) return false;
    uintptr_t cancel = H->sym("SporeCoop::Citizen_CancelAction");
    if (!cancel) return false;
    bool released = false;
    void* home = player_tribe();
    // Native terminal node9 retains the old action26 after the audience leaves.
    // Cancel every completed member before issuing any new order, so another
    // member cannot rejoin that finished session. Active sessions stay intact.
    for (const auto& [c, member] : g_hm) {
        if (member.owner != from || !game::object_alive(c) ||
            seat_of_village(F<void*>(c, kOwnerTribeOff), home) != seat) continue;
        uint32_t token;
        void* session = native_performance(c, token, true);
        if (session && F<uint32_t>(session, 4) == 6) {
            skg::cdecl_call<bool>(cancel, c, 26);
            released = true;
        }
    }
    return released;
}

static void resume_performance(double now)
{
    if (g_pending_performance.ids.empty() || now < g_pending_performance.due) return;
    PendingPerformance pending = std::move(g_pending_performance);
    g_pending_performance = {};
    if (pending.world != modes::current_world() || !g_performance_repeat_fix || !village_orders()) return;
    net::Writer packet;
    packet.u8(CMD_ACTION); packet.u8((uint8_t)pending.ids.size());
    for (uint16_t id : pending.ids) packet.u16(id);
    packet.u32(26); write_target(packet, pending.target);
    packet.f32(0); packet.f32(0); packet.f32(0);
    net::Reader reader(packet.data.data(), packet.size());
    host_command(pending.from, reader, true); // resolves and validates all objects again
}

static bool queue_instrument(uint8_t from, uint16_t id, unsigned tool, uint32_t expected)
{
    const int seat = from < 0xFE ? seat_of_player(from) : -1; // the performer's seat (BUG-9135)
    if (!g_performance_fix || seat < 1 || tool < 4 || tool > 6) return false;
    auto it = g_hm_by_id.find(id);
    if (it == g_hm_by_id.end()) return false;
    void* c = it->second;
    auto member = g_hm.find(c);
    if (member == g_hm.end() || member->second.owner != from || !game::object_alive(c) ||
        seat_of_village(F<void*>(c, kOwnerTribeOff), player_tribe()) != seat || founder_downed(c) ||
        F<uint32_t>(c, kAgeOff) != 1 || F<uint32_t>(c, 0x102C) != tool) return false;
    uint32_t token;
    void* session = native_performance(c, token);
    if (!session || token != expected || F<uint32_t>(session, 4) < 4 || !F<uint8_t>(session, 0x51)) return false;
    uintptr_t abilities = H->sym("SporeCoop::TribeAbilities"), find = H->sym("SporeCoop::Creature_AbilityIndex");
    uintptr_t post = H->sym("SporeCoop::BT_PostStimulus"), lifetime = H->sym("SporeCoop::TribeGiftCost_default");
    if (!abilities || !find || !post || !lifetime) return false;
    void* ability = ((void**)abilities)[tool - 1];
    int index = ability ? skg::cdecl_call<int>(find, c, ability) : -1;
    void* cooldowns = F<void*>(c, 0xC28);
    if (index < 0 || index >= 128 || !cooldowns || !skg::readable(cooldowns, (index + 1) * 16)) return false;
    float ready = F<float>(cooldowns, index * 16 + 4);
    if (!std::isfinite(ready) || ready < 1.f) return false;
    // D1FE00 queues both fields in the same frame. Never substitute PlayAbility
    // or write progress: the native session owns timing, scoring and rewards.
    void* stimulus = thiscall<void*>(post, (uint8_t*)F<void*>(c, 0xB4C) + 8,
                                   0x10000000u, 0u, *(float*)lifetime, (void*)nullptr);
    if (!stimulus) return false;
    F<int>(stimulus, 0xC) = index;
    return true;
}

// `seat`: the performer's founder seat (BUG-9135: the relationship that seat's village earned; seat 1's before)
static void share_performance_result(void* session, uint32_t token, int seat)
{
    if (!g_performance_campaign_fix || g_performance_rewarded.count(token) || seat < 1 || seat >= (int)founder_seats()) return;
    void* ui = F<void*>(session, 0xE8);
    void* target = F<void*>(session, 0xC);
    uintptr_t success = H->sym("SporeCoop::TribePerformance_Succeeded");
    uintptr_t calculate = H->sym("Simulator::cRelationshipManager::CalculateRelationship");
    void* manager = relationship_manager();
    unsigned result = F<uint32_t>(session, 0xEC);
    if (!ui || !skg::readable(ui, 0x6C) || !target || !game::object_alive(target) ||
        !success || !calculate || !manager || (result != 1 && result != 2) ||
        !thiscall<bool>(success, ui)) return;
    uint32_t faction = F<uint32_t>(target, 0x30);
    if (g_order_roster.contains_faction(faction)) return;
    float earned = thiscall<float>(calculate, manager, faction, g_order_roster.entries[seat].faction, 0);
    if (!std::isfinite(earned)) return;
    struct Earned {
        uint64_t epoch;
        uint32_t world, target, guest, home;
        float value;
    };
    g_performance_rewarded.insert(token);
    // Native goal C2F750/C2F7F0 evaluates the campaign player's faction. Share
    // the guest's proven native result with that faction, then let the ordinary
    // goal system award the alliance, history, tools and totem. UI work runs
    // outside Present; the callback retains scalar identities only.
    H->run_outside_frame([](void* data) {
        Earned earned = *static_cast<Earned*>(data);
        delete static_cast<Earned*>(data);
        if (!g_performance_campaign_fix || !active() || !is_host() ||
            earned.epoch != g_campaign_epoch || earned.world != modes::current_world() ||
            earned.home != g_order_roster.home().faction || g_order_roster.seat_of_faction(earned.guest) < 1 ||
            g_order_roster.seat_of_faction(earned.guest) >= (int)founder_seats() || world::load_queued()) return;
        bool present = false;
        for (void* tribe : all_tribes())
            present |= F<uint32_t>(tribe, 0x30) == earned.target && !F<uint8_t>(tribe, 0x556);
        void* manager = relationship_manager();
        uintptr_t calculate = H->sym("Simulator::cRelationshipManager::CalculateRelationship");
        uintptr_t apply = H->sym("Simulator::cRelationshipManager::ApplyRelationship");
        if (!present || !manager || !calculate || !apply) return;
        float guest = thiscall<float>(calculate, manager, earned.target, earned.guest, 0);
        float home = thiscall<float>(calculate, manager, earned.target, earned.home, 0);
        if (!std::isfinite(guest) || !std::isfinite(home) || guest < earned.value || home >= earned.value) return;
        (void)thiscall<float>(apply, manager, earned.target, earned.home, 0x0530CF07u, earned.value - home);
    }, new Earned{g_campaign_epoch, modes::current_world(), faction,
                  g_order_roster.entries[seat].faction, g_order_roster.home().faction, earned});
}

// the performances of each partner seat's members, to that seat's player (BUG-9135; seat 1's before)
static void host_performances(double now)
{
    if (now - g_performance_sent < 0.2 || !g_order_roster.guest().faction) return;
    g_performance_sent = now;
    void* home = player_tribe();
    for (int seat = 1; seat < (int)founder_seats(); ++seat) {
        const uint8_t performer = player_of_seat(seat);
        std::vector<Performance> rows;
        if (g_performance_fix) for (const auto& [c, member] : g_hm) {
            if (member.owner != performer || rows.size() >= 64 || !game::object_alive(c) ||
                seat_of_village(F<void*>(c, kOwnerTribeOff), home) != seat) continue;
            Performance p; p.member = member.id;
            void* session = native_performance(c, p.token, true);
            if (!session) continue;
            p.phase = (uint8_t)F<uint32_t>(session, 4);
            if (p.phase == 6) { share_performance_result(session, p.token, seat); continue; }
            g_performance_rewarded.erase(p.token);
            int request = F<int>(session, 0x1DC);
            p.request = request == 0 ? 5 : request == 1 ? 6 : request == 2 ? 4 : 0;
            p.ready = F<uint8_t>(session, 0x51) != 0;
            p.round = (uint16_t)std::min<uint32_t>(F<uint32_t>(session, 0x44), 65535);
            p.rounds = (uint16_t)std::min<uint32_t>(F<uint32_t>(session, 0x48), 65535);
            void* ui = F<void*>(session, 0xE8);
            if (ui && skg::readable(ui, 0x6C)) p.progress = F<float>(ui, 0x68);
            if (!std::isfinite(p.progress)) continue;
            p.progress = std::clamp(p.progress, 0.f, 1.f);
            rows.push_back(p);
        }
        net::Writer packet;
        packet.u32(modes::current_world()); packet.u32(++g_performance_sequence); packet.u8((uint8_t)rows.size());
        for (const auto& p : rows) {
            packet.u16(p.member); packet.u32(p.token); packet.u8(p.phase); packet.u8(p.request); packet.u8(p.ready);
            packet.f32(p.progress); packet.u16(p.round); packet.u16(p.rounds);
        }
        C.sess->send_unreliable_to(performer, net::MSG_TRIBE_PERFORMANCE, packet);
    }
}

static void guest_performances(net::Reader& packet)
{
    uint32_t world = packet.u32(), sequence = packet.u32();
    unsigned count = packet.u8();
    if (!g_performance_fix || !packet.ok() || !world || world != modes::current_world() || count > 64 ||
        packet.left() != count * 17 || (g_performance_received && (int32_t)(sequence - g_performance_received) <= 0)) return;
    std::vector<Performance> rows;
    std::unordered_set<uint16_t> seen;
    for (unsigned i = 0; i < count; ++i) {
        Performance p;
        p.member = packet.u16(); p.token = packet.u32(); p.phase = packet.u8(); p.request = packet.u8(); p.ready = packet.u8();
        p.progress = packet.f32(); p.round = packet.u16(); p.rounds = packet.u16();
        if (!p.member || !seen.insert(p.member).second || p.phase >= 6 || p.ready > 1 ||
            (p.request && (p.request < 4 || p.request > 6)) || !std::isfinite(p.progress) || p.progress < 0 || p.progress > 1)
            return;
        rows.push_back(p);
    }
    g_performances = std::move(rows); g_performance_received = sequence; g_performance_seen = H->time_seconds();
}

std::string performance_line()
{
    if (!g_performance_fix || !active() || !is_guest() || local_play() ||
        g_performances.empty() || H->time_seconds() - g_performance_seen > 2) return {};
    const auto& p = g_performances.front();
    const char* request = p.request == 4 ? "Horns [1]" : p.request == 5 ? "Maracas [2]" : "Didgeridoos [3]";
    return "Performance " + std::to_string((int)(p.progress * 100)) + "%: " +
        (p.ready && p.request ? std::string(request) : "wait for the audience");
}

static bool request_instrument(unsigned tool)
{
    if (tool < 4 || tool > 6 || performance_line().empty()) return false;
    auto selected = guest_village_ids(true);
    bool sent = false;
    for (const auto& p : g_performances) if (p.ready && std::find(selected.begin(), selected.end(), p.member) != selected.end()) {
        auto member = g_gm.find(p.member);
        if (member == g_gm.end() || !member->second.c || member->second.owner != C.sess->my_id() ||
            !game::object_alive(member->second.c) || F<uint32_t>(member->second.c, 0x102C) != tool) continue;
        Target target; target.kind = 4; target.noun = p.token;
        send_cmd(CMD_INSTRUMENT, {p.member}, (int)tool, target, {}); sent = true;
    }
    return sent;
}

static uint16_t member_id(void* c)
{
    if (C.sess && C.sess->role() == net::Role::Host) {
        auto it = g_hm.find(c);
        return it == g_hm.end() ? 0 : it->second.id;
    }
    auto it = g_gid_of.find(c);
    return it == g_gid_of.end() ? 0 : it->second;
}

uint16_t id_of(void* c) { return member_id(c); }
void* member_of(uint16_t id) // host (tests): the member of this id, listed now
{
    auto it = g_hm_by_id.find(id);
    return it != g_hm_by_id.end() && game::listed(it->second) ? it->second : nullptr;
}
void* mirror_of(uint16_t id)
{
    auto it = g_gm.find(id);
    return it == g_gm.end() || !mirror_ok(it->second) ? nullptr : it->second.c; // (BUG-0955)
}

// tests (game bots): a readable key for tribe buildings on screen: hut<tribe index>, "p" for the player's
std::string object_key(void* obj)
{
    if (!g_ok || !obj)
        return "";
    void* pt = player_tribe();
    auto tribes = all_tribes();
    for (size_t i = 0; i < tribes.size(); i++)
        if (F<void*>(tribes[i], 0x368) == obj) // cTribe::mpHut
            return "hut" + std::to_string(i) + (tribes[i] == pt ? "p" : "");
    return "";
}

// the tribe UI's interaction mode (TribeUI+0x390: 0 social, 1 attack; docs/re/tribe.md B), -1 unknown
static int ui_mode()
{
    uintptr_t get = H->sym("SporeCoop::cTribeUI_Get");
    void* ui = get ? skg::cdecl_call<void*>(get) : nullptr;
    return ui && !IsBadReadPtr((uint8_t*)ui + 0x390, 4) ? F<uint8_t>(ui, 0x390) : -1;
}

bool is_chief(void* c)
{
    for (auto& [o, ch] : g_chief)
        if (ch == c)
            return true;
    return false;
}

// health as the host has it: guests keep the last snapshot value (a mirror is never set to 0, so a
// knocked-out member would still look alive there and the machines would pick different chiefs)
static float host_health(void* c)
{
    if (C.sess && C.sess->role() == net::Role::Host)
        return game::health(c);
    auto it = g_gid_of.find(c);
    if (it == g_gid_of.end())
        return game::health(c);
    auto g = g_gm.find(it->second);
    return g == g_gm.end() ? game::health(c) : g->second.hp;
}

// A former chief gets its own size back (spatial vt 0x40 SetScale). BUG-0081: it is called only
// for a citizen that is still a member of the player tribe in the game's own list; before, the only
// check was object_alive, which reads the citizen's own memory and cannot tell a freed one (a guest
// mirror removed by guest_state, a load): the call went through a vtable read from freed memory.
// keep: the chiefs that stay (nullptr: none, the session ends). `coop.tribe fix chiefs 0`: the old check.
static bool g_fix_chiefs = true;
COOP_FIX_UNSAFE("tribe.chiefs", "BUG-0081", g_fix_chiefs, "tribe: chiefs checked against the player tribe's own list, not freed memory");
static uint32_t g_chief_restores, g_chief_gone, g_chief_bad_calls;
static void restore_chief_scales(const std::unordered_map<uint8_t, void*>* keep)
{
    std::unordered_set<void*> mem;
    if (void* pt = g_ok && game::mode_id() == modes::kTribe ? player_tribe() : nullptr) {
        void** b = F<void**>(pt, kMembersOff);
        void** e = F<void**>(pt, kMembersOff + 4);
        for (void** it = b; it && it < e && mem.size() < 256; ++it)
            if (*it)
                mem.insert(*it);
    }
    for (auto it = g_chief_scale.begin(); it != g_chief_scale.end();) {
        bool still = false;
        if (keep)
            for (auto& [o, c] : *keep)
                if (c == it->first)
                    still = true;
        if (still) {
            ++it;
            continue;
        }
        bool member = mem.count(it->first) != 0;
        if (g_fix_chiefs ? member : game::object_alive(it->first)) {
            if (!member)
                g_chief_bad_calls++; // the old check let a call into a non-member through (test)
            vcall<void>((uint8_t*)it->first + 0xC0, 0x40 / 4, it->second);
            g_chief_restores++;
        } else
            g_chief_gone++; // gone from the tribe: nothing to restore
        it = g_chief_scale.erase(it);
    }
}

// every machine picks the same chiefs (ids, owners and health come from the host)
static void chiefs_tick()
{
    void* pt = player_tribe();
    std::unordered_map<uint8_t, void*> want;
    std::unordered_map<uint8_t, uint16_t> best;
    if (pt)
        for (void* c : members(pt)) {
            uint8_t o = owner_of(c);
            uint16_t id = member_id(c);
            // a knocked-out member (the game's chieftain waits for its respawn with 0 health) leads nobody
            if (o >= 0xFE || !id || F<uint8_t>(c, kAgeOff) != 1 || !game::object_alive(c) || host_health(c) <= 0)
                continue;
            if (!best.count(o) || id < best[o]) {
                best[o] = id;
                want[o] = c;
            }
        }
    // scale: chiefs stand out (spatial vt 0x40 SetScale; citizen vt 0x80 its desired scale)
    restore_chief_scales(&want);
    for (auto& [o, c] : want)
        if (!g_chief_scale.count(c)) {
            float sc = vcall<float>(c, 0x80 / 4, 0); // GetDesiredScale(int), ret 4
            if (sc <= 0.01f || sc > 10.f)
                sc = 1.f;
            g_chief_scale[c] = sc;
            vcall<void>((uint8_t*)c + 0xC0, 0x40 / 4, sc * 1.3f);
        }
    g_chief = want;
    // BUG-9303: each partner founder village's own native chief leads its owner's members (the aura); host only
    for (size_t seat = 0; seat < founders::kMaxSeats; ++seat) {
        g_village_chief[seat] = nullptr;
        g_village_chief_owner[seat] = 0xFF;
    }
    if (!g_guest_chief_fix || !is_host() || !village_orders()) return;
    for (size_t seat = 1; seat < founder_seats() && seat < founders::kMaxSeats; ++seat) {
        void* village = founder_village((int)seat);
        void* chief = village ? F<void*>(village, kNativeLeaderOff) : nullptr;
        const uint8_t owner = player_of_seat((int)seat);
        if (!chief || !is_citizen(chief) || !game::object_alive(chief) || owner >= 0xFE || game::health(chief) <= 0 ||
            F<uint8_t>(chief, 0xB5E) || founder_downed(chief))
            continue;
        g_village_chief[seat] = chief;
        g_village_chief_owner[seat] = owner;
    }
}

static bool near_own_chief(void* c, uint8_t owner)
{
    auto it = g_chief.find(owner);
    if (it == g_chief.end() || !it->second) // BUG-9303: a partner's own village chief (tribe.guest_chief)
        for (size_t seat = 1; seat < founders::kMaxSeats; ++seat)
            if (g_village_chief[seat] && g_village_chief_owner[seat] == owner) {
                void* chief = g_village_chief[seat];
                if (chief == c || !game::listed(chief, 0x18EB4B7u))
                    return false;
                return net::dist(game::position(chief), game::position(c)) < 15.f;
            }
    if (it == g_chief.end() || !it->second || it->second == c)
        return false;
    // BUG-1053: g_chief is chiefs_tick's table; a hit in the game's update before the next tick may come after the
    // chief left (a fall, drop_chief): its position is read only while the game's list has it (walked here: a hook)
    if (g_cmd_listed_fix && !game::listed(it->second, 0x18EB4B7u)) {
        g_cmd_gone++;
        return false;
    }
    return net::dist(game::position(it->second), game::position(c)) < 15.f;
}

// cCreatureCitizen TakeDamage 0xC26920 (this = citizen+0x5A8): every hit on a citizen
using CTD_t = int(SK_THISCALL*)(void*, float, uint32_t, int, const void*, void*);
static CTD_t o_CitizenTD;
static CTD_t o_HutTD;
static bool protect_founder(void* victim, float damage, uint32_t attacker);
static bool protect_founder_hut(void* hut, float damage, uint32_t attacker);
static bool queue_founder_capture(int seat, uint32_t attacker);
static std::set<uint32_t> g_combat_factions;
static std::map<uint16_t,float> g_remote_enemy_max, g_sent_enemy_max;
static double g_combat_poll, g_combat_resend;
static uint32_t g_combat_world;

static bool founder_village(void* village)
{
    return village && (village == player_tribe() || g_order_roster.contains_faction(F<uint32_t>(village,0x30)));
}

static bool village_allied_with_founder(void* village)
{
    auto home = player_tribe();
    auto manager = relationship_manager();
    static uintptr_t calculate = H->sym("Simulator::cRelationshipManager::CalculateRelationship");
    if (!home || !manager || !calculate) return true;
    const auto faction = F<uint32_t>(village,0x30);
    const float allied = F<float>(manager,0x1C);
    if (!(allied > 0) || !std::isfinite(allied)) return true;
    // the host's village and every partner founder's (BUG-9135; seat 1's before)
    std::array<uint32_t, founders::kMaxSeats + 1> partners{F<uint32_t>(home,0x30), g_order_roster.guest().faction};
    for (size_t seat = 2; seat < founder_seats(); ++seat) partners[seat] = g_order_roster.entries[seat].faction;
    for (auto partner : partners) {
        if (partner && thiscall<float>(calculate,manager,faction,partner,0) >= allied) return true;
    }
    return false;
}

static float hostile_hit(void* target, void* attacker, float damage)
{
    if (damage <= 0 || !is_citizen(attacker) || !is_citizen(target)) return damage;
    void* attack_village = F<void*>(attacker,kOwnerTribeOff);
    void* target_village = F<void*>(target,kOwnerTribeOff);
    if (!attack_village || !target_village || attack_village == target_village) return damage;
    const bool defending = founder_village(target_village);
    if (defending == founder_village(attack_village)) return damage;
    auto village = defending ? attack_village : target_village;
    auto enemy = defending ? attacker : target;
    if (F<unsigned>(enemy,kAgeOff) != 1 || village_allied_with_founder(village)) return damage;
    if (world::party_difficulty()) {
        // BUG-9266: a galaxy planet: the enemy keeps the game's own health; the founder village's player's party
        // scales the fight (its hits divided by the health factor, the enemy's hits on it multiplied)
        void* founder = defending ? target_village : attack_village;
        const auto r = world::rules_for_player(player_of_seat(seat_of_village(founder, player_tribe())));
        creature_hp::set_enemy_health(enemy,100);
        return defending ? float(double(damage) * r.enemy_damage_percent() / 100.0)
                         : float(double(damage) * 100.0 / r.enemy_health_percent());
    }
    auto rules = world::rules_for_current();
    if (rules.enemy_health_percent() != 100) {
        g_combat_factions.insert(F<uint32_t>(village,0x30));
        creature_hp::set_enemy_health(enemy,rules.enemy_health_percent());
    }
    return defending ? float(double(damage) * rules.enemy_damage_percent() / 100.0) : damage;
}

float reported_enemy_max(void* citizen)
{
    if (g_remote_enemy_max.empty()) return 0;
    auto it = g_gid_of.find(citizen);
    if (it == g_gid_of.end()) return 0;
    auto hp = g_remote_enemy_max.find(it->second);
    return hp == g_remote_enemy_max.end() ? 0.f : hp->second;
}

static void combat_tick(double now)
{
    if (!is_host() || now < g_combat_poll) return;
    g_combat_poll = now + .5;
    auto world = modes::current_world();
    if (world != g_combat_world) {
        g_combat_factions.clear();
        g_sent_enemy_max.clear();
        g_combat_world = world;
    }
    if (g_combat_factions.empty() && g_sent_enemy_max.empty()) return;
    std::map<uint16_t,float> scaled;
    const auto rules = world::rules_for_current();
    for (auto village : all_tribes()) {
        const auto faction = F<uint32_t>(village,0x30);
        if (!g_combat_factions.count(faction)) continue;
        bool hostile = !founder_village(village) && !village_allied_with_founder(village);
        if (!hostile) g_combat_factions.erase(faction);
        for (auto c : members(village)) {
            if (!is_citizen(c) || !game::object_alive(c) || F<unsigned>(c,kAgeOff) != 1) continue;
            creature_hp::set_enemy_health(c,hostile && !world::party_difficulty() ? rules.enemy_health_percent() : 100);
            if (hostile && member_id(c)) scaled[member_id(c)] = game::max_health(c);
        }
    }
    if (scaled.size() > 2048 || (scaled == g_sent_enemy_max && now < g_combat_resend)) return;
    g_combat_resend = now + 5;
    g_sent_enemy_max = scaled;
    net::Writer w;
    w.u32(world);
    w.u16(uint16_t(scaled.size()));
    for (auto [id,hp] : scaled) { w.u16(id); w.f32(hp); }
    C.sess->broadcast_reliable(net::MSG_TRIBE_COMBAT,w);
}

struct EpicBlows {
    uint32_t n = 0;
    float last = 0, max = 0;
};
static std::unordered_map<void*, EpicBlows> g_epic_blows; // BUG-0515 (diagnostics): an epic -> its blows on members
static bool is_epic_animal(void* a)
{
    static uintptr_t is_epic = H->sym("SporeCoop::cCreatureAnimal_IsEpic");
    return a && is_epic && !IsBadReadPtr(a, 8) && game::noun_id(a) == 0x18EB45E && thiscall<bool>(is_epic, a);
}
// BUG-0685 (docs/re/tribe.md#tribe-guest-game-over): a guest's mirrors have the host's members' health (the snapshot),
// the host's game decides who falls (tribe.ko plays it). A blow of the guest's own game that took a mirror to 0 health
// made that game's own decisions on it: a mirror that was the last member with health of the guest's player tribe (the
// host's tribe down to its chief) brought up the guest's own game over at once (the input lock, 12 s later the caption
// "Alas! Your population has fallen below the minimum ...", its OK reloads the guest's own last save) while the host
// played on; with the input lock up tribe.gameover's guard (BUG-0172/0288) then refused the mirror the host's member
// needed again (campaign 20261107-141346, Carol: `t: 1 missing on the guest (t4)` for good). tribe.mirror_blow: a
// blow of a guest's game never takes a mirror below kMirrorBlowFloor (it falls when the host's member does), also
// not while the host is away (local_play: the guest's game runs on its own then). Off: the game's blow (0.7.10).
static bool g_mirror_blow_fix = true;
COOP_FIX("tribe.mirror_blow", "BUG-0685", g_mirror_blow_fix,
         "tribe: a blow of a guest's own game never kills a mirror of the host's member (no game over of its own there)");
constexpr float kMirrorBlowFloor = 0.3f; // (the game's own floor of a chief that still has its tribe)
static uint32_t g_mirror_blows_kept;
static int SK_THISCALL h_CitizenTD(void* comb, float dmg, uint32_t pol, int type, const void* pos, void* att)
{
    if (civ::hit_is_cosmetic(att)) // BUG-0477: a Civ guest's copy of a host's shot hurts nobody
        return 0;
    if (g_mirror_blow_fix && is_guest() && active() && !local_play()) { // BUG-0685
        void* victim = (uint8_t*)comb - 0x5A8;
        auto it = g_gid_of.find(victim);
        float hp = it != g_gid_of.end() ? F<float>(victim, 0x5E0) : 0.f;
        if (it != g_gid_of.end() && hp > 0 && dmg > hp - kMirrorBlowFloor) {
            if (g_mirror_blows_kept++ < 5)
                H->log(M, SK_INFO, "tribe: a blow of this game on mirror #%u (%.1f of its %.1f health) leaves it %.1f: the host's "
                       "game decides when it falls (tribe.mirror_blow, BUG-0685)", it->second, dmg, hp, std::min(hp, kMirrorBlowFloor));
            dmg = std::max(0.f, hp - kMirrorBlowFloor);
        }
    }
    if (is_host() && active()) {
        void* victim = (uint8_t*)comb - 0x5A8;
        void* pt = player_tribe();
        void* vt = F<void*>(victim, kOwnerTribeOff);
        void* ac = att && !IsBadReadPtr(att, 4) ? vcall<void*>(att, 0xC / 4) : nullptr;
        if (founder_downed(ac)) return 0;
        if (ac && !g_hm.count(ac) && is_epic_animal(ac)) {
            auto& b = g_epic_blows[ac];
            b.n++;
            b.last = dmg;
            b.max = std::max(b.max, dmg);
        }
        dmg = hostile_hit(victim,ac,dmg);
        uint8_t ao = ac && g_hm.count(ac) ? g_hm[ac].owner : 0xFF;
        double now = H->time_seconds();
        if (ao < 0xFE && vt && vt != pt) { // our member hits another tribe
            auto& hits = g_pincer[vt];
            hits[ao] = now;
            int players = 0;
            for (auto& [o, t] : hits)
                if (now - t < kPincerWindow)
                    players++;
            if (players >= 2 && settings::on(settings::kTribePincer)) { // F3 (BUG-0768): tribe.pincer
                dmg *= 1.5f;
                g_pincer_hits++;
                if (now - g_pincer_told[vt] > 60 && C.notice) {
                    g_pincer_told[vt] = now;
                    C.notice("pincer attack: +50% damage");
                }
            }
            if (settings::on(settings::kTribeAura) && near_own_chief(ac, ao)) { // tribe.chief_aura
                dmg *= 1.2f;
                g_aura_hits++;
            }
        }
        // a chief about to fall next to a partner's member: the tribe protects it
        if (vt == pt && is_chief(victim) && settings::on(settings::kTribeAura)) {
            // BUG-1052 (tribe.rescue_max): 30 % of its real maximum (game::max_health), as the heal hook (BUG-0745)
            float hp = F<float>(victim, 0x5E0), mx = g_fix_rescue_max ? game::max_health(victim) : F<float>(victim, 0x5D4);
            uint8_t o = owner_of(victim);
            if (dmg >= hp && mx > 0 && now - g_chief_saved[victim] > 60) {
                for (void* m : members(pt)) {
                    uint8_t mo = owner_of(m);
                    if (mo < 0xFE && mo != o && net::dist(game::position(m), game::position(victim)) < 15.f) {
                        dmg = std::max(0.f, hp - mx * 0.3f);
                        g_chief_saved[victim] = now;
                        g_chief_rescues++;
                        if (C.notice)
                            C.notice(C.sess->name_of(mo) + " saved " + C.sess->name_of(o) + "'s chief");
                        break;
                    }
                }
            }
        }
    }
    if (active() && is_host() && protect_founder((uint8_t*)comb - 0x5A8, dmg, pol)) return 0;
    return o_CitizenTD(comb, dmg, pol, type, pos, att);
}

static int SK_THISCALL h_HutTD(void* combatant, float damage, uint32_t faction, int type, const void* position, void* attacker)
{
    if (active() && is_host() && protect_founder_hut((uint8_t*)combatant - 0x120, damage, faction)) return 0;
    return o_HutTD(combatant, damage, faction, type, position, attacker);
}

static bool living(void* citizen)
{
    return game::health(citizen) > 0 && !F<uint8_t>(citizen, 0xB5E) && !founder_downed(citizen);
}

static bool intact_village(void* t)
{
    void* hut = t ? F<void*>(t, 0x368) : nullptr;
    return t && !F<uint8_t>(t, 0x556) && hut && game::object_alive(hut) && F<float>(hut, 0x158) > 0 &&
           F<void*>(hut, 0x230) == t && F<uint32_t>(hut, 0x30) == F<uint32_t>(t, 0x30);
}

// every founder village is loaded and intact (BUG-9135: all seats; both before)
static bool founders_intact()
{
    if (!founder_seats()) return false;
    for (int seat = 0; seat < (int)founder_seats(); ++seat)
        if (!intact_village(founder_village(seat))) return false;
    return true;
}

static bool g_shared_hut_upgrade = true;
COOP_FIX("tribe.shared_hut_upgrade", "BUG-9045", g_shared_hut_upgrade,
         "tribe: apply earned campaign hut upgrades to the guest founder");
static bool g_hut_upgrade_queued;
static double g_hut_upgrade_poll;

// a partner village (BUG-9135: every partner seat's; seat 1's before) whose hut is behind the host's earned level
static void* behind_hut_level(void* home)
{
    for (int seat = 1; seat < (int)founder_seats(); ++seat) {
        void* guest = founder_village(seat);
        if (intact_village(guest) && F<int>(home, 0x38) != F<int>(guest, 0x38)) return guest;
    }
    return nullptr;
}

static void shared_hut_upgrade_tick(double now)
{
    if (!g_shared_hut_upgrade || !is_host() || g_hut_upgrade_queued || now < g_hut_upgrade_poll ||
        world::load_queued() || world::save_busy() || world::time_paused() || world::cinematic_playing() ||
        rescue_pending() || outfits_pending()) return;
    g_hut_upgrade_poll = now + 1;
    void* home = founder_village(0);
    if (!intact_village(home) || !behind_hut_level(home)) return;
    g_hut_upgrade_queued = true;
    H->run_outside_frame([](void* context) {
        uint64_t epoch = *(uint64_t*)context; delete (uint64_t*)context;
        g_hut_upgrade_queued = false;
        if (epoch != g_campaign_epoch || !active() || !is_host() || !g_shared_hut_upgrade ||
            world::load_queued() || world::save_busy() || world::time_paused() || world::cinematic_playing() ||
            rescue_pending() || outfits_pending()) return;
        void* home = founder_village(0);
        if (!intact_village(home)) return;
        int level = F<int>(home, 0x38);
        uintptr_t set = H->sym("SporeCoop::Community_SetLevel");
        uintptr_t refresh = H->sym("SporeCoop::Tribe_UpdateHutModel");
        if (!set || !refresh || level < 0 || level > 4) return;
        // The native upgrade selects the species-appropriate hut, updates its
        // maximum health and layout, and refills health. Apply it once per
        // changed level, keeping the hut, purchases, village and citizens.
        for (int seat = 1; seat < (int)founder_seats(); ++seat) {
            void* guest = founder_village(seat);
            if (!intact_village(guest) || level == F<int>(guest, 0x38)) continue;
            thiscall<void>(set, guest, level);
            thiscall<void>(refresh, guest);
            g_campaign_refresh_at = H->time_seconds() + 2;
            H->log(M, SK_INFO, "tribe: guest founder hut received shared campaign level %d (seat %d)", level, seat);
        }
    }, new uint64_t(g_campaign_epoch));
}

static bool g_objective_backfill_queued;
static double g_objective_backfill_poll;
static bool missing_last_objective()
{
    void* home = founder_village(0);
    if (!founders_intact()) return false;
    void* totem = F<void*>(home, 0x19D0);
    if (!totem || !game::object_alive(totem)) return false;
    uintptr_t begin = F<uintptr_t>(totem, 0x11C), end = F<uintptr_t>(totem, 0x120);
    if (!begin || end < begin || end-begin != 4*4) return false;
    auto tribes = all_tribes();
    // the founders and only four normal NPC objectives (two founders: six villages)
    if (tribes.size() != tribe_seats::villages_with(founder_seats(), 4)) return false;
    void* manager = relationship_manager();
    uintptr_t relation = H->sym("Simulator::cRelationshipManager::CalculateRelationship");
    if (!manager || !relation) return false;
    for (void* tribe : tribes) {
        uint32_t faction = F<uint32_t>(tribe, 0x30);
        if (g_order_roster.contains_faction(faction) || !intact_village(tribe)) continue;
        float feeling = thiscall<float>(relation, manager, faction, g_order_roster.home().faction, 0);
        if (!std::isfinite(feeling) || feeling < 7) return false;
    }
    return true;
}

static void objective_backfill_tick(double now)
{
    if (!g_founder_npc_budget || !g_form_count_return || g_objective_backfill_queued ||
        now < g_objective_backfill_poll || world::time_paused() || world::cinematic_playing() ||
        world::load_queued() || world::save_busy() || rescue_pending() || outfits_pending()) return;
    g_objective_backfill_poll = now + 5;
    if (!missing_last_objective()) return;
    g_objective_backfill_queued = true;
    H->run_outside_frame([](void* context) {
        uint64_t epoch = *(uint64_t*)context; delete (uint64_t*)context;
        g_objective_backfill_queued = false;
        if (epoch != g_campaign_epoch || !active() || !is_host() || !g_founder_npc_budget ||
            world::time_paused() || world::cinematic_playing() || world::load_queued() || world::save_busy() ||
            rescue_pending() || outfits_pending() || !missing_last_objective()) return;
        uintptr_t get = H->sym("Simulator::cNpcTribeController::Get");
        uintptr_t form = H->sym("SporeCoop::NpcTribeController_FormVillage");
        void* controller = get ? skg::cdecl_call<void*>(get) : nullptr;
        if (!controller || !form) return;
        // An older save may have consumed its native formation trigger already.
        // Retry that same native operation, with its corrected NPC budget. It
        // chooses an available marker/species and grants no campaign progress.
        // Its EAX is not a success flag; inspect the actual village count.
        thiscall<void>(form, controller, uint32_t(0));
        if (all_tribes().size() == tribe_seats::villages_with(founder_seats(), 5)) { // two founders: seven
            g_campaign_refresh_at = H->time_seconds() + 2;
            H->log(M, SK_INFO, "tribe: native controller restored the fifth NPC objective");
        }
    }, new uint64_t(g_campaign_epoch));
}

static bool g_auto_founders = true;
COOP_FIX("tribe.auto_founders", "BUG-9040", g_auto_founders,
         "tribe: found and save a distinct guest species village automatically");
static double g_auto_found_at;
static bool g_auto_found_queued, g_auto_found_refresh;
static bool g_auto_found_manual_off;
static founders::Roster g_auto_found_created;
static std::string g_auto_found_notice;
// BUG-9137 (see wrong_founder_tick): found with the partner's settled own creature
static bool g_found_settle_fix = true;
COOP_FIX("tribe.founder_settle", "BUG-9137", g_found_settle_fix,
         "tribe: the partner's village is founded with the partner's settled own creature (and a wrong one is repaired)");
static double g_auto_found_entered;
static bool founder_creature_settled(uint8_t guest, double now)
{
    // BUG-9304: at a live Creature -> Tribe entry (its share held for the villages) the partner's creature is the one
    // it played in Creature, not one still coming with a new world: only its own 10 s rule
    return (now - g_auto_found_entered >= 15 || world::entry_share_held()) &&
           now - creations::player_key_changed_at(guest, creations::kCreature) >= 10;
}

// two unit directions across the planet's surface at `c` (u, then v = c x u / |c|); false at a degenerate point
static bool surface_frame(const net::Vec3& c, net::Vec3& u, net::Vec3& v)
{
    u = {c.z, 0, -c.x};
    float radius = drive::speed(c), ul = drive::speed(u);
    if (ul < .001f) { u = {0, -c.z, c.y}; ul = drive::speed(u); }
    if (!std::isfinite(radius) || radius < 1 || ul < .001f) return false;
    u = {u.x/ul, u.y/ul, u.z/ul};
    v = {(c.y*u.z-c.z*u.y)/radius, (c.z*u.x-c.x*u.z)/radius, (c.x*u.y-c.y*u.x)/radius};
    return true;
}

// a founding spot at `q` (put onto the ground): the ground within [low, high], level within 3 m 20 m away along u and
// v, 70 m from every occupied spot
static bool level_clear_site(net::Vec3& q, float low, float high, const std::vector<net::Vec3>& occupied,
                             const net::Vec3& u, const net::Vec3& v)
{
    float ground = game::ground_radius(q), length = drive::speed(q);
    if (!std::isfinite(ground) || ground < low || ground > high || length < 1) return false;
    q = {q.x*ground/length, q.y*ground/length, q.z*ground/length};
    for (const auto& other : occupied) if (net::dist(q, other) < 70.f) return false;
    bool clear = true;
    for (const auto& direction : {u, v}) for (float sign : {-1.f, 1.f}) {
        net::Vec3 edge{q.x+direction.x*20*sign, q.y+direction.y*20*sign, q.z+direction.z*20*sign};
        float edge_height = game::ground_radius(edge);
        if (!std::isfinite(edge_height) || std::fabs(edge_height-ground) > 3) clear = false;
    }
    return clear;
}

static void add_clear_sites(net::Vec3 c, std::vector<net::Vec3>& occupied, size_t limit)
{
    net::Vec3 u, v;
    float height = game::ground_radius(c);
    if (!surface_frame(c, u, v) || !std::isfinite(height) || height < 1) return;
    for (float distance : {100.f, 140.f, 180.f}) for (int step = 0; step < 16; ++step) {
        float angle = step * .3926990817f;
        net::Vec3 q{c.x+distance*(u.x*std::cos(angle)+v.x*std::sin(angle)),
                    c.y+distance*(u.y*std::cos(angle)+v.y*std::sin(angle)),
                    c.z+distance*(u.z*std::cos(angle)+v.z*std::sin(angle))};
        // Stay at least as high as the inhabited home site, on similarly flat
        // ground. This deliberately declines valleys or steep terrain.
        if (level_clear_site(q, height, height+3, occupied, u, v)) occupied.push_back(q);
        if (occupied.size() >= limit) return;
    }
}

// BUG-9135 (owner: "the nest becomes the village"): the partner's own Creature-stage nest as their village's site: the
// nearest live nest herd of their species (home_nests.cpp's) within 400 m of the host's village, on level ground within
// 6 m of the host village's height (home_nests' rule for a seat's nest), 70 m from every village. The nest herd stays.
// BUG-9280: on a galaxy planet a player of another party than the host's founds at its own nest wherever it is (its party
// arrived in this era from its own part of the planet: "the nest becomes the village", owner 2026-11-19), level with that
// nest's own ground
static bool g_nest_anywhere = true;
COOP_FIX("tribe.nest_anywhere", "BUG-9280", g_nest_anywhere,
         "tribe: on a galaxy planet another party's player founds its village at its own nest, however far from the host's");
static uint32_t g_nest_anywhere_used = 0;
static bool nest_founding_site(uint8_t player, void* home, net::Vec3& result)
{
    void* profile = creations::player_species(player);
    const net::Vec3 at = tribe_pos(home);
    const float height = game::ground_radius(at);
    if (!profile || !std::isfinite(height) || height < 1) return false;
    const bool anywhere = g_nest_anywhere && parties::galaxy() && parties::table_key(player) != 0;
    struct NestScan {
        void* profile;
        net::Vec3 at;
        std::vector<std::pair<float, net::Vec3>> nests;
        float range;
    } scan{profile, at, {}, anywhere ? 1e6f : 400.f};
    game::for_each_object(
        [](void* o, uint32_t noun, void* u) {
            auto& s = *(NestScan*)u;
            net::Vec3 q;
            if (noun != game::kHerdNoun || !game::object_alive(o) || !skg::readable(o, 0x21C) || game::herd_species(o) != s.profile ||
                F<uint8_t>(o, 0x190)) // extinct
                return true;
            void* nest = game::herd_nest(o);
            if (nest && game::object_alive(nest) && game::object_position(nest, q) && net::dist(q, s.at) <= s.range && s.nests.size() < 64)
                s.nests.push_back({net::dist(q, s.at), q});
            return true;
        },
        &scan);
    std::sort(scan.nests.begin(), scan.nests.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<net::Vec3> villages;
    for (void* t : all_tribes()) villages.push_back(tribe_pos(t));
    for (const auto& nest : scan.nests) {
        net::Vec3 q = nest.second, u, v;
        const float h = anywhere ? game::ground_radius(q) : height; // (BUG-9280: level with its own nest's ground)
        if (!std::isfinite(h) || h < 1) continue;
        if (surface_frame(q, u, v) && level_clear_site(q, h - 6, h + 6, villages, u, v)) {
            result = q;
            if (anywhere && nest.first > 400.f)
                g_nest_anywhere_used++;
            H->log(M, SK_INFO, "tribe: player %u's village at its own nest %.0f m from the host's%s (BUG-9135, BUG-9280)",
                   player, nest.first, anywhere ? " (another party)" : "");
            return true;
        }
    }
    if (anywhere)
        H->log(M, SK_INFO, "tribe: player %u (another party): none of its %zu nest(s) here has a free level site (BUG-9280)",
               player, scan.nests.size());
    return false;
}

static bool founding_site(void* home, net::Vec3& result)
{
    std::vector<net::Vec3> occupied;
    for (auto village : all_tribes()) occupied.push_back(tribe_pos(village));
    size_t target = occupied.size() + 1;
    add_clear_sites(tribe_pos(home),occupied,target);
    // BUG-9135: a third or fourth founder: the rings around the host's village can be full (its rivals, the other
    // partners; seen 2026-11-12 on the owner's Jiff save: no site for seat 2). The other founders' villages are
    // inhabited, dry, level sites too: the same search around each of them keeps the founders' villages together.
    if (g_multi_founders)
        for (int seat = 1; occupied.size() != target && seat < (int)founder_seats(); ++seat)
            if (void* village = founder_village(seat); village && village != home)
                add_clear_sites(tribe_pos(village), occupied, target);
    if (occupied.size() != target) return false;
    result = occupied.back();
    return true;
}

// the two-founder automatic founding (tribe.multi_founders off): exactly one partner, seat 1
static void auto_founders_two(double now)
{
    if (!g_auto_founders || g_auto_found_manual_off || !is_host() || g_auto_found_queued || now < g_auto_found_at ||
        C.sess->players().size() != 2 || world::cinematic_playing() || world::time_paused() ||
        world::load_queued() || world::save_busy() || world::save_pending()) return;
    g_auto_found_at = now + 5;
    if (g_order_roster.guest().faction && !g_auto_found_refresh) return;
    g_auto_found_queued = true;
    H->run_outside_frame([](void* context) {
        uint64_t epoch = *(uint64_t*)context; delete (uint64_t*)context;
        if (epoch != g_campaign_epoch) return;
        g_auto_found_queued = false;
        if (!g_auto_founders || g_auto_found_manual_off || !active() || !is_host() ||
            C.sess->players().size() != 2 || world::load_queued() || world::save_busy() ||
            world::save_pending() || world::cinematic_playing() || world::time_paused()) return;
        auto report = [](const std::string& text) {
            if (text == g_auto_found_notice) return;
            g_auto_found_notice = text;
            H->log(M, SK_INFO, "tribe automatic founders: %s", text.c_str());
            if (C.notice) C.notice(text);
        };
        auto planet = world::current_game_key();
        void* home = player_tribe();
        if (planet.empty() || !home || !intact_village(home) || !a_SpawnNpcTribe) return;
        uint8_t guest = 0;
        for (const auto& p : C.sess->players()) if (p.id) guest = p.id;
        auto key = creations::player_key(guest, creations::kCreature);
        void* species = guest ? creations::player_species(guest) : nullptr;
        uint32_t home_species = tribe_info(home).key.instance, home_faction = F<uint32_t>(home, 0x30);
        if (!guest || !species || !key.instance || !home_species || key.instance == home_species) return;
        if (g_auto_found_created.guest().faction &&
            (g_auto_found_created.home().species != home_species || g_auto_found_created.home().faction != home_faction ||
             g_auto_found_created.guest().species != key.instance)) {
            report("A founding operation is unfinished for the previous species. Keep that species selected to finish saving.");
            return;
        }
        founders::Roster saved;
        std::string error;
        if (founders::read(planet, saved)) {
            if (saved.home().species != home_species || saved.home().faction != home_faction ||
                saved.guest().species != key.instance) {
                report("The selected species do not match this planet's founders."); return;
            }
            g_order_roster = saved;
        } else {
            if (g_found_settle_fix && !g_auto_found_created.guest().faction) { // BUG-9137
                if (!founder_creature_settled(guest, H->time_seconds())) return; // its creature for this world may still come
                if (creations::plays_host_creation(guest, creations::kCreature)) {
                    report("Your partner plays one of your creatures here. They need a creature of their own for their own village.");
                    return;
                }
            }
            // Validate the destination before creating native objects. This
            // placeholder is never persisted; the factory supplies its faction.
            uint32_t placeholder = home_faction == 0xFFFFFFFFu ? 0xFFFFFFFEu : 0xFFFFFFFFu;
            if (!founders::can_record(planet, {home_species, key.instance, home_faction, placeholder}, error)) {
                report(error); return;
            }
            void* village = nullptr;
            for (void* t : all_tribes()) if (t != home && tribe_info(t).key.instance == key.instance) {
                if (village || !g_auto_found_created.guest().faction ||
                    F<uint32_t>(t, 0x30) != g_auto_found_created.guest().faction) {
                    report("This species already belongs to another village; automatic founding stopped."); return;
                }
                village = t;
            }
            if (!creations::archive_guest_model(guest, planet, error)) { report(error); return; }
            if (!village) {
                net::Vec3 site;
                if (!founding_site(home, site)) { report("No clear, level founding site near your village is available yet."); return; }
                skg::Vector3 pos{site.x, site.y, site.z};
                village = skg::cdecl_call<void*>(a_SpawnNpcTribe, &pos, 0, 3, 15, 0, species);
                if (!village) { report("The native game could not create your partner's village."); return; }
                g_auto_found_created = {home_species, key.instance, home_faction, F<uint32_t>(village, 0x30)};
            }
            if (!intact_village(village) || members(village).empty()) {
                report("Your partner's native village is incomplete; automatic founding stopped."); return;
            }
            if (!founders::record(planet, g_auto_found_created, error)) { report(error); return; }
            g_order_roster = g_auto_found_created;
            g_auto_found_refresh = true;
        }
        if (g_auto_found_refresh) {
            if (!world::checkpoint_reload(error)) { report("Founders registered; checkpoint retry pending: " + error); return; }
            g_auto_found_refresh = false;
            report("Both species have their own villages. Saving and refreshing the shared campaign.");
        }
    }, new uint64_t(g_campaign_epoch));
}

// ---- BUG-9135: a village for every partner; the identities of older seats ----
struct FoundPending {
    uint8_t player = 0xFF;
    uint64_t id = 0;                   // the partner's identity (0: a partner of an older version)
    uint32_t species = 0, faction = 0; // the village made for them, its seat not saved yet
};
static std::vector<FoundPending> g_found_pending;
static uint32_t g_found_made, g_found_at_nest, g_identities_bound;
static bool g_bind_queued;
static double g_bind_poll;

static FoundPending* found_pending_of(uint8_t player)
{
    const uint64_t id = identity::of(player);
    for (auto& p : g_found_pending)
        if (id ? p.id == id : (!p.id && p.player == player)) return &p;
    return nullptr;
}

// BUG-9137: a seat founded with one of the host's own creations, no outfit since
static bool wrong_founder_seat(int seat)
{
    return seat >= 1 && seat < (int)founder_seats() && g_outfits.species[seat].size() == 1 &&
           creations::host_owns(g_order_roster.entries[seat].species);
}

// the partner seats as tribe_seats::claimable_seat / founding_held see them (index 0 = seat 1)
static std::vector<tribe_seats::PartnerSeat> partner_seats_view()
{
    std::vector<tribe_seats::PartnerSeat> out;
    for (int seat = 1; seat < (int)founder_seats(); ++seat)
        out.push_back({g_order_roster.entries[seat].player != 0, player_of_seat(seat) < 0xFE, wrong_founder_seat(seat)});
    return out;
}

// the only unseated partner taking over seat `seat` of an older save that was founded with one of the host's creations
// (BUG-9137: their own creature came after the founding), 0xFE: none
static uint8_t wrong_seat_claimant(int seat)
{
    if (!g_multi_founders || seat < 1 || seat >= (int)founder_seats()) return 0xFE;
    const auto unseated = party::unseated_partners(g_order_roster, founder_creature_match);
    return !unseated.empty() && tribe_seats::claimable_seat(partner_seats_view(), unseated.size()) == seat - 1 ? unseated.front() : 0xFE;
}

// ---- BUG-9135 roadmap phase 4 (decision 4): a partner without a creature of their own (tribe_late.h) ----
// The partner and the host are told why there is no village (one notice, the host's Co-op window status line), and the
// partner's Co-op window asks them to choose their own creature (coop_ui.cpp); their pick reaches the host as their
// creature and found_partners founds the village. Off: the notice of before, addressed to the host only, no prompt.
static bool g_late_prompt = true;
COOP_FIX("tribe.late_prompt", "BUG-9135", g_late_prompt,
         "tribe: a partner without a creature of their own is told why they have no village and asked to choose one in the Co-op window");
// BUG-9138: a partner who plays a founder's species (the host's species, an outfit of it, another partner's) was taken
// as ready, so found_partners stopped at them every tick (silently for the host's species): no partner after them in
// join order got a village. Now they wait with a reason and the next partner is founded. Off: as before.
static bool g_founding_skip = true;
COOP_FIX("tribe.founding_skip", "BUG-9138", g_founding_skip,
         "tribe: a partner who plays a founder's species waits with a reason; the partners after them are still founded");
// BUG-9150 (owner decision 14, "1B"): a partner without a creature of their own (none, one of the host's creations, a
// founder's species) gets their village at once, founded with a stand-in: a copy of the host's creature under a key of
// their own (creations::make_stand_in, listed in <planet>.duostandins). When they choose or make a creature of their
// own, the founder repair (wrong_founder_tick, BUG-9137) puts it on the same villagers in place (the outfit path).
// Off: they wait for a creature of their own as before (tribe.late_prompt).
static bool g_stand_in = true;
COOP_FIX("tribe.stand_in", "BUG-9150", g_stand_in,
         "tribe: a late joiner without a creature of their own gets a village at once, with a stand-in of the host's creature");
static std::vector<uint32_t> g_stand_ins; // this planet's stand-in keys (host and guests: read from the save)
static std::string g_stand_ins_planet;
static double g_stand_ins_read;
static uint32_t g_stand_ins_made, g_stand_ins_swapped;
static bool stand_in_key(uint32_t key)
{
    if (!key) return false;
    const auto planet = world::current_game_key();
    const double now = H->time_seconds();
    if (planet != g_stand_ins_planet || now - g_stand_ins_read > 5) { // a share or a checkpoint brings a new list
        g_stand_ins_planet = planet;
        g_stand_ins_read = now;
        if (!founders::read_stand_ins(planet, g_stand_ins)) g_stand_ins.clear();
    }
    return std::find(g_stand_ins.begin(), g_stand_ins.end(), key) != g_stand_ins.end();
}
static uint8_t g_founding_wait_player = 0xFF; // host: the partner the status line is about (0xFF: none)
static tribe_late::Wait g_founding_wait_kind = tribe_late::Wait::Ready;

// the creature is the species of a founder's village or one of its outfits (the host's village's species included)
static bool founder_species(uint32_t creature)
{
    if (!creature) return false;
    if (void* home = player_tribe(); home && tribe_info(home).key.instance == creature) return true;
    for (size_t seat = 0; seat < g_order_roster.seats(); ++seat)
        if (g_order_roster.entries[seat].species == creature || g_outfits.contains(seat, creature)) return true;
    return false;
}

static tribe_late::Wait founding_wait(uint8_t partner, double now)
{
    tribe_late::PartnerState s;
    s.pending = found_pending_of(partner) != nullptr;
    const uint32_t creature = creations::player_key(partner, creations::kCreature).instance;
    s.has_creature = creature && creations::player_species(partner);
    // its creature for this world may still come; without any creature: told only once they play in this world (a
    // partner still receiving the world sends no creature yet)
    s.settled = founder_creature_settled(partner, now) && (s.has_creature || (C.here && C.here(partner)));
    s.host_creation = s.has_creature && creations::plays_host_creation(partner, creations::kCreature);
    s.founder_species = s.has_creature && founder_species(creature);
    s.editing = g_late_editing_until[partner] > now; // BUG-9159
    const auto wait = tribe_late::founding_wait(s, g_found_settle_fix, g_founding_skip, g_stand_in && g_late_prompt);
    // BUG-9159 (decision 2M): before a stand-in, the partner is asked to make their creature in the editor
    const auto ask = tribe_late::editor_ask(wait, g_editor_first, g_editor_asked_at[partner], now);
    if (ask == tribe_late::Ask::AskNow) {
        g_editor_asked_at[partner] = now;
        net::Writer w;
        w.u8(1);
        w.u32(modes::current_world());
        C.sess->send_reliable_to(partner, net::MSG_TRIBE_LATE, w);
        H->log(M, SK_INFO, "tribe: %s has no creature of their own: asked to make one in the editor (BUG-9159)",
               C.sess->name_of(partner).c_str());
    }
    return ask == tribe_late::Ask::None ? wait : tribe_late::Wait::Editing;
}

// the partner is ready for a village of their own (BUG-9137 guards, BUG-9138); `why`: a reason worth telling, `kind`
// its wait
static bool founding_ready(uint8_t partner, double now, std::string* why, tribe_late::Wait* kind = nullptr)
{
    const auto wait = founding_wait(partner, now);
    if (kind) *kind = wait;
    if (why && tribe_late::told(wait)) {
        const std::string name = C.sess->name_of(partner);
        if (g_late_prompt) *why = tribe_late::wait_text(wait, name);
        else if (wait == tribe_late::Wait::HostCreation)
            *why = name + " plays one of your creatures here. They need a creature of their own for their own village.";
        else if (wait == tribe_late::Wait::FounderSpecies)
            *why = name + " plays the creature of another founder's village. They need a creature of their own for their own village.";
        // a partner without any creature was not told before tribe.late_prompt
    }
    return tribe_late::founds_now(wait);
}

// host: the status line of the Co-op window while a connected partner waits for a creature of their own
std::string founding_wait_line()
{
    if (!g_late_prompt || !is_host() || !active() || g_founding_wait_player >= 0xFE) return {};
    for (const auto& p : C.sess->players())
        if (p.id == g_founding_wait_player) return tribe_late::host_status(g_founding_wait_kind, C.sess->name_of(p.id));
    return {};
}

// guest: a member of this player's own village is here (the host's state names its owner; the host's village does
// not count). Unknown (no state yet): true, so nobody is asked too early.
static bool guest_has_village()
{
    void* home = player_tribe();
    if (!home || g_gm.empty()) return true;
    for (const auto& [id, m] : g_gm)
        if (m.c && m.owner == C.sess->my_id() && game::object_alive(m.c) && F<void*>(m.c, kOwnerTribeOff) != home) return true;
    return false;
}

// guest, BUG-9150: this player's own village still wears its stand-in (its members' species is one of the save's stand-ins)
static bool guest_village_stand_in()
{
    if (!g_stand_in) return false;
    void* home = player_tribe();
    for (const auto& [id, m] : g_gm)
        if (m.c && m.owner == C.sess->my_id() && game::object_alive(m.c) && F<void*>(m.c, kOwnerTribeOff) != home)
            return stand_in_key(game::species_key(m.c).instance);
    return false;
}

// BUG-9159 (owner decision 2M): a guest who joined without a creature of their own goes into the creature editor at once
// (opened by coop.cpp outside the frame, which calls late_editor_opened); tried every 3 s up to 10 times per world while
// the game is busy. Off: the Co-op window's choice and the stand-in only, as before.
static uint32_t g_editor_first_world, g_editor_first_opened_world;
static double g_editor_first_asked = -1e9;
static uint32_t g_editor_asked_world; // guest: the world the host asked this player to make their creature in
static int g_editor_first_tries;
static uint32_t g_editor_first_opened;
bool late_needs_creature()
{
    if (!g_late_prompt || !active() || !is_guest() || local_play() || creations::plays_own_creature()) return false;
    return g_editor_asked_world == modes::current_world() || !guest_has_village();
}
static void late_editor_first_tick(double now)
{
    if (!g_editor_first || !g_late_prompt || !is_guest() || local_play() || !C.open_creature_editor) return;
    const uint32_t world = modes::current_world();
    if (world != g_editor_first_world) { g_editor_first_world = world; g_editor_first_tries = 0; }
    if (now - g_editor_first_asked < 3) return;
    const bool asked = world && g_editor_asked_world == world;
    if (!tribe_late::editor_first(true, asked, creations::plays_own_creature(), g_editor_first_opened_world == world,
                                  g_editor_first_tries)) {
        if (asked && g_editor_first_tries >= tribe_late::kEditorTries && g_editor_first_opened_world != world) {
            g_editor_asked_world = 0; // the editor would not open: the host's stand-in now
            late_editor_done(false);
        }
        return;
    }
    g_editor_first_asked = now;
    ++g_editor_first_tries;
    C.open_creature_editor();
}
void late_editor_opened()
{
    if (!is_guest()) return;
    g_editor_first_opened_world = modes::current_world();
    ++g_editor_first_opened;
    send_cmd(CMD_LATE_EDITING, {}, 1, {}, {});
}
void late_editor_done(bool saved)
{
    if (is_guest()) send_cmd(CMD_LATE_EDITING, {}, saved ? 2 : 0, {}, {});
}

int late_prompt()
{
    if (!g_late_prompt || !active() || !is_guest() || local_play()) return 0;
    const bool has = guest_has_village();
    return (int)tribe_late::prompt(true, has, creations::plays_own_creature(), H->time_seconds() - g_auto_found_entered,
                                   has && guest_village_stand_in());
}

// a seat of an older save learns its player's identity (outside the frame: it writes the planet's founder roster)
struct BindRequest {
    uint64_t epoch, id;
    int seat;
};
static void queue_identity_bind(int seat, uint64_t id)
{
    g_bind_queued = true;
    H->run_outside_frame([](void* context) {
        BindRequest request = *(BindRequest*)context;
        delete (BindRequest*)context;
        g_bind_queued = false;
        if (request.epoch != g_campaign_epoch || !active() || !is_host() || world::load_queued() || world::save_busy()) return;
        auto planet = world::current_game_key();
        founders::Roster saved;
        std::string error;
        if (planet.empty() || !founders::read(planet, saved) || request.seat < 1 || request.seat >= (int)saved.seats() ||
            request.seat >= (int)founder_seats()) return;
        auto& entry = saved.entries[request.seat];
        const auto& live = g_order_roster.entries[request.seat];
        if (entry.player || live.player || entry.species != live.species || entry.faction != live.faction ||
            saved.seat_of_player(request.id) >= 0) return;
        entry.player = request.id;
        if (!founders::record(planet, saved, error)) {
            H->log(M, SK_WARN, "tribe founders: seat %d did not learn its player's identity: %s", request.seat, error.c_str());
            return;
        }
        g_order_roster.entries[request.seat].player = request.id;
        g_identities_bound++;
        H->log(M, SK_INFO, "tribe founders: seat %d (species %08X) belongs to player identity %08X... now (BUG-9135)", request.seat,
               entry.species, (unsigned)(request.id >> 32));
    }, new BindRequest{g_campaign_epoch, id, seat});
}

// host: a seat without identity (a DUO1 save, a partner of an older version) learns the identity of the partner the
// creature match found for it (or of the partner taking over a BUG-9137 seat), once
static void bind_founder_identities(double now)
{
    if (!g_multi_founders || !is_host() || g_bind_queued || now < g_bind_poll || founder_seats() < 2 ||
        world::load_queued() || world::save_busy() || world::save_pending()) return;
    g_bind_poll = now + 2;
    for (int seat = 1; seat < (int)founder_seats(); ++seat) {
        if (g_order_roster.entries[seat].player) continue;
        uint8_t player = player_of_seat(seat);
        // a partner who plays one of the host's creations (a rejoin, BUG-9137) is not taken for its seat's player
        if (player < 0xFE && (creations::plays_host_creation(player, creations::kCreature) || !founder_creature_settled(player, now)))
            continue;
        if (player >= 0xFE) {
            player = wrong_seat_claimant(seat);
            if (player >= 0xFE || !founder_creature_settled(player, now)) continue;
        }
        const uint64_t id = identity::of(player);
        if (!id || g_order_roster.seat_of_player(id) >= 0) continue;
        queue_identity_bind(seat, id);
        return;
    }
}

// BUG-9304 (owner decision 7M B): the live Creature -> Tribe entry loaded the world twice: the host's reload of its
// share save (BUG-0332, tribe.host_reload) and, once the partners' villages were made, the founders' checkpoint reload
// (49.5 s of loading screens for the guest). The entry's share now waits (world::set_entry_share_hold, 20 s at most)
// while found_partners makes the villages, so the share save carries them and the BUG-0332 reload is the only one; the
// checkpoint is not needed then. Released when the founding is done, failed or waits for something long (a partner
// without a creature of their own, in the editor); after 20 s the share goes out and the old way follows. Off: the
// share at once, the founding later and its checkpoint reload (0.7.14.1).
static bool g_one_entry_reload = true;
COOP_FIX("tribe.one_entry_reload", "BUG-9304", g_one_entry_reload,
         "tribe: at the live Creature -> Tribe entry the partners' villages are made before the share save: one reload, not two");
static uint64_t g_entry_released_epoch = ~0ull; // the world (g_campaign_epoch) whose entry hold is over
static uint32_t g_entry_foundings, g_entry_releases; // coop.tribe (BUG-9304)
static bool entry_found_hold(uint64_t)
{
    return g_one_entry_reload && g_auto_founders && !g_auto_found_manual_off && g_multi_founders && active() && is_host() &&
           g_entry_released_epoch != g_campaign_epoch;
}
static void entry_release(const char* why)
{
    if (g_entry_released_epoch == g_campaign_epoch) return;
    g_entry_released_epoch = g_campaign_epoch;
    if (!world::entry_share_held()) return;
    g_entry_releases++;
    H->log(M, SK_INFO, "tribe: the Tribe entry's share goes out (BUG-9304): %s", why);
}
// BUG-9304 (live test 2026-11-21, MSI: the share waited its 20 s and no founding ran, no reason in the log): why the
// founding does nothing while the entry's share waits, logged when it changes
static void entry_note(const std::string& why)
{
    static std::string last;
    if (!world::entry_share_held() || why == last) return;
    last = why;
    H->log(M, SK_INFO, "tribe: the Tribe entry's founding waits: %s (BUG-9304)", why.c_str());
}
// the founding of the entry's held share does not wait for the game time: at a live Tribe start the game time can be
// paused for seconds (after a load it is for ~7 s, docs/re/tribe.md), the share's own gate ignores a pause
// (busy::kShareGate) and the pause bit does not stop the native forming (docs/re/tribe.md#tribe-form-needs)
static bool entry_founding_paused_ok() { return g_one_entry_reload && world::entry_share_held(); }

// the checkpoint after new founders were saved (both games load the planet with the new villages)
static void founders_refresh(const std::function<void(const std::string&)>& report)
{
    if (g_one_entry_reload && world::entry_share_held()) {
        // BUG-9304: the entry's share save (held until now) carries the new villages and the host reloads it (BUG-0332).
        // A village made whose seat is not saved yet is tried again first: the reload forgets g_found_pending
        if (!g_found_pending.empty()) return;
        if (g_auto_found_refresh) g_entry_foundings++;
        entry_release(g_auto_found_refresh ? "the villages are made: the share save carries them, no checkpoint reload"
                                           : "no village to make now");
        g_auto_found_refresh = false;
        return;
    }
    if (!g_auto_found_refresh) return;
    std::string error;
    if (!world::checkpoint_reload(error)) { report("Founders registered; checkpoint retry pending: " + error); return; }
    g_auto_found_refresh = false;
    report(g_order_roster.seats() <= 2 ? std::string("Both species have their own villages. Saving and refreshing the shared campaign.")
                                       : std::to_string(g_order_roster.seats()) +
                                             " founders have their own villages. Saving and refreshing the shared campaign.");
}

// ---- BUG-9135 roadmap phase 4 (decision 5): a partner village founded late is caught up to the host's village ----
static bool g_late_catch_up = true;
COOP_FIX("tribe.late_catch_up", "BUG-9135", g_late_catch_up,
         "tribe: a partner village founded after the start gets the host village's member count, hut level and tool racks");
static uint32_t g_catch_ups, g_catch_up_members, g_catch_up_racks; // coop.tribe
static void catch_up_village(int seat, void* village, void* home);

// outside the frame: one partner without a village gets one (their own nest's site, else the next free one)
static const char* g_found_skip = ""; // BUG-9159: why the last automatic founding did nothing (coop.tribe late)
static void found_partners()
{
    if (!g_auto_founders || g_auto_found_manual_off || !active() || !is_host() || C.sess->players().size() < 2 ||
        world::load_queued() || world::save_busy() || (world::save_pending() && !world::entry_share_held()) ||
        world::cinematic_playing() || (world::time_paused() && !entry_founding_paused_ok())) {
        g_found_skip = "off, alone, or the game is busy (load, save, cinematic, pause)";
        entry_note(std::string("found_partners: ") + (world::load_queued() ? "a load is queued" : world::save_busy() ? "a save is written"
                   : world::cinematic_playing() ? "a cinematic plays" : !active() ? "not active" : "off or alone"));
        return;
    }
    if (world::time_paused()) entry_note("the game time is paused: founding anyway");
    auto report = [](const std::string& text) {
        if (text == g_auto_found_notice) return;
        g_auto_found_notice = text;
        H->log(M, SK_INFO, "tribe automatic founders: %s", text.c_str());
        if (C.notice) C.notice(text);
    };
    auto planet = world::current_game_key();
    void* home = player_tribe();
    if (planet.empty() || !home || !intact_village(home) || !a_SpawnNpcTribe) {
        g_found_skip = planet.empty() ? "no planet" : !home ? "no host village" : !a_SpawnNpcTribe ? "no symbol"
                                                                               : "the host's village is not intact (its hut)";
        entry_note(g_found_skip);
        return;
    }
    const uint32_t home_species = tribe_info(home).key.instance, home_faction = F<uint32_t>(home, 0x30);
    if (!home_species) { g_found_skip = "the host's village has no species"; return; }
    g_found_skip = "";
    std::string error;
    // the planet's founders: those of this session (restored at the world's entry, recorded here), else the saved ones,
    // else a new roster of the host's village
    founders::Roster roster = g_order_roster;
    founders::Outfits outfits = g_outfits;
    bool registered = roster.guest().faction != 0;
    if (!registered && founders::read(planet, roster)) {
        founders::read_outfits(planet, outfits, error);
        registered = true;
    } else if (!registered) {
        roster = {};
        roster.entries[0] = {home_species, home_faction, 0};
    }
    // the host's village wears its founding species or one of its outfits
    if (roster.home().faction != home_faction || (roster.home().species != home_species && !outfits.contains(0, home_species))) {
        report("The selected species do not match this planet's founders."); return;
    }
    if (registered && !(roster == g_order_roster)) {
        g_order_roster = roster;
        g_outfits = outfits;
    }
    const double now = H->time_seconds();
    const auto unseated = party::unseated_partners(g_order_roster, founder_creature_match);
    const auto view = partner_seats_view();
    if (tribe_seats::founding_held(view, unseated.size())) {
        // a seat of an older save: its partner may be here with another creature, or takes it over (BUG-9137)
        if (tribe_seats::claimable_seat(view, unseated.size()) < 0)
            for (size_t i = 0; i < view.size(); ++i)
                if (!view[i].identity && !view[i].matched && !unseated.empty()) {
                    report("Village seat " + std::to_string(i + 1) + " was founded before player identities and nobody here plays its "
                           "founder's creature. New partners' villages wait (or the host binds the seat: coop.tribe bind_founder " +
                           std::to_string(i + 1) + " <player>).");
                    break;
                }
        founders_refresh(report);
        return;
    }
    uint8_t partner = 0xFE, why_player = 0xFF;
    tribe_late::Wait why_kind = tribe_late::Wait::Ready, partner_kind = tribe_late::Wait::Ready;
    std::string why;
    bool soon = false; // BUG-9304: a partner's creature settles within seconds
    for (uint8_t p : unseated) {
        std::string reason;
        tribe_late::Wait kind;
        if (founding_ready(p, now, &reason, &kind)) { partner = p; partner_kind = kind; break; }
        if (why.empty() && !reason.empty()) { why = reason; why_player = p; why_kind = kind; }
        if (kind == tribe_late::Wait::Settling || kind == tribe_late::Wait::NoCreatureYet) {
            soon = true;
            char b[200];
            const auto key = creations::player_key(p, creations::kCreature);
            snprintf(b, sizeof b, "player %u's creature %s (key %08X, species %s, changed %.0f s ago)", p,
                     kind == tribe_late::Wait::Settling ? "is settling" : "is not here yet", key.instance,
                     creations::player_species(p) ? "found" : "missing",
                     now - creations::player_key_changed_at(p, creations::kCreature));
            entry_note(b);
        }
    }
    if (partner >= 0xFE && soon && world::entry_share_held()) return; // (BUG-9304: the share waits, 20 s at most)
    if (partner >= 0xFE) { // the host's status line names them (tribe.late_prompt)
        g_founding_wait_player = why_player;
        g_founding_wait_kind = why_kind;
    }
    if (partner >= 0xFE && !why.empty()) report(why);
    if (partner >= 0xFE) { founders_refresh(report); return; }
    // after a failure a checkpoint already due for founders saved before still runs
    auto stop = [&](const std::string& text) {
        if (!text.empty()) report(text);
        founders_refresh(report);
    };
    const size_t seat = roster.seats();
    if (seat >= founders::kPlaySeats) {
        report("Every founder seat is taken (" + std::to_string(founders::kPlaySeats) + " villages). " + C.sess->name_of(partner) +
               " plays along with the founders' villages.");
        founders_refresh(report);
        return;
    }
    auto key = creations::player_key(partner, creations::kCreature);
    void* species = creations::player_species(partner);
    const uint64_t id = identity::of(partner);
    // BUG-9150: no creature of their own: a stand-in of the host's creature (the same key on every try: owner + content)
    const bool stand_in = partner_kind == tribe_late::Wait::StandIn;
    if (stand_in) {
        creations::Key s;
        if (!creations::make_stand_in(partner, {home_species, 0x2B978C46, 0x40626200}, planet, s, error)) { stop(error); return; }
        key = s;
        species = game::species_by_key({s.instance, s.type, s.group});
    }
    if (!species || !key.instance || key.instance == home_species) { stop({}); return; }
    for (size_t s = 0; s < seat; ++s)
        if (roster.entries[s].species == key.instance || g_outfits.contains(s, key.instance)) {
            stop(C.sess->name_of(partner) + " plays the creature of another founder's village. They need a creature of their own for their own village.");
            return;
        }
    FoundPending* pending = found_pending_of(partner);
    if (pending && pending->species != key.instance) {
        stop("A founding operation is unfinished for the previous species. Keep that species selected to finish saving.");
        return;
    }
    // Validate the destination before creating native objects. This placeholder is never persisted; the factory
    // supplies the village's faction.
    founders::Roster next = roster;
    uint32_t placeholder = 0xFFFFFFFFu;
    while (next.contains_faction(placeholder)) --placeholder;
    next.entries[seat] = {key.instance, placeholder, id};
    if (!founders::can_record(planet, next, error)) { stop(error); return; }
    void* village = nullptr;
    for (void* t : all_tribes()) if (t != home && tribe_info(t).key.instance == key.instance) {
        if (village || !pending || F<uint32_t>(t, 0x30) != pending->faction) {
            stop("This species already belongs to another village; automatic founding stopped."); return;
        }
        village = t;
    }
    if (!stand_in && !creations::archive_guest_model(partner, planet, error)) { stop(error); return; }
    auto forget_pending = [&]() {
        g_found_pending.erase(std::remove_if(g_found_pending.begin(), g_found_pending.end(),
                                             [&](const FoundPending& p) { return id ? p.id == id : (!p.id && p.player == partner); }),
                              g_found_pending.end());
    };
    bool at_nest = false;
    if (!village) {
        forget_pending(); // a village made earlier is gone (destroyed before its seat was saved): a new one
        net::Vec3 site;
        at_nest = nest_founding_site(partner, home, site);
        if (!at_nest && !founding_site(home, site)) { stop("No clear, level founding site near your village is available yet."); return; }
        skg::Vector3 pos{site.x, site.y, site.z};
        village = skg::cdecl_call<void*>(a_SpawnNpcTribe, &pos, 0, 3, 15, 0, species);
        if (!village) { stop("The native game could not create your partner's village."); return; }
        g_found_pending.push_back({partner, id, key.instance, F<uint32_t>(village, 0x30)});
        const net::Vec3 at = tribe_pos(village);
        H->log(M, SK_INFO, "tribe automatic founders: village for player %u (seat %zu, species %08X) at (%.0f %.0f %.0f), %.0f m from the host's, %s",
               partner, seat, key.instance, at.x, at.y, at.z, net::dist(at, tribe_pos(home)),
               at_nest ? "at their own nest" : "at the next free site");
        if (at_nest) g_found_at_nest++;
    }
    if (!intact_village(village) || members(village).empty()) {
        stop("Your partner's native village is incomplete; automatic founding stopped."); return;
    }
    next.entries[seat].faction = F<uint32_t>(village, 0x30);
    if (!founders::record(planet, next, error)) { stop(error); return; }
    g_order_roster = next;
    if (stand_in) { // BUG-9150: listed, so the repair puts their own creature on the village later
        std::string list_error;
        if (!founders::add_stand_in(planet, key.instance, list_error))
            H->log(M, SK_WARN, "tribe automatic founders: stand-in %08X not listed: %s", key.instance, list_error.c_str());
        g_stand_ins_read = -1e9;
        g_stand_ins_made++;
        if (C.notice)
            C.notice(C.sess->name_of(partner) + " has no creature of their own yet: their village starts with the host's creature. "
                     "Choose or make one in the Co-op window (F9) and the village takes it.");
    }
    if (g_outfits.species[seat].empty()) g_outfits.species[seat] = {key.instance};
    forget_pending();
    g_found_made++;
    g_auto_found_refresh = true;
    H->log(M, SK_INFO, "tribe automatic founders: seat %zu is player %u's (identity %08X..., species %08X, faction %08X)", seat, partner,
           (unsigned)(id >> 32), key.instance, next.entries[seat].faction);
    // roadmap phase 4 (decision 5): the new village like the host's (once: this seat is never founded again), before
    // the checkpoint below saves it; a village of an older save is never touched (decision 9)
    if (g_late_catch_up) catch_up_village((int)seat, village, home);
    if (g_partner_pens) make_village_pens(village, (int)seat, "founding"); // BUG-9326: before the save that carries it
    // another partner ready now is founded first (one a tick); the checkpoint comes after the last one
    for (uint8_t p : party::unseated_partners(g_order_roster, founder_creature_match))
        if (founding_ready(p, now, nullptr) && g_order_roster.seats() < founders::kPlaySeats) return;
    founders_refresh(report);
}

// the multi-founder automatic founding (tribe.multi_founders): every connected partner without a village, one a tick
static void auto_founders_multi(double now)
{
    if (!g_auto_founders || g_auto_found_manual_off || !is_host() || g_auto_found_queued || now < g_auto_found_at ||
        C.sess->players().size() < 2) return;
    if (world::cinematic_playing() || (world::time_paused() && !entry_founding_paused_ok()) ||
        world::load_queued() || world::save_busy() || (world::save_pending() && !world::entry_share_held())) {
        entry_note(world::cinematic_playing() ? "a cinematic plays" : world::load_queued() ? "a load is queued"
                   : world::save_busy() ? "a save is written" : "busy");
        return;
    }
    g_auto_found_at = now + (world::entry_share_held() ? 1 : 5); // (BUG-9304: the entry's share waits)
    if (!g_auto_found_refresh && g_order_roster.guest().faction &&
        party::unseated_partners(g_order_roster, founder_creature_match).empty()) {
        g_founding_wait_player = 0xFF; // nobody waits for a village
        g_found_skip = "every connected partner has a seat";
        entry_release("every connected partner has a village"); // BUG-9304
        return;
    }
    g_auto_found_queued = true;
    H->run_outside_frame([](void* context) {
        uint64_t epoch = *(uint64_t*)context; delete (uint64_t*)context;
        if (epoch != g_campaign_epoch) return;
        g_auto_found_queued = false;
        found_partners();
    }, new uint64_t(g_campaign_epoch));
}

static void auto_founders_tick(double now)
{
    static const bool s_entry_hold = (world::set_entry_share_hold(entry_found_hold), true); // BUG-9304
    (void)s_entry_hold;
    if (g_multi_founders) auto_founders_multi(now);
    else auto_founders_two(now);
}

static bool birth_cost(float& cost)
{
    uintptr_t address = H ? H->sym("SporeCoop::Tribe_BabyFoodCost") : 0;
    if (!address) return false;
    cost = *(const float*)address;
    return std::isfinite(cost) && cost >= 0 && cost <= 1000000;
}

std::string village_birth_line()
{
    float cost;
    if (!birth_cost(cost)) return "Births are unavailable on this game build.";
    char text[96];
    snprintf(text, sizeof text, "Add a baby (%.2f food from your village).", cost);
    return text;
}

static bool g_tool_slots = true;
COOP_FIX("tribe.tool_slots", "BUG-9024", g_tool_slots,
         "tribe: purchase into a native building slot so placement survives reload");

static bool place_committed_tool(void* village, int kind, void* slot, uintptr_t occupy,
                                 const net::Vec3& pos, uintptr_t layout)
{
    void* tool = vcall<void*>(village, 0xB4 / 4, kind);
    if (!tool) return false;
    vcall<void>(tool, 0x64 / 4, village);
    if (slot) thiscall<void>(occupy, slot, tool);
    vcall<void>((uint8_t*)tool + 0x34, 0x38 / 4, &pos);
    vcall<void>(tool, 0x64 / 4, village);
    thiscall<void>(layout, village, kind);
    return true;
}

// a free native building slot of the village's layout (tribe +0x3B4, CommunityLayout_NearestSlot) 12 to 35 m from its
// centre: the slot nearest to points on rings of `radii` metres around it (16 directions each), the first one found
static bool free_rack_slot(void* village, uintptr_t nearest, std::initializer_list<float> radii, void*& slot_out, net::Vec3& pos_out)
{
    net::Vec3 center = tribe_pos(village);
    float radius = drive::speed(center);
    if (!(radius > 1.f)) return false;
    net::Vec3 up{center.x/radius, center.y/radius, center.z/radius};
    net::Vec3 u{up.z, 0, -up.x};
    if (drive::speed(u) < .01f) u = {0, -up.z, up.y};
    float length = drive::speed(u);
    u = {u.x/length, u.y/length, u.z/length};
    net::Vec3 v{up.y*u.z-up.z*u.y, up.z*u.x-up.x*u.z, up.x*u.y-up.y*u.x};
    for (float ring : radii) for (int i=0; i<16; ++i) {
        float x=ring*std::cos(i*.3926990817f), y=ring*std::sin(i*.3926990817f);
        net::Vec3 point{center.x+u.x*x+v.x*y,center.y+u.y*x+v.y*y,center.z+u.z*x+v.z*y};
        void* slot=thiscall<void*>(nearest, (uint8_t*)village + 0x3B4, &point);
        if (!slot || !skg::readable(slot,24) || F<uint8_t>(slot,0) || F<void*>(slot,4)) continue;
        const auto pos=F<net::Vec3>(slot,0xC);
        float distance=net::dist(pos,center);
        if (distance >= 12 && distance <= 35) {
            slot_out = slot;
            pos_out = pos;
            return true;
        }
    }
    return false;
}

static bool stock_trial_instrument(void* village)
{
    // The raw NPC factory creates a hut and members. A social audience also
    // needs an instrument rack. Use a free native slot and the same complete
    // ownership/placement operation used by the village planner.
    std::array<void*,11> tools{};
    if (!tool_inventory(village, tools)) return false;
    if (tools[4] || tools[5] || tools[6]) return true;
    uintptr_t nearest = H->sym("SporeCoop::CommunityLayout_NearestSlot");
    uintptr_t occupy = H->sym("SporeCoop::CommunitySlot_SetObject");
    uintptr_t layout = H->sym("SporeCoop::Tribe_UpdateToolLayout");
    if (!nearest || !occupy || !layout) return false;
    void* slot = nullptr;
    net::Vec3 pos;
    return free_rack_slot(village, nearest, {22.f}, slot, pos) && place_committed_tool(village,5,slot,occupy,pos,layout);
}

// the host-side shape of a village for the catch-up: hut level, living members by age, its racks and fire pit
static tribe_late::Village village_shape(void* t)
{
    tribe_late::Village v;
    v.level = F<int>(t, 0x38);
    for (void* c : members(t))
        if (living(c)) ++(F<uint8_t>(c, kAgeOff) ? v.adults : v.babies);
    std::array<void*, 11> tools{};
    if (tool_inventory(t, tools))
        for (int kind = 1; kind <= 10; ++kind)
            if (tools[kind]) v.tools = (uint16_t)(v.tools | (1u << kind));
    return v;
}

// BUG-9135 phase 4 (decision 5): the partner village of `seat`, founded this moment, like the host's village: the
// host's hut level (the native upgrade pair shared_hut_upgrade uses), the host's member count (the game's own
// SpawnMember, vt 0x98, under the population limit the founders share: tribe.shared_capacity), the host's racks (the
// village planner's own operations into free layout slots, purchase history set). The host's village is only read.
static void catch_up_village(int seat, void* village, void* home)
{
    if (!village || !home || village == home || !intact_village(village) || !intact_village(home)) return;
    const auto plan = tribe_late::catch_up_plan(village_shape(home), village_shape(village));
    if (!plan.any()) {
        H->log(M, SK_INFO, "tribe late catch-up: seat %d: the host's village is at the start, nothing to add", seat);
        return;
    }
    int level_set = -1;
    if (plan.level >= 0) {
        uintptr_t set = H->sym("SporeCoop::Community_SetLevel"), refresh = H->sym("SporeCoop::Tribe_UpdateHutModel");
        if (set && refresh) {
            thiscall<void>(set, village, plan.level);
            thiscall<void>(refresh, village);
            level_set = plan.level;
        }
    }
    // after the level: a partner village's own limit follows its level when the shared limit is off
    uint32_t adults = 0, babies = 0;
    while (adults < plan.adults && vcall<void*>(village, 0x98 / 4, 1)) ++adults; // null: the population limit
    while (babies < plan.babies && vcall<void*>(village, 0x98 / 4, 0)) ++babies;
    uint16_t racks = 0;
    if (plan.tools) {
        uintptr_t nearest = H->sym("SporeCoop::CommunityLayout_NearestSlot");
        uintptr_t occupy = H->sym("SporeCoop::CommunitySlot_SetObject");
        uintptr_t layout = H->sym("SporeCoop::Tribe_UpdateToolLayout");
        uintptr_t purchased = H->sym("SporeCoop::Tribe_SetPurchasedTool");
        for (int kind : tribe_late::kinds(plan.tools)) {
            void* slot = nullptr;
            net::Vec3 pos;
            if (!nearest || !occupy || !layout || !purchased || !free_rack_slot(village, nearest, {22.f, 16.f, 28.f, 34.f}, slot, pos))
                break;
            if (!place_committed_tool(village, kind, slot, occupy, pos, layout)) continue;
            thiscall<void>(purchased, village, kind);
            racks = (uint16_t)(racks | (1u << kind));
        }
    }
    g_catch_ups++;
    g_catch_up_members += adults + babies;
    g_catch_up_racks += (uint32_t)tribe_late::kinds(racks).size();
    H->log(M, SK_INFO, "tribe late catch-up: seat %d (faction %08X): %s", seat, F<uint32_t>(village, 0x30),
           tribe_late::describe(plan, level_set, adults, babies, racks).c_str());
}

// BUG-9153: a refused purchase is told to the player who asked (their native hut and planner have no other answer;
// before, the host read it), and logged on the host
static bool tell_buyer(uint8_t from, const char* reason)
{
    net::Writer w;
    w.str8(reason);
    C.sess->send_reliable_to(from, net::MSG_NOTICE, w);
    H->log(M, SK_INFO, "tribe: player %u's purchase refused: %s", (unsigned)from, reason);
    return false;
}

static bool buy_guest_tool(uint8_t from, int seat, uint16_t witness, int kind, net::Vec3 pos)
{
    auto reject = [from](const char* reason) { return tell_buyer(from, reason); };
    auto found = g_hm_by_id.find(witness);
    void* village = seat >= 1 ? founder_village(seat) : nullptr; // the buyer's own village (BUG-9135)
    if (!village || !intact_village(village) || found == g_hm_by_id.end() || !living(found->second) ||
        owner_of(found->second) != from || F<void*>(found->second, kOwnerTribeOff) != village ||
        world::load_queued() || world::save_busy() || (!g_guest_birth_gate && world::save_pending())) {
        if (!g_guest_birth_gate)
            return reject("The host could not check that rack just now (your village, or a save running). Try again.");
        if (world::load_queued() || world::save_busy()) // BUG-9299: the reason itself
            return reject("The host's game is saving or loading right now. Try the rack again in a few seconds.");
        return reject("The host could not find your village or a living villager of yours in it. Try again.");
    }
    int cost;
    uintptr_t layout = H->sym("SporeCoop::Tribe_UpdateToolLayout");
    uintptr_t purchased = H->sym("SporeCoop::Tribe_SetPurchasedTool");
    if (!layout || !purchased || !tool_cost(kind, cost)) return reject("The game could not price that rack.");
    if (!(tool_unlocks() & (1u << kind))) return reject("Ally with or conquer other tribes to unlock that tool.");
    std::array<void*, 11> tools{};
    if (!tool_inventory(village, tools) || tools[kind]) return reject("That rack already exists, or the village planner is busy.");
    double food;
    if (!shared::tribe_food(village, food) || food < cost) return reject("Your village needs more food for that rack.");
    if (!std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z)) return reject("Choose ground near your village for the rack.");
    net::Vec3 anchor = tribe_pos(village);
    float distance = net::dist(pos, anchor);
    if (distance < 12.f || distance > 35.f) return reject("Place the rack on clear ground 12 to 35 metres from your hut.");
    float radius = std::sqrt(pos.x*pos.x + pos.y*pos.y + pos.z*pos.z);
    float ground = game::ground_radius(pos), home_ground = game::ground_radius(anchor);
    if (!std::isfinite(ground) || ground < 1 || radius < 1 || std::fabs(radius-ground) > 4 ||
        !std::isfinite(home_ground) || std::fabs(ground-home_ground) > 3)
        return reject("Choose level ground near your village for the rack.");
    pos = {pos.x*ground/radius, pos.y*ground/radius, pos.z*ground/radius};
    void* slot = nullptr;
    uintptr_t occupy = H->sym("SporeCoop::CommunitySlot_SetObject");
    if (g_tool_slots) {
        uintptr_t nearest = H->sym("SporeCoop::CommunityLayout_NearestSlot");
        if (!nearest || !occupy) return reject("The game could not find the building spots of your village.");
        slot = thiscall<void*>(nearest, (uint8_t*)village + 0x3B4, &pos);
        if (!slot || IsBadReadPtr(slot, 24) || F<uint8_t>(slot, 0) || F<void*>(slot, 4))
            return reject("Choose an empty building spot around your village.");
        net::Vec3 snapped = F<net::Vec3>(slot, 0xC);
        if (!std::isfinite(snapped.x) || !std::isfinite(snapped.y) || !std::isfinite(snapped.z) ||
            net::dist(snapped, pos) > 12.f || net::dist(snapped, anchor) > 35.f)
            return reject("Choose ground closer to a building spot around your village.");
        pos = snapped;
    }
    struct Clearance { net::Vec3 pos; bool blocked = false; } clearance{pos};
    game::for_each_object([](void* object, uint32_t noun, void* context) {
        auto& c = *(Clearance*)context;
        // Ignore moving creatures; preserve eight metres around buildings.
        // The village's food mat is checked by its native reference below.
        if (noun != kHutNoun && noun != kToolNoun) return true;
        net::Vec3 at;
        if (game::object_alive(object) && game::object_position(object, at) && net::dist(at, c.pos) < 8.f) c.blocked = true;
        return true;
    }, &clearance);
    void* mat = F<void*>(village, 0x260);
    net::Vec3 mat_pos;
    if (mat && game::object_position(mat, mat_pos) && net::dist(mat_pos, pos) < 8.f) clearance.blocked = true;
    if (clearance.blocked) return reject("Leave eight metres between the new rack and existing village buildings.");
    if (!place_committed_tool(village,kind,slot,occupy,pos,layout)) return reject("The game could not create that tool rack.");
    thiscall<void>(purchased, village, kind);
    shared::mirror_village_food(village, food-cost);
    ++g_cmds_done;
    if (C.notice) C.notice("Your partner built a tool rack in their village.");
    return true;
}

enum class Birth { Done, Refused, Wait };
static const char* g_birth_wait = ""; // the reason of the last Birth::Wait (BUG-9299)
struct HeldBirth { uint8_t from; int seat; uint16_t witness; uint32_t world; double since, next; };
static std::vector<HeldBirth> g_held_births; // host: guest births waiting for a save or the host's own birth

// one try of a guest's birth; Wait (tribe.guest_birth_gate): only a passing state of the host's game stops it
static Birth try_guest_baby(uint8_t from, int seat, uint16_t witness)
{
    auto refuse = [from](const char* reason) { tell_buyer(from, reason); return Birth::Refused; };
    auto found = g_hm_by_id.find(witness);
    void* village = seat >= 1 ? founder_village(seat) : nullptr; // the buyer's own village (BUG-9135)
    const bool own = village && intact_village(village) && found != g_hm_by_id.end() &&
        game::object_alive(found->second) && is_citizen(found->second) &&
        owner_of(found->second) == from && living(found->second) &&
        F<void*>(found->second, kOwnerTribeOff) == village;
    if (!g_guest_birth_gate && (!own || world::load_queued() || world::save_busy() || world::save_pending()))
        return refuse("The host could not add that baby just now (your village, or a save running). Try again.");
    if (!own) return refuse("The host could not find your village or a living villager of yours in it. Try again.");
    float cost;
    double food;
    uintptr_t get = H->sym("SporeCoop::TribalGame_Get");
    uintptr_t blocked = H->sym("SporeCoop::TribalGame_BirthBlocked");
    void* ui = get ? skg::cdecl_call<void*>(get) : nullptr;
    // +3A3: the host's own birth flag; with the gate a flag that is down holds the birth below instead
    if (!birth_cost(cost) || !blocked || !ui || (!g_guest_birth_gate && !F<uint8_t>(ui, 0x3A3)) ||
        skg::cdecl_call<bool>(blocked))
        return refuse("Births are not available at this point in the Tribal campaign.");
    if (!shared::tribe_food(village, food) || food < cost)
        return refuse("Your village needs more food to add a baby.");
    if (g_guest_birth_gate) {
        const char* wait = world::load_queued() ? "a world is loading in the host's game"
                         : world::save_busy()   ? "the host's game is saving"
                         : !F<uint8_t>(ui, 0x3A3) ? "the host's own baby is on its way (the game makes one at a time)"
                                                  : nullptr;
        if (wait) {
            g_birth_wait = wait;
            return Birth::Wait;
        }
    }
    // Use the capped native path, never the mirror helper's uncapped fallback.
    // SpawnMember has no price side effect. Charge only after successful creation.
    void* baby = vcall<void*>(village, 0x98 / 4, 0);
    if (!baby) return refuse("Your village is at its population limit.");
    shared::mirror_village_food(village, food - cost);
    ++g_cmds_done;
    if (C.notice) C.notice("A baby joined your partner's original species village.");
    return Birth::Done;
}

// the guest's order (CMD_BABY); false: refused (told to the buyer). A held birth is not refused (guest_birth_tick).
static bool buy_guest_baby(uint8_t from, int seat, uint16_t witness)
{
    for (const auto& held : g_held_births)
        if (held.from == from)
            return tell_buyer(from, "Your last baby is still waiting for the host's game: one at a time.");
    const Birth r = try_guest_baby(from, seat, witness);
    if (r != Birth::Wait) return r == Birth::Done;
    const double now = H->time_seconds();
    g_held_births.push_back({from, seat, witness, modes::current_world(), now, now + kBirthRetry});
    ++g_births_held;
    uintptr_t get = H->sym("SporeCoop::TribalGame_Get");
    void* ui = get ? skg::cdecl_call<void*>(get) : nullptr;
    H->log(M, SK_INFO, "tribe: player %u's baby waits up to %.0f s: %s (host birth flag +3A3=%d, save queued=%d busy=%d, "
           "load=%d) (BUG-9299)", (unsigned)from, kBirthHold, g_birth_wait, ui ? (int)F<uint8_t>(ui, 0x3A3) : -1,
           (int)world::save_pending(), (int)world::save_busy(), (int)world::load_queued());
    net::Writer w;
    w.str8(std::string("Your baby comes in a few seconds: ") + g_birth_wait + ".");
    C.sess->send_reliable_to(from, net::MSG_NOTICE, w);
    return true;
}

// host, every Tribe tick: the held guest births, tried again every kBirthRetry s for kBirthHold s (BUG-9299)
static void guest_birth_tick(double now)
{
    for (size_t i = 0; i < g_held_births.size();) {
        const HeldBirth held = g_held_births[i];
        if (now < held.next) { ++i; continue; }
        Birth r = Birth::Refused;
        if (held.world != modes::current_world())
            tell_buyer(held.from, "The host's world changed before your baby could be added. Try again.");
        else
            r = try_guest_baby(held.from, held.seat, held.witness);
        if (r == Birth::Wait && now - held.since < kBirthHold) {
            g_held_births[i].next = now + kBirthRetry;
            ++i;
            continue;
        }
        if (r == Birth::Wait) {
            ++g_births_wait_expired;
            tell_buyer(held.from, (std::string("The host could not add that baby: ") + g_birth_wait +
                                   " for 20 seconds. Try again.").c_str());
        } else if (r == Birth::Done) {
            ++g_births_after_wait;
            H->log(M, SK_INFO, "tribe: player %u's held baby added after %.1f s (BUG-9299)", (unsigned)held.from,
                   now - held.since);
        }
        if (r != Birth::Done) ++g_cmds_rejected;
        g_held_births.erase(g_held_births.begin() + (std::ptrdiff_t)i);
    }
}

// BUG-9135: a downed founder of seat `seat` can be helped: its partners are here (two players with the partner
// commanding, as before; several: the seat's own player), and another founder village (of a player who is here) has a
// living member. Before, "the partner" was the other one of two villages.
static bool rescue_players_here(int seat)
{
    if (!g_multi_founders) return C.sess->players().size() == 2 && village_commander() < 0xFE;
    return player_of_seat(seat) < 0xFE;
}
static bool rescue_helper_alive(int seat)
{
    for (int other = 0; other < (int)founder_seats(); ++other) {
        if (other == seat || (g_multi_founders && player_of_seat(other) >= 0xFE)) continue;
        if (void* village = founder_village(other))
            for (void* c : members(village)) if (living(c)) return true;
    }
    return false;
}

// BUG-9320 (live QA 2026-11-21: the host's village went down about every 100 s in a raided test world, a party wipe
// each time): the party wipe replaces the native hut-destroyed defeat, whose OK reloads an earlier save (the hut whole,
// the raid not there yet). The wipe's checkpoint is saved at the moment of the wipe instead: the raiders stood at the
// hut in that save and went on after the reload, the hut came back at 40 % (160 of 400: about 25 s of a raid), and the
// newest ally turned rival raided too: down again 25-40 s after each reload, then the 60 s window, then the next wipe.
// On: the wipe gives the downed village's hut its full health (as the native defeat's reload does), and once the
// reloaded world settles, the members of non-party villages within kRegroupReach of a founder village who are away
// from their own village walk home (the order again every 4 s: the game's raid AI turns them back at once), and for
// kRegroupSeconds no blow of a non-party faction harms a founder hut (the
// partners load the world in that time too). Later raids are ordinary play. Off: the hut at 40 %, the raid goes on.
// Decision 7Y A ("but 2 minutes", 2026-11-21): the raiders stay calm toward the party for the 2 minutes. Live
// (fix/l47-final-tribe): a wipe whose last villager fell AT the raiders' village came back with that villager still
// standing there (60 hp), the village's members killed it again 41 s after the reload, and the next wipe came inside
// the window. So for the window no blow of a non-party faction harms a founder village's member either, and at its
// start the founder villages' members away from their own village (over 25 m) walk home.
static bool g_wipe_regroup = true;
COOP_FIX("tribe.wipe_regroup", "BUG-9320", g_wipe_regroup,
         "tribe: after a party wipe the village's hut is whole again and outside raiders withdraw for 120 s");
constexpr double kRegroupSeconds = 120;
constexpr float kRegroupReach = 90.f;
static bool g_regroup_pending;          // a wipe asked for the regroup: it starts when the (reloaded) world settles
static uint64_t g_regroup_epoch;        // the world epoch at the wipe (a reload changes it)
static uint64_t g_regroup_withdrawn = ~0ull; // the world epoch whose raiders were sent home
static double g_regroup_asked, g_regroup_until;
static uint32_t g_regroups, g_regroup_blocked, g_regroup_sent_home;
static uint32_t g_regroup_members_blocked, g_regroup_walked_home; // decision 7Y A: the party's villagers too
static bool g_regroup_villagers = true; // off: the regroup guards the huts only (the wipe inside the window comes back)
COOP_FIX("tribe.regroup_villagers", "BUG-9320", g_regroup_villagers,
         "tribe: in the 2 minutes after a party wipe outside blows spare the party's villagers too, and they walk home");

// BUG-9320 diagnostics: who an attacker's political id is (a founder village, an NPC village and its relation to the
// victim village, or no village: wildlife or a test blow), for the village-down and party-wipe log lines
static std::string attacker_label(uint32_t attacker, void* victim_village)
{
    char b[160];
    if (!attacker || attacker == 0xFFFFFFFFu) {
        snprintf(b, sizeof b, "no faction (%08X: a test blow, an effect or an epic creature)", attacker);
        return b;
    }
    for (size_t s = 0; s < founder_seats(); ++s)
        if (void* f = founder_village((int)s); f && F<uint32_t>(f, 0x30) == attacker) {
            snprintf(b, sizeof b, "founder seat %u's village %08X", (unsigned)s, attacker);
            return b;
        }
    for (void* t : all_tribes()) {
        if (F<uint32_t>(t, 0x30) != attacker) continue;
        float rel = NAN;
        void* manager = relationship_manager();
        uintptr_t calculate = H->sym("Simulator::cRelationshipManager::CalculateRelationship");
        if (manager && calculate && victim_village)
            rel = thiscall<float>(calculate, manager, attacker, F<uint32_t>(victim_village, 0x30), 0);
        snprintf(b, sizeof b, "NPC village %08X (archetype %d, %u members, relation to the victim %.1f, defeated %d)",
                 attacker, F<int>(t, 0x550), (unsigned)members(t).size(), rel, (int)F<uint8_t>(t, 0x556));
        return b;
    }
    snprintf(b, sizeof b, "faction %08X (no village: wildlife or a creature)", attacker);
    return b;
}

static bool protect_founder(void* victim, float damage, uint32_t attacker)
{
    if (!std::isfinite(damage) || damage <= 0 || !g_order_roster.guest().faction) return false;
    if (founder_downed(victim)) return true;
    if (g_wipe_regroup && g_regroup_villagers && H->time_seconds() < g_regroup_until &&
        !g_order_roster.contains_faction(attacker)) {
        void* home = F<void*>(victim, kOwnerTribeOff); // BUG-9320, 7Y A: a founder village's member, an outside blow
        const int seat = home ? seat_of_village(home, player_tribe()) : -1;
        if (seat >= 0 && home == founder_village(seat)) {
            ++g_regroup_members_blocked;
            return true;
        }
    }
    auto tracked = g_hm.find(victim);
    if (tracked == g_hm.end()) return false;
    double now = H->time_seconds();
    for (const auto& rescue : g_founder_rescues)
        if (rescue.member == tracked->second.id && now < rescue.grace_until) return true;
    if (damage < game::health(victim) || game::health(victim) <= 0 || F<uint8_t>(victim, 0xB5E)) return false;
    void* tribe = F<void*>(victim, kOwnerTribeOff);
    const int seat = seat_of_village(tribe, player_tribe()); // the downed founder's seat (BUG-9135)
    if (seat < 0 || !rescue_players_here(seat) || tribe != founder_village(seat) || !intact_village(tribe)) return false;
    for (void* c : members(tribe)) if (c != victim && living(c)) return false;
    // BUG-9147: with no partner villager alive the last one died the game's way (the host's: the native game over for
    // everyone). With the party wipe (BUG-9155) it goes down anyway: a partner may respawn and come, else the window ends
    // in the party wipe and it gets up at its village.
    if (!rescue_helper_alive(seat) && !g_party_wipe) return false;
    auto& rescue = g_founder_rescues[seat];
    rescue = {tracked->second.id, F<uint32_t>(tribe, 0x30), now + down_time(), -1, 0, game::position(victim)};
    rescue.attacker_faction = attacker;
    H->log(M, SK_INFO, "tribe: last villager down, seat %d (village %08X): member %u took a blow of %.1f at %.1f hp from %s "
           "(BUG-9320)", seat, F<uint32_t>(tribe, 0x30), (unsigned)tracked->second.id, damage, game::health(victim),
           attacker_label(attacker, tribe).c_str());
    game::set_health(victim, 1);
    game::stop(victim);
    if (C.notice) C.notice("Last villager down. Bring a partner villager within 15 metres for " + std::to_string((int)downed::revive_hold(1.5)) + " seconds to revive. " + std::to_string((int)down_time()) + " seconds before respawn or capture (hold G to give up).");
    return true;
}

static bool protect_founder_hut(void* hut, float damage, uint32_t attacker)
{
    if (!std::isfinite(damage) || damage <= 0 || !village_orders()) return false;
    void* tribe = F<void*>(hut, 0x230);
    const int seat = tribe ? seat_of_village(tribe, player_tribe()) : -1; // the village's seat (BUG-9135)
    if (seat < 0 || !rescue_players_here(seat) || tribe != founder_village(seat) || F<void*>(tribe, 0x368) != hut ||
        !intact_village(tribe)) return false;
    auto& rescue = g_founder_rescues[seat];
    double now = H->time_seconds();
    if (g_wipe_regroup && now < g_regroup_until && !g_order_roster.contains_faction(attacker)) {
        ++g_regroup_blocked; // BUG-9320: the regroup after a party wipe
        return true;
    }
    if (rescue.faction == F<uint32_t>(tribe, 0x30) && now < rescue.grace_until) return true;
    if (rescue.until && rescue.hut_down) return true;
    float health = F<float>(hut, 0x158);
    if (!std::isfinite(health) || health <= 0 || damage < health) return false;
    if (!rescue_helper_alive(seat)) return false;
    if (!rescue.until) {
        void* representative = nullptr;
        for (void* person : members(tribe)) if (living(person) && g_hm.count(person)) { representative = person; break; }
        if (!representative) return false;
        rescue = {g_hm[representative].id, F<uint32_t>(tribe, 0x30), now + down_time(), -1, 0, game::position(representative)};
        rescue.attacker_faction = attacker;
        game::set_health(representative, 1);
    }
    rescue.hut_down = true;
    H->log(M, SK_INFO, "tribe: village down, seat %d (village %08X): its hut took a blow of %.1f at %.1f/%.0f hp from %s "
           "(BUG-9320)", seat, F<uint32_t>(tribe, 0x30), damage, health, F<float>(hut, 0x14C),
           attacker_label(attacker, tribe).c_str());
    F<float>(hut, 0x158) = 1;
    for (void* person : members(tribe)) game::stop(person);
    if (C.notice) C.notice("Village down. Bring a partner villager to the marked survivor within " + std::to_string((int)down_time()) + " seconds to prevent capture (hold G to give up).");
    return true;
}

// ---- BUG-9155: the party wipe (owner decision 1U, changed 2026-11-12: "a players whole tribe causes the loss of
// progression for both players, encouraging rescues") ----
// When any founder's last villager is not revived in its window (or its player gives up), the whole party pays instead
// of that village being captured: the newest win of the campaign is undone (the stage's goal history, TribeUI +0x40 /
// +0x44, records {vt, kind 1 conquered / 2 allied, cTribe*, 0}; the record goes, cPlayer +0x10F0 drops by one, the
// top totem piece goes from every founder village's totem, and an ally becomes a rival again: its relation to every
// founder village is set to kRivalRelation); with no win yet every present founder village loses 10% of its food. The
// villager gets up at its village; the world is saved and reloaded (checkpoint_reload) so the totem and the bar are the
// game's own again on every game. Unlocks and the tools stay. `coop.fix tribe.party_wipe off`: the capture as before.
COOP_FIX("tribe.party_wipe", "BUG-9155", g_party_wipe,
         "tribe: a founder village wiped out costs the whole party its newest win (or 10% food) instead of a capture");
static uint32_t g_party_wipes;
static std::string g_last_wipe;
// the wipe's world refresh, when the game was saving (a win's autosave) or loading at that moment: tried again each
// second for a minute (seen 2026-11-12: a wipe right after a win kept the partner's old bar and totem)
static double g_wipe_refresh_until = 0, g_wipe_refresh_next = 0;
static void wipe_refresh(double now)
{
    std::string error;
    if (world::checkpoint_reload(error)) { g_wipe_refresh_until = 0; return; }
    if (!g_wipe_refresh_until) {
        g_wipe_refresh_until = now + 60;
        H->log(M, SK_INFO, "tribe: party wipe refresh waits: %s (BUG-9155)", error.c_str());
    }
    g_wipe_refresh_next = now + 1;
}
constexpr float kRivalRelation = -5.f;

struct GoalRecord { uintptr_t vt; int kind; void* tribe; uintptr_t zero; };
static_assert(sizeof(GoalRecord) == 16, "tTribeGoalData");

static bool goal_history(void*& ui, GoalRecord*& begin, GoalRecord*& end)
{
    uintptr_t get = H->sym("SporeCoop::cTribeUI_Get");
    ui = get ? skg::cdecl_call<void*>(get) : nullptr;
    if (!ui || !skg::readable((uint8_t*)ui + 0x40, 12)) return false;
    begin = F<GoalRecord*>(ui, 0x40);
    end = F<GoalRecord*>(ui, 0x44);
    if (begin == end) return true;
    if (!begin || end < begin || end - begin > 64 || !skg::readable(begin, (end - begin) * sizeof(GoalRecord))) return false;
    return true;
}

static std::string goal_history_line()
{
    void* ui;
    GoalRecord *b, *e;
    if (!goal_history(ui, b, e)) return "goal history: unreadable";
    std::string out = "goal history: " + std::to_string(e - b) + " win(s)";
    for (GoalRecord* r = b; r < e; ++r) {
        char line[96];
        snprintf(line, sizeof line, "\n  %s %08X", r->kind == 1 ? "conquered" : r->kind == 2 ? "allied" : "kind?",
                 r->tribe && game::object_alive(r->tribe) ? F<uint32_t>(r->tribe, 0x30) : 0u);
        out += line;
    }
    void* nm = game::noun_manager();
    void* player = nm ? F<void*>(nm, 0x74) : nullptr;
    if (player && skg::readable((uint8_t*)player + 0x10F0, 8)) {
        char line[64];
        snprintf(line, sizeof line, "\n  progress %.1f / %.1f", F<float>(player, 0x10F0), F<float>(player, 0x10F4));
        out += line;
    }
    return out;
}

// the top piece off every founder village's totem that has `count` pieces (the game redraws it on the reload)
static void drop_totem_piece(size_t count)
{
    for (size_t seat = 0; seat < founder_seats(); ++seat) {
        void* village = founder_village((int)seat);
        void* totem = village ? F<void*>(village, 0x19D0) : nullptr;
        if (!totem || !game::object_alive(totem) || !skg::readable((uint8_t*)totem + 0x11C, 0x1C)) continue;
        uintptr_t types = F<uintptr_t>(totem, 0x11C), end = F<uintptr_t>(totem, 0x120);
        uintptr_t colors = F<uintptr_t>(totem, 0x130), colors_end = F<uintptr_t>(totem, 0x134);
        if (end < types || (end - types) % 4 || (end - types) / 4 != count || count == 0 ||
            colors_end < colors || colors_end - colors != (end - types) * 3) continue;
        F<uintptr_t>(totem, 0x120) = end - 4;
        F<uintptr_t>(totem, 0x134) = colors_end - 12;
    }
}

// BUG-9320: the members of non-party villages near a founder village, away from their own village, walk home
// (DoAction 4 with the walk's point, as `coop.tribe order <id> 4`); the number sent
static unsigned regroup_withdraw()
{
    if (!a_DoAction || !a_SetValueVector3) return 0;
    std::vector<net::Vec3> founders_at;
    for (size_t s = 0; s < founder_seats(); ++s)
        if (void* f = founder_village((int)s)) founders_at.push_back(tribe_pos(f));
    unsigned sent = 0;
    for (void* t : all_tribes()) {
        if (g_order_roster.contains_faction(F<uint32_t>(t, 0x30))) continue;
        const net::Vec3 home = tribe_pos(t);
        for (void* c : members(t)) {
            if (!c || !game::object_alive(c) || game::health(c) <= 0) continue;
            const net::Vec3 at = game::position(c);
            if (net::dist(at, home) < 25.f) continue;
            bool near = false;
            for (const auto& f : founders_at) near = near || net::dist(at, f) < kRegroupReach;
            if (!near) continue;
            void* rec = thiscall<void*>(a_DoAction, c, 4, (void*)nullptr, (void*)nullptr);
            if (rec) thiscall<void>(a_SetValueVector3, (uint8_t*)rec + 0x39, (const float*)&home);
            ++sent;
        }
    }
    return sent;
}
// BUG-9320, 7Y A: at the regroup's start the founder villages' members away from their own village walk home (a wipe's
// checkpoint can keep a villager at the raiders' village)
static unsigned regroup_walk_home()
{
    if (!a_DoAction || !a_SetValueVector3) return 0;
    unsigned sent = 0;
    for (size_t s = 0; s < founder_seats(); ++s) {
        void* f = founder_village((int)s);
        if (!f) continue;
        const net::Vec3 home = tribe_pos(f);
        for (void* c : members(f)) {
            if (!c || !game::object_alive(c) || game::health(c) <= 0 || F<uint8_t>(c, 0xB5E)) continue;
            if (net::dist(game::position(c), home) < 25.f) continue;
            void* rec = thiscall<void*>(a_DoAction, c, 4, (void*)nullptr, (void*)nullptr);
            if (rec) thiscall<void>(a_SetValueVector3, (uint8_t*)rec + 0x39, (const float*)&home);
            ++sent;
        }
    }
    return sent;
}

// BUG-9320 diagnostics: every founder village's hut health, state (2: dead) and whether a down window runs
static std::string founder_huts_line()
{
    std::string huts;
    for (size_t s = 0; s < founder_seats(); ++s) {
        void* v = founder_village((int)s);
        void* hut = v ? F<void*>(v, 0x368) : nullptr;
        char b[112];
        if (hut && game::object_alive(hut))
            snprintf(b, sizeof b, " seat %u %.0f/%.0f state %d%s;", (unsigned)s, F<float>(hut, 0x158), F<float>(hut, 0x14C),
                     F<int>(hut, 0x120 + 0x34), g_founder_rescues[s].until ? " (down window)" : "");
        else
            snprintf(b, sizeof b, " seat %u no hut;", (unsigned)s);
        huts += b;
    }
    return huts;
}

static std::string party_wipe(int seat, const char* reason)
{
    void* ui;
    GoalRecord *b, *e;
    std::string lost;
    if (goal_history(ui, b, e) && e > b) {
        GoalRecord last = e[-1];
        F<GoalRecord*>(ui, 0x44) = e - 1; // the newest win leaves the history
        void* nm = game::noun_manager();
        void* player = nm ? F<void*>(nm, 0x74) : nullptr;
        if (player && skg::readable((uint8_t*)player + 0x10F0, 4)) {
            const float before = F<float>(player, 0x10F0);
            F<float>(player, 0x10F0) = std::max(0.f, before - 1.f);
            progress_debt::step_lost(before); // decision 1U: the lost step shows red on the bar until it is won back
        }
        drop_totem_piece((size_t)(e - b));
        void* village = last.tribe && game::object_alive(last.tribe) ? last.tribe : nullptr;
        std::string name = "a village";
        if (village) {
            const uint32_t faction = F<uint32_t>(village, 0x30);
            char id[16];
            snprintf(id, sizeof id, "%08X", faction);
            name = id;
            void* manager = relationship_manager();
            uintptr_t calculate = H->sym("Simulator::cRelationshipManager::CalculateRelationship");
            uintptr_t apply = H->sym("Simulator::cRelationshipManager::ApplyRelationship");
            if (last.kind == 2 && manager && calculate && apply)
                for (size_t s = 0; s < founder_seats(); ++s) {
                    void* founder = founder_village((int)s);
                    if (!founder) continue;
                    const uint32_t f = F<uint32_t>(founder, 0x30);
                    const float now_rel = thiscall<float>(calculate, manager, faction, f, 0);
                    if (std::isfinite(now_rel) && now_rel > kRivalRelation)
                        (void)thiscall<float>(apply, manager, faction, f, 0x0530CF07u, kRivalRelation - now_rel);
                }
        }
        lost = last.kind == 2 ? "its newest ally (" + name + ") is a rival again, a totem piece and a step of progress are lost"
                              : "its newest conquest no longer counts: a totem piece and a step of progress are lost";
    } else {
        int villages = 0;
        for (size_t s = 0; s < founder_seats(); ++s) {
            void* v = founder_village((int)s);
            double food = 0;
            if (!v || player_of_seat((int)s) >= 0xFE || !shared::tribe_food(v, food) || !(food > 0)) continue;
            const double cost = std::ceil(food * 0.10);
            shared::mirror_village_food(v, std::max(0.0, food - cost));
            share_moved(v, -cost);
            ++villages;
        }
        lost = "no win to lose yet: every village lost 10% of its food";
    }
    ++g_party_wipes;
    if (g_wipe_regroup) { // BUG-9320: the regroup starts when the wipe's reloaded world settles
        g_regroup_pending = true;
        g_regroup_epoch = g_campaign_epoch;
        g_regroup_asked = H->time_seconds();
    }
    const uint8_t player = player_of_seat(seat);
    const std::string who = player < 0xFE ? C.sess->name_of(player) + "'s village" : "A party village";
    g_last_wipe = who + " was wiped out: " + lost + ".";
    H->log(M, SK_INFO, "tribe: party wipe, seat %d: %s (BUG-9155)", seat, g_last_wipe.c_str());
    H->log(M, SK_INFO, "tribe: party wipe reason (seat %d): %s; huts:%s (BUG-9320)", seat, reason,
           founder_huts_line().c_str()); // BUG-9320: why, and every founder hut at that moment
    return g_last_wipe;
}

static void founder_rescue_tick(double now)
{
    if (g_wipe_refresh_until && now >= g_wipe_refresh_next) {
        if (now > g_wipe_refresh_until) {
            g_wipe_refresh_until = 0;
            H->log(M, SK_WARN, "tribe: party wipe refresh gave up after 60 s (BUG-9155)");
            if (C.notice) C.notice("The party wipe could not refresh the world: partners see the old totem until the next load.");
        } else
            wipe_refresh(now);
    }
    for (size_t seat = 0; seat < g_founder_rescues.size(); ++seat) {
        auto& rescue = g_founder_rescues[seat];
        if (!rescue.until) continue;
        if (seat == 0 && !rescue.gave_up && (give_up::held(H, now) || g_give_up_now)) rescue.gave_up = true; // BUG-9118: the host's founder
        if (rescue.gave_up) rescue.until = std::min(rescue.until, now);
        auto found = g_hm_by_id.find(rescue.member);
        void* t = founder_village((int)seat);
        if (!t || F<uint32_t>(t, 0x30) != rescue.faction || found == g_hm_by_id.end()) { rescue = {}; continue; }
        void* body = found->second;
        auto people = members(t);
        if (std::find(people.begin(), people.end(), body) == people.end() || F<uint8_t>(body, 0xB5E)) { rescue = {}; continue; }
        if (!intact_village(t)) {
            rescue = {};
            skg::Vector3 direction{};
            o_CitizenTD((uint8_t*)body + 0x5A8, 1e6f, 0xFFFFFFFFu, 0, &direction, nullptr);
            continue;
        }
        game::set_health(body, 1);
        game::stop(body);
        if (rescue.hut_down) for (void* person : people) game::stop(person);
        if (net::dist(game::position(body), rescue.anchor) > 0.4f)
            game::teleport(body, rescue.anchor, game::orientation(body));
        bool partner_near = false; // a living member of another founder village (BUG-9135: any; the other one of two before)
        for (int other = 0; other < (int)founder_seats(); ++other)
            if (void* partner = other != (int)seat ? founder_village(other) : nullptr)
                for (void* c : members(partner))
                    if (living(c) && net::dist(game::position(c), rescue.anchor) <= 15) partner_near = true;
        if (!partner_near) rescue.near_since = -1;
        else if (rescue.near_since < 0) rescue.near_since = now;
        bool revived = !rescue.gave_up && partner_near && rescue.near_since + downed::revive_hold(1.5) <= std::min(now, rescue.until);
        if (!revived && now < rescue.until) continue;
        bool wiped = false; // BUG-9155: the party pays instead of a capture
        if (!revived && g_party_wipe) {
            const std::string why = std::string(rescue.gave_up ? "its player gave up" : "no partner revived it in time") +
                (rescue.hut_down ? " (the village was down: its hut fell to " : " (its last villager fell to ") +
                attacker_label(rescue.attacker_faction, t) + ")";
            if (C.notice) C.notice(party_wipe((int)seat, why.c_str()));
            wiped = true;
        }
        if (!revived && !wiped && queue_founder_capture((int)seat, rescue.attacker_faction)) continue;
        double cost = 0;
        if (!revived) {
            double food = 0;
            if (!wiped && shared::tribe_food(t, food) && std::isfinite(food) && food > 0) {
                cost = std::min(food, std::ceil(food * 0.10));
                shared::mirror_village_food(t, food - cost);
            }
            net::Vec3 at = tribe_pos(t);
            if (void* mat = F<void*>(t, 0x260); mat && game::object_alive(mat)) game::object_position(mat, at);
            game::teleport(body, at, game::orientation(body));
        }
        game::set_health(body, std::max(1.f, game::max_health(body) * 0.4f));
        bool refresh_hut = rescue.hut_down;
        if (refresh_hut) { // BUG-9320: after a wipe the hut is whole (the native defeat's reload), else 40 %
            void* hut = F<void*>(t, 0x368);
            F<float>(hut, 0x158) = std::max(1.f, F<float>(hut, 0x14C) * (wiped && g_wipe_regroup ? 1.f : 0.4f));
        }
        rescue.until = 0;
        rescue.grace_until = now + 2;
        if (C.notice && !wiped) C.notice(revived ? "Your partner revived the last villager." :
            "The last villager respawned at its village. Food setback " + std::to_string((int)cost) + ".");
        if (wiped) { // BUG-9155: the reload redraws the totem and the bar on every game (again later if busy now)
            wipe_refresh(now);
            refresh_hut = false;
        }
        if (refresh_hut) {
            std::string error;
            if (!world::checkpoint_reload(error) && C.notice) C.notice("Village recovered; world refresh failed: " + error);
        }
    }
}

float revive_seconds(void* c)
{
    double now = H->time_seconds();
    uint16_t id = id_of(c);
    if (!id) return 0;
    if (is_host()) {
        for (const auto& rescue : g_founder_rescues)
            if (rescue.member == id && rescue.until > 0) return (float)std::max(0.1, rescue.until - now);
    } else {
        for (const auto& rescue : g_remote_rescues)
            if (rescue.first == id && rescue.second > now) return (float)(rescue.second - now);
    }
    return 0;
}

float revive_total() { return (float)down_time(); }

float revive_progress(void* c)
{
    const uint16_t id = id_of(c);
    if (!id || !is_host()) return 0.f; // the host decides (near_since); the guests see the time only
    const double now = H->time_seconds();
    for (const auto& rescue : g_founder_rescues)
        if (rescue.member == id && rescue.until > 0 && rescue.near_since >= 0)
            return (float)std::clamp((now - rescue.near_since) / downed::revive_hold(1.5), 0.0, 1.0);
    return 0.f;
}

bool rescue_pending()
{
    if (!active()) return false;
    if (is_host()) {
        for (const auto& rescue : g_founder_rescues) if (rescue.until > 0) return true;
    } else {
        for (const auto& rescue : g_remote_rescues) if (rescue.second > H->time_seconds()) return true;
    }
    return false;
}

// Shared native reconstruction operation. The explicit host probe below is
// retained for regression fixtures; normal requests come from a living helper.
static std::string g_home_probe_result;
static std::string g_home_probe_world;
static bool g_home_probe_pending;
static bool g_refound_campaign = true;
COOP_FIX("tribe.refound_campaign", "BUG-9030", g_refound_campaign,
         "tribe: preserve earned totem history and level when rebuilding a founder");

static bool restore_founder_campaign(void* old, void* replacement)
{
    uintptr_t level = H->sym("SporeCoop::Community_SetLevel");
    uintptr_t create = H->sym("SporeCoop::Tribe_CreateTotem");
    uintptr_t append = H->sym("SporeCoop::Totem_AddSegment");
    uintptr_t hut_model = H->sym("SporeCoop::Tribe_UpdateHutModel");
    int earned_level = F<int>(old, 0x38);
    if (!level || !create || !append || !hut_model || earned_level < 0 || earned_level > 4) return false;
    void* prior = F<void*>(old, 0x19D0);
    if (prior) {
        if (!game::object_alive(prior)) return false;
        uintptr_t types = F<uintptr_t>(prior, 0x11C), end = F<uintptr_t>(prior, 0x120);
        uintptr_t colors = F<uintptr_t>(prior, 0x130), colors_end = F<uintptr_t>(prior, 0x134);
        if (end < types || end - types > 256 || (end - types) % 4 ||
            colors_end < colors || colors_end - colors != (end - types) * 3) return false;
        size_t count = (end - types) / 4;
        if (count && (IsBadReadPtr((void*)types, count * 4) || IsBadReadPtr((void*)colors, count * 12))) return false;
        for (size_t i = 0; i < count; ++i) {
            if (((int*)types)[i] < 0 || ((int*)types)[i] > 1) return false;
            for (int k = 0; k < 3; ++k) if (!std::isfinite(((float*)colors)[i * 3 + k])) return false;
        }
        if (F<void*>(replacement, 0x19D0) || !thiscall<bool>(create, replacement)) return false;
        void* totem = F<void*>(replacement, 0x19D0);
        if (!totem || !game::object_alive(totem)) return false;
        F<int>(totem, 0x144) = F<int>(prior, 0x144);
        for (size_t i = 0; i < count; ++i)
            thiscall<void>(append, totem, ((int*)types)[i], (const float*)(colors + i * 12));
    }
    thiscall<void>(level, replacement, earned_level);
    return true;
}

// `defeated_seat`: the founder seat rebuilt (0 the host's), `helper_seat`: the seat whose village helps (-1: the other
// one of two founders, as before). BUG-9135: any partner seat for both.
static std::string rebuild_founder(uint32_t conqueror_id, int defeated_seat = 0, int helper_seat = -1, const net::Vec3* chosen = nullptr)
{
    if (!active() || !is_host() || (g_multi_founders ? C.sess->players().size() < 2 : C.sess->players().size() != 2) ||
        rescue_pending() || !g_refound_ready)
        return "Requires a two-player Tribal campaign with no pending rescue.";
    if (world::save_busy() || world::load_queued()) return "Wait for the current save or load to finish.";
    founders::Roster roster;
    void* home = player_tribe();
    if (!home || !founders::read(world::current_game_key(), roster) ||
        F<uint32_t>(home, 0x30) != roster.home().faction)
        return "The original host founder is not loaded.";
    const int seats = g_multi_founders ? (int)roster.seats() : 2;
    if (helper_seat < 0) helper_seat = defeated_seat == 0 ? 1 : 0;
    if (defeated_seat < 0 || defeated_seat >= seats || helper_seat >= seats || helper_seat == defeated_seat)
        return "Requires an enemy conqueror and an intact surviving partner village.";
    const bool defeated_guest = defeated_seat != 0;
    void* conqueror = nullptr;
    void* survivor = nullptr;
    auto tribes = all_tribes();
    for (void* t : tribes) {
        if (F<uint32_t>(t, 0x30) == conqueror_id) conqueror = t;
        if (F<uint32_t>(t, 0x30) == roster.entries[helper_seat].faction) survivor = t;
    }
    if (defeated_guest) {
        home = nullptr;
        for (void* t : tribes) if (F<uint32_t>(t, 0x30) == roster.entries[defeated_seat].faction) home = t;
        if (!home) return "The defeated guest founder is not loaded.";
    }
    uint32_t founder_faction = roster.entries[defeated_seat].faction;
    if (!conqueror || !survivor || conqueror == home || conqueror == survivor || !intact_village(survivor))
        return "Requires an enemy conqueror and an intact surviving partner village.";
    auto old_people = members(home);
    for (void* c : old_people) if (game::health(c) > 0 && !F<uint8_t>(c, 0xB5E))
        return "Your partner still has a living villager and does not need a new village.";
    auto helpers = members(survivor);
    if (std::none_of(helpers.begin(), helpers.end(), living)) return "No surviving partner member.";
    void* hut = F<void*>(home, 0x368);
    void* mat = F<void*>(home, 0x260);
    void* species = F<void*>(home, 0x18CC);
    if (!hut || !mat || !species || !game::object_alive(hut) || !game::object_alive(mat))
        return "The native host buildings or species are missing.";
    uintptr_t selective = H->sym("SporeCoop::Tribe_RemoveSelectable");
    uintptr_t defeat = H->sym("SporeCoop::Tribe_SetDefeated");
    uintptr_t assign = H->sym("SporeCoop::IntrusivePtr_Assign");
    uintptr_t owner = H->sym("SporeCoop::GameData_SetOwner2");
    uintptr_t destroy = H->sym("Simulator::cGameNounManager::DestroyInstance");
    uintptr_t set_player = H->sym("Simulator::cGameNounManager::SetPlayerTribe");
    void* manager = game::noun_manager();
    if (!selective || !defeat || !assign || !owner || !destroy || !set_player || !manager || !a_SpawnNpcTribe)
        return "The native replacement methods are unavailable.";
    net::Vec3 c = tribe_pos(survivor), tangent{c.z, 0, -c.x};
    float radius = drive::speed(c), length = drive::speed(tangent);
    if (radius < 1 || length < 1) return "No valid test-site direction.";
    net::Vec3 q{c.x + tangent.x * 120 / length, c.y, c.z + tangent.z * 120 / length};
    float qr = drive::speed(q);
    skg::Vector3 pos{q.x * radius / qr, q.y * radius / qr, q.z * radius / qr};
    if (chosen) {
        if (!std::isfinite(chosen->x) || !std::isfinite(chosen->y) || !std::isfinite(chosen->z) ||
            std::abs(drive::speed(*chosen) - radius) > 30) return "The rebuilding site is not on this planet.";
        pos = {chosen->x, chosen->y, chosen->z};
    }
    for (void* t : tribes)
        if (net::dist(tribe_pos(t), {pos.x, pos.y, pos.z}) < 60)
            return "The host replacement test site is occupied.";
    // Prepare the new tribe before modifying the defeated settlement. A null
    // factory result must leave the native player and captured-site candidates
    // untouched. The outside-frame operation does not expose duplicate factions
    // to a simulation tick.
    g_refound_faction = founder_faction;
    void* replacement = skg::cdecl_call<void*>(a_SpawnNpcTribe, &pos, 0, 3, 15, 0, species);
    g_refound_faction = 0;
    if (!replacement) return "Native replacement failed; the original settlement was retained.";
    auto new_people = members(replacement);
    if (F<uint32_t>(replacement, 0x30) != founder_faction || new_people.size() != 3 ||
        !intact_village(replacement) || std::any_of(new_people.begin(), new_people.end(), [](void* person) {
            return !living(person);
        })) {
        thiscall<void>(destroy, manager, replacement);
        return "Native replacement was incomplete; the original settlement was retained.";
    }
    // Reconstruct scalar campaign history through the native factory and segment
    // method. The old totem remains alive until replacement preparation succeeds.
    if (g_refound_campaign && !restore_founder_campaign(home, replacement)) {
        thiscall<void>(destroy, manager, replacement);
        return "Campaign history could not be restored; the original settlement was retained.";
    }
    vcall<int>(home, 0); vcall<int>(hut, 0); vcall<int>(mat, 0);
    for (void* body : old_people) {
        vcall<int>(body, 0);
        vcall<void>(home, 0x9C / 4, body, 1);
        thiscall<void>(selective, home, body);
        vcall<int>(body, 1);
    }
    thiscall<void>(defeat, home, true);
    vcall<void>(hut, 0x54 / 4, conqueror);
    vcall<void>(mat, 0x54 / 4, conqueror);
    if (F<void*>(hut, 0x2C) == home) thiscall<void>(owner, hut, conqueror);
    // Keep the native player getter valid during the synchronous replacement.
    // The old primary references must be detached before DestroyInstance,
    // which otherwise retires the captured buildings too (BUG-9017).
    if (!defeated_guest) thiscall<void>(set_player, manager, survivor);
    for (unsigned count = 0; count < 32; ++count) {
        void** begin = F<void**>(home, 0x36C);
        if (begin == F<void**>(home, 0x370)) break;
        vcall<void>(home, 0xB8 / 4, *begin);
    }
    thiscall<void>(assign, (uint8_t*)home + 0x368, nullptr);
    thiscall<void>(assign, (uint8_t*)home + 0x260, nullptr);
    thiscall<void>(destroy, manager, home);
    if (!defeated_guest) thiscall<void>(set_player, manager, replacement);
    if (g_refound_campaign)
        thiscall<void>(H->sym("SporeCoop::Tribe_UpdateHutModel"), replacement);
    vcall<int>(mat, 1); vcall<int>(hut, 1); vcall<int>(home, 1);
    char result[140];
    snprintf(result, sizeof result, "%s replacement %08X faction %08X: %u members, native player=%d",
             defeated_guest ? "Guest" : "Host", F<uint32_t>(replacement, 0x24), F<uint32_t>(replacement, 0x30),
             (unsigned)members(replacement).size(), player_tribe() == replacement);
    return result;
}

static bool g_rebuild_pending;
static std::string g_rebuild_world;
// the founder village of a seat other than `helper` that an enemy captured (its hut owned by another tribe), -1: none
static int captured_founder_seat(int helper)
{
    for (int seat = 0; seat < (int)founder_seats(); ++seat) {
        if (seat == helper) continue;
        void* defeated = nullptr;
        for (void* t : all_tribes()) if (F<uint32_t>(t, 0x30) == g_order_roster.entries[seat].faction) defeated = t;
        void* hut = defeated ? F<void*>(defeated, 0x368) : nullptr;
        if (hut && game::object_alive(hut) && F<void*>(hut, 0x230) != defeated) return seat;
    }
    return -1;
}

static bool queue_partner_rebuild(uint8_t from, uint16_t member, int action)
{
    if (!active() || !is_host() || !village_orders() || g_rebuild_pending || !member || !net::is_player(*C.sess, from) ||
        (g_multi_founders ? C.sess->players().size() < 2 : C.sess->players().size() != 2)) return false;
    auto found = g_hm_by_id.find(member);
    if (found == g_hm_by_id.end() || owner_of(found->second) != from || !living(found->second)) return false;
    // BUG-9135: the helper's seat and the seat rebuilt (the action word's seat, else the captured one; the other one of
    // two founders before)
    int target = from == 0 ? 1 : 0;
    if (g_multi_founders) {
        const int helper = seat_of_player(from);
        int asked = -1;
        if (helper < 0 || !tribe_seats::action_seat(action, asked)) return false;
        target = asked >= 0 ? asked : captured_founder_seat(helper);
        if (target < 0) target = helper == 0 ? 1 : 0; // nothing captured: the lambda says so as before
        if (target == helper || target >= (int)founder_seats()) return false;
    }
    g_rebuild_world = world::current_game_key();
    if (g_rebuild_world.empty()) return false;
    g_rebuild_pending = true;
    H->run_outside_frame([](void* data) {
        g_rebuild_pending = false;
        uint8_t from = (uint8_t)((uintptr_t)data >> 16);
        uint16_t member = (uint16_t)(uintptr_t)data;
        const int target = (int)(((uintptr_t)data >> 24) & 0xFF);
        if (!active() || !is_host() || g_rebuild_world != world::current_game_key()) return;
        auto found = g_hm_by_id.find(member);
        if (found == g_hm_by_id.end() || owner_of(found->second) != from || !living(found->second)) return;
        const int helper = g_multi_founders ? seat_of_player(from) : (target == 0 ? 1 : 0);
        if (helper < 0 || helper == target || target >= (int)founder_seats()) return;
        uint32_t faction = g_order_roster.entries[target].faction;
        void* defeated = nullptr;
        for (void* t : all_tribes()) if (F<uint32_t>(t, 0x30) == faction) defeated = t;
        void* hut = defeated ? F<void*>(defeated, 0x368) : nullptr;
        if (!hut || !game::object_alive(hut) || F<void*>(hut, 0x230) == defeated) {
            if (C.notice) C.notice("Your partner has no captured village to rebuild.");
            return;
        }
        net::Vec3 site = game::position(found->second);
        struct SiteCheck { net::Vec3 site; bool occupied = false; } check{site};
        game::for_each_object([](void* object, uint32_t noun, void* data) {
            auto& check = *static_cast<SiteCheck*>(data);
            net::Vec3 position;
            if (noun == 0x1E4DAAE && game::object_alive(object) && game::object_position(object, position) &&
                net::dist(position, check.site) < 60) check.occupied = true;
            return true;
        }, &check);
        if (check.occupied) {
            if (C.notice) C.notice("Move the selected helper at least 60 metres from existing village huts, then rebuild.");
            return;
        }
        auto result = rebuild_founder(F<uint32_t>(hut, 0x30), target, helper, &site);
        if (!result.starts_with("Host replacement ") && !result.starts_with("Guest replacement ")) {
            if (C.notice) C.notice(result);
            return;
        }
        std::string error;
        if (C.notice) C.notice(world::checkpoint_reload(error) ?
            "Your partner's original species has a new village. Saving and refreshing both worlds." :
            "Village rebuilt, but the world refresh failed: " + error);
    }, (void*)(((uintptr_t)target << 24) | ((uintptr_t)from << 16) | member));
    return true;
}

static bool g_capture_pending;
static std::string g_capture_world;
// `seat`: the founder seat whose village is captured (BUG-9135; the host's or the guest's before)
static bool queue_founder_capture(int seat, uint32_t attacker)
{
    if (g_capture_pending) return true;
    if (!attacker || g_order_roster.contains_faction(attacker))
        return false;
    bool enemy = false;
    for (void* t : all_tribes())
        if (F<uint32_t>(t, 0x30) == attacker && intact_village(t)) enemy = true;
    if (!enemy) return false; // Wildlife or an unavailable conqueror uses food-loss respawn.
    if (!H->sym("SporeCoop::Tribe_SetDefeated") || !H->sym("SporeCoop::GameData_SetOwner2")) return false;
    if (seat < 0 || seat >= (int)g_founder_rescues.size()) return false;
    void* victim_tribe = founder_village(seat);
    void* mat = victim_tribe ? F<void*>(victim_tribe, 0x260) : nullptr;
    if (!mat || !game::object_alive(mat)) return false;
    if (world::save_busy() || world::load_queued()) return true;
    g_capture_world = world::current_game_key();
    if (g_capture_world.empty()) return false;
    g_capture_pending = true;
    H->run_outside_frame([](void* value) {
        const int seat = (int)(uintptr_t)value;
        g_capture_pending = false;
        if (!active() || !is_host() || g_capture_world != world::current_game_key()) return;
        auto& rescue = g_founder_rescues[seat];
        void* tribe = founder_village(seat);
        void* conqueror = nullptr;
        for (void* t : all_tribes())
            if (F<uint32_t>(t, 0x30) == rescue.attacker_faction && intact_village(t)) conqueror = t;
        auto found = g_hm_by_id.find(rescue.member);
        uintptr_t defeat = H->sym("SporeCoop::Tribe_SetDefeated");
        uintptr_t owner = H->sym("SporeCoop::GameData_SetOwner2");
        if (!rescue.until || !tribe || !conqueror || !intact_village(tribe) ||
            found == g_hm_by_id.end() || !defeat || !owner) return;
        void* body = found->second;
        auto population = members(tribe);
        if (std::find(population.begin(), population.end(), body) == population.end()) return;
        for (void* person : population) if (person != body && living(person)) return;
        void* hut = F<void*>(tribe, 0x368);
        void* mat = F<void*>(tribe, 0x260);
        if (!mat || !game::object_alive(mat)) return;
        // Keep the original native tribe and its primary references while it
        // waits for a helper. This captured state survives native save/load.
        thiscall<void>(defeat, tribe, true);
        vcall<void>(hut, 0x54 / 4, conqueror);
        vcall<void>(mat, 0x54 / 4, conqueror);
        if (F<void*>(hut, 0x2C) == tribe) thiscall<void>(owner, hut, conqueror);
        uint32_t attacker = rescue.attacker_faction;
        bool village_down = rescue.hut_down;
        if (village_down) F<float>(hut, 0x158) = std::max(1.f, F<float>(hut, 0x14C) * 0.4f);
        rescue = {};
        skg::Vector3 direction{};
        auto casualties = village_down ? population : std::vector<void*>{body};
        for (void* person : casualties) vcall<int>(person, 0);
        for (void* person : casualties) {
            if (game::health(person) > 0 && !F<uint8_t>(person, 0xB5E))
                o_CitizenTD((uint8_t*)person + 0x5A8, 1e6f, attacker, 0, &direction, nullptr);
            vcall<int>(person, 1);
        }
        std::string error;
        if (!world::checkpoint_reload(error)) {
            if (C.notice) C.notice("Village captured; world refresh failed: " + error);
        } else if (C.notice) C.notice("Village captured. Your partner can help rebuild your original species at a new site.");
    }, (void*)(uintptr_t)seat);
    return true;
}

static void bonus_food(int n)
{
    void* pt = player_tribe();
    if (!pt || !a_AddFood)
        return;
    thiscall<void>(a_AddFood, pt, n);
    if (a_FoodFx)
        game::tribe_food_visuals(pt, (float)n); // BUG-0585: not without the tribe's food mat
}

// heal tick 0xDB9B20 (cdecl: arg1 healer, *arg6 patient): a full heal of a partner's member
// BUG-0745: the patient's maximum is cCombatant::GetMaxHitPoints (game::max_health); the field +0x5D4
// (combatant +0x2C) holds 1.0, so the bonus never fired. `coop.fix tribe.heal_max off`: that field (tests)
static bool g_fix_heal_max = true;
COOP_FIX("tribe.heal_max", "BUG-0745", g_fix_heal_max, "tribe: the healer bonus compares the patient's health with its real maximum");
using HealTick_t = bool(SK_CDECL*)(void*, void*, void*, void*, void*, void**, void*, float, void*, void*, void*, void*);
static HealTick_t o_HealTick;
static bool SK_CDECL h_HealTick(void* healer, void* a2, void* a3, void* a4, void* a5, void** target, void* a7, float a8,
                                void* a9, void* a10, void* a11, void* a12)
{
    void* pat = nullptr;
    float hp0 = 0, mx = 0;
    if (is_host() && active() && target && a_PatientOf) {
        pat = skg::cdecl_call<void*>(a_PatientOf, *target);
        if (pat) {
            hp0 = F<float>(pat, 0x5E0);
            mx = g_fix_heal_max ? game::max_health(pat) : F<float>(pat, 0x5D4);
        }
    }
    bool r = o_HealTick(healer, a2, a3, a4, a5, target, a7, a8, a9, a10, a11, a12);
    if (pat && mx > 0 && hp0 < mx && F<float>(pat, 0x5E0) >= mx) {
        uint8_t ho = owner_of(healer), po = owner_of(pat);
        if (ho < 0xFE && po < 0xFE && ho != po) {
            bonus_food(5);
            if (g_heals++ % 4 == 0 && C.notice)
                C.notice(C.sess->name_of(ho) + " healed " + C.sess->name_of(po) + "'s tribe member: +5 food");
        }
    }
    return r;
}

// duet: performances (BT node 0xB46E8803) of both players for the same tribe
// BUG-0748 (the duet's test): `coop.fix tribe.duet off` leaves the performances to the game alone (the test's twin)
static bool g_duet_fix = true;
COOP_FIX("tribe.duet", "BUG-0748", g_duet_fix, "tribe: performances of two players' members for the same village fill its social mini-game faster (the duet)");
struct Performer {
    uint16_t id;
    uint8_t owner;
    void* target;
    void* ui;
    int state;
};
static std::vector<Performer> performers()
{
    std::vector<Performer> v;
    void* pt = player_tribe();
    if (!pt || !a_SessionGet)
        return v;
    for (void* c : members(pt)) {
        uint8_t o = owner_of(c);
        uint8_t* ai = o < 0xFE ? F<uint8_t*>(c, 0xB4C) : nullptr;
        if (!ai || IsBadReadPtr(ai, 0x604) || F<uint32_t>(ai, 0x1D8) != 0xB46E8803u)
            continue;
        uint8_t* blk = F<uint8_t*>(ai, 0x600);
        if (!blk || IsBadReadPtr(blk, 0x1AC))
            continue;
        uint8_t* ss = skg::cdecl_call<uint8_t*>(a_SessionGet, F<int>(blk, 0x1A8));
        if (!ss || IsBadReadPtr(ss, 0xF0))
            continue;
        auto h = g_hm.find(c);
        v.push_back({h == g_hm.end() ? (uint16_t)0 : h->second.id, o, F<void*>(ss, 0xC), F<void*>(ss, 0xE8), F<int>(ss, 4)});
    }
    return v;
}
static void duet_tick(double now)
{
    if (!g_duet_fix || now - g_last_duet < 0.5 || !a_SessionGet || !settings::on(settings::kTribeDuet)) // F3: tribe.duet
        return;
    g_last_duet = now;
    void* pt = player_tribe();
    if (!pt)
        return;
    std::unordered_map<void*, std::unordered_set<uint8_t>> perf; // target tribe -> owners
    std::unordered_map<void*, void*> ui_of;
    for (void* c : members(pt)) {
        uint8_t o = owner_of(c);
        uint8_t* ai = o < 0xFE ? F<uint8_t*>(c, 0xB4C) : nullptr;
        if (!ai || IsBadReadPtr(ai, 0x604) || F<uint32_t>(ai, 0x1D8) != 0xB46E8803u)
            continue;
        uint8_t* blk = F<uint8_t*>(ai, 0x600);
        if (!blk || IsBadReadPtr(blk, 0x1AC))
            continue;
        uint8_t* ss = skg::cdecl_call<uint8_t*>(a_SessionGet, F<int>(blk, 0x1A8));
        if (!ss || IsBadReadPtr(ss, 0xF0))
            continue;
        void* target = F<void*>(ss, 0xC);
        if (!target)
            continue;
        perf[target].insert(o);
        ui_of[target] = F<void*>(ss, 0xE8);
    }
    for (auto& [target, owners] : perf) {
        if (owners.size() < 2)
            continue;
        void* ui = ui_of[target];
        if (ui && !IsBadReadPtr(ui, 0x6C)) {
            float& p = F<float>(ui, 0x68);
            if (p < 0.97f)
                p = std::min(0.97f, p + 0.04f); // +8% a second on top of the performance
            g_duet_ticks++;
        }
        if (now - g_duet_told > 60 && C.notice) {
            g_duet_told = now;
            C.notice("duet: friendship grows faster");
        }
    }
}

// a herd of ours for epics: the epic archetype, no nest, not the avatar's, target size 0 (the
// game's own herds have a target size). prof: of this species (null: any). Checked in the object list.
static bool is_epic_herd_of_ours(void* o)
{
    return game::object_alive(o) && skg::readable(o, 0x21C) && F<uint32_t>(o, 0x88) == kEpicArchetype &&
           !game::herd_nest(o) && !F<uint8_t>(o, 0x84) && F<int32_t>(o, 0xF4) == 0;
}

static void* epic_herd_find(void* prof)
{
    struct Q {
        void* prof;
        void* found = nullptr;
    } q{prof};
    game::for_each_object(
        [](void* o, uint32_t noun, void* u) {
            auto* q = (Q*)u;
            if (noun != game::kHerdNoun || !is_epic_herd_of_ours(o) || (q->prof && game::herd_species(o) != q->prof))
                return true;
            q->found = o;
            return false;
        },
        &q);
    return q.found;
}

static bool herd_listed(void* h)
{
    struct Q {
        void* want;
        bool found = false;
    } q{h};
    if (!h)
        return false;
    game::for_each_object(
        [](void* o, uint32_t noun, void* u) {
            auto* q = (Q*)u;
            if (o == q->want && noun == game::kHerdNoun)
                q->found = true;
            return !q->found;
        },
        &q);
    return q.found;
}

// the epic is gone (killed, removed before a save, the session ended): its herd spawns nothing.
// Target size 0 holds; the game enables the herd again after its member died (lane 7: disabled at
// the kill, enabled again within seconds; a disable later stayed), so `enabled` is best effort.
static void epic_herd_release()
{
    if (g_fix_epic_herd && g_epic_herd && herd_listed(g_epic_herd))
        game::herd_quiet(g_epic_herd);
    g_epic_herd = nullptr;
}

// epic: a giant of a species on the planet comes to the village (host)
// BUG-0515 (players: "giants only deal 8 damage"): the co-op epic's herd was made by CreateHerd with the
// epic archetype and nothing else: its mDamageMultiplier (+0x158) stayed 1.0, while the game's own epic herd
// of the planet has 15.0 (lab, the 'tribe' fixture's epic, archetype 0xEC4C89F8): the co-op epic hit members
// for 1.5-8 (a normal animal's blows). The herd gets the game's epic herd's multiplier (15 when the planet has
// no epic of its own). `coop.fix tribe.epic_tuning off`: x1 as before.
// BUG-0563: the co-op epic took the species of the animal nearest the village: after the live Creature -> Tribe
// change that was the guest's own creature (its puppet of the Creature stage, species of the guest's creation, near
// the host's village where the guest stood): the host fought the guest's creature as an epic monster. The epic's
// species is never a puppet's, a proxy's or a player's creature. `coop.fix tribe.epic_species off`: the nearest
// animal (0.7.6).
static bool g_fix_epic_species = true;
COOP_FIX("tribe.epic_species", "BUG-0563", g_fix_epic_species, "tribe: the co-op epic is never a player's creature (nor a puppet of one)");
static uint32_t g_epic_skipped;
static bool g_fix_epic_tuning = true;
COOP_FIX("tribe.epic_tuning", "BUG-0515", g_fix_epic_tuning, "tribe: the co-op epic hits as hard as the game's own epics (its herd's damage multiplier)");
constexpr float kEpicDamageMult = 15.f;
static float game_epic_damage_mult()
{
    struct U {
        float m = 0;
    } u;
    game::for_each_object(
        [](void* o, uint32_t noun, void* up) {
            auto* u = (U*)up;
            if (noun != 0x18EB45E || o == g_epic || !game::object_alive(o) || !is_epic_animal(o))
                return true;
            void* h = game::herd_of(o);
            if (h && skg::readable(h, 0x21C) && !is_epic_herd_of_ours(h) && F<float>(h, 0x158) > 1.f && F<float>(h, 0x158) < 100.f) {
                u->m = F<float>(h, 0x158);
                return false;
            }
            return true;
        },
        &u);
    return u.m > 1.f ? u.m : kEpicDamageMult;
}

static bool spawn_epic()
{
    void* pt = player_tribe();
    if (!pt || !a_CreateHerd || !a_HerdEnable || !a_CreatureCreate || g_epic)
        return false;
    net::Vec3 tp = tribe_pos(pt);
    // a species already on the planet (the guests have its model): the nearest animal
    void* prof = nullptr;
    struct Pick {
        net::Vec3 tp;
        void* prof = nullptr;
        float bd = 1e9f;
        std::vector<void*> players; // BUG-0563: the players' own species (their creatures of the Creature stage)
        uint32_t skipped = 0;
    } pick{tp};
    if (g_fix_epic_species)
        for (auto& pl : C.sess->players())
            if (void* sp = creations::player_species(pl.id))
                pick.players.push_back(sp);
    game::for_each_object(
        [](void* a, uint32_t noun, void* u) {
            auto* pk = (Pick*)u;
            if (noun != 0x18EB45E || !game::object_alive(a))
                return true;
            if (g_fix_epic_species && (game::is_puppet(a) || npc::is_proxy(a) ||
                                       std::find(pk->players.begin(), pk->players.end(), game::species_profile(a)) != pk->players.end())) {
                pk->skipped++; // a puppet / proxy of ours, or a player's species: never the epic (BUG-0563)
                return true;
            }
            float d = net::dist(game::position(a), pk->tp);
            if (d < pk->bd && game::species_profile(a)) {
                pk->bd = d;
                pk->prof = game::species_profile(a);
            }
            return true;
        },
        &pick);
    prof = pick.prof;
    if (!prof)
        return false;
    g_epic_skipped += pick.skipped;
    float len = std::sqrt(tp.x * tp.x + tp.y * tp.y + tp.z * tp.z);
    // 60 m from the village, along a tangent of the planet
    net::Vec3 up = len > 1 ? net::Vec3{tp.x / len, tp.y / len, tp.z / len} : net::Vec3{0, 0, 1};
    net::Vec3 side = std::fabs(up.z) < 0.9f ? net::Vec3{up.y, -up.x, 0} : net::Vec3{0, up.z, -up.y};
    float sl = std::sqrt(side.x * side.x + side.y * side.y + side.z * side.z);
    net::Vec3 p{tp.x + side.x / sl * 60.f, tp.y + side.y / sl * 60.f, tp.z + side.z / sl * 60.f};
    float pp[3] = {p.x, p.y, p.z};
    void* nmgr = game::noun_manager();
    // BUG-0121: one quiet epic herd of the species is reused (also one a save brought back), not a
    // new herd per epic that stayed in the world and in every save
    void* herd = g_fix_epic_herd ? epic_herd_find(prof) : nullptr;
    if (herd)
        g_epic_herd_reused++;
    else
        herd = nmgr ? thiscall<void*>(a_CreateHerd, nmgr, pp, prof, 0, false, 0, false) : nullptr;
    if (!herd)
        return false;
    F<uint32_t>(herd, 0x88) = kEpicArchetype; // an archetype with isEpic = 1
    F<uint32_t>(herd, 0xF0) = 0;
    if (g_fix_epic_tuning)
        F<float>(herd, 0x158) = game_epic_damage_mult(); // mDamageMultiplier, BUG-0515
    else if (F<float>(herd, 0x158) > 1.f && is_epic_herd_of_ours(herd))
        F<float>(herd, 0x158) = 1.f; // a reused herd of ours: the old x1 (tests)
    if (g_fix_epic_herd)
        F<float>(herd, 0x34) = pp[0], F<float>(herd, 0x38) = pp[1], F<float>(herd, 0x3C) = pp[2]; // its home
    thiscall<void>(a_HerdEnable, herd, true);
    void* c = skg::cdecl_call<void*>(a_CreatureCreate, pp, prof, 1, herd, false, false);
    if (g_fix_epic_herd)
        F<int32_t>(herd, 0xF4) = 0; // mTargetHerdSize: the game adds no more epics to it
    if (!c) {
        if (g_fix_epic_herd)
            game::herd_quiet(herd);
        return false;
    }
    g_epic = c;
    g_epic_serial = game::object_serial(c); // BUG-0951
    g_epic_herd = herd;
    g_epic_hitters.clear();
    g_epics++;
    if (C.notice)
        C.notice("an epic creature comes! together: 80 food");
    return true;
}

// the epic is still an animal of the game's object list (BUG-0171: object_alive reads the
// creature's own memory and cannot tell a freed one; g_epic is a raw pointer kept for minutes)
static bool epic_listed()
{
    struct Q {
        void* want;
        bool found = false;
    } q{g_epic};
    if (!g_epic)
        return false;
    game::for_each_object(
        [](void* o, uint32_t noun, void* u) {
            auto* q = (Q*)u;
            if (o == q->want)
                q->found = true;
            return !q->found;
        },
        &q);
    return q.found;
}

static void epic_tick(double now)
{
    if (g_epic && ((g_kept_refs_fix ? !kept_alive(g_epic, g_epic_serial, 0x18EB45Eu) // (BUG-0951: listed, the same object)
                                    : (!epic_listed() || !game::object_alive(g_epic))) ||
                   game::is_dead(g_epic))) {
        int food = g_epic_hitters.size() >= 2 ? 80 : 30;
        bonus_food(food);
        g_epic_kills++;
        if (C.notice)
            C.notice(std::string("epic creature down: +") + std::to_string(food) + " food");
        g_epic = nullptr;
        epic_herd_release();
        g_epic_next = now + 600;
    }
    if (!g_epic_next)
        g_epic_next = now + 480; // the first one after 8 minutes together
    if (!g_epic && now > g_epic_next && C.sess->players().size() >= 2 && settings::on(settings::kTribeEpic)) { // F3
        g_epic_next = now + 600;
        spawn_epic();
    }
}

// the epic's hitters (animals go through the game's creature damage filter)
void note_animal_hit(void* animal, void* attacker_creature)
{
    if (animal && animal == g_epic && attacker_creature && g_hm.count(attacker_creature)) {
        uint8_t o = g_hm[attacker_creature].owner;
        if (!g_fix_epic_players || (o < 0xFE && net::is_player(*C.sess, o)))
            g_epic_hitters.insert(o);
    }
}


// BUG-0340: every player's chief (the player's character in Tribe) could stand on another's: the
// members the game spawns for a tribe (its hut, the co-op split of new members, a rejoin) appear at
// one spot, and two chiefs standing in each other blocked each other. On the host, two chiefs that
// both stand still less than kChiefApart apart for a second are parted: the later owner's chief goes
// to its own spot on a ring round the village (kChiefRing m from the tribe's centre, a quarter turn
// per owner, on this game's ground). The guests follow through the snapshots.
// `coop.fix tribe.spread_chiefs off`: chiefs stay where they are.
static bool g_spread_fix = true;
COOP_FIX("tribe.spread_chiefs", "BUG-0340", g_spread_fix, "tribe: two players' chiefs standing in each other are parted onto a ring round the village");
constexpr float kChiefApart = 1.5f, kChiefRing = 12.f;
static std::map<std::pair<uint8_t, uint8_t>, double> g_stack_since;
static uint32_t g_spread_moves;

static net::Vec3 ring_spot(const net::Vec3& centre, uint8_t owner)
{
    float r = std::sqrt(centre.x * centre.x + centre.y * centre.y + centre.z * centre.z);
    if (r < 1.f)
        return centre;
    net::Vec3 up{centre.x / r, centre.y / r, centre.z / r};
    net::Vec3 a = std::fabs(up.y) < 0.9f ? net::Vec3{0, 1, 0} : net::Vec3{1, 0, 0};
    net::Vec3 e1{up.y * a.z - up.z * a.y, up.z * a.x - up.x * a.z, up.x * a.y - up.y * a.x};
    float l = std::sqrt(e1.x * e1.x + e1.y * e1.y + e1.z * e1.z);
    e1 = {e1.x / l, e1.y / l, e1.z / l};
    net::Vec3 e2{up.y * e1.z - up.z * e1.y, up.z * e1.x - up.x * e1.z, up.x * e1.y - up.y * e1.x};
    float t = 6.2831853f * (float)(owner % 8) / 4.f + (owner >= 4 ? 0.785f : 0.f);
    float cs = std::cos(t) * kChiefRing, sn = std::sin(t) * kChiefRing;
    net::Vec3 p{centre.x + e1.x * cs + e2.x * sn, centre.y + e1.y * cs + e2.y * sn, centre.z + e1.z * cs + e2.z * sn};
    float g = game::ground_radius(p), pr = std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z);
    if (g > 1.f && pr > 1.f)
        p = {p.x * g / pr, p.y * g / pr, p.z * g / pr};
    return p;
}

// a chief put on its spot also gets a walk order there (the game's own order, as a player's walk on
// the host): a member only put there walked back to where it stood before (seen: 9 m in 6 s)
static void put_chief(void* c, const net::Vec3& spot)
{
    game::teleport(c, spot, game::orientation(c));
    void* rec = thiscall<void*>(a_DoAction, c, 4, (void*)nullptr, (void*)nullptr);
    float p[3] = {spot.x, spot.y, spot.z};
    if (rec)
        thiscall<void>(a_SetValueVector3, (uint8_t*)rec + 0x39, (const float*)p);
}

static void spread_chiefs(double now)
{
    void* pt = player_tribe();
    if (!g_spread_fix || !pt)
        return;
    net::Vec3 centre = tribe_pos(pt);
    std::vector<std::pair<uint8_t, void*>> ch(g_chief.begin(), g_chief.end());
    std::sort(ch.begin(), ch.end());
    for (size_t i = 0; i < ch.size(); i++)
        for (size_t j = i + 1; j < ch.size(); j++) {
            auto key = std::make_pair(ch[i].first, ch[j].first);
            void *a = ch[i].second, *b = ch[j].second;
            bool stacked = game::object_alive(a) && game::object_alive(b) &&
                           net::dist(game::position(a), game::position(b)) < kChiefApart &&
                           drive::speed(game::velocity(a)) < 0.3f && drive::speed(game::velocity(b)) < 0.3f;
            if (!stacked) {
                g_stack_since.erase(key);
                continue;
            }
            auto it = g_stack_since.emplace(key, now).first;
            if (now - it->second < 1.0)
                continue;
            put_chief(b, ring_spot(centre, ch[j].first));
            g_spread_moves++;
            g_stack_since.erase(key);
            H->log(M, SK_INFO, "tribe: %s's chief stood in %s's: put on its own spot round the village",
                   C.sess->name_of(ch[j].first).c_str(), C.sess->name_of(ch[i].first).c_str());
        }
}

static void place_chiefs(double now)
{
    void* pt = player_tribe();
    if (!g_place_fix || !pt || g_place_due == 0 || now < g_place_due)
        return;
    if (now > g_place_until) {
        g_place_due = 0;
        return;
    }
    g_place_due = now + 2.0; // looked at again every 2 s inside the window (a guest's members come late)
    net::Vec3 centre = tribe_pos(pt);
    std::vector<std::pair<uint8_t, void*>> ch(g_chief.begin(), g_chief.end());
    std::sort(ch.begin(), ch.end());
    for (size_t j = 1; j < ch.size(); j++) {
        void* b = ch[j].second;
        if (!game::object_alive(b))
            continue;
        if (g_place_still_fix)
            g_place_first.emplace(b, game::position(b)); // (the first look of this window)
        bool close = false;
        for (size_t i = 0; i < ch.size() && !close; i++) {
            void* a = ch[i].second;
            if (i == j || !game::object_alive(a))
                continue;
            close = net::dist(game::position(a), game::position(b)) <
                    game::bounding_radius(a) + game::bounding_radius(b) + 1.f;
        }
        if (!close)
            continue;
        if (g_place_still_fix) {
            // a chief that walks, or walked since it was first looked at in this window, moves by its player's
            // orders: not a chief stacked at the arrival (seen: walked next to the host's chief and put 13.8 m away)
            if (drive::speed(game::velocity(b)) >= 0.3f || net::dist(game::position(b), g_place_first[b]) > 1.5f) {
                if (g_placed_now.insert(b).second)
                    g_place_walking++;
                continue;
            }
        }
        if (g_placed_now.count(b))
            continue; // once per arrival
        g_placed_now.insert(b);
        put_chief(b, ring_spot(centre, ch[j].first));
        g_placed++;
        H->log(M, SK_INFO, "tribe: %s's chief stood next to another one at the arrival: put on its own spot round the village "
                           "(t %.3f)", C.sess->name_of(ch[j].first).c_str(), H->time_seconds());
    }
}

// BUG-0505: the grab behaviour (node 0x0462854D, tick 0xDAB4A0) claims one of the tribe's grab spots of the
// tool's type (SporeCoop::cTribe_ToolLayout: a ring ~7 m round the tool for the fixture's creature) and walks
// to it (node state 1: wait for the walk's arrival, no time limit). A spot next to another object (seen: 2.2 m
// from the fire pit, the member's radius 2.87) is never reached: the walk stops 1.5 m short and the member
// stands there for good, for the host's own orders as for a guest's (a second order with the same tool makes
// the same record and does not restart the node). Here a player tribe member standing still for 4 s in that
// state within 3 m of its walk's goal is set onto the goal facing the tool, and the game's behaviour goes on
// (arrival, the grab animation, SetSpecializedTool). `coop.fix tribe.grab_spot off`: it stands there.
static uint32_t bt_node(void* c);
static uint32_t cur_anim(void* c);
static bool g_grab_spot_fix = true;
COOP_FIX("tribe.grab_spot", "BUG-0505", g_grab_spot_fix,
         "tribe: a member that cannot reach its spot at a tool rack is set onto it and takes the tool");
constexpr uint32_t kGrabNode = 0x0462854D;
static uint32_t g_grab_spot_moves;
struct GrabWatch {
    net::Vec3 pos;
    double since;
};
static std::unordered_map<void*, GrabWatch> g_grab_watch;
static double g_grab_next;

// the leaf behaviour node's memory (the 6th argument of its enter / tick; docs/re/tribe.md#tribe-orders)
static uint32_t* leaf_mem(void* c)
{
    uint8_t* ai = F<uint8_t*>(c, 0xB4C);
    if (!ai || !skg::readable(ai + 0x1D0, 0x20))
        return nullptr;
    int depth = *(int*)(ai + 0x1DC);
    if (depth < 1 || depth > 15)
        return nullptr;
    uint32_t* m = (uint32_t*)(ai + 0x1D0 + 4 * (0xF + 0x2B * (depth - 1)));
    return skg::readable(m, 0x20) ? m : nullptr;
}

// the walk's goal of a citizen (spatial c+0xC0: list +0x1F4..+0x1F8 of 0x3C-byte goals, else +0x208)
static bool walk_goal(void* c, net::Vec3& g)
{
    uint8_t* sp = (uint8_t*)c + 0xC0;
    if (!skg::readable(sp + 0x1F4, 0x80))
        return false;
    uint8_t *lb = *(uint8_t**)(sp + 0x1F4), *le = *(uint8_t**)(sp + 0x1F8);
    float* p = (float*)(lb == le ? sp + 0x208 : le - 0x3C);
    if (!skg::readable(p, 12))
        return false;
    g = {p[0], p[1], p[2]};
    return true;
}

// a rotation whose forward (+Y) points from `at` toward `to` and whose up (+Z) is the planet's up at `at`
static net::Quat facing(const net::Vec3& at, const net::Vec3& to)
{
    float l = std::sqrt(at.x * at.x + at.y * at.y + at.z * at.z);
    if (l < 1.f)
        return {0, 0, 0, 1};
    net::Vec3 u{at.x / l, at.y / l, at.z / l}, d{to.x - at.x, to.y - at.y, to.z - at.z};
    float k = d.x * u.x + d.y * u.y + d.z * u.z;
    net::Vec3 f{d.x - k * u.x, d.y - k * u.y, d.z - k * u.z};
    float fl = std::sqrt(f.x * f.x + f.y * f.y + f.z * f.z);
    if (fl < 1e-3f)
        return upright(at);
    f = {f.x / fl, f.y / fl, f.z / fl};
    net::Vec3 r{f.y * u.z - f.z * u.y, f.z * u.x - f.x * u.z, f.x * u.y - f.y * u.x}; // right = forward x up
    // the matrix with the columns r, f, u to a quaternion
    float m00 = r.x, m01 = f.x, m02 = u.x, m10 = r.y, m11 = f.y, m12 = u.y, m20 = r.z, m21 = f.z, m22 = u.z;
    float tr = m00 + m11 + m22;
    net::Quat q;
    if (tr > 0) {
        float s = std::sqrt(tr + 1.f) * 2;
        q = {(m21 - m12) / s, (m02 - m20) / s, (m10 - m01) / s, 0.25f * s};
    } else if (m00 > m11 && m00 > m22) {
        float s = std::sqrt(1.f + m00 - m11 - m22) * 2;
        q = {0.25f * s, (m01 + m10) / s, (m02 + m20) / s, (m21 - m12) / s};
    } else if (m11 > m22) {
        float s = std::sqrt(1.f + m11 - m00 - m22) * 2;
        q = {(m01 + m10) / s, 0.25f * s, (m12 + m21) / s, (m02 - m20) / s};
    } else {
        float s = std::sqrt(1.f + m22 - m00 - m11) * 2;
        q = {(m02 + m20) / s, (m12 + m21) / s, 0.25f * s, (m10 - m01) / s};
    }
    return q;
}

static void grab_spot_tick(double now)
{
    if (!g_grab_spot_fix || now < g_grab_next)
        return;
    g_grab_next = now + 0.5;
    void* pt = player_tribe();
    std::unordered_set<void*> seen;
    for (void* c : pt ? members(pt) : std::vector<void*>{}) {
        if (!game::object_alive(c) || game::is_dead(c) || bt_node(c) != kGrabNode)
            continue;
        uint32_t* m = leaf_mem(c);
        net::Vec3 goal;
        if (!m || m[0] != 1 || (int)m[6] < 0 || !m[1] || !walk_goal(c, goal))
            continue; // state 1: walking to the claimed spot m[6] of the tool m[1]
        seen.insert(c);
        net::Vec3 p = game::position(c);
        auto it = g_grab_watch.find(c);
        if (it == g_grab_watch.end() || net::dist(it->second.pos, p) > 0.3f || drive::speed(game::velocity(c)) > 0.3f) {
            g_grab_watch[c] = {p, now};
            continue;
        }
        float d = net::dist(p, goal);
        if (now - it->second.since < 4.0 || d > 3.f || d < 0.05f)
            continue;
        net::Vec3 tp = goal;
        game::object_position((void*)(uintptr_t)m[1], tp);
        H->log(M, SK_INFO, "tribe: member #%u stood %.1f s %.2f m short of its grab spot: set onto it at (%.1f %.1f %.1f), %.2f m over "
               "the ground (BUG-0505, BUG-1104)", (unsigned)member_id(c), now - it->second.since, d, goal.x, goal.y, goal.z,
               drive::over_ground(goal));
        game::teleport(c, goal, facing(goal, tp));
        g_grab_spot_moves++;
        g_grab_watch.erase(c);
        H->log(M, SK_INFO, "tribe: member #%u stood %.1f m short of its spot at a tool for 4 s: set onto it", member_id(c), d);
    }
    for (auto it = g_grab_watch.begin(); it != g_grab_watch.end();)
        it = seen.count(it->first) ? std::next(it) : g_grab_watch.erase(it);
}

// BUG-0531 (docs/re/tribe.md#tribe-conquer-caption): a village the player tribe conquers (its hut down to health 0) or
// allies plays TRG_TotemPole_Conquer / TRG_TotemPole_Social on the host, then TRG_Upgrade (the tribe's new level), and
// their captions wait for the host's OK with the game time standing (input lock, paused): every member, the guests' too, stands and takes no order (a guest's
// order changes the order record only) until the host clicks it away. A host who looks elsewhere or is away stops
// everybody's tribe for good (play_tribe: minutes). With guests in the session the caption closes itself after
// kVillageCaptionWait s (the game's EndCinematic, as the OK / Enter does) and everybody is told, as civ.caption
// does for a capture (BUG-0187). `coop.fix tribe.conquer_caption off`: the wait for the host's OK (0.7.10).
static bool g_conquer_caption_fix = true;
COOP_FIX("tribe.conquer_caption", "BUG-0531", g_conquer_caption_fix,
         "tribe: the host's caption of a conquered or allied village closes itself after 8 s when guests wait");
// the registry ids (FNV-1 of the lower-case names): TRG_TotemPole_Conquer, TRG_TotemPole_Social, TRG_Upgrade
constexpr uint32_t kVillageCines[] = {0x5418B038, 0x6A4BB900, 0x94D17D9F};
static bool village_cine(uint32_t id)
{
    return std::find(std::begin(kVillageCines), std::end(kVillageCines), id) != std::end(kVillageCines);
}
constexpr double kVillageCaptionWait = 8.0;
// BUG-0983: a guest's game plays the same captions when the realign conquers the village there too (BUG-0777) and
// stood paused (input lock, game time) until the guest clicked it, while the host's tribe went on after 8 s. Now a
// guest's village caption closes itself after the same 8 s. `coop.fix tribe.conquer_caption_guest off`: it waits for
// the guest's click (0.7.12).
static bool g_guest_caption_fix = true;
COOP_FIX("tribe.conquer_caption_guest", "BUG-0983", g_guest_caption_fix,
         "tribe: a guest's caption of a village conquered in the session closes itself after 8 s, as the host's does");
static uint32_t g_village_cine, g_village_captions_closed;
static double g_village_cine_since;
static bool g_village_cine_ending;
// tests (BUG-1101, `coop.tribe caption_race <msg hex> <send|post> <before|after>`): the guest's next forced end of a
// village caption also sends (MessageSend, at once) or posts (MessagePost, the game's next message pump) that message
// of the caption's buttons, before or after its own EndCinematic: a player's OK in the same moment
static uint32_t g_race_msg;
static bool g_race_post, g_race_before;
static void caption_race(bool before)
{
    if (!g_race_msg || before != g_race_before)
        return;
    uint32_t msg = g_race_msg;
    g_race_msg = 0;
    uintptr_t get = H->sym("App::IMessageManager::Get");
    void* mm = get ? skg::cdecl_call<void*>(get) : nullptr;
    static uint8_t data[0x40];
    if (!mm)
        return;
    if (g_race_post)
        skg::vcall<void>(mm, 0x18 / 4, msg, (void*)nullptr, (void*)nullptr, 0);
    else
        skg::vcall<void>(mm, 0x14 / 4, msg, (void*)data, 0);
    H->log(M, SK_INFO, "tribe: tests: the caption's message %08X %s %s the forced end (now %08X, BUG-1101)", msg,
           g_race_post ? "posted" : "sent", before ? "before" : "after", world::cinematic_id());
}
static void village_caption_tick(double now)
{
    uint32_t id = world::cinematic_id();
    bool village = village_cine(id);
    bool host = is_host();
    bool guests = C.sess->players().size() >= 2;
    if (!village) {
        g_village_cine = 0;
        g_village_cine_ending = false;
        return;
    }
    if (id != g_village_cine) {
        bool chained = g_village_cine != 0; // TRG_Upgrade right after the conquest: told once
        g_village_cine = id;
        g_village_cine_since = now;
        g_village_cine_ending = false;
        H->log(M, SK_INFO, "tribe: the village cinematic %08X plays on the %s (BUG-0531)", id, host ? "host" : "guest");
        if (host && guests && C.notice && !chained)
            C.notice(C.sess->name_of(C.sess->my_id()) + " watches a cinematic: the tribe waits for the OK" +
                     (g_conquer_caption_fix ? " (or " + std::to_string((int)kVillageCaptionWait) + " s)" : ""));
    }
    if (!(host ? g_conquer_caption_fix : g_guest_caption_fix) || !guests || g_village_cine_ending ||
        now - g_village_cine_since < kVillageCaptionWait)
        return;
    g_village_cine_ending = true;
    H->run_outside_frame(
        host ? +[](void*) {
            uint32_t now_id = world::cinematic_id();
            if (!village_cine(now_id) || game::mode_id() != modes::kTribe ||
                !world::end_cinematic("in Tribe after 8 s with guests waiting (BUG-0531)"))
                return;
            g_village_captions_closed++;
            if (C.notice)
                C.notice("the caption closed by itself: the tribe goes on");
        }
             : +[](void*) { // BUG-0983: the guest's own game only (no notice: the host's tribe did not wait)
                   if (!village_cine(world::cinematic_id()) || game::mode_id() != modes::kTribe)
                       return;
                   caption_race(true);
                   if (!world::end_cinematic("in Tribe after 8 s on a guest (BUG-0983)"))
                       return;
                   g_village_captions_closed++;
                   caption_race(false);
               },
        nullptr);
}

static void coop_tick(double now)
{
    chiefs_tick();
    if (is_host() && !g_power_watch.empty())
        power_watch_tick(now); // BUG-9306
    if (!is_host())
        village_caption_tick(now); // BUG-0983
    partner_totems_tick(); // BUG-9318
    partner_pens_tick(); // BUG-9326
    if (is_host()) {
        village_caption_tick(now);
        grab_spot_tick(now);
        spread_chiefs(now);
        place_chiefs(now);
        duet_tick(now);
        epic_tick(now);
    }
}

static void coop_init()
{
    a_CitizenTD = H->sym("Simulator::cCreatureCitizen::TakeDamage");
    a_HealTick = H->sym("SporeCoop::BT_HealTick");
    a_PatientOf = H->sym("SporeCoop::BT_ValidTarget");
    a_AddFood = H->sym("SporeCoop::cTribe_AddFood");
    a_FoodFx = H->sym("Simulator::cTribe::UpdateFoodVisuals");
    a_SessionGet = H->sym("SporeCoop::SocialSession_Get");
    a_CreateHerd = H->sym("Simulator::cGameNounManager::CreateHerd");
    a_HerdEnable = H->sym("Simulator::cHerd::SetEnabled");
    a_CreatureCreate = H->sym("Simulator::cCreatureAnimal::Create");
    spaceext::on_save(before_save); // space_allies' save hook (the one hook on SaveGame)
    if (a_CitizenTD)
        H->hook_create(M, (void*)a_CitizenTD, (void*)h_CitizenTD, (void**)&o_CitizenTD);
    if (uintptr_t hut_damage = H->sym("SporeCoop::cTribeHut_TakeDamage"))
        H->hook_create(M, (void*)hut_damage, (void*)h_HutTD, (void**)&o_HutTD);
    if (a_HealTick && a_PatientOf)
        H->hook_create(M, (void*)a_HealTick, (void*)h_HealTick, (void**)&o_HealTick);
    H->log(M, SK_INFO, "tribe co-op: citizen damage %s, heal %s, duet %s, epic %s", a_CitizenTD ? "on" : "off",
           a_HealTick && a_PatientOf ? "on" : "off", a_SessionGet ? "on" : "off",
           a_CreateHerd && a_HerdEnable && a_CreatureCreate ? "on" : "off");
}

// a member that changed hands (a gift) stayed selected on the giver's machine, so the giver could
// still order the partner's member (play_tribe.py): drop members of others from the own selection
static uint32_t g_unselected;
static void drop_foreign_selection()
{
    void* pt = player_tribe();
    if (!pt)
        return;
    uint8_t me = C.sess->my_id();
    for (void* c : members(pt)) {
        uint8_t o = owner_of(c);
        if (o < 0xFE && o != me && F<uint8_t>(c, kSelectedOff)) {
            vcall<int>((uint8_t*)c + 0xC0, 0x54 / 4, 0); // SetSelected(false)
            g_unselected++;
        }
    }
}

static std::vector<uint16_t> guest_village_ids(bool selected_only)
{
    std::vector<uint16_t> ids;
    void* home = player_tribe();
    for (const auto& [id, m] : g_gm)
        if (home && m.c && m.owner == C.sess->my_id() && game::object_alive(m.c) && F<void*>(m.c, kOwnerTribeOff) != home &&
            game::health(m.c) > 0 && !F<uint8_t>(m.c, 0xB5E) && (!selected_only || F<uint8_t>(m.c, kSelectedOff)))
            ids.push_back(id);
    return ids;
}

static const char* request_performance(const Target& target)
{
    const auto ids = guest_village_ids(true);
    if (ids.empty()) return "Select your villagers before choosing Perform.";
    if (g_guest_orders_held) return "Village orders are paused while the campaign synchronizes.";
    if (!send_cmd(CMD_ACTION, ids, 26, target, {})) return "Could not send the performance order to the host.";
    return "Performance requested.";
}

// BUG-9154: a guest's game offers no Gift on a party member's village (no action comes from a right press on its hut,
// left or right, social stance or not: seen 2026-11-12 on the MSI); the game's own gesture for other tribes is the right
// press in the social stance with villagers selected. That press on a party member's hut (within 9 m of it) sends the
// gift order (CMD_ACTION 9 on that village: party_gift on the host) and the game does not get it.
static bool g_gift_press;
static uint32_t g_gift_presses;
// BUG-9186: the same holds for a rival village on a guest's game (the MSI 2026-11-13: social stance, own villager
// selected, the rival's hover card shown, a right press on its hut: no order; the guest's copy of a rival runs no game
// AI). That press on a rival's hut sends the gift order too; the host checks it as a native gift (BUG-9033: a live
// recipient with a hut, the game's price, the sender's food) and runs the game's own gift. Off: party villages only.
static bool g_rival_gift = true;
COOP_FIX("tribe.rival_gift_click", "BUG-9186", g_rival_gift,
         "tribe: a guest's social right-click on a rival village's hut gives it food (the game's own gift on the host)");
static bool party_village_here(void* t)
{
    if (!t || t == g_own_village) return false;
    if (t == g_persp_host) return true;
    for (const auto& [id, m] : g_gm)
        if (m.c && m.owner < 0xFE && game::object_alive(m.c) && F<void*>(m.c, kOwnerTribeOff) == t) return true;
    return false;
}
static bool party_gift_input(unsigned message, uintptr_t, int x, int y)
{
    if (message == WM_RBUTTONUP) {
        const bool ours = g_gift_press;
        g_gift_press = false;
        return ours;
    }
    if (message != WM_RBUTTONDOWN || !g_food_share || !g_own_player || !g_persp_host || !active() || !is_guest() ||
        local_play() || ui_mode() != 0)
        return false;
    const auto ids = guest_village_ids(true);
    net::Vec3 at;
    if (ids.empty() || !modes::planet_at_pixel(x, y, at)) return false;
    void* best = nullptr;
    float nearest = 9.f;
    for (void* t : all_tribes()) {
        if (!party_village_here(t) && !(g_rival_gift && t && t != g_own_village && !F<uint8_t>(t, 0x556))) continue;
        void* hut = F<void*>(t, 0x368);
        net::Vec3 p;
        if (!hut || !game::object_alive(hut) || !game::object_position(hut, p)) continue;
        const float d = net::dist(p, at);
        if (d < nearest) { nearest = d; best = t; }
    }
    if (!best) return false;
    send_cmd(CMD_ACTION, ids, 9, encode_target(best), {});
    g_gift_press = true;
    ++g_gift_presses;
    return true;
}

static void march_click(double now)
{
    if (!g_march_until) return;
    if (now >= g_march_until || coop_ui::is_open() || local_play()) {
        g_march_until = 0;
        return;
    }
    if (mouse::clicks() == g_march_click) return;
    g_march_until = 0;
    int x, y;
    mouse::last_click(x, y);
    net::Vec3 pos;
    if (g_build_kind) {
        int kind = g_build_kind; g_build_kind = 0;
        auto ids = guest_village_ids();
        if (!ids.empty() && modes::planet_at_pixel(x, y, pos)) send_cmd(CMD_BUILD, {ids.front()}, kind, {}, pos);
        else if (C.feed) C.feed("No village ground under that click. Choose Build again to retry.");
        return;
    }
    if (g_attack_click) {
        g_attack_click = false;
        net::Vec3 camera, direction;
        if (!modes::camera_ray_at_pixel(x, y, camera, direction)) return;
        if (!g_target_ray && !modes::planet_at_pixel(x, y, pos)) return;
        if (g_raid_click || g_equip_click || g_gift_click) {
            // BUG-9135: a gift goes to a native village, never to a founder's: this game's player village and every
            // village with a player's members (this guest knows no founder roster)
            std::vector<uint32_t> founder_factions;
            if (g_multi_founders && g_gift_click) {
                if (void* own = player_tribe()) founder_factions.push_back(F<uint32_t>(own, 0x30));
                for (const auto& [id, m] : g_gm)
                    if (m.c && m.owner < 0xFE && game::object_alive(m.c))
                        if (void* t = F<void*>(m.c, kOwnerTribeOff)) founder_factions.push_back(F<uint32_t>(t, 0x30));
            }
            struct Pick { int x, y; net::Vec3 surface, camera; void* object = nullptr; float distance = 24.f * 24.f;
                          const std::vector<uint32_t>* founders = nullptr; } pick{x, y, pos, camera};
            pick.founders = &founder_factions;
            game::for_each_object([](void* object, uint32_t noun, void* data) {
                auto& pick = *(Pick*)data;
                if ((noun != kHutNoun && noun != kToolNoun) || !game::object_alive(object) || F<float>(object, 0x158) <= 0)
                    return true;
                if (g_equip_click && (noun != kToolNoun || F<uint32_t>(object, 0x1FC) < 1 || F<uint32_t>(object, 0x1FC) > 9)) return true;
                if (g_gift_click && (noun != kHutNoun || F<uint32_t>(object, 0x30) == g_order_roster.home().faction ||
                    F<uint32_t>(object, 0x30) == g_order_roster.guest().faction)) return true;
                if (g_gift_click && std::find(pick.founders->begin(), pick.founders->end(), F<uint32_t>(object, 0x30)) != pick.founders->end())
                    return true;
                net::Vec3 point;
                if (!game::object_position(object, point) || (g_target_ray ? !target_near_side(pick.camera, point) :
                    net::dist(point, pick.surface) > 25.f)) return true;
                float world[3] = {point.x, point.y, point.z}, screen[2];
                if (!H->world_to_screen(world, screen)) return true;
                float d = (screen[0] - pick.x) * (screen[0] - pick.x) + (screen[1] - pick.y) * (screen[1] - pick.y);
                if (std::isfinite(d) && d < pick.distance) { pick.distance = d; pick.object = object; }
                return true;
            }, &pick);
            if (pick.object) {
                void* target = g_gift_click ? vcall<void*>(pick.object, 0x58 / 4) : pick.object;
                if (target) send_cmd(CMD_ACTION, guest_village_ids(true), g_gift_click ? 9 : g_equip_click ? 3 : 15, encode_target(target), {});
            }
            else if (C.feed) C.feed(g_gift_click ? "No other tribe's hut under that click. Choose Gift food again to retry." :
                                  g_equip_click ? "No tool rack under that click. Choose Equip again to retry." :
                                  "No hut or tool building under that click. Choose Raid again to retry.");
            return;
        }
        uint16_t target = 0;
        float distance = 24.f * 24.f;
        for (const auto& [id, member] : g_gm) {
            if (!member.c || (g_heal_click ? member.owner >= 0xFE : member.owner < 0xFE) ||
                !game::object_alive(member.c) || game::health(member.c) <= 0 ||
                F<uint8_t>(member.c, 0xB5E)) continue;
            if (g_heal_click && (game::health(member.c) >= game::max_health(member.c) || founder_downed(member.c))) continue;
            net::Vec3 point = game::position(member.c);
            if (g_target_ray ? !target_near_side(camera, point) : net::dist(point, pos) > 25.f) continue;
            float world[3] = {point.x, point.y, point.z}, screen[2];
            if (!H->world_to_screen(world, screen)) continue;
            float d = (screen[0] - x) * (screen[0] - x) + (screen[1] - y) * (screen[1] - y);
            if (std::isfinite(d) && d < distance) { distance = d; target = id; }
        }
        if (target) {
            Target encoded; encoded.kind = 1; encoded.id = target;
            if (g_perform_click) {
                const char* result = request_performance(encoded);
                if (C.feed) C.feed(result);
            } else send_cmd(CMD_ACTION, guest_village_ids(true), g_heal_click ? 5 : 7, encoded, {});
        } else if (C.feed) C.feed(g_perform_click ? "No NPC villager under that click. Choose Perform again to retry." :
                                 g_heal_click ? "No friendly villager under that click. Choose Heal again to retry." :
                                 "No enemy villager under that click. Choose Attack again to retry.");
        return;
    }
    if (modes::planet_at_pixel(x, y, pos)) send_cmd(CMD_WALK, guest_village_ids(), 4, {}, pos);
}

// the partner founder village of seat `seat` (its members and its species slots) gets the founder model `target` (an
// outfit; BUG-9135: any partner seat, seat 1 before)
static bool apply_guest_model(void* guest, uint32_t target, int seat, std::string& error)
{
    uintptr_t set_tribe = H->sym("SporeCoop::Tribe_SetSpeciesProfile");
    uintptr_t set_member = H->sym("Simulator::cCreatureBase::SetSpeciesProfile");
    void* profile = game::species_by_key({target, 0x2B978C46, 0x40626200});
    auto people = members(guest);
    if (seat < 1 || !profile || !set_tribe || !set_member || people.empty()) { error = "The saved guest model is not ready."; return false; }
    for (void* person : people)
        if (!game::object_alive(person) || !founder_model((size_t)seat, game::species_key(person).instance)) {
            error = "Village membership changed while applying the outfit."; return false;
        }
    // Species profiles are owned by the species manager. The native
    // cTribe Save derives1904 keys from this raw14-profile array.
    for (unsigned i = 0; i < 14; ++i) {
        void* old = F<void*>(guest, 0x18CC + 4*i);
        if (old && founder_model((size_t)seat, F<uint32_t>(old, 0x504)))
            thiscall<void>(set_tribe, guest, profile, (int)i);
    }
    for (void* person : people) thiscall<void>(set_member, person, profile);
    return true;
}

// BUG-9137: the automatic founders took the partner's creature key at the arrival in Tribe. A partner that rejoined
// in the host's Creature world still reported the host's creature it played there (sent by key, no records), and its
// own creature for the Tribe world came 2 s after the founding (owner's save, 2026-11-11: the guest seat bound to the
// host's 291EE5B5 'Clop', the partner plays 7C67F1C3 'Squart'). The partner then commands nothing: the village is not
// of its creature. Now (1) the founding waits until the partner's creature has not changed for 10 s, 15 s after the
// world was entered, and never uses one of the host's own creations; (2) a village already founded with one of the
// host's own creations gets the partner's own creature as its outfit (the same native change as an editor outfit),
// once, on the host. `coop.fix tribe.founder_settle off`: as before (0.7.8-lineages53). (Switch: next to the founders.)
// BUG-9135: per partner seat; the seat's player (identity or creature match), or the only unseated partner taking over
// an older save's seat (wrong_seat_claimant). With tribe.multi_founders off: seat 1, the only partner of two players.
static bool g_wrong_founder_queued;
static uint32_t g_wrong_founder_repairs;

// the partner a repair of seat `seat` is for, 0: none
static uint8_t wrong_founder_partner(int seat)
{
    if (!g_multi_founders) {
        if (seat != 1 || C.sess->players().size() != 2) return 0;
        uint8_t guest = 0;
        for (const auto& p : C.sess->players()) if (p.id) guest = p.id;
        return guest;
    }
    uint8_t player = player_of_seat(seat);
    if (player >= 0xFE) player = wrong_seat_claimant(seat);
    return player >= 0xFE ? 0 : player;
}

// the creature `model` is the founder or an outfit of a seat other than `seat`
static bool other_founder_model(int seat, uint32_t model)
{
    for (int other = 0; other < (int)founder_seats(); ++other)
        if (other != seat && founder_model((size_t)other, model)) return true;
    return false;
}

static void wrong_founder_tick(double now)
{
    static double poll;
    bool voting = false;
    for (const auto& vote : g_votes) voting |= vote.token != 0;
    if (!g_found_settle_fix || g_wrong_founder_queued || now < poll || !is_host() ||
        (g_multi_founders ? C.sess->players().size() < 2 : C.sess->players().size() != 2) ||
        !g_order_roster.guest().faction || voting || world::cinematic_playing() || world::time_paused() ||
        world::load_queued() || world::save_busy() || world::save_pending()) return;
    poll = now + 2;
    for (int seat = 1; seat < (int)founder_seats(); ++seat) {
        const uint8_t guest = wrong_founder_partner(seat);
        const uint32_t model = guest ? creations::player_key(guest, creations::kCreature).instance : 0;
        const uint32_t founded = g_order_roster.entries[seat].species;
        if (!model || !founded || founder_model((size_t)seat, model) || other_founder_model(seat, model) ||
            g_outfits.species[seat].size() != 1 || !(creations::host_owns(founded) || (g_stand_in && stand_in_key(founded))) ||
            creations::plays_host_creation(guest, creations::kCreature) || !founder_creature_settled(guest, now) ||
            !creations::player_species(guest)) continue;
        g_wrong_founder_queued = true;
        struct Repair { uint64_t epoch; int seat; };
        H->run_outside_frame([](void* context) {
            const Repair repair = *(Repair*)context; delete (Repair*)context;
            g_wrong_founder_queued = false;
            if (repair.epoch != g_campaign_epoch || !active() || !is_host() || world::load_queued() ||
                (g_multi_founders ? C.sess->players().size() < 2 : C.sess->players().size() != 2)) return;
            const int seat = repair.seat;
            const uint8_t guest = wrong_founder_partner(seat);
            const uint32_t model = guest ? creations::player_key(guest, creations::kCreature).instance : 0;
            auto planet = world::current_game_key();
            std::string error;
            void* village = founder_village(seat);
            if (!village || !model || founder_model((size_t)seat, model) || other_founder_model(seat, model)) return;
            auto fail = [&](const std::string& message) {
                H->log(M, SK_WARN, "tribe: founder repair (BUG-9137) not applied: %s", message.c_str());
                if (C.notice) C.notice("The partner's village could not take their creature yet: " + message);
            };
            if (!creations::archive_guest_model(guest, planet, error) ||
                !founders::record_outfit(planet, (size_t)seat, g_outfits.current((size_t)seat), model, error) ||
                !founders::read_outfits(planet, g_outfits, error) || !apply_guest_model(village, model, seat, error)) { fail(error); return; }
            g_wrong_founder_repairs++;
            const bool was_stand_in = stand_in_key(g_order_roster.entries[seat].species);
            if (was_stand_in) g_stand_ins_swapped++;
            H->log(M, SK_INFO, "tribe: founder repair (BUG-9137%s): the guest village was founded with %08X, now %08X (seat %d)",
                   was_stand_in ? ", BUG-9150 stand-in" : "", g_order_roster.entries[seat].species, model, seat);
            if (C.notice)
                C.notice(was_stand_in ? C.sess->name_of(guest) + "'s village now wears their own creature."
                                      : std::string("Your partner's village now uses their own creature."));
            if (!world::checkpoint_reload(error)) fail("Native outfit applied; checkpoint could not start: " + error);
        }, new Repair{g_campaign_epoch, seat});
        return; // one a tick
    }
}

// the model seat `seat`'s village should wear: its vote's new outfit, else its current saved one (0: none saved)
static uint32_t seat_outfit_target(int seat)
{
    const auto& vote = g_votes[seat];
    return vote.token && vote.model != vote.previous ? vote.model : g_outfits.current((size_t)seat);
}

// BUG-9298 (host, every Tribe tick): end the votes nobody answers (tribe.outfit_vote_timeout)
static void outfit_vote_timeouts(double now)
{
    static double last = -1;
    const bool gap = now - last > 2; // the tick did not run: the host was out of Tribe (its own outfitter, a load)
    last = now;
    if (!g_outfit_vote_timeout || !is_host() || game::mode_id() != modes::kTribe) return;
    for (int seat = 1; seat < (int)g_votes.size(); ++seat) {
        auto& vote = g_votes[seat];
        const uint32_t mode = vote.token ? own_world::peer_mode(vote.owner) : 0;
        // a ready vote the host has entered is being applied (outfit_tick waits for a pause or a cinematic to end)
        if (gap || !vote_pending(vote) || (vote.ready && vote.host_entered) || mode == modes::kEditor ||
            mode == modes::kEdit) {
            vote.idle_since = 0;
            continue;
        }
        if (!vote.idle_since) vote.idle_since = now;
        if (now - vote.idle_since < kOutfitVoteIdle) continue;
        ++g_outfit_votes_timed_out;
        H->log(M, SK_INFO, "tribe: seat %d's outfit vote (token %u, player %u, mode %08X, ready=%d host_entered=%d) ended "
               "unanswered %.0f s after the player left any editor: the village keeps its outfit (BUG-9298)", seat,
               vote.token, (unsigned)vote.owner, mode, (int)vote.ready, (int)vote.host_entered, now - vote.idle_since);
        net::Writer w;
        w.str8("Your new outfit did not reach the host in time: your village keeps its outfit. Saves go on.");
        C.sess->send_reliable_to(vote.owner, net::MSG_NOTICE, w);
        vote = {};
        g_outfit_settled = 0;
    }
}

static void outfit_tick(double now)
{
    if (is_host()) outfit_vote_timeouts(now); // BUG-9298: before the pause gates below (a held save waits on it)
    if (is_host() && (world::time_paused() || world::cinematic_playing() || world::load_queued())) {
        g_outfit_settled = 0;
        return;
    }
    if (g_outfit_queued || now < g_outfit_poll || world::load_queued() || world::save_busy()) return;
    g_outfit_poll = now + 1;
    if (is_guest()) {
        if (!g_outfit.token || !g_outfit.ready || g_outfit.model || g_outfit.world != modes::current_world()) return;
        uint32_t model = g_outfit.saved ? creations::player_key(C.sess->my_id(), creations::kCreature).instance : g_outfit.previous;
        if (!model || (g_outfit.saved && model == g_outfit.previous)) return; // own bundle has not been published yet
        net::Writer w;
        w.u8(1); w.u32(g_outfit.world); w.u32(g_outfit.token); w.u32(g_outfit.previous); w.u32(model);
        if (C.sess->send_reliable_to(0, net::MSG_TRIBE_OUTFIT, w)) g_outfit.model = model;
        return;
    }
    if (!is_host() || !g_order_roster.guest().faction || world::cinematic_playing() || world::time_paused()) return;
    // Closing the native planner resumes time before all outfit callbacks have
    // updated the host citizens. Let those deferred native changes settle before
    // taking a checkpoint (the same five-second model gate
    // used by Creature edits), rather than racing a second save against a reload.
    if (!g_outfit_settled) g_outfit_settled = now;
    if (now - g_outfit_settled < 5) return;
    for (auto& vote : g_votes) if (vote.token && !vote_pending(vote)) vote = {};
    for (const auto& vote : g_votes) if (vote.token && (!vote.ready || !vote.host_entered)) return; // every partner's result
    void* home = player_tribe();
    if (!home) return;
    uint32_t home_model = tribe_info(home).key.instance;
    bool villages = false, due = false;
    for (int seat = 1; seat < (int)founder_seats(); ++seat) { // BUG-9135: every partner seat (seat 1 before)
        void* guest = founder_village(seat);
        if (!guest) continue;
        villages = true;
        uint32_t guest_model = tribe_info(guest).key.instance;
        uint32_t target = seat_outfit_target(seat);
        if (!target) target = guest_model;
        due |= g_votes[seat].token || target != guest_model;
    }
    if (!villages || (!due && founder_model(0, home_model))) return;
    g_outfit_queued = true;
    H->run_outside_frame([](void* context) {
        uint64_t epoch = *(uint64_t*)context; delete (uint64_t*)context;
        g_outfit_queued = false;
        if (epoch != g_campaign_epoch || !active() || !is_host() || world::load_queued()) return;
        static std::string last_error;
        auto fail = [&](const std::string& message) {
            if (message != last_error && C.notice) C.notice("Outfit not applied: " + message);
            last_error = message;
        };
        auto planet = world::current_game_key();
        std::string error;
        if (!founders::read_outfits(planet, g_outfits, error)) { fail(error); return; }
        void* home = player_tribe();
        if (!home) return;
        uint32_t home_model = tribe_info(home).key.instance;
        if (!home_model) return;
        struct SeatOutfit { int seat; void* village; uint32_t old_model, target; };
        std::vector<SeatOutfit> seats;
        for (int seat = 1; seat < (int)founder_seats(); ++seat) {
            void* guest = founder_village(seat);
            if (!guest) continue;
            const auto& vote = g_votes[seat];
            uint32_t old_guest = tribe_info(guest).key.instance;
            uint32_t target = seat_outfit_target(seat);
            if (vote.token && (!vote.ready || !vote.host_entered || !vote_pending(vote))) return; // every partner's result
            if (!target || !founder_model((size_t)seat, old_guest)) continue;
            if (vote.token && target != vote.previous &&
                (creations::player_key(vote.owner, creations::kCreature).instance != target ||
                 (g_outfit_recovery ? !g_outfits.contains((size_t)seat, vote.previous) :
                                     vote.previous != g_outfits.current((size_t)seat)))) continue;
            seats.push_back({seat, guest, old_guest, target});
        }
        if (seats.empty()) return;
        bool changed = false;
        // The native host editor already applied this model. Keep its original
        // founding identity, recording only the newly saved appearance.
        if (!g_outfits.contains(0, home_model)) {
            if (!founders::record_outfit(planet, 0, g_outfits.current(0), home_model, error) ||
                !founders::read_outfits(planet, g_outfits, error)) { fail(error); return; }
            changed = true;
        }
        for (const auto& s : seats) {
            const auto& vote = g_votes[s.seat];
            if (!g_outfits.contains((size_t)s.seat, s.target)) {
                if (!vote.token || !creations::archive_guest_model(vote.owner, planet, error) ||
                    !founders::record_outfit(planet, (size_t)s.seat, g_outfits.current((size_t)s.seat), s.target, error) ||
                    !founders::read_outfits(planet, g_outfits, error)) { fail(error); return; }
                changed = true;
            }
            if (s.old_model != s.target) {
                if (!apply_guest_model(s.village, s.target, s.seat, error)) { fail(error); return; }
                changed = true;
            }
        }
        for (const auto& s : seats) {
            auto& vote = g_votes[s.seat];
            if (vote.token) {
                net::Writer w;
                w.u8(2); w.u32(vote.world); w.u32(vote.token); w.u32(vote.previous); w.u32(vote.model);
                if (!C.sess->send_reliable_to(vote.owner, net::MSG_TRIBE_OUTFIT, w)) return;
            }
            vote = {};
        }
        last_error.clear();
        if (changed) {
            std::string more;
            for (size_t i = 1; i < seats.size(); ++i) {
                char b[40];
                snprintf(b, sizeof b, " seat%d=%08X", seats[i].seat, seats[i].target);
                more += b;
            }
            H->log(M, SK_INFO, "tribe: founder outfits saved home=%08X guest=%08X%s", home_model, seats.front().target, more.c_str());
            if (!world::checkpoint_reload(error)) fail("Native outfit applied; checkpoint could not start: " + error);
        }
    }, new uint64_t(g_campaign_epoch));
}

// BUG-9147: the host's village with no living member (a partner founder village lives) gets one villager at its home
// one villager back at the home of village t when it has no living member (not spawn_member: it refuses an empty player
// tribe, BUG-0172, a member added under the game-over caption faulted; the caption is held here, h_TribeMessage)
static bool villager_back(void* t)
{
    for (void* m : members(t))
        if (game::health(m) > 0 && !F<uint8_t>(m, 0xB5E)) return false;
    // once per village per kWipeAllGap s (a member made here that did not count as living came back every event: the MSI)
    static std::map<uint32_t, double> last;
    const double now = H->time_seconds();
    auto it = last.find(F<uint32_t>(t, 0x30));
    if (it != last.end() && now - it->second < kWipeAllGap) return false;
    last[F<uint32_t>(t, 0x30)] = now;
    void* c = vcall<void*>(t, 0x98 / 4, 1);
    if (!c && a_CreateCitizen && a_AddMember) {
        c = thiscall<void*>(a_CreateCitizen, t, 1);
        if (c) thiscall<void>(a_AddMember, t, c, 1);
    }
    if (!c) {
        H->log(M, SK_WARN, "tribe: village %08X got no villager back (BUG-9147)", F<uint32_t>(t, 0x30));
        return false;
    }
    net::Vec3 at = tribe_pos(t);
    if (void* mat = F<void*>(t, 0x260); mat && game::object_alive(mat)) game::object_position(mat, at);
    game::teleport(c, at, game::orientation(c));
    ++g_home_respawns;
    H->log(M, SK_INFO, "tribe: village %08X had no living member: one villager is back at its home (BUG-9147)", F<uint32_t>(t, 0x30));
    return true;
}

static void home_respawn_tick(double now)
{
    if (g_home_respawn_at < 0 || now < g_home_respawn_at) return;
    g_home_respawn_at = -1;
    void* home = player_tribe();
    if (!home || rescue_pending()) return;
    if (g_wipe_all_due) { // every founder village down: the party wipe, then a villager at each empty one
        g_wipe_all_due = false;
        for (size_t seat = 0; seat < founder_seats(); ++seat)
            if (void* t = founder_village((int)seat)) villager_back(t);
        if (now - g_last_wipe_all_at < kWipeAllGap) {
            ++g_wipes_all_held;
            H->log(M, SK_INFO, "tribe: the population event again %.0f s after the party wipe: held, no second wipe (BUG-9147)",
                   now - g_last_wipe_all_at);
            return;
        }
        g_last_wipe_all_at = now;
        ++g_wipes_all;
        if (C.notice) C.notice(party_wipe(0, "every founder village had no living member (the population event)"));
        wipe_refresh(now);
        return;
    }
    if (villager_back(home) && C.notice)
        C.notice("A villager returned to your village. A partner's village kept the tribe going.");
}

// tests (BUG-0672): `coop.tribe frametool <tribe index> <type> <metres>`: the host's tool made in this game's tribe of
// that index the way the wobj tool kind makes it (make_tool), from the next frame's tick (inside SporeKit's frame, as the
// wobj snapshot runs), with a task for outside the frame queued just before (as one often is)
struct FrameTool {
    bool armed = false;
    int ix = 0, type = 0;
    float metres = 10.f;
};
static FrameTool g_frame_tool;
static void frame_tool_run()
{
    FrameTool f = g_frame_tool;
    g_frame_tool.armed = false;
    void* t = f.ix >= 0 && f.ix < (int)g_local_tribe_of.size() ? g_local_tribe_of[f.ix] : nullptr;
    net::Vec3 c = t ? tribe_pos(t) : net::Vec3{};
    float l = std::sqrt(c.x * c.x + c.y * c.y + c.z * c.z);
    H->log(M, SK_INFO, "tribe: tests: frametool tribe %d (mapped to %p) type %d", f.ix, t, f.type);
    H->run_outside_frame([](void*) {}, nullptr);
    if (l < 1.f)
        return;
    net::Vec3 p{c.x + 0.3f * f.metres, c.y, c.z};
    void* tool = make_tool(f.ix, f.type, p);
    H->log(M, SK_INFO, "tribe: tests: frametool made %p", tool);
}

// BUG-0693: a guest's command (an order, a baby bought, a gift) that reaches a host out of the Tribe mode (an editor, a
// menu, a load) is held and run when the host is back in the same Tribe world (net/held_cmds.h). Off: dropped (0.7.10).
static bool g_cmd_hold_fix = true;
COOP_FIX("tribe.cmd_hold", "BUG-0693", g_cmd_hold_fix,
         "tribe: a guest's command made while the host is in an editor or a menu runs when the host is back");
static net::HeldCommands g_cmd_held;
PLAYER_STATE("tribe.held_cmds", [](uint8_t id) { g_cmd_held.forget(id); }, // BUG-0422 / BUG-0693: a leaver's held commands
             [](uint8_t id) -> size_t {
                 size_t n = 0;
                 for (auto& c : g_cmd_held.q)
                     n += c.from == id;
                 return n;
             });
static uint32_t g_cmd_world; // BUG-0693: the save this game last played the stage in (modes::current_world)

// tests (BUG-0844, class BUG-0426): mirror <id>'s citizen is removed by the game (RemoveMember with destroy on its
// tribe, no bookkeeping of ours: the mirror still names it), then once a frame a member is made in the guest's own
// tribe (removed again unless it is at the freed address) until the game gives it that block
struct TribeHunt {
    uint8_t* target = nullptr;
    uint16_t id = 0;
    int left = 0, tries = 0;
    void* hit = nullptr;
    uint32_t hit_serial = 0;
};
static TribeHunt g_th;
static void tribe_hunt_tick()
{
    if (g_th.left <= 0 || !g_th.target)
        return;
    g_th.left--;
    void* t = player_tribe();
    if (!t)
        return;
    void* c = spawn_member(t, 1);
    g_th.tries++;
    if (!c)
        return;
    if ((uint8_t*)c == g_th.target) {
        g_th.hit = c;
        g_th.hit_serial = game::object_serial(c);
        g_th.left = 0;
        H->log(M, SK_INFO, "tribe reuse: the freed citizen address %p holds a new member of the player tribe (serial %u, try %d)",
               c, g_th.hit_serial, g_th.tries);
        return;
    }
    vcall<void>(t, 0x9C / 4, c, 1);
}
static std::string tribe_hunt_status()
{
    char b[400];
    bool l = g_th.hit && game::listed(g_th.hit, kCitizenNoun) && game::object_serial(g_th.hit) == g_th.hit_serial;
    net::Vec3 q = l ? game::position(g_th.hit) : net::Vec3{};
    auto it = g_gm.find(g_th.id);
    net::Vec3 want = it != g_gm.end() ? it->second.pos : net::Vec3{};
    auto gi = l ? g_gid_of.find(g_th.hit) : g_gid_of.end();
    snprintf(b, sizeof b, "tribe reuse target=%p mirror=%u left=%d tries=%d hit=%p alive=%d own_tribe=%d pos=(%.2f %.2f %.2f) "
             "host_member=(%.2f %.2f %.2f) bound_as=%d stale=%u refused=%u ring=%d ring_order=%d kept_stale=%u\n",
             (void*)g_th.target, g_th.id, g_th.left, g_th.tries, g_th.hit, (int)l,
             (int)(l && tribe_holding(g_th.hit) == player_tribe()), q.x, q.y, q.z, want.x, want.y, want.z,
             gi != g_gid_of.end() ? (int)gi->second : -1, g_mirror_stale, g_remove_refused,
             l ? (int)ring_shown(g_th.hit) : -1, (int)(g_ring.target && g_ring.target == g_th.target), g_kept_stale);
    return b;
}

// BUG-0947 (docs/re/tribe.md#tribe-village-load-stamp): a village has two ground stamps: the one made with it
// (0xC9DEE0) and the tribe's own (cTribe +0x19D4, SporeCoop::cTribe_ApplyGroundStamp 0xC91890: 50 m wide). The live
// Creature -> Tribe change and every load make the tribe's stamp (a load: for a village saved without it); the NPC
// tribe controller's forming and SpawnNpcTribe (a guest's copy of the host's) do not. So the games that saw a village
// made had one stamp there and a game that loaded the world later (a guest's rejoin, a host's reload) two: its ground
// 50 m round the village 5-8 m off (lab 20261112-094334: 7.95 m). The same stamp applied live gives the loaded ground
// exactly (lab: the host stamped it by hand, 0.00 m at every point). Fix: every game in Tribe gives a village without
// it the tribe's stamp through the game's own call, a second after it appeared. Off: the village keeps one stamp.
static bool g_village_stamp_fix = true;
COOP_FIX("tribe.village_load_stamp", "BUG-0947", g_village_stamp_fix,
         "tribe: a village made during play gets the ground stamp a load of the world gives it (a rejoining guest's ground round it was 5-8 m off)");
static uint32_t g_village_stamps;
constexpr uintptr_t kTribeStampOff = 0x19D4, kTribeStampPropOff = 0x2D4;
static void village_stamps_tick(double now)
{
    static double last;
    static std::unordered_map<void*, double> seen; // tribe -> first seen without its stamp
    if (now - last < 0.5 && now >= last)
        return;
    last = now;
    if (!g_village_stamp_fix || !a_TribeGroundStamp || game::mode_id() != modes::kTribe) {
        seen.clear();
        return;
    }
    std::unordered_map<void*, double> next;
    for (void* t : all_tribes()) {
        if (!skg::readable((uint8_t*)t + kTribeStampOff, 4) || F<uint32_t>(t, kTribeStampOff) || !F<void*>(t, kTribeStampPropOff))
            continue;
        auto it = seen.find(t);
        double since = it == seen.end() ? now : it->second;
        if (now - since < 1.0) { // (the live change makes it itself right after the village)
            next[t] = since;
            continue;
        }
        thiscall<void>(a_TribeGroundStamp, t);
        g_village_stamps++;
        net::Vec3 p = tribe_pos(t);
        H->log(M, SK_INFO, "tribe: the village at (%.0f %.0f %.0f) made during play gets the ground stamp a load gives it: id %u (BUG-0947)",
               p.x, p.y, p.z, F<uint32_t>(t, kTribeStampOff));
    }
    seen.swap(next);
}

// BUG-0576: the goal bar full (cPlayer +0x10F0 = +0x10F4), then the message 0x5CC2589 the stage's listener 0xCD81F0
// takes after a goal: with the bar full it shows the HUD's advance button (window 0x6454B47), whose click
// (TribeHutUI_HandleMessage, bar / need >= 1) plays the stage card and TRG2CVG_PreEditor, then the City Hall editor
// (docs/re/tribe.md#tribe-civ-transition)
static bool fill_goal_bar(float& done_out, float& need_out)
{
    uintptr_t nmg = H->sym("Simulator::cGameNounManager::Get"), get = H->sym("App::IMessageManager::Get");
    void* nm = nmg ? skg::cdecl_call<void*>(nmg) : nullptr;
    void* p = nm && skg::readable((uint8_t*)nm + 0x74, 4) ? F<void*>(nm, 0x74) : nullptr;
    void* mm = get ? skg::cdecl_call<void*>(get) : nullptr;
    if (game::mode_id() != modes::kTribe || !p || !skg::readable((uint8_t*)p + 0x10F0, 8) || !mm)
        return false;
    float& done = *(float*)((uint8_t*)p + 0x10F0);
    float need = F<float>(p, 0x10F4);
    if (need < 1)
        need = 1, *(float*)((uint8_t*)p + 0x10F4) = need;
    done = need;
    skg::vcall<void>(mm, 0x18 / 4, 0x5CC2589u, (void*)nullptr, (void*)nullptr, 0); // MessagePost
    done_out = done, need_out = need;
    return true;
}

// BUG-9343 (5R A, a Civ start from a Tribe era, as BUG-9336's Creature start): the start crossing's game ends its Tribe
// stage the game's own way: the bar full (fill_goal_bar), then its advance button pressed through the HUD's handler
// with a button click message (msg +8 0x287259F6, +0xC the control id), as a player's click: the stage card, the
// cinematic, the City Hall and vehicle editors, Civ. The press waits for the button to show (the message takes a
// frame) and for the handler object (any message through the HUD's handler), 30 s at most
static double g_adv_press_at, g_adv_until;
static unsigned g_adv_asked, g_adv_pressed, g_adv_missed;
static std::string g_adv_last;
constexpr uint32_t kAdvanceButton = 0x06454B47u;
bool stage_end_request()
{
    float done = 0, need = 0;
    if (!o_HutUI || !fill_goal_bar(done, need))
        return false;
    const double now = H->time_seconds();
    g_adv_press_at = now + 1.0;
    g_adv_until = now + 30.0;
    g_adv_asked++;
    g_adv_last = "bar full, the advance button to press";
    H->log(M, SK_INFO, "tribe: the start crossing asks the Tribe stage's end: goal %.0f / %.0f (BUG-9343)", done, need);
    return true;
}
static void advance_press_tick(double now)
{
    if (g_adv_press_at <= 0 || now < g_adv_press_at)
        return;
    if (now > g_adv_until || game::mode_id() != modes::kTribe) {
        g_adv_press_at = 0;
        g_adv_missed++;
        g_adv_last = "the advance button was not pressed (not shown, or no HUD handler)";
        H->log(M, SK_WARN, "tribe: %s (BUG-9343)", g_adv_last.c_str());
        notify::show("Press the advance button (bottom right) to start the Civilization stage.", "info");
        return;
    }
    g_adv_press_at = now + 0.5; // (again until it can)
    H->run_outside_frame([](void*) {
        if (g_adv_press_at <= 0) return;
        sui::Win b = sui::find(sui::main_window(), kAdvanceButton);
        if (!b || !sui::visible(b) || !g_hut_self || !o_HutUI) return;
        sui::Msg m{b, 0, (int)sui::kMsgComponentActivated, kAdvanceButton, 0, 0, 0};
        g_adv_press_at = 0;
        g_adv_pressed++;
        g_adv_last = "the advance button pressed";
        H->log(M, SK_INFO, "tribe: the start crossing pressed the Tribe stage's advance button (BUG-9343)");
        o_HutUI(g_hut_self, b, &m);
    }, nullptr);
}
std::string stage_end_status()
{
    char b[200];
    snprintf(b, sizeof b, "tribe stage end (BUG-9343): asked %u, pressed %u, missed %u, hud handler %s, last: %s", g_adv_asked,
             g_adv_pressed, g_adv_missed, g_hut_self ? "seen" : "not seen", g_adv_last.empty() ? "-" : g_adv_last.c_str());
    return b;
}

void tick(double now)
{
    advance_press_tick(now); // BUG-9343
    persp_update(); // BUG-9153 (also puts the host's village back when the session or the stage ends)
    tribe_hunt_tick();
    if (is_guest() || g_go_paused)
        gameover_guest_tick(now); // BUG-0960 (also outside Tribe: the wait ends there)
    if (is_guest())
        pause_net_tick(now); // BUG-1101
    foreign_note_tick(now); // BUG-1087
    if (g_frame_tool.armed && is_guest())
        frame_tool_run();
    village_stamps_tick(now); // BUG-0947
    if (!active())
        return;
    g_cmd_world = modes::current_world();
    static double active_at, active_since;
    if (now - active_at > 1.0) // the stage just came back (a load, an editor): its world settles first
        active_since = now;
    active_at = now;
    if (is_host() && !g_cmd_held.q.empty() && now - active_since > net::HeldCommands::kSettle && game::mode_id() == modes::kTribe) // BUG-0693
        g_cmd_held.drain(modes::current_world(), now, [](const net::HeldCommands::Cmd& c) {
            net::Reader r(c.bytes.data(), c.bytes.size());
            H->log(M, SK_INFO, "tribe: a command of player %u held while away runs now", c.from);
            host_command(c.from, r);
        });
    auto_founders_tick(now);
    bind_founder_identities(now); // BUG-9135
    wrong_founder_tick(now); // BUG-9137
    drop_foreign_selection();
    away_conquest_tick(now); // BUG-0879 (guest)
    if (!is_host()) {
        // the own founder's rescue: seat 1 of two founders; BUG-9135: the seat whose downed member is this player's
        int own = g_multi_founders ? -1 : 1;
        for (int seat = 0; g_multi_founders && seat < (int)g_remote_rescues.size(); ++seat) {
            auto member = g_remote_rescues[seat].first ? g_gm.find(g_remote_rescues[seat].first) : g_gm.end();
            if (member != g_gm.end() && member->second.owner == C.sess->my_id()) { own = seat; break; }
        }
        if (own >= 0 && g_remote_rescues[own].first && g_remote_rescues[own].second > now && (give_up::held(H, now) || g_give_up_now)) {
            // BUG-9118: the guest founder is down and gives up (its seat in the action word, tribe_seats.h)
            send_cmd(CMD_GIVE_UP, {}, g_multi_founders ? (int)tribe_seats::seat_action(own) : 0, {}, {});
            g_give_up_now = false;
        }
        late_editor_first_tick(now); // BUG-9159
    }
    if (is_host()) {
        for (uint8_t p = 1; p < 0xFE; ++p) // BUG-9159: a partner who left is asked again when they come back
            if (g_editor_asked_at[p] && !net::is_player(*C.sess, p)) g_editor_asked_at[p] = g_late_editing_until[p] = 0;
        if (g_wipe_regroup && now - active_since > 3 && game::mode_id() == modes::kTribe) { // BUG-9320: the regroup
            if (g_regroup_pending && (g_campaign_epoch != g_regroup_epoch || now - g_regroup_asked > 20)) {
                g_regroup_pending = false;
                g_regroup_until = now + kRegroupSeconds;
                ++g_regroups;
            }
            static double next_withdraw; // the game's raid AI sends them back: the order again every 4 s
            const bool first = g_regroup_withdrawn != g_campaign_epoch;
            if (now < g_regroup_until && (first || now >= next_withdraw)) {
                g_regroup_withdrawn = g_campaign_epoch;
                next_withdraw = now + 4;
                const unsigned sent = regroup_withdraw();
                g_regroup_sent_home += sent;
                const unsigned own = first && g_regroup_villagers ? regroup_walk_home() : 0;
                g_regroup_walked_home += own;
                if (first) H->log(M, SK_INFO, "tribe: regroup after the party wipe: %u raider(s) of other villages walk home, %u "
                       "party villager(s) away from home walk home, founder huts and villagers take no outside blow for %.0f s;%s "
                       "(BUG-9320)", sent, own, g_regroup_until - now, founder_huts_line().c_str());
            }
        }
        static uint64_t huts_logged_epoch = ~0ull; // BUG-9320: the founder huts as each Tribe world settles
        if (huts_logged_epoch != g_campaign_epoch && now - active_since > 3 && founder_seats()) {
            huts_logged_epoch = g_campaign_epoch;
            H->log(M, SK_INFO, "tribe: founder huts after this world's load:%s (BUG-9320)", founder_huts_line().c_str());
        }
        founder_rescue_tick(now);
        g_give_up_now = false;
        home_respawn_tick(now); // BUG-9147
        host_tick(now);
        food_share_tick(now); // BUG-9154
        combat_tick(now);
        load_six_trial();
        outfit_tick(now);
        guest_birth_tick(now); // BUG-9299
        shared_hut_upgrade_tick(now);
        objective_backfill_tick(now);
        host_buildings(now);
        host_equipment(now);
        host_tools(now);
        host_relationships(now);
        host_npc_food(now);
        host_performances(now);
        resume_performance(now);
        host_campaign_tick(now);
    }
    else if (is_guest()) {
        outfit_tick(now);
        away_tree_end_tick(); // BUG-1084
        guest_tick(now);
        held_items_tick(now); // BUG-0906
        march_click(now);
    }
    coop_tick(now);
}

static uint32_t g_rx, g_rx_skipped, g_resets;

void on_message(uint8_t type, uint8_t from, net::Reader& r)
{
    if (type == net::MSG_TRIBE_COMBAT) {
        if (!active() || !is_guest() || from != 0 || r.u32() != modes::current_world()) return;
        uint16_t count = r.u16();
        if (!r.ok() || count > 2048 || r.left() != size_t(count)*6) return;
        std::map<uint16_t,float> next;
        for (unsigned i = 0; i < count; ++i) {
            auto id = r.u16();
            auto max_hp = r.f32();
            if (!id || !(max_hp > 0) || !std::isfinite(max_hp) || !next.emplace(id,max_hp).second) return;
        }
        g_remote_enemy_max = std::move(next);
        return;
    }

    if (type == net::MSG_TRIBE_LATE) { // BUG-9159: the host asks this player to make their creature in the editor
        const uint8_t kind = r.u8();
        const uint32_t world = r.u32();
        if (r.ok() && from == 0 && is_guest() && kind == 1 && world && world == modes::current_world()) {
            g_editor_asked_world = world;
            H->log(M, SK_INFO, "tribe: the host asks for a creature of our own: the creature editor opens (BUG-9159)");
        }
        return;
    }
    if (!g_ok)
        return;
    if (type == net::MSG_TRIBE_OUTFIT) { receive_outfit(from, r); return; }
    if (type == net::MSG_TRIBE_STATE) {
        g_rx++;
        if (!is_guest() || game::mode_id() != modes::kTribe)
            g_rx_skipped++;
    }
    if (type == net::MSG_TRIBE_STATE && from == 0 && is_guest() && game::mode_id() == modes::kTribe && !g_state_hold)
        guest_state(r);
    else if (type == net::MSG_TRIBE_VILLAGES && from == 0 && is_guest() && game::mode_id() == modes::kTribe && !g_state_hold)
        guest_villages(r); // W4 (BUG-9271)
    else if (type == net::MSG_TRIBE_BUILDINGS && from == 0 && is_guest() && game::mode_id() == modes::kTribe && !local_play())
        guest_buildings(r);
    else if (type == net::MSG_TRIBE_EQUIPMENT && from == 0 && is_guest() && game::mode_id() == modes::kTribe && !local_play())
        guest_equipment(r);
    else if (type == net::MSG_TRIBE_TOOLS && from == 0 && is_guest() && game::mode_id() == modes::kTribe && !local_play())
        guest_tools(r);
    else if (type == net::MSG_TRIBE_RELATIONSHIPS && from == 0 && is_guest() && game::mode_id() == modes::kTribe && !local_play())
        guest_relationships(r);
    else if (type == net::MSG_TRIBE_FOOD && from == 0 && is_guest() && game::mode_id() == modes::kTribe && !local_play())
        guest_npc_food(r);
    else if (type == net::MSG_TRIBE_PERFORMANCE && from == 0 && is_guest() && game::mode_id() == modes::kTribe && !local_play())
        guest_performances(r);
    else if (type == net::MSG_TRIBE_CMD && is_host() && game::mode_id() == modes::kTribe)
        host_command(from, r);
    else if (type == net::MSG_TRIBE_CMD && is_host() && g_cmd_hold_fix && r.left()) { // BUG-0693: run when back
        g_cmd_held.push(from, r.cur(), r.left(), g_cmd_world, H->time_seconds());
        H->log(M, SK_INFO, "tribe: a command of player %u held: this game is not in Tribe (mode %08X)", from, game::mode_id());
    }
}

// BUG-0217: forget the co-op mechanics' pointers of a world that is gone (no game call: the
// objects are freed). The epic and its herd are no longer ours to destroy or quiet.
// tribe.chiefs gates only the chief and pincer part; the epic part has its own switch
// (tribe.epic_herd) and runs whatever tribe.chiefs says (BUG-0214: one bug per switch)
static void forget_world_tables()
{
    g_combat_factions.clear();
    g_remote_enemy_max.clear();
    g_sent_enemy_max.clear();
    g_combat_poll = g_combat_resend = 0;
    g_combat_world = 0;

    g_outfit = {};
    g_votes = {};
    g_outfits = {};
    g_seat_food = unknown_food();
    g_found_pending.clear(); // BUG-9135
    g_founding_wait_player = 0xFF;
    g_bind_poll = 0;
    g_outfit_queued = false;
    g_outfit_poll = 0;
    g_outfit_settled = 0;
    g_hut_upgrade_queued = false;
    g_hut_upgrade_poll = 0;
    g_objective_backfill_queued = false;
    g_objective_backfill_poll = 0;
    g_auto_found_at = 0;
    g_auto_found_entered = H ? H->time_seconds() : 0; // BUG-9137
    g_auto_found_queued = g_auto_found_refresh = false;
    g_auto_found_manual_off = false;
    g_auto_found_created = {};
    g_auto_found_notice.clear();
    g_building_received.clear();
    g_equipment_received.clear();
    g_tools_received.clear();
    g_tool_unlocks = 0;
    g_relationships_received.clear();
    g_local_factions.clear();
    g_faction_world = 0;
    g_relationships_sent = 0;
    g_npc_food_sent = 0;
    g_npc_food_received = 0;
    g_performances.clear(); g_performance_received = 0; g_performance_seen = 0; g_performance_sent = 0;
    g_perform_click = false;
    g_pending_performance = {};
    g_performance_rewarded.clear();
    g_village_defeats.clear();
    g_campaign_unlocks = 0;
    g_campaign_segments = 0;
    g_six = {}; g_six_loaded = false;
    g_perform_dispatch = {};
    g_campaign_observed = false;
    g_campaign_refresh_at = 0;
    g_campaign_poll_at = 0;
    ++g_campaign_epoch;
    g_campaign_targets.clear();
    g_build_kind = 0;
    g_restore_village_orders = true;
    g_founder_rescues = {};
    g_own_village = nullptr; // BUG-9152: a world change frees the old villages
    g_persp_host = nullptr;  // BUG-9153: the game's own teardown let go of both villages
    g_share_village.fill(nullptr); // BUG-9154
    g_persp_cam_pending = true;    // BUG-9153: the new world's set-up looks at the host's village
    g_rack_asked = {};
    g_remote_rescues = {};
    g_epic_blows.clear(); // BUG-0515 diagnostics: keys are animals of the world left
    for (auto& chief : g_village_chief) chief = nullptr; // BUG-9303: the old world's villages are freed
    if (g_fix_chiefs) {
        g_chief_scale.clear();
        g_chief.clear();
        g_chief_saved.clear();
        g_pincer.clear();
        g_pincer_told.clear();
    }
    g_epic = nullptr;
    g_epic_herd = nullptr;
    g_epic_hitters.clear();
    if (g_fix_epic_herd)
        g_epic_next = 0; // BUG-0067: the first epic of the next session comes after 8 minutes again
}

// the co-op mechanics' tables of game pointers (chiefs, pincer, epic): a new session or world
// must not inherit them (BUG-0081: a former chief's size was restored through a freed pointer)
static void clear_coop_tables(bool restore)
{
    if (restore) {
        if (g_fix_chiefs)
            restore_chief_scales(nullptr); // the chiefs are plain members again after the session
        // the co-op epic ends with the session (BUG-0121: not left in the solo game and its saves)
        if (g_fix_epic_herd && g_epic && game::mode_id() == modes::kTribe && epic_listed())
            game::destroy_creature(g_epic);
        epic_herd_release();
    }
    forget_world_tables();
}

// BUG-0121: the host saves (pause menu, quit, the world sent to a joining guest): a live co-op epic
// and its herd's spawning must not go into the save, where a load brought it back as an untracked
// epic. The epic leaves without a reward; the next one comes a minute later.
void before_save()
{
    if (!g_ok || !g_fix_epic_herd || !g_epic || game::mode_id() != modes::kTribe)
        return;
    if (epic_listed())
        game::destroy_creature(g_epic);
    g_epic = nullptr;
    g_epic_hitters.clear();
    epic_herd_release();
    g_epic_saved_out++;
    double now = H->time_seconds();
    if (g_epic_next < now + 60)
        g_epic_next = now + 60;
    if (C.notice && is_host())
        C.notice("the epic creature went away");
}

void on_session_end()
{
    persp_restore("session end"); // BUG-9153 (also the mod's unload)
    g_cmd_held.clear(); // BUG-0693
    g_hold_seen.clear(); // BUG-0906
    for (auto& [c, t] : g_detached) // BUG-0667: the bodies stay in this world; the game tears them down later
        if (game::object_alive(c))
            restore_body_tribe(c, t);
    g_detached.clear();
    g_bt_frozen.clear();
    g_bt_freeze_at.clear();
    g_bt_local.clear(); // (g_left_tribe stays until the world goes: its citizens are torn down later)
    theme_forget(); // BUG-0568
    party_forget(); // BUG-0646
    baby_forget(); // BUG-0671
    clear_coop_tables(true);
    std::fill(std::begin(g_late_editing_until), std::end(g_late_editing_until), 0.0); // BUG-9159
    std::fill(std::begin(g_editor_asked_at), std::end(g_editor_asked_at), 0.0);
    g_editor_first_opened_world = g_editor_asked_world = 0;
    g_food_cycle = -1;
    g_guest_order_mode = false;
    g_extra_since = -1;
    g_guest_orders_held = g_repair_requested = g_repair_served = false;
    g_march_until = 0;
    g_order_roster = {};
    g_split_for.clear();
    g_hm.clear();
    g_hm_by_id.clear();
    for (auto& [id, g] : g_gm) // BUG-0946: no air hold left on a mirror (a pointer compare only)
        if (g.air)
            game::air_hold(g.c, false);
    g_gm.clear();
    g_cyc.reset();
    g_cycle_ids.clear();
    g_gid_of.clear();
    g_npc_tribe_made.clear(); // BUG-0381
    g_npc_tribe_tried.clear();
    g_player_members_seen = 0;
    if (g_world_map_fix)
        g_local_tribe_of.clear(); // BUG-0672: the old world's tribes are freed; the next tribe state maps the new ones
}

// a world of the Tribe stage is gone (a load, a received world, the stage left, the game-over
// bounce back): every pointer of it is forgotten, with no game call (BUG-0217: no longer through
// on_session_end, whose restoring clear would touch the old world if the order ever changed)
void on_world_change()
{
    theme_forget(); // BUG-0568
    party_forget(); // BUG-0646
    baby_forget(); // BUG-0671
    g_resets++;
    g_food_cycle = -1;
    g_guest_order_mode = false;
    g_extra_since = -1;
    g_guest_orders_held = g_repair_requested = g_repair_served = false;
    g_march_until = 0;
    g_order_roster = {};
    forget_world_tables(); // every citizen of the old world is freed: nothing to restore
    g_detached.clear(); // (BUG-0667: freed with the world)
    g_left_tribe.clear();
    g_bt_local.clear();
    g_split_for.clear();
    g_hm.clear();
    g_hm_by_id.clear();
    for (auto& [id, g] : g_gm) // BUG-0946: no air hold left on a mirror (a pointer compare only)
        if (g.air)
            game::air_hold(g.c, false);
    g_gm.clear();
    g_cyc.reset();
    g_cycle_ids.clear();
    g_gid_of.clear();
    g_npc_tribe_made.clear(); // BUG-0381
    g_npc_tribe_tried.clear();
    g_player_members_seen = 0;
}

// BUG-0217: which Tribe world is open. Before, any frame without the stage's local entity (every
// editor: no adapter) counted as a world change, so an editor visit dropped the live co-op epic
// untracked into the share save that follows. Now: the stage counter (game::stage_epoch: a load,
// a received world, another stage), leaving Tribe for a mode that is not an editor, and the
// in-stage signals (another player tribe object, another save name). Limit: a reload of the same
// save that reuses the player tribe's address and never shows a non-stage frame is not seen.
// `coop.fix tribe.editor_world off`: the old trigger (coop.cpp avatar_change_check).
static bool g_fix_editor_world = true;
COOP_FIX("tribe.editor_world", "BUG-0217", g_fix_editor_world, "tribe: an editor visit keeps the world (the co-op epic stays tracked)");
static stage_epoch::Watch g_world_watch;
static bool g_world_left = true; // the Tribe world is not open (forgotten when it was left)
static uint32_t g_world_checks_fired;

bool editor_world_fix() { return g_fix_editor_world; }

void world_check()
{
    if (!g_fix_editor_world) {
        g_world_watch = {};
        g_world_left = true;
        return;
    }
    uint32_t m = game::mode_id();
    bool in = m == modes::kTribe;
    bool editor = m == modes::kEdit || m == modes::kEditor;
    if (editor && is_host())
        for (auto& vote : g_votes) // every partner seat's vote (BUG-9135)
            if (vote.token) { vote.host_entered = true; g_outfit_settled = 0; }
    void* pt = in && g_ok ? player_tribe() : nullptr;
    bool ch = stage_epoch::changed(g_world_watch, game::stage_epoch(modes::kTribe), in, pt,
                                   in ? modes::current_world() : 0);
    bool fire = false;
    if (!in && !editor) { // the Tribe world is gone (menu, load, another stage)
        fire = !g_world_left;
        g_world_left = true;
    } else if (in) {
        fire = ch && !g_world_left; // a new world while one was open (in-stage signals)
        g_world_left = false;
    }
    if (fire) {
        g_world_checks_fired++;
        if (g_ok)
            H->log(M, SK_INFO, "tribe: the world changed (mode %08X, epoch %u)", m, game::stage_epoch(modes::kTribe));
        on_world_change();
    }
}

void* player_chief()
{
    void* t = g_ok ? player_tribe() : nullptr;
    void* c = t && skg::readable(t, kNativeLeaderOff + 4) ? F<void*>(t, kNativeLeaderOff) : nullptr;
    return c && game::object_alive(c) ? c : nullptr;
}

bool center(net::Vec3& pos)
{
    void* t = g_ok ? player_tribe() : nullptr;
    if (!t)
        return false;
    pos = tribe_pos(t);
    return true;
}

void for_each_owned(void (*fn)(void* citizen, uint8_t owner, void* user), void* user)
{
    void* t = active() ? player_tribe() : nullptr;
    if (!t)
        return;
    for (void* c : members(t)) {
        uint8_t o = owner_of(c);
        if (o != 0xFF && o != 0xFE)
            fn(c, o, user);
    }
}

void for_each_tracked(void (*fn)(const TrackMember& m, void* user), void* user)
{
    if (!active())
        return;
    if (is_host()) {
        for (auto& [c, hm] : g_hm)
            if (hm.owner < 0xFE && game::object_alive(c))
                fn({hm.id, hm.owner, c, nullptr, drive::speed(game::velocity(c)), 0, nullptr}, user);
        return;
    }
    double now = H->time_seconds();
    for (auto& [id, g] : g_gm) {
        if (g.owner >= 0xFE || !mirror_ok(g) || now - g.seen > 3.0) // (BUG-0955)
            continue;
        fn({id, g.owner, g.c, &g.aim, g.aim_speed, (uint16_t)g.ds.teleports, &g.ds.drawn}, user);
    }
}

std::string member_brief(void* c)
{
    if (!c || !game::object_alive(c) || !skg::readable(c, 0x1040))
        return "gone";
    char b[160];
    snprintf(b, sizeof b, "bt=%08X hp=%.0f dead=%d age=%u tool=%d item=%d leader=%d", bt_node(c), game::health(c),
             (int)game::is_dead(c), F<uint8_t>(c, kAgeOff), F<int>(c, kHeldToolOff), F<int>(c, kHeldItemOff), (int)is_leader(c));
    return b;
}

void for_each_diag(void (*fn)(const char* key, const net::Vec3& p, void* user), void* user)
{
    if (!active() || is_host())
        return;
    double now = H->time_seconds();
    char k[8];
    for (auto& [id, g] : g_gm) {
        if (!mirror_ok(g) || now - g.seen > 3.0 || g.buf.empty()) // (BUG-0955)
            continue;
        snprintf(k, sizeof k, "a%u", (unsigned)id);
        fn(k, g.aim, user);
        snprintf(k, sizeof k, "r%u", (unsigned)id);
        fn(k, g.buf.raw_lead(now), user);
        snprintf(k, sizeof k, "l%u", (unsigned)id);
        fn(k, net::Vec3{(float)g.buf.late_behind(now), g.buf.lead_off() ? 1.f : 0.f, g.ds.last_err}, user);
    }
}

std::string status()
{
    char b[1024];
    if (C.sess && C.sess->role() == net::Role::Host)
        snprintf(b, sizeof b, "tribe(host): members=%u cmds_done=%u rejected=%u gifts=%u unselected=%u bodies_sent=%u village_captions_closed=%u member_moves=%u/%u cmd_gone=%u guest_missions=%u "
                 "commander=%u founder_guest=%08X outfit_guest=%08X founder_repairs=%u\n",
                 (unsigned)g_hm.size(), g_cmds_done, g_cmds_rejected, g_gifts, g_unselected, g_bodies_sent, g_village_captions_closed,
                 g_member_moves, g_member_moves_unowned, g_cmd_gone, g_guest_missions,
                 (unsigned)(g_multi_founders ? player_of_seat(1) : village_commander()),
                 g_order_roster.guest().species, g_outfits.current(1), g_wrong_founder_repairs);
    else
        snprintf(b, sizeof b,
                 "tribe(guest): mirrors=%u spawned=%u removed=%u cmds_sent=%u rx=%u skipped=%u resets=%u "
                 "local_tribes=%u player_tribe=%p unselected=%u incomplete=%u older_chunks=%u ai_skipped=%u/%u away_orders=%u local=%d mirror_walks=%u timed=%u "
                 "npc_tribes_made=%u failed=%u mirror_grounded=%u ours=%u/%u save_stripped=%u/%u forms_blocked=%u forms_run=%u unmapped_removed=%u bodies_detached=%u teardown_restored=%u slot_null_skipped=%u teardown_tribe_back=%u teardown_bt_emptied=%u map_stale_skipped=%u join_bodies=%u mirrors_grown=%u away_trees_ended=%u\n",
                 (unsigned)g_gm.size(), g_spawned, g_removed, g_cmds_sent, g_rx, g_rx_skipped, g_resets,
                 (unsigned)all_tribes().size(), player_tribe(), g_unselected, g_incomplete, g_cyc.older, g_bt_skipped, g_bt_calls, g_away_orders, (int)local_play(),
                 g_mirror_walks, g_mirror_timed, g_npc_tribes_made, g_npc_tribes_failed, g_mirror_grounded, (unsigned)g_ours_c.size(),
                 (unsigned)g_ours_t.size(), g_save_stripped, g_save_saves, g_forms_blocked, g_forms_run, g_unmapped_removed, g_bodies_detached, g_teardown_restored, g_slot_null_skipped, g_teardown_tribe_back,
                 g_teardown_bt_emptied, g_map_stale_skipped, g_join_bodies, g_mirrors_grown, g_away_trees_ended);
    std::string out = b;
    if (C.sess && C.sess->role() == net::Role::Host && founder_seats()) { // BUG-9135: every founder seat
        snprintf(b, sizeof b, "tribe founders: multi=%d seats=%u made=%u at_nest=%u identities_bound=%u pending=%u one_entry_reload=%d "
                 "entry_foundings=%u entry_releases=%u\n", (int)g_multi_founders, (unsigned)founder_seats(), g_found_made, g_found_at_nest,
                 g_identities_bound, (unsigned)g_found_pending.size(), (int)g_one_entry_reload, g_entry_foundings, g_entry_releases);
        out += b;
        // roadmap phase 4: the partner waiting for a creature of their own, the catch-ups of late villages
        snprintf(b, sizeof b, "tribe late: prompt=%d skip=%d catch_up=%d stand_in=%d made=%u swapped=%u catch_ups=%u members_added=%u racks_added=%u waiting=%u\n",
                 (int)g_late_prompt, (int)g_founding_skip, (int)g_late_catch_up, (int)g_stand_in, g_stand_ins_made, g_stand_ins_swapped,
                 g_catch_ups, g_catch_up_members, g_catch_up_racks,
                 (unsigned)g_founding_wait_player);
        out += b;
        for (int seat = 0; seat < (int)founder_seats(); ++seat) {
            const auto& f = g_order_roster.entries[seat];
            snprintf(b, sizeof b, "  seat %d: species=%08X faction=%08X identity=%08X commander=%u outfit=%08X village=%d food=%.2f\n",
                     seat, f.species, f.faction, (unsigned)(f.player >> 32), (unsigned)player_of_seat(seat),
                     g_outfits.current((size_t)seat), founder_village(seat) ? 1 : 0, g_seat_food[seat]);
            out += b;
        }
    }
    out += "tribe building health applied=" + std::to_string(g_building_applied) + "\n";
    out += "founder population rewinds held=" + std::to_string(g_founder_rewinds_held) + " guest population events held=" +
           std::to_string(g_guest_pops_held) + "\n";
    out += "tribe cleared-species layouts deferred=" + std::to_string(g_layout_deferred) + "\n";
    if (village_orders()) out += "founder worlds: native village formation skipped=" + std::to_string(g_form_skipped) +
                                " guest orders held=" + std::to_string(g_guest_orders_held) + "\n";
    if (!g_last_cmd.empty())
        out += "tribe last order: " + g_last_cmd + "\n";
    out += "tribe ui mode=" + std::to_string(ui_mode()) + " (0 social, 1 attack)\n";
    if (!g_last_local.empty())
        out += "tribe last local order: #" + std::to_string(g_local_orders) + " " + g_last_local + "\n";
    snprintf(b, sizeof b, "tribe game over wait: host_up=%d why=%u hut_ups=%u sent=%u paused=%d pauses=%u resumes=%u (BUG-0960, BUG-1081); host pauses told %u (BUG-1086); foreign clicks %u told %u (BUG-1087); body cards off %u (BUG-0961); unsent holds ended %u (BUG-0962)\n",
             (int)g_go_host_up, (unsigned)g_go_why, g_go_hut_ups, g_go_sent, (int)g_go_paused, g_go_pauses, g_go_resumes, g_hp_ups,
             g_foreign_clicks, g_foreign_told, g_body_cards, g_hold_only_ended);
    out += b;
    snprintf(b, sizeof b, "tribe pause net: releases=%u rebalanced=%u standing=%.0f s (BUG-1101)\n", g_net_releases,
             g_net_rebalanced, g_net_since ? H->time_seconds() - g_net_since : 0.0);
    out += b;
    std::string chiefs;
    for (auto& [o, c] : g_chief)
        chiefs += " " + std::to_string(o) + ":#" + std::to_string(member_id(c));
    snprintf(b, sizeof b,
             "tribe co-op: pincer=%u aura=%u chief_rescues=%u duet=%u heals=%u epics=%u epic_kills=%u epic=%p "
             "chiefs=%s spread=%u placed=%u place_walking=%u\n",
             g_pincer_hits, g_aura_hits, g_chief_rescues, g_duet_ticks, g_heals, g_epics, g_epic_kills, g_epic,
             chiefs.c_str(), g_spread_moves, g_placed, g_place_walking);
    out += b;
    // the chiefs' size in the game (spatial GetScale / their own scale) and the lifetime checks
    std::string scales;
    {
        game::LiveScope live; // BUG-0919: a chief of the last tick is asked only when the game's list has it now
        for (auto& [o, c] : g_chief) {
            auto it = g_chief_scale.find(c);
            char sb[32];
            bool ok = !npc::entries_listed() || game::listed(c);
            snprintf(sb, sizeof sb, ok ? " %u:%.2f" : " %u:gone", o,
                     ok && it != g_chief_scale.end() && it->second > 0 ? game::scale(c) / it->second : 0.f);
            scales += sb;
        }
    }
    snprintf(b, sizeof b,
             "tribe lifetime: chief_restores=%u chief_gone=%u chief_bad_calls=%u spawns_blocked=%u mirror_out_passed=%u fix_chiefs=%d "
             "fix_gameover=%d knocked_out=%u ko_replaced=%u mirror_blows_kept=%u epic_herd_reused=%u epic_saved_out=%u chief_scale=%s\n",
             g_chief_restores, g_chief_gone, g_chief_bad_calls, g_spawns_blocked, g_mirror_out_passed, (int)g_fix_chiefs, (int)g_fix_gameover,
             g_ko_shown, g_ko_replaced, g_mirror_blows_kept, g_epic_herd_reused, g_epic_saved_out, scales.c_str());
    return out + b;
}

// ---- debug (tests): orders through the same hooked functions the UI uses ----
static bool g_fix_act_check = true;
COOP_FIX("tribe.act_check", "BUG-0260", g_fix_act_check, "tribe: coop.tribe act refuses a tool / hut action on a member (tests)");
static bool act_needs_object(int action) { return action == 3 || action == 12 || action == 15 || action == 24; }

static void* local_of(uint16_t id)
{
    if (C.sess && C.sess->role() == net::Role::Host) {
        auto it = g_hm_by_id.find(id);
        return it == g_hm_by_id.end() ? nullptr : it->second;
    }
    auto it = g_gm.find(id);
    return it == g_gm.end() || !mirror_ok(it->second) ? nullptr : it->second.c; // (BUG-0955)
}

bool near_member(const net::Vec3& p, float radius)
{
    struct Ctx { const net::Vec3* p; float r; uint8_t me; bool hit; } ctx{&p, radius, (uint8_t)(C.sess ? C.sess->my_id() : 0), false};
    for_each_owned([](void* c, uint8_t owner, void* user) {
        auto* q = (Ctx*)user;
        if (!q->hit && owner == q->me && net::dist(game::position(c), *q->p) < q->r)
            q->hit = true;
    }, &ctx);
    return ctx.hit;
}

std::vector<net::Vec3> local_member_positions()
{
    std::vector<net::Vec3> v;
    std::pair<std::vector<net::Vec3>*, uint8_t> ctx{&v, C.sess ? C.sess->my_id() : 0};
    for_each_owned([](void* c, uint8_t owner, void* user) {
        auto* p = (std::pair<std::vector<net::Vec3>*, uint8_t>*)user;
        if (owner == p->second)
            p->first->push_back(game::position(c));
    }, &ctx);
    return v;
}

// BUG-0171 (0.7.11 N1): the dead-victim stop of the test commands' hits as a lab switch; off: blows on a victim at
// hp 0 or dead go through TakeDamage as before ba9dc46 (coop_tribe_epic_dying.py)
static bool g_fix_hit_dead = true;
COOP_FIX("tribe.hit_dead", "BUG-0171", g_fix_hit_dead, "tribe: the test commands' blows stop at a dead victim (no TakeDamage on hp 0)");

std::string debug(const std::vector<std::string>& a)
{
    // tests (BUG-9135 roadmap phase 4): the late joiner's state on this game (guest: the Co-op window's prompt; host:
    // who waits for a creature of their own, the catch-ups made)
    if (a.size() == 1 && a[0] == "late") {
        char line[300];
        if (is_guest())
            snprintf(line, sizeof line, "late prompt=%d has_village=%d plays_own=%d in_world=%.0f s switch=%d", late_prompt(),
                     (int)guest_has_village(), (int)creations::plays_own_creature(), H->time_seconds() - g_auto_found_entered,
                     (int)g_late_prompt);
        else
            snprintf(line, sizeof line, "late waiting=%u line='%s' skipped='%s' catch_ups=%u members_added=%u racks_added=%u skip=%d catch_up=%d",
                     (unsigned)g_founding_wait_player, founding_wait_line().c_str(), g_found_skip, g_catch_ups, g_catch_up_members,
                     g_catch_up_racks, (int)g_founding_skip, (int)g_late_catch_up);
        std::string out = line;
        if (is_host()) { // BUG-9159: each unseated partner's wait and why
            const double now = H->time_seconds();
            for (uint8_t p : party::unseated_partners(g_order_roster, founder_creature_match)) {
                const uint32_t creature = creations::player_key(p, creations::kCreature).instance;
                snprintf(line, sizeof line,
                         "\n  player %u: wait=%d creature=%08X species=%d entered=%.0f s ago key_changed=%.0f s ago here=%d "
                         "editing=%.0f s asked=%.0f s ago",
                         (unsigned)p, (int)founding_wait(p, now), creature, (int)(creations::player_species(p) != nullptr),
                         now - g_auto_found_entered, now - creations::player_key_changed_at(p, creations::kCreature),
                         (int)(C.here && C.here(p)), g_late_editing_until[p] > now ? g_late_editing_until[p] - now : 0.0,
                         g_editor_asked_at[p] ? now - g_editor_asked_at[p] : -1.0);
                out += line;
            }
        }
        return out;
    }
    // tests (BUG-9135 phase 4, decision 5): every village of this game as the catch-up compares them (the game's own
    // objects: on a guest its loaded world, not the host's state): faction, species, hut level, living members by age,
    // rack kinds (bit k: kind k; 10 the fire pit)
    if (a.size() == 1 && a[0] == "shapes") {
        if (!active()) return "Open the tribal planet first.";
        std::string out;
        void* home = player_tribe();
        for (void* t : all_tribes()) {
            const auto v = village_shape(t);
            char row[200];
            snprintf(row, sizeof row, "village faction=%08X species=%08X player=%d level=%d adults=%u babies=%u racks=%03X\n",
                     F<uint32_t>(t, 0x30), tribe_info(t).key.instance, (int)(t == home), v.level, v.adults, v.babies, (unsigned)v.tools);
            out += row;
        }
        return out.empty() ? "No villages." : out;
    }
    // hut_level <0..4>: test setup (BUG-9135 phase 4), the host's village at an earned hut level, through the native
    // upgrade pair shared_hut_upgrade uses (outside the frame); shared_hut_upgrade then gives it to every partner
    if (a.size() == 2 && a[0] == "hut_level") {
        const int level = atoi(a[1].c_str());
        if (!active() || !is_host() || level < 0 || level > tribe_late::kMaxLevel) return "Set a level 0 to 4 on the Tribal host.";
        H->run_outside_frame([](void* context) {
            const int level = (int)(intptr_t)context;
            void* home = player_tribe();
            uintptr_t set = H->sym("SporeCoop::Community_SetLevel"), refresh = H->sym("SporeCoop::Tribe_UpdateHutModel");
            if (!active() || !home || !intact_village(home) || !set || !refresh) return;
            thiscall<void>(set, home, level);
            thiscall<void>(refresh, home);
            H->log(M, SK_INFO, "tribe: test hut level %d on the host's village", level);
        }, (void*)(intptr_t)level);
        return "Hut level " + std::to_string(level) + " queued for the host's village.";
    }
    if (!a.empty() && a[0] == "villages_apart") { // tests (W4, BUG-9271): villages_apart [on|off]: always on its own
        if (a.size() > 1)
            g_villages_apart_test = a[1] == "on";
        return "village table apart: test " + std::string(g_villages_apart_test ? "on" : "off") + ", parts sent " +
               std::to_string(g_vt_sent) + ", got " + std::to_string(g_vt_got) + ", used " + std::to_string(g_vt_used) +
               ", complete table " + std::to_string(g_vt_ready.complete ? g_vt_ready.total : 0) + " villages";
    }
    if (a.size() == 1 && a[0] == "planned_sites") {
        if (!active() || !is_host()) return "Open a hosted Tribal campaign.";
        const auto rules = world::rules_for_largest_party(); // (BUG-9266)
        const size_t target = world::rules_for_current().seats + rules.rival_target(5);
        if (target > 128) return "The requested site count exceeds the placement probe limit.";
        std::vector<net::Vec3> sites;
        for (auto village : all_tribes()) sites.push_back(tribe_pos(village));
        const size_t existing = sites.size();
        for (size_t i = 0; i < sites.size() && sites.size() < target; ++i)
            add_clear_sites(sites[i],sites,target);
        std::string out = "terrain sites " + std::to_string(sites.size()) + "/" + std::to_string(target) +
                          ", live villages " + std::to_string(existing) + "\n";
        for (size_t i = existing; i < sites.size(); ++i) {
            char line[96];
            snprintf(line,sizeof line,"clear %.2f %.2f %.2f\n",sites[i].x,sites[i].y,sites[i].z);
            out += line;
        }
        return out;
    }
    if (a.size() == 2 && a[0] == "combat_hp") {
        const auto id = uint16_t(strtoul(a[1].c_str(),nullptr,10));
        // Use the current native village member list, including the guest's
        // live mirror bindings, instead of dereferencing a saved pointer.
        for (auto t : all_tribes()) for (auto c : members(t)) {
            if (member_id(c) != id || !is_citizen(c) || !game::object_alive(c)) continue;
            char text[150];
            snprintf(text,sizeof text,"member %u hp=%.3f max=%.3f faction=%08X founder=%u native=%.3f",
                     id,game::health(c),game::max_health(c),F<uint32_t>(t,0x30),founder_village(t) ? 1u : 0u,creature_hp::native_citizen_max(c));
            return text;
        }
        return "No live Tribal member for this ID.";
    }
    if (a.size() == 1 && a[0] == "performance_orders" && active() && is_host()) {
        char line[160];
        snprintf(line, sizeof line, "sequence=%u target=%u requested=%u dispatched=%u records=%u deferred=%u",
                 g_perform_dispatch.sequence, g_perform_dispatch.target, g_perform_dispatch.requested,
                 g_perform_dispatch.dispatched, g_perform_dispatch.records, g_perform_dispatch.deferred ? 1u : 0u);
        return line;
    }
    if (a.size() == 2 && a[0] == "six_rival_trial") {
        if (!active() || !is_host() || !g_six_hook_ready || !g_order_roster.guest().faction)
            return "Requires the connected Tribal founder campaign.";
        load_six_trial();
        if (g_six.extra) return "Six-rival trial already active.";
        char* end = nullptr;
        const auto faction = (uint32_t)strtoul(a[1].c_str(), &end, 16);
        auto tribes = all_tribes();
        auto* player = tribal_player();
        // the founders and six NPC villages (two founders: eight)
        if (!player || tribes.size() != tribe_seats::villages_with(founder_seats(), 6) || !faction || !end || *end ||
            g_order_roster.contains_faction(faction) ||
            F<float>(player, 0x10F0) != 3.f || F<float>(player, 0x10F4) != 5.f ||
            std::none_of(tribes.begin(), tribes.end(), [&](void* t){ return F<uint32_t>(t, 0x30) == faction; }))
            return "Requires three earned victories, both founders and six distinct NPC factions.";
        founders::SixRivals trial{faction, 0, 0};
        if (!founders::save_six_rivals(world::current_game_key(), g_order_roster, trial, true))
            return "Could not create the six-rival trial record.";
        g_six = trial; g_six_loaded = true;
        return "Six-rival trial active.";
    }
    if (a.size() == 1 && a[0] == "npc_budget")
        return "native formation calls=" + std::to_string(g_form_calls) + " filtered=" +
               std::to_string(g_form_budget_filtered) + " last_total=" + std::to_string(g_form_budget_total);
    if (a.size() == 1 && a[0] == "outfits") {
        founders::Outfits saved;
        std::string error;
        bool ok = founders::read_outfits(world::current_game_key(), saved, error);
        char line[240];
        const OutfitVote& vote = is_host() ? g_votes[1] : g_outfit; // the host: seat 1's vote (more seats below)
        const double idle = vote.idle_since > 0 ? H->time_seconds() - vote.idle_since : 0; // BUG-9298
        snprintf(line, sizeof line, "outfits readable=%d home=%08X guest=%08X token=%u previous=%08X result=%08X ready=%d host_entered=%d pending=%d idle=%.0f timed_out=%u\n",
                 (int)ok, saved.current(0), saved.current(1), vote.token, vote.previous, vote.model,
                 (int)vote.ready, (int)vote.host_entered, (int)outfits_pending(), idle, g_outfit_votes_timed_out);
        std::string out = line;
        for (size_t seat = 2; is_host() && seat < founder_seats(); ++seat) { // BUG-9135
            snprintf(line, sizeof line, "  seat %u outfit=%08X token=%u previous=%08X result=%08X ready=%d host_entered=%d owner=%u\n",
                     (unsigned)seat, saved.current(seat), g_votes[seat].token, g_votes[seat].previous, g_votes[seat].model,
                     (int)g_votes[seat].ready, (int)g_votes[seat].host_entered, (unsigned)g_votes[seat].owner);
            out += line;
        }
        return out + (ok ? "" : error);
    }
    if (a.size() == 1 && a[0] == "births") { // BUG-9299: the guest births the host held, and the guest's guarded clicks
        char line[200];
        snprintf(line, sizeof line, "births gate=%d waiting=%u held=%u after_wait=%u expired=%u clicks_guarded=%u rejected=%u",
                 (int)g_guest_birth_gate, (unsigned)g_held_births.size(), g_births_held, g_births_after_wait,
                 g_births_wait_expired, g_birth_clicks_guarded, g_cmds_rejected);
        return line;
    }
    // tests of the co-op mechanics through the game's damage path (host): ids as in coop.tribe
    auto hit = [](void* victim, void* attacker, float dmg) {
        float before = F<float>(victim, 0x5E0);
        // a dead victim takes no more blows: the test loop went on hitting the dying epic (BUG-0171)
        if (g_fix_hit_dead && (before <= 0 || game::is_dead(victim)))
            return std::string("hp 0.00 -> 0.00 (dead)");
        // the combatant's TakeDamage (vt 0x18): the same path as a real blow, with our hooks
        // (the push vector: (0,0,0) as the game's own bites and strikes, docs/re/creature.md 3)
        static const float zero[3] = {0, 0, 0}; // the hit direction must not be null
        vcall<int>((uint8_t*)victim + 0x5A8, 0x18 / 4, dmg, 0xFFFFFFFFu, 0, zero,
                   attacker ? (uint8_t*)attacker + 0x5A8 : nullptr);
        char b[64];
        snprintf(b, sizeof b, "hp %.2f -> %.2f", before, F<float>(victim, 0x5E0));
        return std::string(b);
    };
    if (a.size() >= 3 && a[0] == "fix") { // fix chiefs|gameover 0|1: the code before BUG-0081 / BUG-0172 (tests)
        bool on = atoi(a[2].c_str()) != 0;
        if (a[1] == "chiefs")
            g_fix_chiefs = on;
        else if (a[1] == "gameover")
            g_fix_gameover = on;
        else if (a[1] == "ko")
            g_fix_ko = on;
        else if (a[1] == "epic_players")
            g_fix_epic_players = on;
        else if (a[1] == "epic_herd")
            g_fix_epic_herd = on;
        else if (a[1] == "away")
            g_fix_away = on;
        else
            return "usage: coop.tribe fix chiefs|gameover|ko|epic_players|epic_herd|away 0|1";
        return "fix " + a[1] + " " + (on ? "on" : "off");
    }
    if (a.size() >= 2 && a[0] == "ring") { // ring <id>: the HUD shows the target ring under member / NPC creature <id>
        void* c = local_of((uint16_t)atoi(a[1].c_str()));
        char b[96];
        snprintf(b, sizeof b, "ring=%d drawn=%u order=%p", (int)ring_shown(c), g_rings_drawn, g_ring.target);
        return c ? std::string(b) : std::string("no such member");
    }
    if (!a.empty() && a[0] == "stage_end") // tests (BUG-9343): the start crossing's Tribe stage end
        return stage_end_status();
    if (!a.empty() && a[0] == "advance") { // tests (BUG-0576): the goal bar full, the advance button shown
        float done = 0, need = 0;
        if (!fill_goal_bar(done, need))
            return "not possible here";
        char b[96];
        snprintf(b, sizeof b, "goal %.0f / %.0f, goal message posted", done, need);
        return b;
    }
    if (a.size() >= 2 && a[0] == "drop_chief") { // drop_chief <owner>: the chief leaves the tribe at once
        // (RemoveMember(c, destroy) as guest_state does for a mirror the host no longer sends):
        // BUG-0081, the next chiefs_tick must not call into it
        auto it = g_chief.find((uint8_t)atoi(a[1].c_str()));
        if (it == g_chief.end() || !it->second)
            return "no chief";
        void* c = it->second;
        uint16_t id = member_id(c);
        remove_member(c);
        return "dropped chief #" + std::to_string(id);
    }
    if (a.size() >= 2 && a[0] == "drop_member" && is_host()) { // drop_member <id>: tests (BUG-1053), the member leaves its
        // tribe at once (RemoveMember(c, destroy), as a fall or a raid's end); the host's table keeps it until the next tick
        void* c = local_of((uint16_t)atoi(a[1].c_str()));
        if (!c || !game::listed(c, 0x18EB4B7u))
            return "no such member";
        remove_member(c);
        char b[96];
        snprintf(b, sizeof b, "dropped member #%s %p listed_now=%d", a[1].c_str(), c, (int)game::listed(c, 0x18EB4B7u));
        return b;
    }
    if (a.size() >= 5 && a[0] == "guestcmd" && is_host()) { // guestcmd <from> <action> <target member id> <member id>:
        // tests (BUG-1053), a guest's order (MSG_TRIBE_CMD CMD_ACTION on a member as its target) handled here now, as
        // on_message does; then the ordered member's order record in the game
        uint16_t tid = (uint16_t)atoi(a[3].c_str()), mid = (uint16_t)atoi(a[4].c_str());
        auto ti = g_hm_by_id.find(tid);
        void* tc = ti == g_hm_by_id.end() ? nullptr : ti->second;
        net::Writer w;
        w.u8(CMD_ACTION);
        w.u8(1);
        w.u16(mid);
        w.u32((uint32_t)atoi(a[2].c_str()));
        Target t;
        t.kind = 1;
        t.id = tid;
        write_target(w, t);
        w.f32(0); w.f32(0); w.f32(0);
        uint32_t d0 = g_cmds_done, r0 = g_cmds_rejected;
        net::Reader r(w.data.data(), w.data.size());
        host_command((uint8_t)atoi(a[1].c_str()), r);
        auto mi = g_hm_by_id.find(mid);
        void* mc = mi == g_hm_by_id.end() ? nullptr : mi->second;
        char b[480];
        snprintf(b, sizeof b, "guestcmd: target #%u %p in_table=%d listed=%d ran=%u refused=%u | %s | member: ", tid, tc,
                 (int)(tc != nullptr), (int)(tc && game::listed(tc, 0x18EB4B7u)), g_cmds_done - d0, g_cmds_rejected - r0,
                 g_last_cmd.c_str());
        return std::string(b) + (mc && game::listed(mc, 0x18EB4B7u) ? ai_line(mc) : std::string("gone"));
    }
    if (a.size() >= 4 && a[0] == "caption_race") { // see caption_race (BUG-1101)
        g_race_msg = (uint32_t)strtoul(a[1].c_str(), nullptr, 16);
        g_race_post = a[2] == "post";
        g_race_before = a[3] == "before";
        return "armed " + a[1] + " " + a[2] + " " + a[3];
    }
    if (a.size() == 2 && a[0] == "cine" && a[1] == "upgrade") { // BUG-9318 tests: this game's own hut upgrade path
        H->run_outside_frame(+[](void*) { H->log(M, SK_INFO, "tribe: tests: %s", play_hut_upgrade().c_str()); }, nullptr);
        return "the hut upgrade (TRG_Upgrade with its actors) runs outside the frame";
    }
    if (a.size() >= 2 && a[0] == "cine") { // cine <name> (tests, BUG-1101): this game plays that cinematic, outside the frame
        static std::string name;
        name = a[1];
        H->run_outside_frame(
            +[](void*) {
                uintptr_t get = H->sym("Simulator::cCinematicManager::Get"),
                          play = H->sym("Simulator::cCinematicManager::PlayCinematic");
                void* cm = get ? skg::cdecl_call<void*>(get) : nullptr;
                if (cm && play)
                    thiscall<int>(play, cm, name.c_str(), 1, 1, 0, 0, 0);
                H->log(M, SK_INFO, "tribe: tests: played the cinematic %s (now %08X)", name.c_str(), world::cinematic_id());
            },
            nullptr);
        return "playing " + name;
    }
    if (a.size() >= 2 && a[0] == "stale_chief") { // stale_chief <id>: as if a former chief's freed block
        // now held this member (another tribe's citizen): the next chiefs_tick must leave it alone
        // (BUG-0081; before the fix it got the old chief's size, 2.0 here)
        void* c = local_of((uint16_t)atoi(a[1].c_str()));
        if (!c)
            return "no such member";
        g_chief_scale[c] = 2.f;
        return "stale chief entry for #" + a[1];
    }
    if (a.size() >= 2 && a[0] == "scale") { // scale <id>: the member's size in the game (spatial GetScale)
        void* c = local_of((uint16_t)atoi(a[1].c_str()));
        char b[64];
        snprintf(b, sizeof b, "scale %.3f", c ? game::scale(c) : 0.f);
        return c ? std::string(b) : std::string("no such member");
    }
    if (a.size() >= 4 && a[0] == "pincer" && is_host()) { // pincer <victim id>[,<victim id>...] <attacker id> <dmg>
        // (BUG-1083: several victims get their blows in this one call, i.e. in one frame, before any behaviour tick)
        void* at = local_of((uint16_t)atoi(a[2].c_str()));
        std::vector<void*> vs;
        for (size_t p = 0; p < a[1].size();) {
            size_t q = a[1].find(',', p);
            if (q == std::string::npos)
                q = a[1].size();
            void* v = local_of((uint16_t)atoi(a[1].substr(p, q - p).c_str()));
            if (!v)
                return "no such member";
            vs.push_back(v);
            p = q + 1;
        }
        if (vs.empty() || !at)
            return "no such member";
        std::string r;
        for (void* v : vs)
            r += (r.empty() ? "" : "; ") + hit(v, at, (float)atof(a[3].c_str()));
        return r;
    }
    if (!a.empty() && a[0] == "scales") { // the player tribe's members: size in the game / own size (BUG-0067)
        void* pt = game::mode_id() == modes::kTribe ? player_tribe() : nullptr;
        int n = 0, big = 0;
        float mx = 0;
        std::string list;
        for (void* c : pt ? members(pt) : std::vector<void*>{}) {
            float own = vcall<float>(c, 0x80 / 4, 0); // GetDesiredScale(int)
            if (own <= 0.01f || own > 10.f)
                continue;
            float r = game::scale(c) / own;
            n++;
            big += r > 1.15f;
            mx = std::max(mx, r);
            char e[48];
            snprintf(e, sizeof e, " %u:%.2f/%.2f", (unsigned)member_id(c), game::scale(c), own);
            list += e; // id:scale in the game/own size (tests, BUG-0152)
        }
        char b[96];
        snprintf(b, sizeof b, "scales members=%d big=%d max_ratio=%.2f", n, big, mx);
        return b + list;
    }
    if (a.size() >= 2 && a[0] == "epic" && a[1] == "herds") { // the game's epic herds and epic creatures (BUG-0121)
        struct Cnt {
            uintptr_t is_epic;
            int herds = 0, ours = 0, enabled = 0, epics = 0;
        } n{H->sym("SporeCoop::cCreatureAnimal_IsEpic")};
        game::for_each_object(
            [](void* o, uint32_t noun, void* u) {
                auto* n = (Cnt*)u;
                if (!game::object_alive(o))
                    return true;
                if (noun == game::kHerdNoun && skg::readable(o, 0x21C) && F<uint32_t>(o, 0x88) == kEpicArchetype) {
                    n->herds++;
                    n->ours += is_epic_herd_of_ours(o);
                    n->enabled += F<uint8_t>(o, 0x218) != 0;
                } else if (noun == 0x18EB45E && n->is_epic && !game::is_dead(o) && thiscall<bool>(n->is_epic, o))
                    n->epics++;
                return true;
            },
            &n);
        char b[192];
        snprintf(b, sizeof b, "epic herds=%d quiet_ours=%d enabled=%d live_epics=%d tracked=%p resets=%u world_changes=%u epoch=%u",
                 n.herds, n.ours, n.enabled, n.epics, g_epic, g_resets, g_world_checks_fired, game::stage_epoch(modes::kTribe));
        return b;
    }
    if (!a.empty() && a[0] == "airprobe") { // BUG-1082/1088 (diagnostics): members off their ground, every live epic
        // airprobe [min m]: one line per member of any tribe more than <min> m (default 1) over the terrain: id, owner,
        // height, node, locomotion mode +0x2B0, grounded byte +0x137, velocity, container +0x34, the nearest epic's distance
        float mn = a.size() > 1 ? (float)atof(a[1].c_str()) : 1.f;
        std::vector<void*> eps;
        uintptr_t is_epic = H->sym("SporeCoop::cCreatureAnimal_IsEpic");
        struct EU {
            uintptr_t is_epic;
            std::vector<void*>* v;
        } eu{is_epic, &eps};
        game::for_each_object(
            [](void* o, uint32_t noun, void* up) {
                auto* u = (EU*)up;
                if (noun == 0x18EB45E && game::object_alive(o) && !game::is_dead(o) && u->is_epic && thiscall<bool>(u->is_epic, o))
                    u->v->push_back(o);
                return true;
            },
            &eu);
        std::string out;
        char b[480];
        snprintf(b, sizeof b, "t=%.3f water=%.2f\n", H->time_seconds(), game::water_radius());
        out += b;
        for (void* e : eps) {
            net::Vec3 p = game::position(e), v = game::velocity(e);
            snprintf(b, sizeof b, "E %p pos=(%.2f %.2f %.2f) agl=%.2f lm=%d gr=%d v=(%.2f %.2f %.2f) scale=%.2f hp=%.0f ours=%d\n", e, p.x,
                     p.y, p.z, drive::over_ground(p), F<int>(e, 0x2B0), (int)F<uint8_t>(e, 0x137), v.x, v.y, v.z, game::scale(e),
                     game::health(e), (int)(e == g_epic));
            out += b;
        }
        for (void* t : all_tribes())
            for (void* c : members(t)) {
                net::Vec3 p = game::position(c);
                float h = drive::over_ground(p);
                if (!(h > mn))
                    continue;
                auto it = g_hm.find(c);
                uint16_t id = it != g_hm.end() ? it->second.id : 0;
                net::Vec3 v = game::velocity(c);
                float de = 1e9f;
                void* ne = nullptr;
                for (void* e : eps) {
                    float d = net::dist(game::position(e), p);
                    if (d < de)
                        de = d, ne = e;
                }
                float sr = game::surface_radius(p); // BUG-1104: the height over the game's own surface point too
                snprintf(b, sizeof b, "M #%u %p owner=%d agl=%.2f surf=%.2f pos=(%.2f %.2f %.2f) %s lm=%d gr=%d v=(%.2f %.2f %.2f) cont=%p "
                         "epic=%p d_epic=%.2f anim=%08X\n", id, c, owner_of(c) == 0xFF ? -1 : (int)owner_of(c), h,
                         sr > 1.f ? drive::speed(p) - sr : -999.f, p.x, p.y, p.z,
                         member_brief(c).c_str(), F<int>(c, 0x2B0), (int)F<uint8_t>(c, 0x137), v.x, v.y, v.z, F<void*>(c, 0x34), ne,
                         ne ? de : -1.f, cur_anim(c));
                out += b;
            }
        // BUG-1104: the bodies the host still tracks (out of their tribe's list, dead, BUG-0620): every one, any height
        for (auto& [c, hm] : g_hm) {
            if (!hm.body_since || !kept_alive(c, hm.serial, 0x18EB4B7u))
                continue;
            net::Vec3 p = game::position(c);
            float sr = game::surface_radius(p);
            snprintf(b, sizeof b, "B #%u %p owner=%d agl=%.2f surf=%.2f pos=(%.2f %.2f %.2f) %s lm=%d gr=%d body_age=%.1f anim=%08X\n",
                     hm.id, c, (int)hm.owner, drive::over_ground(p), sr > 1.f ? drive::speed(p) - sr : -999.f, p.x, p.y, p.z,
                     member_brief(c).c_str(), F<int>(c, 0x2B0), (int)F<uint8_t>(c, 0x137), H->time_seconds() - hm.body_since,
                     cur_anim(c));
            out += b;
        }
        return out + "end";
    }
    if (a.size() >= 2 && a[0] == "epic" && a[1] == "stats") { // BUG-0515: every live epic, its herd's tuning, its blows
        struct U {
            uintptr_t is_epic;
            std::string s;
        } u{H->sym("SporeCoop::cCreatureAnimal_IsEpic"), {}};
        game::for_each_object(
            [](void* o, uint32_t noun, void* up) {
                auto* u = (U*)up;
                if (noun != 0x18EB45E || !game::object_alive(o) || game::is_dead(o) || !u->is_epic || !thiscall<bool>(u->is_epic, o))
                    return true;
                void* h = game::herd_of(o);
                bool hr = h && skg::readable(h, 0x21C);
                auto& d = g_epic_blows[o];
                char b[360];
                snprintf(b, sizeof b,
                         "epic %p ours=%d hp=%.0f/%.0f scale=%.2f herd=%p arch=%08X gen=%d scale_mult=%.2f hp_override=%.0f dmg_mult=%.2f "
                         "blows=%u last=%.1f max=%.1f\n",
                         o, (int)(o == g_epic), game::health(o), game::max_health(o), game::scale(o), h, hr ? F<uint32_t>(h, 0x88) : 0,
                         hr ? F<int>(h, 0xF0) : -1, hr ? F<float>(h, 0x150) : 0.f, hr ? F<float>(h, 0x154) : 0.f, hr ? F<float>(h, 0x158) : 0.f,
                         d.n, d.last, d.max);
                u->s += b;
                return true;
            },
            &u);
        return u.s + "end";
    }
    if (a.size() >= 3 && a[0] == "epic" && a[1] == "near" && is_host()) { // epic near <member id>: the co-op epic next to it
        void* c = local_of((uint16_t)atoi(a[2].c_str()));
        if (!g_epic || !c || !epic_listed())
            return "no epic / member";
        net::Vec3 p = game::position(c);
        p.x += 6.f;
        game::teleport(g_epic, p, game::orientation(g_epic));
        return "epic moved next to #" + a[2];
    }
    if (a.size() >= 3 && a[0] == "epic" && a[1] == "on" && is_host()) { // epic on <member id> [dx]: tests (BUG-1104), the co-op
        // epic put onto the member (dx m off along x), quieted (its herd's idle: it stands there)
        void* c = local_of((uint16_t)atoi(a[2].c_str()));
        if (!g_epic || !c || !epic_listed())
            return "no epic / member";
        net::Vec3 p = game::position(c);
        p.x += a.size() > 3 ? (float)atof(a[3].c_str()) : 0.f;
        game::teleport(g_epic, p, game::orientation(g_epic));
        return "epic put on #" + a[2];
    }
    if (a.size() >= 2 && a[0] == "epic" && a[1] == "quiet") { // RE: quiet every epic herd of ours now
        std::string out;
        game::for_each_object(
            [](void* o, uint32_t noun, void* u) {
                if (noun == game::kHerdNoun && is_epic_herd_of_ours(o)) {
                    char b[96];
                    uint8_t e0 = F<uint8_t>(o, 0x218);
                    game::herd_quiet(o);
                    snprintf(b, sizeof b, "herd %p enabled %d -> %d (ours %p)\n", o, e0, F<uint8_t>(o, 0x218), g_epic_herd);
                    *(std::string*)u += b;
                }
                return true;
            },
            &out);
        return out.empty() ? "no herd of ours" : out;
    }
    if (a.size() >= 2 && a[0] == "epic" && a[1] == "save") { // as if the game saved now (BUG-0121)
        before_save();
        return "before_save done";
    }
    if (!a.empty() && a[0] == "epic" && is_host()) {
        if (a.size() >= 3 && a[1] == "hit") { // epic hit <attacker id> <dmg>
            void* at = local_of((uint16_t)atoi(a[2].c_str()));
            if (!g_epic || !at || !epic_listed())
                return "no epic / member";
            return hit(g_epic, at, a.size() > 3 ? (float)atof(a[3].c_str()) : 50.f);
        }
        // F3 (BUG-0768): tribe.epic off: no co-op epic (`epic force` spawns one anyway, tests)
        if (!settings::on(settings::kTribeEpic) && !(a.size() >= 2 && a[1] == "force"))
            return "no epic: the session setting tribe.epic is off";
        bool ok = spawn_epic();
        uintptr_t is_epic = H->sym("SporeCoop::cCreatureAnimal_IsEpic");
        char b[200];
        // BUG-0563 (tests): the epic's species, and whether it is a player's creature (any player of the session)
        void* sp = g_epic ? game::species_profile(g_epic) : nullptr;
        int players = 0;
        for (auto& pl : C.sess->players())
            players += sp && creations::player_species(pl.id) == sp;
        snprintf(b, sizeof b, "epic %s %p is_epic=%d hp=%.0f species=%08X player_species=%d skipped=%u", ok ? "spawned" : "not spawned", g_epic,
                 g_epic && is_epic ? (int)thiscall<bool>(is_epic, g_epic) : -1, g_epic ? F<float>(g_epic, 0x5E0) : 0.f,
                 g_epic ? game::species_key(g_epic).instance : 0u, players, g_epic_skipped);
        return b;
    }
    if (a.size() >= 3 && a[0] == "select") { // select <id> <0|1>
        void* c = local_of((uint16_t)atoi(a[1].c_str()));
        if (!c)
            return "no such member";
        vcall<int>((uint8_t*)c + 0xC0, 0x54 / 4, atoi(a[2].c_str()));
        return std::string("selected=") + std::to_string(F<uint8_t>(c, kSelectedOff));
    }
    if (a.size() >= 3 && a[0] == "select_own") { // select_own <n> <0|1>: the player tribe's n-th member (tests:
        // a guest in a world of its own has no shared ids, BUG-0231)
        void* pt = player_tribe();
        auto ms = pt ? members(pt) : std::vector<void*>{};
        size_t n = (size_t)atoi(a[1].c_str());
        if (n >= ms.size())
            return "no such member";
        vcall<int>((uint8_t*)ms[n] + 0xC0, 0x54 / 4, atoi(a[2].c_str()));
        return std::string("selected=") + std::to_string(F<uint8_t>(ms[n], kSelectedOff));
    }
    if (a.size() >= 4 && a[0] == "walk") { // walk <x> <y> <z> : the selected members walk there
        float p[3] = {(float)atof(a[1].c_str()), (float)atof(a[2].c_str()), (float)atof(a[3].c_str())};
        thiscall<int>(a_WalkSelected, (void*)nullptr, (const float*)p);
        return "walk ordered";
    }
    if (!a.empty() && a[0] == "tools" && (a.size() < 2 || a[1] != "all")) { // BUG-0514: the player tribe's tools, and what the own members hold
        std::string s;
        struct U {
            std::string* s;
            int i;
            net::Vec3 c;
        } u{&s, 0, {}};
        center(u.c);
        for_each_player_tool(
            [](void* t, int type, const net::Vec3& p, void* up) {
                auto* u = (U*)up;
                char b[160];
                snprintf(b, sizeof b, "tool %d %p serial=%u type=%d pos=(%.2f %.2f %.2f) dist=%.1f\n", u->i++, t, game::object_serial(t), type,
                         p.x, p.y, p.z, net::dist(p, u->c));
                *u->s += b;
            },
            &u);
        void* pt = player_tribe();
        for (void* c : pt ? members(pt) : std::vector<void*>{}) {
            uint16_t id = member_id(c);
            char b[96];
            snprintf(b, sizeof b, "held %u owner=%u tool=%d leader=%d\n", id, owner_of(c), F<int>(c, kHeldToolOff),
                     (int)is_leader(c));
            s += b;
        }
        char b[192];
        snprintf(b, sizeof b, "tools n=%d tool_sets=%u hold_fix=%d grab_spot=%d moves=%u leader_kept=%u\n", u.i, g_tool_sets,
                 (int)g_tool_hold_fix, (int)g_grab_spot_fix, g_grab_spot_moves, g_leader_tools_kept);
        return s + b;
    }
    if (a.size() >= 2 && a[0] == "build" && is_host()) { // build <type> [metres]: test setup, a tool as if bought
        void* pt = player_tribe();
        net::Vec3 c;
        if (!pt || !center(c))
            return "no player tribe";
        float d = a.size() >= 3 ? (float)atof(a[2].c_str()) : 10.f;
        float l = std::sqrt(c.x * c.x + c.y * c.y + c.z * c.z);
        if (l < 1.f)
            return "no player tribe";
        net::Vec3 n{c.x / l, c.y / l, c.z / l};
        // a tangent: up x (an axis away from up)
        net::Vec3 ax = std::fabs(n.z) < 0.9f ? net::Vec3{0, 0, 1} : net::Vec3{1, 0, 0};
        net::Vec3 t{n.y * ax.z - n.z * ax.y, n.z * ax.x - n.x * ax.z, n.x * ax.y - n.y * ax.x};
        float tl = std::sqrt(t.x * t.x + t.y * t.y + t.z * t.z);
        net::Vec3 p{c.x + t.x / tl * d, c.y + t.y / tl * d, c.z + t.z / tl * d};
        float g = game::ground_radius(p), pl = std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z);
        if (g > 1.f && pl > 1.f)
            p = {p.x / pl * g, p.y / pl * g, p.z / pl * g};
        void* tool = make_player_tool(atoi(a[1].c_str()), p);
        char b[128];
        snprintf(b, sizeof b, "built %p type=%s at (%.2f %.2f %.2f)", tool, a[1].c_str(), p.x, p.y, p.z);
        return tool ? std::string(b) : std::string("build failed");
    }
    // BUG-0523 / BUG-0524 (tests): every tribe's tools with the host's index of their tribe
    if (a.size() >= 2 && a[0] == "tools" && a[1] == "all") {
        std::string s;
        for_each_tool(
            true,
            [](void* t, int type, int ix, bool player, const net::Vec3& p, void* up) {
                char b[160];
                snprintf(b, sizeof b, "atool %p serial=%u tribe=%d player=%d type=%d pos=(%.2f %.2f %.2f)\n", t, game::object_serial(t), ix,
                         (int)player, type, p.x, p.y, p.z);
                *(std::string*)up += b;
            },
            &s);
        char b[96];
        snprintf(b, sizeof b, "tribes=%u mapped=%u bought=%u\n", (unsigned)all_tribes().size(), (unsigned)g_local_tribe_of.size(), g_tools_bought);
        return s + b;
    }
    // place <tribe index | p> <type> <metres> [degrees]: test setup, a tool for a tribe of this game (the host's index;
    // p the player tribe) that far from the tribe's centre, as a tribe's purchase makes it (no drag)
    // buy <type> <metres> [degrees]: the palette's placement in this game's player tribe (0xD13C05): the old tool of
    // the type goes, the new one is made and dragged (spatial +0x72) until `buy_end`, which sets the purchased bit
    if (a.size() >= 4 && (a[0] == "place" || a[0] == "buy")) {
        bool buy = a[0] == "buy";
        size_t o = buy ? 0 : 1;
        void* t = buy || a[1] == "p" ? player_tribe() : tribe_of_index(atoi(a[1].c_str()));
        if (!t)
            return "no such tribe";
        int type = atoi(a[1 + o].c_str());
        float d = (float)atof(a[2 + o].c_str()), deg = a.size() > 3 + o ? (float)atof(a[3 + o].c_str()) : 0.f;
        net::Vec3 c = tribe_pos(t);
        float l = std::sqrt(c.x * c.x + c.y * c.y + c.z * c.z);
        if (l < 1.f)
            return "no tribe position";
        net::Vec3 n{c.x / l, c.y / l, c.z / l};
        net::Vec3 ax = std::fabs(n.z) < 0.9f ? net::Vec3{0, 0, 1} : net::Vec3{1, 0, 0};
        net::Vec3 u{n.y * ax.z - n.z * ax.y, n.z * ax.x - n.x * ax.z, n.x * ax.y - n.y * ax.x};
        float ul = std::sqrt(u.x * u.x + u.y * u.y + u.z * u.z);
        u = {u.x / ul, u.y / ul, u.z / ul};
        net::Vec3 w{n.y * u.z - n.z * u.y, n.z * u.x - n.x * u.z, n.x * u.y - n.y * u.x};
        float ca = std::cos(deg * 3.14159265f / 180.f), sa = std::sin(deg * 3.14159265f / 180.f);
        net::Vec3 p{c.x + (u.x * ca + w.x * sa) * d, c.y + (u.y * ca + w.y * sa) * d, c.z + (u.z * ca + w.z * sa) * d};
        float g = game::ground_radius(p), pl = std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z);
        if (g > 1.f && pl > 1.f)
            p = {p.x / pl * g, p.y / pl * g, p.z / pl * g};
        void* tool = nullptr;
        if (buy) {
            std::vector<void*> old;
            for (void* x : tribe_tools(t))
                if (tool_type(x) == type)
                    old.push_back(x);
            tool = vcall<void*>(t, 0xB4 / 4, type);
            if (tool) {
                F<uint32_t>(tool, 0x84) |= 8;
                vcall<void>(tool, 0x64 / 4, t);
                thiscall<void>(a_ToolModelReset, tool);
                F<uint8_t>(tool, kToolDragOff) = 1;
                void* sp = game::cast(tool, 0x1186577);
                if (sp) {
                    float pp[3] = {p.x, p.y, p.z};
                    net::Quat r = upright(p);
                    float q[4] = {r.x, r.y, r.z, r.w};
                    vcall<void>(sp, 0x38 / 4, (const float*)pp);
                    vcall<void>(sp, 0x3C / 4, (const float*)q);
                }
                for (void* x : old)
                    vcall<void>(t, 0xB8 / 4, x);
                g_test_dragged = tool;
            }
        } else
            tool = make_tool_in(t, type, p);
        char b[160];
        snprintf(b, sizeof b, "%s %p type=%d at (%.2f %.2f %.2f)", buy ? "dragging" : "placed", tool, type, p.x, p.y, p.z);
        return tool ? std::string(b) : std::string("failed");
    }
    if (!a.empty() && a[0] == "buy_end") { // the end of `buy`'s drag: placed, the purchased bit (0xD10F90)
        void* pt = player_tribe();
        void* tool = g_test_dragged;
        g_test_dragged = nullptr;
        auto ts = tribe_tools(pt);
        if (!tool || std::find(ts.begin(), ts.end(), tool) == ts.end())
            return "nothing dragged";
        F<uint8_t>(tool, kToolDragOff) = 0;
        thiscall<void>(a_SetToolPurchased, pt, tool_type(tool));
        net::Vec3 p;
        game::object_position(tool, p);
        char b[128];
        snprintf(b, sizeof b, "placed %p type=%d at (%.2f %.2f %.2f)", tool, tool_type(tool), p.x, p.y, p.z);
        return b;
    }
    if (a.size() >= 2 && a[0] == "layout" && a_ToolLayout) { // layout <tool type>: the tribe's grab spots of a type
        void* pt = player_tribe();
        if (!pt)
            return "no player tribe";
        int type = atoi(a[1].c_str());
        uint8_t* l = thiscall<uint8_t*>(a_ToolLayout, (uint8_t*)pt + 0x394, &type);
        if (!l || !skg::readable(l, 0x58))
            return "no layout";
        uint8_t *sb = *(uint8_t**)(l + 0x50), *se = *(uint8_t**)(l + 0x54);
        char b[160];
        snprintf(b, sizeof b, "layout type=%d at=(%.1f %.1f %.1f) slots=%d\n", type, *(float*)(l + 0x14), *(float*)(l + 0x18),
                 *(float*)(l + 0x1C), sb && se > sb ? (int)((se - sb) / 0x18) : 0);
        std::string s = b;
        for (uint8_t* q = sb; q && q < se && skg::readable(q, 0x18); q += 0x18) {
            void* o = *(void**)(q + 4);
            net::Vec3 sp{*(float*)(q + 0xC), *(float*)(q + 0x10), *(float*)(q + 0x14)};
            snprintf(b, sizeof b, "  slot used=%u obj=%p member=%d pos=(%.1f %.1f %.1f) agl=%.2f\n", q[0], o,
                     is_citizen(o) ? (int)member_id(o) : -1, sp.x, sp.y, sp.z, drive::over_ground(sp)); // (BUG-1104: agl)
            s += b;
        }
        return s;
    }
    if (a.size() >= 5 && a[0] == "put" && is_host()) { // put <member id> <x> <y> <z>: test setup (BUG-0505), on the ground
        void* c = local_of((uint16_t)atoi(a[1].c_str()));
        if (!c)
            return "no such member";
        net::Vec3 p{(float)atof(a[2].c_str()), (float)atof(a[3].c_str()), (float)atof(a[4].c_str())};
        float g = game::ground_radius(p), pl = std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z);
        if (g > 1.f && pl > 1.f)
            p = {p.x / pl * g, p.y / pl * g, p.z / pl * g};
        game::teleport(c, p, game::orientation(c));
        char b[96];
        snprintf(b, sizeof b, "put #%s at (%.1f %.1f %.1f)", a[1].c_str(), p.x, p.y, p.z);
        return b;
    }
    if (a.size() >= 3 && a[0] == "sink" && is_host()) { // sink <member id> <m>: test setup (BUG-1104), <m> under the ground once
        void* c = local_of((uint16_t)atoi(a[1].c_str()));
        if (!c)
            return "no such member";
        net::Vec3 p = game::position(c);
        float g = game::ground_radius(p), pl = std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z), m = (float)atof(a[2].c_str());
        if (g < 1.f || pl < 1.f)
            return "no ground";
        p = {p.x / pl * (g - m), p.y / pl * (g - m), p.z / pl * (g - m)};
        game::teleport(c, p, game::orientation(c));
        if (a.size() > 3 && a[3] == "air") { // not grounded, standing still (the airborne node's state, BUG-1082)
            game::set_grounded(c, false);
            F<net::Vec3>(c, game::kVelOff) = {0, 0, 0};
        }
        char b[128];
        snprintf(b, sizeof b, "sunk #%s to (%.2f %.2f %.2f), %.2f m over the ground", a[1].c_str(), p.x, p.y, p.z, drive::over_ground(p));
        return b;
    }
    // order <member id> <action> <x> <y> <z>: test setup (BUG-0531, host), the member's DoAction as an order gives it:
    // 4 walks there, 2 gathers the tree there, others take the object of this game nearest there (8 m)
    // (on a guest while the host is away too: its own game runs its members then, BUG-0879 tests)
    if (!a.empty() && a[0] == "conquests") { // BUG-0879 / BUG-0777 counters
        char b[160];
        snprintf(b, sizeof b, "conquests fix=%d sent=%u done=%u refused=%u local_play=%d\n", (int)g_away_conquest_fix, g_conquests_sent,
                 g_conquests_done, g_conquests_refused, (int)local_play());
        return b;
    }
    if (a.size() >= 6 && a[0] == "order" && (is_host() || local_play())) {
        void* c = local_of((uint16_t)atoi(a[1].c_str()));
        int action = atoi(a[2].c_str());
        net::Vec3 p{(float)atof(a[3].c_str()), (float)atof(a[4].c_str()), (float)atof(a[5].c_str())};
        if (!c)
            return "no such member";
        if (action == 4) {
            void* rec = thiscall<void*>(a_DoAction, c, 4, (void*)nullptr, (void*)nullptr);
            if (rec)
                thiscall<void>(a_SetValueVector3, (uint8_t*)rec + 0x39, (const float*)&p);
            return "walk ordered";
        }
        // [noun hex]: the object of that kind within 8 m of the point (a raid's hut 0x1E4DAAE, a village 0x18C6D19)
        uint32_t noun = a.size() >= 7 ? (uint32_t)strtoul(a[6].c_str(), nullptr, 16) : 0;
        void* tgt = noun ? game::find_object(noun, p, 8.f) : action == 2 ? find_tree(p, 3.f) : nullptr;
        if (!tgt)
            return "no target there";
        thiscall<void*>(a_DoAction, c, action, tgt, (void*)nullptr);
        return "ordered " + std::to_string(action);
    }
    // huthp <x> <y> <z> <hp>: tests (BUG-0531, host), the health of the hut within 10 m of the point (cCombatant at
    // +0x120, docs/re/tribe.md): a raid then ends in a few blows
    if (a.size() >= 5 && a[0] == "huthp" && (is_host() || local_play())) {
        net::Vec3 p{(float)atof(a[1].c_str()), (float)atof(a[2].c_str()), (float)atof(a[3].c_str())};
        void* h = game::find_object(0x01E4DAAE, p, 10.f);
        if (!h || !skg::readable(h, 0x160))
            return "no hut there";
        float& hp = F<float>(h, 0x120 + 0x38);
        char b[200];
        // BUG-0761: exact= the health unrounded; state= cCombatant +0x34 (2: dead, set by TakeDamage 0xBFCF10 when the
        // health goes under 1.5e-5, which posts the death message); last= +0x28 the last attacker (a cCombatant owner)
        snprintf(b, sizeof b, "hut %p health %.0f/%.0f exact=%.5f state=%d last=%p", h, hp, F<float>(h, 0x120 + 0x2C), hp,
                 F<int>(h, 0x120 + 0x34), F<void*>(h, 0x120 + 0x28));
        if (a.size() >= 5 && a[4] != "-")
            hp = (float)atof(a[4].c_str());
        return std::string(b) + " -> " + std::to_string((int)hp);
    }
    // hutfall <x> <y> <z>: tests (BUG-1076, host), the game's own killing blow on the hut within 10 m of the point
    // (as fell_hut, also while a cinematic plays): the players' own hut falls as when an NPC village raids it back
    if (a.size() >= 4 && a[0] == "hutfall" && (is_host() || local_play())) {
        net::Vec3 p{(float)atof(a[1].c_str()), (float)atof(a[2].c_str()), (float)atof(a[3].c_str())};
        void* h = game::find_object(0x01E4DAAE, p, 10.f);
        if (!h || !skg::readable(h, 0x160))
            return "no hut there";
        if (F<int>(h, 0x120 + 0x34) == 2)
            return "the hut is down already";
        static const float zero[3] = {0, 0, 0};
        float hp = F<float>(h, 0x120 + 0x38);
        vcall<int>((uint8_t*)h + 0x120, 0x18 / 4, hp + 10.f, 0xFFFFFFFFu, 0, zero, (void*)nullptr);
        char b[120];
        snprintf(b, sizeof b, "hut %p: blow of %.0f, state %d", h, hp + 10.f, F<int>(h, 0x120 + 0x34));
        return b;
    }
    if (a.size() >= 2 && a[0] == "who") { // who <citizen pointer>: BUG-0620, what a citizen of the object list is
        void* c = (void*)(uintptr_t)strtoul(a[1].c_str(), nullptr, 16);
        bool listed = false;
        game::for_each_object(
            [](void* o, uint32_t, void* u) {
                if (o == *(void**)((void**)u)[0])
                    *(bool*)((void**)u)[1] = true;
                return true;
            },
            (void*)(void* []){&c, &listed});
        if (!listed || !is_citizen(c))
            return "not a citizen of the object list";
        void* t = F<void*>(c, 0x1014);
        char b[200];
        int in_members = -1, n_tribes = 0, in_any = 0;
        for (void* tt : all_tribes()) {
            n_tribes++;
            auto m = members(tt);
            bool in = std::find(m.begin(), m.end(), c) != m.end();
            in_any += in;
            if (tt == t)
                in_members = in;
        }
        uint8_t ow = owner_of(c);
        snprintf(b, sizeof b, "tribe=%p (a tribe of the list: %s, in its members: %d) in any tribe's members: %d of %d tribes; "
                 "player tribe=%p; mod owner=%d id=%u; age=%u dead=%u species=%08X city=%p; ",
                 t, in_members >= 0 ? "yes" : "no", in_members, in_any, n_tribes, player_tribe(), ow == 0xFF ? -1 : ow, id_of(c),
                 F<uint8_t>(c, 0xB34), F<uint8_t>(c, 0xB5E), F<uint32_t>(c, 0xB28), F<void*>(c, 0x1010));
        return std::string(b) + ai_line(c);
    }
    if (a.size() >= 3 && a[0] == "frametool" && is_guest()) {
        g_frame_tool.ix = atoi(a[1].c_str());
        g_frame_tool.type = atoi(a[2].c_str());
        g_frame_tool.metres = a.size() >= 4 ? (float)atof(a[3].c_str()) : 10.f;
        g_frame_tool.armed = true;
        char b[96];
        snprintf(b, sizeof b, "frametool armed: tribe %d type %d (mapped=%u)", g_frame_tool.ix, g_frame_tool.type,
                 (unsigned)g_local_tribe_of.size());
        return b;
    }
    if (a.size() >= 1 && a[0] == "reusehunt" && is_guest()) { // reusehunt [<mirror id> [frames]]: BUG-0844 (tests)
        if (a.size() < 2)
            return tribe_hunt_status();
        auto it = g_gm.find((uint16_t)atoi(a[1].c_str()));
        // any: the first mirror with a living member of a live tribe, alive on the host, seen now; npc: of a tribe that
        // is not the guest's player tribe (the new member is made in the player tribe: another tribe's)
        if (a[1] == "any" || a[1] == "npc")
            for (it = g_gm.begin(); it != g_gm.end(); ++it)
                if (it->second.c && it->second.hp > 0 && !it->second.body && H->time_seconds() - it->second.seen < 1.0 &&
                    !g_detached.count(it->second.c) && tribe_holding(it->second.c) && !game::is_dead(it->second.c) &&
                    (a[1] == "any" || tribe_holding(it->second.c) != player_tribe()))
                    break;
        void* c = it != g_gm.end() ? it->second.c : nullptr;
        void* lt = c ? tribe_holding(c) : nullptr;
        if (!lt || g_detached.count(c))
            return "no mirror with a member of a live tribe\n";
        g_th = TribeHunt{};
        g_th.target = (uint8_t*)c;
        g_th.id = it->first;
        g_th.left = a.size() > 2 ? atoi(a[2].c_str()) : 150;
        vcall<void>(lt, 0x9C / 4, c, 1); // the game's removal (RemoveMember with destroy): the mirror still names it
        return "mirror's citizen removed by the game; " + tribe_hunt_status();
    }
    if (a.size() >= 2 && a[0] == "statehold" && is_guest()) { // statehold 1|0: tests (BUG-0672), the host's tribe
        // states are ignored (the mapping of host tribe index -> this game's tribe stays as it is, as before the first
        // state of a new world)
        g_state_hold = atoi(a[1].c_str()) != 0;
        char b[96];
        snprintf(b, sizeof b, "tribe states %s; mapped=%u stale_skipped=%u map=", g_state_hold ? "held" : "taken",
                 (unsigned)g_local_tribe_of.size(), g_map_stale_skipped);
        std::string out = b;
        void* pt = player_tribe();
        for (size_t i = 0; i < g_local_tribe_of.size() && i < 32; i++) {
            snprintf(b, sizeof b, "%u:%p%s ", (unsigned)i, g_local_tribe_of[i], g_local_tribe_of[i] && g_local_tribe_of[i] == pt ? "(p)" : "");
            out += b;
        }
        return out;
    }
    if (a.size() >= 3 && a[0] == "localbt" && is_guest()) { // localbt <member id> 1|0: tests (BUG-0667), that mirror's
        // behaviour tree runs on this guest as while the host is away (local_play), or is skipped again
        void* c = member_mirror((uint16_t)atoi(a[1].c_str()));
        if (!c)
            return "no such mirror";
        if (atoi(a[2].c_str()))
            g_bt_local.insert(c);
        else
            g_bt_local.erase(c);
        return std::string("mirror's tree ") + (g_bt_local.count(c) ? "runs" : "skipped");
    }
    if (a.size() >= 3 && a[0] == "freezeat" && is_guest()) { // freezeat <member id> <node hex> [state [ticks]]: tests
        // (BUG-1084), the mirror's tree is held in that node from the tick it is there in that state or a later one
        // (after that many more ticks) (while the host is away) until the host is back
        void* c = member_mirror((uint16_t)atoi(a[1].c_str()));
        if (!c)
            return "no such mirror";
        g_bt_freeze_at[c] = {(uint32_t)strtoul(a[2].c_str(), nullptr, 16), a.size() >= 4 ? atoi(a[3].c_str()) : 0,
                             a.size() >= 5 ? atoi(a[4].c_str()) : 0};
        return "armed; held now: " + std::to_string(g_bt_frozen.size());
    }
    if (a.size() >= 2 && a[0] == "eat" && is_guest()) { // eat <member id>: tests (BUG-0667), the mirror's own Eat
        // (CitizenAction 0) at its tribe's food mat (+0x260) in this game, as a click on the mat gives it
        void* c = member_mirror((uint16_t)atoi(a[1].c_str()));
        void* t = c ? F<void*>(c, kOwnerTribeOff) : nullptr;
        void* mat = t ? F<void*>(t, 0x260) : nullptr;
        if (!mat)
            return "no such mirror or no food mat";
        void* rec = thiscall<void*>(a_DoAction, c, 0, mat, (void*)nullptr);
        return std::string("eat ordered (rec ") + (rec ? "made" : "none") + ")";
    }
    if (a.size() >= 2 && a[0] == "ai") { // ai <member id>: BUG-0505, the member's order record, node and walk
        void* c = local_of((uint16_t)atoi(a[1].c_str()));
        return c ? ai_line(c) : "no such member";
    }
    if (a.size() >= 2 && a[0] == "hand") { // hand <member id> [item | end]: tests (BUG-0906), the member's hand: what it
        // holds, its scale; with an item the game's attach again (the hand emptied first)
        void* c = is_guest() ? member_mirror((uint16_t)atoi(a[1].c_str())) : local_of((uint16_t)atoi(a[1].c_str()));
        if (!has_body(c))
            return "no such member";
        if (a.size() >= 3 && a[2] != "end" && a_SetHandheldItem) {
            thiscall<void>(a_SetHandheldItem, c, 0, -1);
            set_hand(c, atoi(a[2].c_str()));
            if (is_guest()) {
                hold_ev((uint16_t)atoi(a[1].c_str()), 'H', (uint32_t)atoi(a[2].c_str()), 0); // tests (BUG-0993): the hand set here
                g_hand_probe_id = (uint16_t)atoi(a[1].c_str());
                g_hand_probe_handle = 0;
                g_hand_probe_until = H->time_seconds() + 3.0;
            }
        }
        if (a.size() >= 3 && a[2] == "end")
            return "end " + std::to_string(hold_modifier(c, true) ? 1 : 0);
        char b[160];
        snprintf(b, sizeof b, "hand item=%d model=%d hand=%d scale=%.3f desired=%.3f sets=%u", F<int>(c, kHeldItemOff),
                 hand_model(c), F<int>(c, kHandOff), vcall<float>((uint8_t*)c + 0xC0, 0x34 / 4), vcall<float>(c, 0x80 / 4, 0),
                 g_item_sets);
        return std::string(b) + " hold=" + std::to_string(hold_modifier(c, false) ? 1 : 0) + " holds_ended=" +
               std::to_string(g_item_holds_ended);
    }
    if (a.size() >= 2 && a[0] == "bhvzero" && is_host()) { // bhvzero <member id>: tests (BUG-1071), the member as after
        // the save's load: no behaviour start seen yet (bhv_anim 0)
        for (auto& [c, m] : g_hm)
            if (m.id == (uint16_t)atoi(a[1].c_str())) {
                m.bhv_anim = 0;
                return "bhvzero " + a[1];
            }
        return "no such member";
    }
    if (a.size() >= 3 && a[0] == "mplay" && is_guest()) { // mplay <member id> <hex anim>: tests (BUG-0972), the mirror
        // plays that animation as an earlier relayed start that came back after another one (not the last relayed)
        auto it = g_gm.find((uint16_t)atoi(a[1].c_str()));
        if (it == g_gm.end() || !mirror_ok(it->second) || !has_body(it->second.c))
            return "no such mirror";
        bool ok = game::play_behaviour_anim(it->second.c, (uint32_t)strtoul(a[2].c_str(), nullptr, 16), 0, 1, -1);
        uint32_t cur = 0;
        game::drawn_state(it->second.c, nullptr, &cur);
        char b[96];
        snprintf(b, sizeof b, "mplay %d cur=%08X relayed=%08X", (int)ok, cur, it->second.relayed_anim);
        return b;
    }
    if (a.size() >= 3 && a[0] == "applytool" && is_guest()) { // applytool <member id> <type>: tests (BUG-0583), the
        // mirror's tool field applied as if the host's member held that tool (tribe.tool_hold's own apply)
        void* c = member_mirror((uint16_t)atoi(a[1].c_str()));
        if (!c)
            return "no such mirror";
        apply_held_tool(c, (float)atoi(a[2].c_str()));
        return "tool " + std::to_string(F<int>(c, kHeldToolOff)) + " leader=" + std::to_string((int)is_leader(c));
    }
    if (a.size() >= 3 && a[0] == "hurt" && is_guest()) { // hurt <member id> <dmg>: tests (BUG-0685), a blow of this
        // game on the mirror (the citizen's TakeDamage, as a fight in the guest's own game)
        void* c = member_mirror((uint16_t)atoi(a[1].c_str()));
        if (!c)
            return "no such mirror";
        return hit(c, nullptr, (float)atof(a[2].c_str()));
    }
    if (a.size() >= 2 && a[0] == "chief" && is_guest()) { // chief <member id>: tests (BUG-0652), this game's
        // cTribe::SetChieftain on the mirror (the state a load or a respawned mirror left: another leader here)
        void* c = member_mirror((uint16_t)atoi(a[1].c_str()));
        void* tribe = c && is_citizen(c) ? F<void*>(c, 0x1014) : nullptr;
        if (!tribe || !a_SetChieftain)
            return "no such mirror";
        thiscall<void>(a_SetChieftain, tribe, c);
        return "leader=" + std::to_string((int)is_leader(c)) + " tool " + std::to_string(F<int>(c, kHeldToolOff));
    }
    if (a.size() >= 6 && a[0] == "setvel" && is_host()) { // setvel <id> <vx> <vy> <vz> <s>: tests (BUG-0759), above
        void* c = local_of((uint16_t)atoi(a[1].c_str()));
        if (!c)
            return "no such member";
        g_test_vel[c] = {{(float)atof(a[2].c_str()), (float)atof(a[3].c_str()), (float)atof(a[4].c_str())},
                         H->time_seconds() + atof(a[5].c_str())};
        return "velocity held";
    }
    if (a.size() >= 4 && a[0] == "hang" && is_host()) { // hang <id> <m> <s>: tests (BUG-1082), above
        void* c = local_of((uint16_t)atoi(a[1].c_str()));
        if (!c)
            return "no such member";
        game::test_hang(c, (float)atof(a[2].c_str()), atof(a[3].c_str()));
        return "member held up";
    }
    // hunger <member id> <v>: tests (BUG-0935), the member's (host) or mirror's (guest) hunger through the game's setter,
    // as minutes of the game's own hunger update leave it (a guest's mirror that never eats: 0)
    if (a.size() >= 3 && a[0] == "hunger") {
        void* c = local_of((uint16_t)atoi(a[1].c_str()));
        if (!c || !has_body(c) || !a_SetHunger)
            return "no such member";
        thiscall<void>(a_SetHunger, c, (float)atof(a[2].c_str()));
        return "hunger " + std::to_string(F<float>(c, kHungerOff)) + " sets=" + std::to_string(g_hunger_sets) +
               " fix=" + std::to_string((int)g_hunger_fix);
    }
    if (a.size() >= 3 && a[0] == "sethp" && is_host()) { // sethp <member id> <hp>: tests (BUG-0759), the member's health
        void* c = local_of((uint16_t)atoi(a[1].c_str()));
        if (!c)
            return "no such member";
        game::set_health(c, (float)atof(a[2].c_str()));
        return "hp " + std::to_string(game::health(c));
    }
    if (a.size() >= 3 && a[0] == "settool" && is_host()) { // settool <member id> <type>: tests (BUG-0583), the game's
        // SetSpecializedTool on the host's member (any tribe's), as when it takes a rack's weapon
        void* c = nullptr;
        for (auto& kv : g_hm)
            if (kv.second.id == (uint16_t)atoi(a[1].c_str()) && game::object_alive(kv.first))
                c = kv.first;
        if (!c || !is_citizen(c) || !a_SetSpecializedTool)
            return "no such member";
        thiscall<void>(a_SetSpecializedTool, c, atoi(a[2].c_str()));
        return "tool " + std::to_string(F<int>(c, kHeldToolOff)) + " leader=" + std::to_string((int)is_leader(c));
    }
    if (a.size() >= 3 && a[0] == "grab") { // grab <member id> <tool index>: the member's GrabTool (3) order as a
        // click on the tool gives it (DoToolActionForAllSelected -> DoActionForObjects): a guest sends it to the host
        void* c = local_of((uint16_t)atoi(a[1].c_str()));
        int want = atoi(a[2].c_str());
        struct U {
            int i, want;
            void* tool;
        } u{0, want, nullptr};
        for_each_player_tool(
            [](void* t, int, const net::Vec3&, void* up) {
                auto* u = (U*)up;
                if (u->i++ == u->want)
                    u->tool = t;
            },
            &u);
        if (!c || !u.tool)
            return "no such member or tool";
        void* sel[1] = {(uint8_t*)c + 0xC0};
        void* vec[3] = {sel, sel + 1, sel + 1};
        int r = thiscall<int>(a_DoActionForObjects, (void*)nullptr, (void*)vec, 3, u.tool, (void*)nullptr);
        return "grab ordered (ret " + std::to_string(r) + ") " + g_last_cmd;
    }
    // fruit <x> <y> <z>: tests (BUG-0744), the selected members' Gather (2) on this game's cFruit nearest the point
    // (within 3 m), as a right-click on it gives (DoActionForObjects; a guest sends it to the host)
    if (a.size() >= 4 && a[0] == "fruit") {
        net::Vec3 p{(float)atof(a[1].c_str()), (float)atof(a[2].c_str()), (float)atof(a[3].c_str())};
        void* f = game::find_object(kFruitNoun, p, 3.f);
        if (!f)
            return "no fruit there";
        std::vector<void*> sel;
        for (auto& [id, g] : g_gm)
            if (g.c && F<uint8_t>(g.c, kSelectedOff))
                sel.push_back((uint8_t*)g.c + 0xC0);
        for (auto& [c, hm] : g_hm)
            if (F<uint8_t>(c, kSelectedOff))
                sel.push_back((uint8_t*)c + 0xC0);
        void* vec[3] = {sel.data(), sel.data() + sel.size(), sel.data() + sel.size()};
        int r = thiscall<int>(a_DoActionForObjects, (void*)nullptr, (void*)vec, 2, f, (void*)nullptr);
        return "gather ordered (" + std::to_string(sel.size()) + " selected, ret " + std::to_string(r) + ") " + g_last_cmd;
    }
    // unfruit <x> <y> <z> <r>: tests (BUG-0744, host), this game's cFruit within r m of the point destroyed (a fruit
    // the guest's game still shows there is then on the guest only)
    if (a.size() >= 5 && a[0] == "unfruit" && is_host()) {
        net::Vec3 p{(float)atof(a[1].c_str()), (float)atof(a[2].c_str()), (float)atof(a[3].c_str())};
        float r = (float)atof(a[4].c_str());
        struct Q {
            net::Vec3 p;
            float r;
            std::vector<void*> v;
        } q{p, r, {}};
        game::for_each_object(
            [](void* o, uint32_t noun, void* u) {
                auto* q = (Q*)u;
                net::Vec3 op;
                if (noun == kFruitNoun && game::object_position(o, op) && net::dist(op, q->p) <= q->r)
                    q->v.push_back(o);
                return true;
            },
            &q);
        for (void* f : q.v)
            game::destroy_instance(f);
        size_t n = q.v.size();
        return "destroyed " + std::to_string(n) + " fruit; tribe.fruit_order moved " + std::to_string(g_fruit_orders_moved);
    }
    // powers [grant <type> | use <type>]: BUG-9306, a chief's stage powers (ability types 0x34..0x39, CitizenAction 22).
    // powers: this game's player tribe's chief (the bar's avatar): each power's ability index, the bar's status (0 usable,
    // 8 / 0xF recharging, 10 not earned, 0xB the chief refuses), this player's earlier-stage cards and the unlock words the
    // game caches from them; on the host each partner village's chief too; the counters and the last power command.
    // grant <type>: tests, this player earns that power (the unlock words 0x5FF7BAF |= 1 << (type - 0x20), 0x5FF7BB6 = 0;
    // they are the player's saved properties: a test world only); select the chief again for the bar.
    // use <type>: the power pressed as on the bar (AbilityBar_Use with the chief's ability index: the game's status check,
    // then Ability_Use, so a guest's press takes the tribe.guest_powers path).
    if (!a.empty() && a[0] == "powers") {
        void* nm = game::noun_manager();
        void* player = nm ? F<void*>(nm, 0x74) : nullptr;
        void* t = native_player_tribe();
        void* chief = t ? F<void*>(t, kNativeLeaderOff) : nullptr;
        if (!is_citizen(chief)) chief = nullptr;
        static uintptr_t get_prop = H->sym("SporeCoop::Player_GetProperty"), set_prop = H->sym("SporeCoop::Player_SetProperty"),
                         status = H->sym("SporeCoop::AbilityBar_Status"), bar_use = H->sym("SporeCoop::AbilityBar_Use");
        const uint32_t type = a.size() >= 3 ? (uint32_t)strtoul(a[2].c_str(), nullptr, 0) : 0;
        if (a.size() >= 3 && (type < kChiefPowerFirst || type > kChiefPowerLast))
            return "the type is one of 0x34..0x39";
        if (a.size() >= 3 && a[1] == "grant") {
            if (!player || !get_prop || !set_prop) return "no player or symbols";
            const int bits = thiscall<int>(get_prop, player, 0x5FF7BAFu) | (int)(1u << (type - 0x20));
            thiscall<void>(set_prop, player, 0x5FF7BAFu, bits);
            thiscall<void>(set_prop, player, 0x5FF7BB6u, 0);
            char b[96];
            snprintf(b, sizeof b, "granted 0x%X: unlock words %08X / 0 (select the chief again)", type, (unsigned)bits);
            return b;
        }
        // pets: tests (BUG-9306), the TribalGame's animal list (+0x94..+0x98, the list power 0x39 fills; read as
        // pointers) with each entry's political id and the tribes' ids, to see whose tribe a tamed animal follows
        if (a.size() >= 2 && a[1] == "pets") {
            static uintptr_t get = H->sym("SporeCoop::TribalGame_Get");
            void* tg = get ? skg::cdecl_call<void*>(get) : nullptr;
            if (!tg || !skg::readable(tg, 0xA0)) return "no TribalGame";
            void** b0 = F<void**>(tg, 0x94);
            void** e0 = F<void**>(tg, 0x98);
            std::string o;
            char b[200];
            const long n = b0 && e0 >= b0 ? (long)(e0 - b0) : -1;
            snprintf(b, sizeof b, "TribalGame %p list +0x94 %p +0x98 %p (%ld entries); pet_cap_per_village fix=%d split=%u "
                     "restored=%u calls=%u taming_steps=%u step=%d (BUG-9306)\n", tg, (void*)b0, (void*)e0, n,
                     (int)g_pet_cap_fix, g_pet_cap_split, g_pet_cap_restored, g_pet_cap_calls, g_pet_cap_steps, g_tame_step);
            o += b;
            // each chief's cap: the 0x39 ability's prop 0x217997F4 (the node reads it from the ability's list +0x130)
            static uintptr_t prop_int = H->sym("SporeCoop::App_GetPropInt");
            auto cap_line = [&](const char* who, void* c) {
                if (!is_citizen(c)) return;
                const int idx = citizen_ability_index(c, 0x39);
                uint8_t* ab = idx >= 0 ? citizen_ability(c, idx) : nullptr;
                void* props = ab && skg::readable(ab + 0x130, 4) ? F<void*>(ab, 0x130) : nullptr;
                const int cap = props && prop_int ? skg::cdecl_call<int>(prop_int, props, 0x217997F4u, 4) : -1;
                const uint32_t pol = game::political_id(c);
                long own = 0;
                for (long i = 0; i >= 0 && i < n && i < 64 && skg::readable(b0 + i, 4); ++i)
                    if (b0[i] && game::object_alive(b0[i]) && game::political_id(b0[i]) == pol) ++own;
                const std::string st = idx >= 0 ? power_state(c, idx).substr(0, 40) : std::string();
                snprintf(b, sizeof b, "%s %p political=%08X 0x39 ability %d cap=%d pets_in_list=%ld %s\n", who, c, pol, idx,
                         cap, own, st.c_str());
                o += b;
            };
            {
                void* t = native_player_tribe();
                cap_line("this game's chief", t ? F<void*>(t, kNativeLeaderOff) : nullptr);
                if (is_host())
                    for (size_t seat = 1; seat < founder_seats() && seat < founders::kMaxSeats; ++seat) {
                        void* v = founder_village((int)seat);
                        char who[32];
                        snprintf(who, sizeof who, "seat %u chief", (unsigned)seat);
                        cap_line(who, v ? F<void*>(v, kNativeLeaderOff) : nullptr);
                    }
            }
            for (long i = 0; i >= 0 && i < n && i < 32 && skg::readable(b0 + i, 4); ++i) {
                void* c = b0[i];
                const bool ok = c && game::object_alive(c);
                net::Vec3 p = ok ? game::position(c) : net::Vec3{};
                snprintf(b, sizeof b, "pet %ld %p alive=%d political=%08X pos=(%.1f %.1f %.1f)\n", i, c, (int)ok,
                         ok ? game::political_id(c) : 0u, p.x, p.y, p.z);
                o += b;
            }
            for (void* tr : all_tribes()) {
                net::Vec3 p = tribe_pos(tr);
                snprintf(b, sizeof b, "tribe %p political=%08X player=%d at (%.0f %.0f %.0f)\n", tr, F<uint32_t>(tr, 0x30),
                         (int)(tr == native_player_tribe()), p.x, p.y, p.z);
                o += b;
            }
            return o;
        }
        // ready <type> <seat>: tests (BUG-9306, host), ends a chief's recharge of that power (+0xC28 slot progress 1, the
        // +0xBF8 bit cleared): power 0x39 otherwise recharges for many minutes
        if (a.size() >= 4 && a[1] == "ready" && is_host()) {
            const uint32_t ty = type;
            const int seat = atoi(a[3].c_str());
            void* v = seat == 0 ? native_player_tribe() : founder_village(seat);
            void* c = v ? F<void*>(v, kNativeLeaderOff) : nullptr;
            const int idx = is_citizen(c) && ty >= kChiefPowerFirst && ty <= kChiefPowerLast ? citizen_ability_index(c, ty) : -1;
            uint8_t* slots = idx >= 0 && idx < 0x58 ? F<uint8_t*>(c, 0xC28) : nullptr;
            if (!slots || !skg::readable(slots + idx * 16, 8)) return "no such chief or power";
            F<float>(slots + idx * 16, 4) = 1.0f;
            F<uint32_t>(c, 0xBF8 + (idx >> 5) * 4) &= ~(1u << (idx & 31));
            return "ready: " + power_state(c, idx);
        }
        if (a.size() >= 3 && a[1] == "use") {
            const int idx = chief ? citizen_ability_index(chief, type) : -1;
            if (idx < 0 || !bar_use) return "this game's chief has no such ability";
            const int st = status ? skg::cdecl_call<int>(status, idx) : -1;
            skg::cdecl_call<void>(bar_use, idx);
            return "pressed ability " + std::to_string(idx) + " (bar status " + std::to_string(st) + "): " + g_power_last;
        }
        std::string o;
        char b[256];
        snprintf(b, sizeof b, "powers fix=%d sent=%u run=%u refused=%u cards cell=%08X creature=%08X unlock=%08X/%08X\n",
                 (int)g_guest_powers_fix, g_powers_sent, g_powers_run, g_powers_refused,
                 player ? F<uint32_t>(player, 0x10FC) : 0, player ? F<uint32_t>(player, 0x1100) : 0,
                 player && get_prop ? (unsigned)thiscall<int>(get_prop, player, 0x5FF7BAFu) : 0,
                 player && get_prop ? (unsigned)thiscall<int>(get_prop, player, 0x5FF7BB6u) : 0);
        o += b;
        auto list = [&](const char* who, void* c) {
            if (!c) { o += std::string(who) + ": no chief\n"; return; }
            for (uint32_t ty = kChiefPowerFirst; ty <= kChiefPowerLast; ++ty) {
                const int idx = citizen_ability_index(c, ty);
                const int st = idx >= 0 && status && c == chief ? skg::cdecl_call<int>(status, idx) : -1;
                uint8_t* ab = idx >= 0 ? citizen_ability(c, idx) : nullptr; // reach +0xA8 (+ +0xF4), cost +0x104
                snprintf(b, sizeof b, "%s %p power 0x%X ability %d status %d recharging %d reach=%.0f+%.0f cost=%.0f energy=%.0f in_use=%d\n",
                         who, c, ty, idx, st, idx >= 0 ? (int)chief_power_recharging(c, idx) : -1, ab ? F<float>(ab, 0xA8) : -1.f,
                         ab ? F<float>(ab, 0xF4) : -1.f, ab ? F<float>(ab, 0x104) : -1.f, F<float>(c, 0xE58), F<int>(c, 0xE8C));
                o += b;
            }
        };
        list("this game's chief", chief);
        if (is_host())
            for (size_t seat = 1; seat < founder_seats() && seat < founders::kMaxSeats; ++seat) {
                void* v = founder_village((int)seat);
                void* c = v ? F<void*>(v, kNativeLeaderOff) : nullptr;
                char who[32];
                snprintf(who, sizeof who, "seat %u chief", (unsigned)seat);
                list(who, is_citizen(c) ? c : nullptr);
            }
        snprintf(b, sizeof b, "refusals logged=%u quiet=%u; village chiefs (aura) fix=%d\n", g_rejects_logged, g_rejects_quiet,
                 (int)g_guest_chief_fix);
        o += b;
        { // 7Q A: the own cards behind the powers (this game's; on the host each partner seat's record)
            uint32_t eff[cards::kStages];
            cards::effective(cards::own(), eff);
            snprintf(b, sizeof b, "partner_cards fix=%d own %s -> power bits %08X (applied %08X)\n", (int)g_partner_cards_fix,
                     cards::line(cards::own()).c_str(), cards::tribe_power_bits(eff), g_own_bits_applied);
            o += b;
            if (is_host())
                for (size_t seat = 1; seat < founder_seats() && seat < founders::kMaxSeats; ++seat) {
                    const cards::Own own = cards::of_identity(g_order_roster.entries[seat].player);
                    cards::effective(own, eff);
                    snprintf(b, sizeof b, "seat %u cards %s -> power bits %08X%s\n", (unsigned)seat, cards::line(own).c_str(),
                             cards::tribe_power_bits(eff), own.mask & 3 ? "" : " (no record: shared)");
                    o += b;
                }
        }
        return o + "last: " + g_power_last;
    }
    // duet: tests (BUG-0748), the player tribe's members in the social performance node 0xB46E8803 (host): id, owner, the
    // session's target tribe, its state, the mini-game's progress (ui +0x68)
    if (!a.empty() && a[0] == "duet") {
        std::string o;
        char b[160];
        for (auto& p : performers()) {
            float pr = p.ui && !IsBadReadPtr(p.ui, 0x6C) ? F<float>(p.ui, 0x68) : -1.f;
            snprintf(b, sizeof b, "performer #%u owner=%u target=%p state=%d ui=%p progress=%.3f\n", p.id, p.owner, p.target,
                     p.state, p.ui, pr);
            o += b;
        }
        return o + "duet fix=" + std::to_string((int)g_duet_fix) + " ticks=" + std::to_string(g_duet_ticks) + "\n";
    }
    // act_obj <action> <noun hex> <x> <y> <z>: tests (BUG-0748), the selected members' order on this game's object of
    // that noun nearest the point (8 m), through DoActionForObjects as a click gives (a guest sends it to the host)
    if (a.size() >= 6 && a[0] == "act_obj") {
        int action = atoi(a[1].c_str());
        uint32_t noun = (uint32_t)strtoul(a[2].c_str(), nullptr, 16);
        net::Vec3 p{(float)atof(a[3].c_str()), (float)atof(a[4].c_str()), (float)atof(a[5].c_str())};
        void* t = game::find_object(noun, p, 8.f);
        if (!t)
            return "no such object there";
        if (g_fix_act_check && act_needs_object(action) && is_citizen(t))
            return "action needs a tool or a hut";
        std::vector<void*> sel;
        for (auto& [id, g] : g_gm)
            if (g.c && F<uint8_t>(g.c, kSelectedOff))
                sel.push_back((uint8_t*)g.c + 0xC0);
        for (auto& [c, hm] : g_hm)
            if (F<uint8_t>(c, kSelectedOff))
                sel.push_back((uint8_t*)c + 0xC0);
        void* vec[3] = {sel.data(), sel.data() + sel.size(), sel.data() + sel.size()};
        int r = thiscall<int>(a_DoActionForObjects, (void*)nullptr, (void*)vec, action, t, (void*)nullptr);
        return "action ordered (" + std::to_string(sel.size()) + " selected, ret " + std::to_string(r) + ") " + g_last_cmd;
    }
    if (!a.empty() && a[0] == "party") { // party: tests (BUG-0646), the selected members party at the own fire pit
        // (a click on the fire pit: CitizenAction 12 Party with the tool of type 10, docs/re/tribe.md 2)
        void* pt = player_tribe();
        void* pit = nullptr;
        if (pt)
            for (void** it = F<void**>(pt, kToolsOff); it && it < F<void**>(pt, kToolsOff + 4); ++it)
                if (*it && tool_type(*it) == 10)
                    pit = *it;
        if (!pit)
            return "no fire pit";
        std::vector<void*> sel;
        for (auto& [c, hm] : g_hm)
            if (F<uint8_t>(c, kSelectedOff))
                sel.push_back((uint8_t*)c + 0xC0);
        void* vec[3] = {sel.data(), sel.data() + sel.size(), sel.data() + sel.size()};
        int r = thiscall<int>(a_DoActionForObjects, (void*)nullptr, (void*)vec, 12, pit, (void*)nullptr);
        return "party ordered (" + std::to_string(sel.size()) + " selected, ret " + std::to_string(r) + ")";
    }
    if (a.size() >= 3 && (a[0] == "act" || a[0] == "act_npc")) { // act <action> <member id | npc id>
        void* t = a[0] == "act" ? local_of((uint16_t)atoi(a[2].c_str())) : npc::proxy((uint16_t)atoi(a[2].c_str()));
        int action = atoi(a[1].c_str());
        // BUG-0260: the object actions (3 GrabTool, 12 Party, 15 RaidHuts, 24 Repair) take a tool or a
        // hut; with a citizen as the target DoAction read a field of the citizen as a tool's and
        // faulted (DoAction+0x78C, data 0x39C). The game's UI never pairs them (docs/re/tribe.md 2).
        if (g_fix_act_check && a[0] == "act" && t && act_needs_object(action))
            return "action " + std::to_string(action) + " needs a tool or a hut, not a member (attack a member: 7)";
        std::vector<void*> sel;
        for (auto& [id, g] : g_gm)
            if (g.c && F<uint8_t>(g.c, kSelectedOff))
                sel.push_back((uint8_t*)g.c + 0xC0);
        for (auto& [c, hm] : g_hm)
            if (F<uint8_t>(c, kSelectedOff))
                sel.push_back((uint8_t*)c + 0xC0);
        void* vec[3] = {sel.data(), sel.data() + sel.size(), sel.data() + sel.size()};
        int r = thiscall<int>(a_DoActionForObjects, (void*)nullptr, (void*)vec, action, t, (void*)nullptr);
        return "action ordered (" + std::to_string(sel.size()) + " selected, ret " + std::to_string(r) + ")";
    }
    if (a.size() >= 2 && a[0] == "chief_away" && is_host()) { // chief_away <m> [deg]: tests (F2, BUG-0764), the host's own
        // chief put <m> metres from where it stands, on the ground (off the partners' view)
        auto it = g_chief.find(0);
        if (it == g_chief.end() || !it->second)
            return "no host chief";
        void* c = it->second;
        net::Vec3 p0 = game::position(c);
        float l = std::sqrt(p0.x * p0.x + p0.y * p0.y + p0.z * p0.z), d = (float)atof(a[1].c_str());
        if (l < 1.f)
            return "no position";
        net::Vec3 n{p0.x / l, p0.y / l, p0.z / l};
        net::Vec3 ax = std::fabs(n.z) < 0.9f ? net::Vec3{0, 0, 1} : net::Vec3{1, 0, 0};
        net::Vec3 u{n.y * ax.z - n.z * ax.y, n.z * ax.x - n.x * ax.z, n.x * ax.y - n.y * ax.x};
        float ul = std::sqrt(u.x * u.x + u.y * u.y + u.z * u.z);
        u = {u.x / ul, u.y / ul, u.z / ul};
        net::Vec3 v{n.y * u.z - n.z * u.y, n.z * u.x - n.x * u.z, n.x * u.y - n.y * u.x}; // [angle]: degrees from u
        float an = a.size() >= 3 ? (float)atof(a[2].c_str()) * 0.0174533f : 0.f, ca = std::cos(an), sa = std::sin(an);
        net::Vec3 p{p0.x + (u.x * ca + v.x * sa) * d, p0.y + (u.y * ca + v.y * sa) * d, p0.z + (u.z * ca + v.z * sa) * d};
        float g = game::ground_radius(p), pl = std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z);
        if (g > 1.f && pl > 1.f)
            p = {p.x / pl * g, p.y / pl * g, p.z / pl * g};
        game::teleport(c, p, game::orientation(c));
        return "chief put " + std::to_string((int)d) + " m away";
    }
    if (a.size() >= 2 && a[0] == "near" && is_host()) { // near <ratio>: tests (BUG-0340), the later chief put that
        // part of the sum of the two chiefs' bounding radii from the first one, standing (no order)
        if (g_chief.size() < 2)
            return "no two chiefs";
        std::vector<std::pair<uint8_t, void*>> ch(g_chief.begin(), g_chief.end());
        std::sort(ch.begin(), ch.end());
        void *c0 = ch[0].second, *c1 = ch[1].second;
        float d = (float)atof(a[1].c_str()) * (game::bounding_radius(c0) + game::bounding_radius(c1));
        net::Vec3 p0 = game::position(c0);
        float l = std::sqrt(p0.x * p0.x + p0.y * p0.y + p0.z * p0.z);
        if (l < 1.f)
            return "no position";
        net::Vec3 n{p0.x / l, p0.y / l, p0.z / l};
        net::Vec3 ax = std::fabs(n.z) < 0.9f ? net::Vec3{0, 0, 1} : net::Vec3{1, 0, 0};
        net::Vec3 u{n.y * ax.z - n.z * ax.y, n.z * ax.x - n.x * ax.z, n.x * ax.y - n.y * ax.x};
        float ul = std::sqrt(u.x * u.x + u.y * u.y + u.z * u.z);
        net::Vec3 p{p0.x + u.x / ul * d, p0.y + u.y / ul * d, p0.z + u.z / ul * d};
        float g = game::ground_radius(p), pl = std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z);
        if (g > 1.f && pl > 1.f)
            p = {p.x / pl * g, p.y / pl * g, p.z / pl * g};
        game::teleport(c1, p, game::orientation(c1));
        char b[128];
        snprintf(b, sizeof b, "put player %u's chief %.1f m from player %u's (radii %.1f + %.1f)", ch[1].first, d, ch[0].first,
                 game::bounding_radius(c0), game::bounding_radius(c1));
        return b;
    }
    if (!a.empty() && a[0] == "stack" && is_host()) { // tests (BUG-0340): every chief onto the first one
        if (g_chief.empty())
            return "no chiefs";
        auto first = *std::min_element(g_chief.begin(), g_chief.end());
        net::Vec3 at = game::position(first.second);
        int n = 0;
        for (auto& [o, c] : g_chief)
            if (c != first.second) {
                game::teleport(c, at, game::orientation(c));
                n++;
            }
        return "stacked " + std::to_string(n) + " chiefs on the chief of player " + std::to_string(first.first);
    }
    if (a.size() >= 2 && a[0] == "delay" && is_guest()) { // delay <s>: tests (BUG-0481), the mirrors' interpolation delay
        g_test_delay = std::max(0.0, std::min(3.0, atof(a[1].c_str())));
        return "mirrors follow the host's states " + std::to_string(g_test_delay) + " s back";
    }
    if (a.size() >= 3 && a[0] == "undo" && is_guest()) { // undo <id> <s>: tests (BUG-0386), placings of a mirror undone
        auto it = g_gm.find((uint16_t)atoi(a[1].c_str()));
        if (it == g_gm.end() || !it->second.c)
            return "no mirror " + a[1];
        it->second.test_undo_until = H->time_seconds() + std::max(0.0, std::min(10.0, atof(a[2].c_str())));
        it->second.test_undo_at = game::position(it->second.c);
        return "mirror " + a[1] + ": placings without the mark undone for " + a[2] + " s";
    }
    if (!a.empty() && a[0] == "reload") { // reload [arm]: tests (BUG-1054), the host's reload after the live Tribe change
        if (a.size() >= 2 && a[1] == "arm")
            world::host_reload_after_share();
        return "host_reloads=" + std::to_string(world::host_reloads()) + "\n";
    }
    if (a.size() >= 2 && a[0] == "cycle" && is_host()) { // cycle <n>: tests (BUG-1051), the host's snapshot counter as after a restart
        g_cycle = (uint16_t)strtoul(a[1].c_str(), nullptr, 0);
        return "tribe cycle=" + std::to_string(g_cycle) + "\n";
    }
    if (a.size() >= 2 && a[0] == "lift" && is_guest()) { // lift <m>: tests (BUG-0329), the host's members m higher
        g_test_lift = (float)atof(a[1].c_str());
        return "members of the host taken " + a[1] + " m further from the planet's centre";
    }
    if (a.size() >= 3 && a[0] == "color") { // color <tribe index> <hex colour id>: tests (BUG-0644), this game's village colour
        auto tribes = all_tribes();
        size_t i = (size_t)atoi(a[1].c_str());
        if (i >= tribes.size())
            return "no such tribe";
        F<uint32_t>(tribes[i], 0x234) = (uint32_t)strtoul(a[2].c_str(), nullptr, 16); // mIDColorID (+0x230 +4)
        memset((uint8_t*)tribes[i] + 0x254, 0, 12);                                 // mCachedColor
        return "color set";
    }
    if (a.size() >= 2 && a[0] == "setspecies") { // setspecies <hex crt inst>: tests (BUG-0643), this game's player tribe
        // members get that species (cCreatureAnimal::SetSpecies, as the game does after an editor: 0xD5BFA0)
        uintptr_t set = H->sym("Simulator::cCreatureAnimal::SetSpecies");
        void* prof = game::species_by_key({(uint32_t)strtoul(a[1].c_str(), nullptr, 16), 0x2B978C46, 0x40626200});
        void* pt = player_tribe();
        if (!set || !prof || !pt)
            return "no species / tribe";
        int n = 0;
        for (void* c : members(pt)) {
            thiscall<bool>(set, c, prof, F<int>(c, kAgeOff), true);
            n++;
        }
        // the tribe's own species key (mSpeciesKeys +0x1904: a vector whose first key sits at +0x1920 here, runtime
        // 2026-11-07): the roster's portraits are of this species
        if (F<uint32_t>(pt, 0x1924) == 0x2B978C46)
            F<uint32_t>(pt, 0x1920) = (uint32_t)strtoul(a[1].c_str(), nullptr, 16);
        return "species set on " + std::to_string(n);
    }
    if (a.size() >= 2 && a[0] == "level" && is_host()) { // level <0..7>: tests (BUG-0645), the stores of the hut upgrade
        void* pt = player_tribe();
        int lv = atoi(a[1].c_str());
        if (!pt || lv < 0 || lv > 7)
            return "no player tribe / level 0..7";
        F<int>(pt, 0x38) = lv; // 0xFF0260, as the upgrade 0xCDA4F0 sets it
        uintptr_t hudp = H->sym("SporeCoop::TribeHud_ptr");
        void* hud = hudp && skg::readable((void*)hudp, 4) ? *(void**)hudp : nullptr;
        if (hud && skg::readable(hud, 0x14) && a_MaxPop)
            F<int>(hud, 0x10) = thiscall<int>(a_MaxPop, pt);
        return "level " + std::to_string(lv);
    }
    if (a.size() >= 2 && a[0] == "spawn" && is_host()) { // spawn <n> [age]: test setup, n more adults (age 0: babies)
        void* pt = player_tribe();
        int n = 0, age = a.size() >= 3 ? atoi(a[2].c_str()) : 1; // BUG-0700: babies grow up in the host's game
        for (int i = 0; pt && i < atoi(a[1].c_str()) && i < 40; i++) {
            void* c = spawn_member(pt, age);
            if (!c)
                break;
            n++;
        }
        return "spawned " + std::to_string(n);
    }
    if (a.size() == 3 && a[0] == "tool_fixture") {
        // Tests only: CreateTool leaves its owner unset. A raw console call followed
        // by SetTribe in a later frame crashes native tool Update at owner+556.
        if (!active() || !is_host()) return "Create a rack fixture on the active Tribal host.";
        unsigned kind = (unsigned)strtoul(a[1].c_str(), nullptr, 10);
        unsigned id = (unsigned)strtoul(a[2].c_str(), nullptr, 10);
        auto member = g_hm_by_id.find((uint16_t)id);
        if (kind < 1 || kind > 9 || id > 65535 || member == g_hm_by_id.end() || !living(member->second)) return "Invalid rack fixture.";
        void* citizen = member->second;
        void* tribe = F<void*>(citizen, kOwnerTribeOff);
        std::array<void*, 11> tools{};
        if (!tribe || !tool_inventory(tribe, tools) || tools[kind]) return "Rack exists or village is busy.";
        void* tool = vcall<void*>(tribe, 0xB4 / 4, (int)kind);
        if (!tool) return "Native rack creation failed.";
        vcall<void>(tool, 0x64 / 4, tribe);
        auto position = game::position(citizen);
        auto rotation = game::orientation(citizen);
        vcall<void>((uint8_t*)tool + 0x34, 0x44 / 4, &position, &rotation);
        if (uintptr_t layout = H->sym("SporeCoop::Tribe_UpdateToolLayout")) thiscall<void>(layout, tribe, (int)kind);
        return "Native rack fixture created without a purchase.";
    }
    if (a.size() == 1 && a[0] == "food") {
        if (!active()) return "Open the tribal planet first.";
        std::string result;
        for (void* t : all_tribes()) {
            double food;
            if (!shared::tribe_food(t, food)) continue;
            char row[80];
            snprintf(row, sizeof row, "species=%08X food=%.2f\n", tribe_info(t).key.instance, food);
            result += row;
        }
        return result;
    }
    if (a.size() == 1 && a[0] == "gather") {
        if (!active() || !is_guest() || local_play()) return "Gather on the guest in the host's Tribe world.";
        auto ids = guest_village_ids();
        if (ids.empty()) return "The host must enable orders for your registered village.";
        send_cmd(CMD_FORAGE, ids, 0, {}, {});
        return "Gather requested. The host will find the nearest tree with fruit.";
    }
    if (a.size() == 1 && a[0] == "performance") {
        std::string result = performance_line();
        for (const auto& p : g_performances) {
            result += "\nmember=" + std::to_string(p.member) + " token=" + std::to_string(p.token) +
                " phase=" + std::to_string(p.phase) + " request=" + std::to_string(p.request) +
                " ready=" + std::to_string(p.ready) + " progress=" + std::to_string(p.progress);
        }
        return result.empty() ? "No active guest performance." : result;
    }
    if (a.size() == 2 && a[0] == "instrument")
        return request_instrument((unsigned)strtoul(a[1].c_str(), nullptr, 10)) ?
            "Instrument choice sent." : "Select your performers and wait for the audience's request.";
    if (a.size() == 2 && (a[0] == "gift_to" || a[0] == "perform_to") && active() && is_guest() && !local_play()) {
        uint32_t faction = (uint32_t)strtoul(a[1].c_str(), nullptr, 16);
        for (void* target : all_tribes()) if (F<uint32_t>(target, 0x30) == faction) {
            if (a[0] == "perform_to") {
                void* chief = F<void*>(target, kNativeLeaderOff);
                if (!chief || !game::object_alive(chief)) return "That tribe has no living chief.";
                return request_performance(encode_target(chief));
            }
            send_cmd(CMD_ACTION, guest_village_ids(true), 9, encode_target(target), {});
            return "Food gift requested.";
        }
        return "No such tribe.";
    }
    if (a.size() == 3 && a[0] == "relation" && active()) {
        uint32_t from = (uint32_t)strtoul(a[1].c_str(), nullptr, 16);
        uint32_t to = (uint32_t)strtoul(a[2].c_str(), nullptr, 16);
        bool have_from = false, have_to = false;
        for (void* t : all_tribes()) { have_from |= F<uint32_t>(t, 0x30) == from; have_to |= F<uint32_t>(t, 0x30) == to; }
        void* manager = relationship_manager();
        uintptr_t calculate = H->sym("Simulator::cRelationshipManager::CalculateRelationship");
        if (!have_from || !have_to || !manager || !calculate) return "No such live tribe pair.";
        char line[96];
        snprintf(line, sizeof line, "relation %08X/%08X=%.6f", from, to, thiscall<float>(calculate, manager, from, to, 0));
        return line;
    }
    if (a.size() == 1 && a[0] == "eat") {
        if (!active() || !is_guest() || local_play()) return "Eat from the guest's Village page.";
        auto ids = guest_village_ids(true);
        if (ids.empty()) return "Select your villagers before choosing Eat.";
        void* citizen = g_gm.at(ids.front()).c;
        void* owner = citizen ? F<void*>(citizen, kOwnerTribeOff) : nullptr;
        void* mat = owner ? F<void*>(owner, 0x260) : nullptr;
        if (!mat || !game::object_alive(mat)) return "Your village has no food mat.";
        send_cmd(CMD_ACTION, ids, 0, encode_target(mat), {});
        return "Your selected villagers will eat at their village's food mat.";
    }
    if (a.size() == 2 && a[0] == "build") {
        int kind = atoi(a[1].c_str());
        if (!active() || !is_guest() || local_play() || guest_village_ids().empty() || kind < 1 || kind > 9)
            return "Build from the guest's Village page while your village has a living member.";
        if (!(g_tool_unlocks & (1u << kind))) return "Ally with or conquer other tribes to unlock that tool.";
        mouse::install(H->game_window());
        g_build_kind = kind;
        g_attack_click = g_raid_click = g_equip_click = g_heal_click = g_gift_click = g_perform_click = false;
        g_march_click = mouse::clicks();
        g_march_until = H->time_seconds() + 30;
        return "Click clear ground 12 to 35 metres from your hut within 30 seconds. Leave eight metres around other buildings.";
    }
    if (a.size() == 1 && a[0] == "baby") {
        if (!active() || !is_guest() || local_play()) return "Add a baby from the guest's Village page.";
        auto ids = guest_village_ids();
        if (ids.empty()) return "Your village needs a living member before adding a baby.";
        if (!guest_birth_click()) return "That baby was requested a moment ago."; // BUG-9299
        send_cmd(CMD_BABY, {ids.front()}, 0, {}, {});
        return "Birth requested. The host checks your village's food and population limit.";
    }
    if ((a.size() == 1 || a.size() == 2) && a[0] == "rebuild") {
        if (!active() || !village_orders()) return "Rebuilding requires a two-founder Tribal campaign.";
        // `rebuild <seat>` (BUG-9135): the founder seat to rebuild (0 the host's); without one the captured founder village
        int action = 0;
        if (a.size() == 2) {
            char* end = nullptr;
            const long seat = strtol(a[1].c_str(), &end, 10);
            if (!end || *end || seat < 0 || seat >= (long)founders::kMaxSeats) return "Supply a founder seat (0 is the host's village).";
            action = (int)tribe_seats::seat_action((int)seat);
        }
        uint16_t helper = 0;
        if (is_host()) {
            for (const auto& [person, entry] : g_hm)
                if (entry.owner == 0 && living(person) && F<uint8_t>(person, kSelectedOff)) { helper = entry.id; break; }
            return helper && queue_partner_rebuild(0, helper, action) ? "Rebuilding requested." : "Select a living villager to help your partner rebuild.";
        }
        for (const auto& [id, entry] : g_gm)
            if (entry.c && entry.owner == C.sess->my_id() && F<uint8_t>(entry.c, kSelectedOff)) { helper = id; break; }
        if (!helper) return "Select a living villager to help your partner rebuild.";
        send_cmd(CMD_REBUILD, {helper}, action, {}, {});
        return "Rebuilding requested.";
    }
    // bind_founder <seat> <player>: host (BUG-9135), a seat of an older save (no identity, its partner not recognised
    // by creature) belongs to connected player <player> from now on
    if (a.size() == 3 && a[0] == "bind_founder") {
        if (!active() || !is_host() || !g_multi_founders) return "Requires the Tribe host with tribe.multi_founders on.";
        const int seat = atoi(a[1].c_str());
        const int player = atoi(a[2].c_str());
        if (seat < 1 || seat >= (int)founder_seats()) return "No such partner founder seat.";
        if (g_order_roster.entries[seat].player) return "That seat already knows its player.";
        if (player <= 0 || player >= 0xFE || !net::is_player(*C.sess, (uint8_t)player)) return "No such connected player.";
        const uint64_t id = identity::of((uint8_t)player);
        if (!id) return "That player has not sent an identity (an older version?).";
        if (g_order_roster.seat_of_player(id) >= 0) return "That player already has a founder seat.";
        if (g_bind_queued) return "A seat binding is being saved; try again.";
        queue_identity_bind(seat, id);
        return "Binding queued; coop.tribe shows the seat's identity once saved.";
    }
    if (a.size() == 1 && (a[0] == "march" || a[0] == "attack" || a[0] == "raid" || a[0] == "equip" || a[0] == "heal" || a[0] == "gift_food" || a[0] == "perform")) {
        if (!active() || !is_guest() || local_play() || guest_village_ids().empty())
            return "The host must enable village orders for your registered species.";
        mouse::install(H->game_window());
        g_build_kind = 0;
        g_raid_click = a[0] == "raid";
        g_equip_click = a[0] == "equip";
        g_heal_click = a[0] == "heal";
        g_gift_click = a[0] == "gift_food";
        g_perform_click = a[0] == "perform";
        g_attack_click = a[0] == "attack" || g_raid_click || g_equip_click || g_heal_click || g_gift_click || g_perform_click;
        if (g_attack_click && guest_village_ids(true).empty()) return "Select your villagers before choosing this action.";
        g_march_click = mouse::clicks();
        g_march_until = H->time_seconds() + 30;
        return g_perform_click ? "Left-click an NPC villager within 30 seconds. Bring your chief and musicians, then answer requests with 1, 2 or 3." :
            g_gift_click ? "Left-click another tribe's hut within 30 seconds. Your selected villagers will deliver food from your village." :
            g_heal_click ? "Left-click an injured friendly villager within 30 seconds. Selected villagers with healing tools will help them." :
            g_equip_click ? "Left-click a rack in your village within 30 seconds. Selected adult villagers will collect tools; your chief keeps their staff." :
            g_raid_click ? "Left-click an enemy hut or tool building within 30 seconds. Your selected villagers will raid it." :
            g_attack_click ? "Left-click an enemy villager within 30 seconds. Your selected villagers will attack." :
            "Left-click the destination within 30 seconds.";
    }
    if (a.size() == 1 && a[0] == "select_village") {
        if (!active() || !is_guest()) return "Select the village on the guest in Tribe Stage.";
        unsigned selected = 0;
        for (uint16_t id : guest_village_ids()) {
            void* c = g_gm.at(id).c;
            vcall<int>((uint8_t*)c + 0xC0, 0x54 / 4, 1);
            selected += F<uint8_t>(c, kSelectedOff) != 0;
        }
        return "Guest villagers selected: " + std::to_string(selected);
    }
    if (a.size() == 2 && a[0] == "village_orders") {
        if (!active() || !is_host()) return "Change village orders on the Tribe host.";
        if (rescue_pending()) return "Wait for the last villager to revive or respawn.";
        g_restore_village_orders = false;
        if (a[1] == "off") {
            g_auto_found_manual_off = true;
            g_order_roster = {};
            g_split_for.clear(); // restore the normal split on the next snapshot
            return "Shared tribe orders restored.";
        }
        founders::Roster roster;
        if (a[1] != "on") return "Use village_orders on or off.";
        if (!founders::read(world::current_game_key(), roster)) return "Register both founding villages first.";
        g_auto_found_manual_off = false;
        g_order_roster = roster;
        return "Village walking orders enabled for this host session.";
    }
    if (a.size() == 1 && a[0] == "register_guest") {
        if (!active() || !is_host() || C.sess->players().size() != 2)
            return "Register founders on the Tribe host with exactly one guest.";
        uint8_t guest = 0;
        for (const auto& player : C.sess->players())
            if (player.id) guest = player.id;
        auto key = creations::player_key(guest, creations::kCreature);
        void* home = player_tribe();
        if (!home || !guest || !key.instance || !creations::player_species(guest))
            return "Waiting for the guest's selected creature.";
        void* village = nullptr;
        for (void* t : all_tribes()) {
            if (tribe_info(t).key.instance != key.instance) continue;
            if (t == home || village) return "Founders need two distinct, identifiable villages.";
            village = t;
        }
        if (!village) return "No village matches the guest's selected species.";
        founders::Roster roster{tribe_info(home).key.instance, key.instance,
                               F<uint32_t>(home, 0x30), F<uint32_t>(village, 0x30)};
        std::string err;
        auto planet = world::current_game_key();
        if (!founders::can_record(planet, roster, err) || !creations::archive_guest_model(guest, planet, err)) return err;
        return founders::record(planet, roster, err) ? founders::describe(roster) : err;
    }
    if (a.size() == 1 && a[0] == "wins") return goal_history_line() + "\nparty wipes: " + std::to_string(g_party_wipes) +
        (g_last_wipe.empty() ? "" : "\nlast: " + g_last_wipe) + // BUG-9155
        "\nregroup (BUG-9320) fix=" + std::to_string((int)g_wipe_regroup) + " regroups=" + std::to_string(g_regroups) +
        " blocked=" + std::to_string(g_regroup_blocked) + " sent_home=" + std::to_string(g_regroup_sent_home) +
        " members_blocked=" + std::to_string(g_regroup_members_blocked) + " walked_home=" +
        std::to_string(g_regroup_walked_home) + " left=" + std::to_string((int)std::max(0.0, g_regroup_until - H->time_seconds())) + " s";
    if (a.size() == 1 && a[0] == "pens") { // BUG-9326 tests: each founder village's animal pen, egg pen and pen herd
        std::string out;
        char line[320];
        auto row = [&](const char* who, int seat, void* v) {
            if (!v || !skg::readable((uint8_t*)v + 0x19C4, 12)) {
                snprintf(line, sizeof line, "%s %d: no village\n", who, seat);
            } else {
                void* herd = F<void*>(v, 0x19CC);
                int animals = -1;
                if (herd && skg::readable((uint8_t*)herd + 0x40, 8))
                    animals = (int)((F<uintptr_t>(herd, 0x44) - F<uintptr_t>(herd, 0x40)) / 4);
                snprintf(line, sizeof line, "%s %d village %p (%08X): pen %p egg_pen %p herd %p animals %d egg_food %.1f\n", who,
                         seat, v, F<uint32_t>(v, 0x30), F<void*>(v, 0x19C4), F<void*>(v, 0x19C8), herd, animals,
                         F<float>(v, 0x2C0));
            }
            out += line;
        };
        for (size_t seat = 0; seat < founder_seats(); ++seat) row("seat", (int)seat, founder_village((int)seat));
        if (!is_host()) row("own", -1, g_own_village);
        snprintf(line, sizeof line, "partner_pens fix=%d guard=%d made=%u fails=%u last: %s\n", (int)g_partner_pens,
                 (int)g_partner_pen_fix, g_pens_made, g_pen_fails, g_pens_last.empty() ? "-" : g_pens_last.c_str());
        out += line;
        return out;
    }
    if (a.size() == 1 && a[0] == "totems") { // BUG-9155 tests: each founder village's totem: pieces and model slots
        std::string out;
        for (size_t seat = 0; seat < founder_seats(); ++seat) {
            void* village = founder_village((int)seat);
            void* t = village ? F<void*>(village, 0x19D0) : nullptr;
            char line[512];
            if (!t || !game::object_alive(t) || !skg::readable((uint8_t*)t + 0x80, 0xC0)) {
                snprintf(line, sizeof line, "seat %zu: no totem\n", seat);
                out += line;
                continue;
            }
            const uintptr_t types = F<uintptr_t>(t, 0x11C), types_end = F<uintptr_t>(t, 0x120);
            const uintptr_t slots = F<uintptr_t>(t, 0x108);
            snprintf(line, sizeof line,
                     "seat %zu totem %p: pieces %d (cap %d) colours %d; +108 %08X +10C %08X +110 %08X +114 %08X "
                     "+118 %08X; height +80 %.2f radius +90 %.2f\n  slots:",
                     seat, t, (int)((types_end - types) / 4), (int)((F<uintptr_t>(t, 0x124) - types) / 4),
                     (int)((F<uintptr_t>(t, 0x134) - F<uintptr_t>(t, 0x130)) / 12), (unsigned)slots,
                     F<uint32_t>(t, 0x10C), F<uint32_t>(t, 0x110), F<uint32_t>(t, 0x114), F<uint32_t>(t, 0x118),
                     F<float>(t, 0x80), F<float>(t, 0x90));
            out += line;
            for (int i = 0; i < 8 && slots && skg::readable((void*)(slots + i * 4), 4); ++i) {
                snprintf(line, sizeof line, " %08X", *(uint32_t*)(slots + i * 4));
                out += line;
            }
            out += "\n";
        }
        { // BUG-9318: the partner totems (host) and this game's own village's totem (a guest's)
            void* own = native_player_tribe();
            void* ot = own ? F<void*>(own, 0x19D0) : nullptr;
            char line[320];
            snprintf(line, sizeof line, "partner_totems fix=%d made=%u pieces=%u fails=%u cutscenes=%u seen=%d own_totem=%p own_pieces=%d last: %s\n",
                     (int)g_partner_totems, g_partner_totems_made, g_partner_pieces, g_partner_totem_fails, g_totem_cines,
                     g_totem_seen, ot, ot && game::object_alive(ot) ? (int)((F<uintptr_t>(ot, 0x120) - F<uintptr_t>(ot, 0x11C)) / 4) : -1,
                     g_totem_last.empty() ? "-" : g_totem_last.c_str());
            out += line;
        }
        return out;
    }
    if (a.size() == 2 && a[0] == "win") { // BUG-9155 tests (host): an alliance with village <faction hex> as a native win
        if (!active() || !is_host()) return "Requires the Tribe host.";
        const uint32_t faction = (uint32_t)strtoul(a[1].c_str(), nullptr, 16);
        void* village = nullptr;
        for (void* t : all_tribes()) if (F<uint32_t>(t, 0x30) == faction) village = t;
        uintptr_t get = H->sym("SporeCoop::cTribeUI_Get"), add = H->sym("SporeCoop::TribeStage_AddGoalProgress");
        uintptr_t calculate = H->sym("Simulator::cRelationshipManager::CalculateRelationship");
        uintptr_t apply = H->sym("Simulator::cRelationshipManager::ApplyRelationship");
        void* ui = get ? skg::cdecl_call<void*>(get) : nullptr;
        void* manager = relationship_manager();
        void* home = player_tribe();
        void* totem = home ? F<void*>(home, 0x19D0) : nullptr;
        if (!village || !ui || !add || !calculate || !apply || !manager || !totem || g_order_roster.contains_faction(faction))
            return "No such NPC village, or the goal functions are missing.";
        const float allied = F<float>(manager, 0x1C);
        for (size_t s = 0; s < founder_seats(); ++s)
            if (void* founder = founder_village((int)s)) {
                const uint32_t f = F<uint32_t>(founder, 0x30);
                const float now_rel = thiscall<float>(calculate, manager, faction, f, 0);
                (void)thiscall<float>(apply, manager, faction, f, 0x0530CF07u, allied + 1 - now_rel);
            }
        // the queued win; its totem piece comes from the game itself (TribeGame_ModeChanged runs the reward queue,
        // 0xCDAC90, which calls Totem_AddSegment). Until 2026-11-12 this command added a piece too: two per test win,
        // which filled the test copy's totem past its 5 model slots (BUG-9158).
        thiscall<void>(add, ui, 2, village);
        return "Allied with " + a[1] + " as a win. " + goal_history_line();
    }
    if (a.size() == 2 && a[0] == "wipe") { // BUG-9155 tests (host): the party wipe of seat N now, then the reload
        if (!active() || !is_host() || !founder_seats()) return "Requires the Tribe host with founder villages.";
        const std::string text = party_wipe(atoi(a[1].c_str()), "the test command coop.tribe wipe");
        if (C.notice) C.notice(text);
        wipe_refresh(H->time_seconds());
        return text + (g_wipe_refresh_until ? " (the refresh waits for the save)" : "");
    }
    if ((a.size() == 1 || a.size() == 2) && a[0] == "camera") { // BUG-9153: `camera own`: look at the own village now
        std::string out = gamefixes::camera_status();
        if (a.size() == 2 && a[1] == "own" && g_own_village && game::object_alive(g_own_village)) {
            net::Vec3 home = tribe_pos(g_own_village);
            const float at[3] = {home.x, home.y, home.z};
            out += gamefixes::tribe_camera_to(at) ? " -> moved to the own village" : " -> not moved";
        }
        return out;
    }
    if (a.size() == 1 && a[0] == "foodshare") { // BUG-9154: the party's food share (host)
        char b[200];
        snprintf(b, sizeof b, "party food: share=%d shares=%u given=%.2f created=%.2f gifts=%u presses=%u", (int)g_food_share,
                 g_shares, g_share_given, g_share_created, g_party_gifts, g_gift_presses);
        std::string out = b;
        for (size_t seat = 0; seat < founder_seats() && seat < g_share_village.size(); ++seat) {
            double f = -1;
            if (g_share_village[seat]) shared::tribe_food(g_share_village[seat], f);
            snprintf(b, sizeof b, "\n  seat %u: player=%u food=%.2f base=%.2f", (unsigned)seat, (unsigned)player_of_seat((int)seat),
                     f, g_share_base[seat]);
            out += b;
        }
        return out;
    }
    if (a.size() == 1 && a[0] == "species") { // BUG-9301: each village's species (host: its tribes; guest: the mapped copies)
        std::string out;
        char b[200];
        snprintf(b, sizeof b, "species fixed=%u members=%u wanted=%u last=%s\n", g_species_fixed, g_species_members,
                 g_species_wanted, g_species_last.empty() ? "-" : g_species_last.c_str());
        out += b;
        auto list = is_host() ? all_tribes() : g_local_tribe_of;
        for (size_t i = 0; i < list.size() && i < 32; i++) {
            void* t = list[i];
            if (!t || !game::object_alive(t)) { out += "  tribe " + std::to_string(i) + ": none\n"; continue; }
            void* s0 = F<void*>(t, 0x18CC);
            std::set<uint32_t> keys;
            for (void* c : members(t)) keys.insert(game::species_key(c).instance);
            std::string ks;
            for (uint32_t k : keys) { snprintf(b, sizeof b, " %08X", k); ks += b; }
            snprintf(b, sizeof b, "  tribe %u%s: slot0=%08X members=%u species:", (unsigned)i, t == player_tribe() ? " (player)" : "",
                     s0 && skg::readable((uint8_t*)s0 + 0x504, 4) ? F<uint32_t>(s0, 0x504) : 0u, (unsigned)members(t).size());
            out += b + ks;
            if (!is_host() && i < g_species_host.size() && g_species_host[i]) { // the host's key, and what it is here
                const uint32_t h = g_species_host[i];
                const uint32_t l = creations::local_species({h, 0x2B978C46, 0x40626200}).instance;
                snprintf(b, sizeof b, " (host %08X = %08X here)", h, l);
                out += b;
            }
            out += "\n";
        }
        return out;
    }
    if (a.size() == 1 && a[0] == "perspective") { // BUG-9153
        char b[384];
        void* nt = native_player_tribe();
        snprintf(b, sizeof b, "perspective native=%p host=%p own=%p swaps=%u restores=%u babies=%u tools=%u hutless=%u last=%p "
                 "cards=%d player_members=%u cards_off=%u card_passes=%u",
                 nt, g_persp_host, g_own_village, g_persp_swaps, g_persp_restores, g_native_babies,
                 g_native_tools, g_hutless_reads, g_hutless_last, roster_cards(), nt ? (unsigned)members(nt).size() : 0u,
                 g_swap_cards_off, g_swap_card_passes);
        return b;
    }
    if (a.size() == 2 && a[0] == "test_perspective") {
        if (!active() || !is_guest()) return "Requires a guest in Tribe Stage.";
        char* end = nullptr;
        uint32_t species = (uint32_t)strtoul(a[1].c_str(), &end, 16);
        if (!species || !end || *end) return "Supply the guest's creature instance in hex.";
        uintptr_t set = H->sym("Simulator::cGameNounManager::SetPlayerTribe");
        void* mgr = game::noun_manager();
        void* original = player_tribe();
        if (!set || !mgr || !original) return "Native tribe selection unavailable on this build.";
        void* other = nullptr;
        for (void* t : all_tribes()) {
            if (tribe_info(t).key.instance != species) continue;
            if (t == original || other) return "Expected one distinct guest village.";
            other = t;
        }
        if (!other) return "Guest village has not arrived.";
        // One main-thread call. Keep the original alive until the native manager holds it again.
        vcall<int>(original, 0);
        thiscall<void>(set, mgr, other);
        bool selected = player_tribe() == other;
        thiscall<void>(set, mgr, original);
        bool restored = player_tribe() == original;
        vcall<int>(original, 1);
        return selected && restored ? "Native guest village selected and original restored." :
                                      "Native tribe selection check failed.";
    }
    if (!a.empty() && a[0] == "villages") {
        if (!active()) return "Open a Tribe-stage session first.";
        std::string out;
        for (void* t : all_tribes()) {
            auto people = members(t);
            char line[180];
            snprintf(line, sizeof line, "village %08X species=%08X members=%u native_player=%d\n",
                     F<uint32_t>(t, 0x30), tribe_info(t).key.instance, (unsigned)people.size(), t == player_tribe());
            out += line;
        }
        return out;
    }
    // Explicit founding probes remain for fixtures. Normal campaign entry uses
    // auto_founders_tick with placement, archive, registration and checkpoint guards.
    if (a.size() == 1 && a[0] == "refound_home_status") return g_home_probe_result;
    if (a.size() == 2 && a[0] == "refound_home_probe") {
        char* end = nullptr;
        uint32_t conqueror = (uint32_t)strtoul(a[1].c_str(), &end, 16);
        if (!conqueror || !end || *end) return "Supply the enemy conqueror faction in hex.";
        if (g_home_probe_pending) return "Host refounding probe already queued.";
        g_home_probe_pending = true;
        g_home_probe_result = "pending";
        g_home_probe_world = world::current_game_key();
        H->run_outside_frame([](void* value) {
            g_home_probe_result = !g_home_probe_world.empty() && g_home_probe_world == world::current_game_key()
                ? rebuild_founder((uint32_t)(uintptr_t)value) : "The test world changed; host replacement cancelled.";
            if (g_home_probe_result.starts_with("Host replacement ")) {
                std::string error;
                if (world::checkpoint_reload(error)) {
                    if (C.notice) C.notice("Rebuilding village: saving and refreshing both players' worlds.");
                } else {
                    g_home_probe_result += "; recovery refresh failed: " + error;
                    if (C.notice) C.notice(g_home_probe_result);
                }
            }
            g_home_probe_pending = false;
            H->log(M, SK_INFO, "tribe: %s", g_home_probe_result.c_str());
        }, (void*)(uintptr_t)conqueror);
        return "Host refounding probe queued. Read refound_home_status.";
    }
    bool refounding = a.size() == 1 && a[0] == "refound_guest";
    bool founding = refounding || (!a.empty() && a[0] == "found_guest");
    if (founding && (!active() || !is_host() || !a_SpawnNpcTribe || C.sess->players().size() != 2))
        return "Founding requires a host and one guest in Tribe Stage.";
    // npc_tribe <members> <metres>: tests (BUG-0381), the host's game forms an NPC tribe that far from the
    // village (as the game's tribe controller does during play: the guests' games do not)
    if (founding || (a.size() >= 3 && a[0] == "npc_tribe" && is_host() && a_SpawnNpcTribe)) {
        void* pt = player_tribe();
        if (!pt)
            return "no player tribe";
        net::Vec3 c = tribe_pos(pt);
        float r = drive::speed(c), d = founding ? (refounding ? -120.f : 120.f) : (float)atof(a[2].c_str());
        if (r < 1)
            return "no village position";
        // a direction across the surface: c x (0,1,0) (or x (1,0,0) at a pole), then back onto the sphere
        net::Vec3 u{c.z, 0, -c.x};
        if (drive::speed(u) < 1e-3f)
            u = {0, -c.z, c.y};
        float ul = drive::speed(u);
        net::Vec3 q{c.x + u.x / ul * d, c.y + u.y / ul * d, c.z + u.z / ul * d};
        float ql = drive::speed(q);
        skg::Vector3 pos{q.x / ql * r, q.y / ql * r, q.z / ql * r};
        if (!founding && a[2] == "clear") {
            net::Vec3 site;
            bool found = false;
            for (void* anchor : all_tribes()) {
                if (founding_site(anchor, site)) { found = true; break; }
            }
            if (!found) return "No clear, level rival site was found.";
            pos = {site.x, site.y, site.z};
        }
        void* species = nullptr;
        uint32_t replacement_faction = 0;
        int archetype = 0;
        if (!founding && a.size() == 4 && a[2] == "clear") {
            char* end = nullptr;
            const auto instance = (uint32_t)strtoul(a[3].c_str(), &end, 16);
            if (!instance || !end || *end) return "Supply the rival's creature model key.";
            for (void* village : all_tribes())
                if (tribe_info(village).key.instance == instance) return "That creature already has a village.";
            species = game::species_by_key({instance, 0x2B978C46, 0x40626200});
            if (!species) return "The requested rival species is unavailable.";
            // Use the first native rival's configuration for a three-member
            // opponent. The raw factory leaves both archetypes without an
            // instrument, so stock the new opponent before returning.
            archetype = 2;
        }
        if (founding) {
            uint8_t guest = 0;
            for (const auto& player : C.sess->players())
                if (player.id) guest = player.id;
            auto key = creations::player_key(guest, creations::kCreature);
            if (!guest || !key.instance || !(species = creations::player_species(guest)))
                return "Waiting for the guest's selected creature. No village created.";
            for (void* other : all_tribes()) {
                if (tribe_info(other).key.instance == key.instance)
                    return "This species already has a village. No village created.";
                if (net::dist(tribe_pos(other), {pos.x, pos.y, pos.z}) < 60.f)
                    return "The test founding site is occupied. No village created.";
            }
            std::string err;
            auto planet = world::current_game_key();
            founders::Roster prior;
            bool registered = founders::read(planet, prior);
            if (refounding) {
                if (!registered || !g_refound_ready || prior.guest().species != key.instance ||
                    prior.home().faction != F<uint32_t>(pt, 0x30) || prior.home().species != tribe_info(pt).key.instance)
                    return "Refounding requires the original two founders and the supported native factory.";
                for (void* other : all_tribes())
                    if (F<uint32_t>(other, 0x30) == prior.guest().faction)
                        return "Retire the defeated village before refounding its faction.";
                replacement_faction = prior.guest().faction;
            } else if (registered) return "This planet already has two registered founders. No village created.";
            if (!creations::archive_guest_model(guest, planet, err)) return err;
        }
        g_refound_faction = replacement_faction;
        void* t = skg::cdecl_call<void*>(a_SpawnNpcTribe, &pos, archetype, founding ? 3 : atoi(a[1].c_str()),
                                          founding ? 15 : 0, 0, species);
        g_refound_faction = 0;
        if (!t)
            return "SpawnNpcTribe returned null";
        if (archetype == 2 && !stock_trial_instrument(t))
            return "Rival village founded, but no native instrument slot could be filled.";
        net::Vec3 tp = tribe_pos(t);
        char b[160];
        snprintf(b, sizeof b, "npc tribe %p at (%.1f %.1f %.1f): %u members, %.0f m from the village", t, tp.x, tp.y, tp.z,
                 (unsigned)members(t).size(), net::dist(tp, c));
        return b;
    }
    // npc_tribe_at <members> <x> <y> <z>: tests (BUG-0332), SpawnNpcTribe at exactly that position (as a guest makes its
    // copy of a host's new village, tribe.npc_tribes), with the game's ground there before and after
    if (a.size() >= 5 && a[0] == "npc_tribe_at" && a_SpawnNpcTribe) {
        net::Vec3 q{(float)atof(a[2].c_str()), (float)atof(a[3].c_str()), (float)atof(a[4].c_str())};
        float g0 = game::ground_radius(q);
        skg::Vector3 pos{q.x, q.y, q.z};
        void* t = skg::cdecl_call<void*>(a_SpawnNpcTribe, &pos, 0, atoi(a[1].c_str()), 0, 0, (void*)nullptr);
        if (!t)
            return "SpawnNpcTribe returned null";
        net::Vec3 tp = tribe_pos(t);
        char b[200];
        snprintf(b, sizeof b, "npc tribe %p at (%.2f %.2f %.2f) r %.2f: %u members; ground before %.2f after %.2f, %.2f m from the given point",
                 t, tp.x, tp.y, tp.z, drive::speed(tp), (unsigned)members(t).size(), g0, game::ground_radius(q), net::dist(tp, q));
        return b;
    }
    // anims: tests (BUG-0569), the animation each member plays now as the game holds it (Anim::AnimatedCreature
    // vt 0x58 GetCurrentAnimation): host, its members by id (with the tribe index), guest, its mirrors by the host's id
    if (!a.empty() && a[0] == "holdtrace") { // tests (BUG-0968): the guest's last hold events, oldest first
        int want = a.size() > 1 ? atoi(a[1].c_str()) : -1;
        std::string o;
        char b[96];
        uint32_t n = std::min<uint32_t>(g_hold_ev_n, 4096);
        for (uint32_t i = g_hold_ev_n - n; i != g_hold_ev_n; i++) {
            const HoldEv& e = g_hold_ev[i % 4096];
            if (want >= 0 && e.id != want)
                continue;
            snprintf(b, sizeof b, "hev %.3f %u %c %08X %08X\n", e.t, e.id, e.what, e.a, e.b);
            o += b;
        }
        snprintf(b, sizeof b, "now %.3f\n", H->time_seconds());
        return o + b;
    }
    if (!a.empty() && a[0] == "anims") {
        std::string o;
        char b[224];
        auto line = [&](uint16_t id, void* c, uint32_t bhv, uint32_t idle) {
            uint32_t an = 0;
            if (c && game::object_alive(c) && game::drawn_state(c, nullptr, &an)) {
                net::Vec3 p = game::position(c);
                uint8_t* tr = main_track(c);
                snprintf(b, sizeof b, "cur %u anim=%08X bhv=%08X pos=(%.1f %.1f %.1f) idle=%08X hold=%d t=%.3f loop=%d now=%.3f a0=%.3f b0=%d\n", id, an,
                         bhv, p.x, p.y, p.z, idle, has_body(c) && hold_modifier(c, false) ? 1 : 0, tr ? *(double*)(tr + 0xA8) : -1.0,
                         tr ? (int)track_loops(tr) : -1, H->time_seconds(), tr ? *(float*)(tr + 0xA0) : 0.f, tr ? *(int*)(tr + 0xB0) : 0);
                o += b;
            }
        };
        if (is_host()) // bhv: the last animation its behaviour tree started (the game's call, game.cpp's listener)
            for (auto& [c, m] : g_hm)
                line(m.id, c, m.bhv_anim, m.idle_anim);
        else
            for (auto& [id, g] : g_gm)
                line(id, mirror_ok(g) ? g.c : nullptr, g.relayed_anim, 0);
        return o + "anims fix=" + std::to_string((int)g_mirror_anims_fix) + " sent=" + std::to_string(g_anim_relay_sent) +
               " rx=" + std::to_string(g_anim_relay_rx) + " played=" + std::to_string(g_anim_relay_played) + " failed=" +
               std::to_string(g_anim_relay_failed) + " snap_played=" + std::to_string(g_anim_snap_played) + "\nair fix=" + std::to_string((int)g_mirror_air_fix) + " sent=" + std::to_string(g_air_sent) +
               " rx=" + std::to_string(g_air_rx) + " placed=" + std::to_string(g_air_placed) + " landed=" + std::to_string(g_air_landed) + " culled_lifts=" + std::to_string(game::air_culled_lifts()) + " hunger_sets=" + std::to_string(g_hunger_sets) + "\nidle fix=" + std::to_string((int)g_mirror_idle_fix) +
               " sent=" + std::to_string(g_idle_sent) + " refreshed=" + std::to_string(g_idle_refreshed) + " played=" + std::to_string(g_idle_played) +
               " stale_cut=" + std::to_string(g_stale_cut) + "\nphase fix=" + std::to_string((int)g_mirror_phase_fix) +
               " sent=" + std::to_string(g_phase_sent) + " rx=" + std::to_string(g_phase_rx) + " set=" + std::to_string(g_phase_set) + " unlooped=" + std::to_string(g_phase_unlooped) +
               " last_off=" + std::to_string(g_phase_last_off) + "\ntracks fix=" + std::to_string((int)g_phase_tracks_fix) +
               " sent=" + std::to_string(g_tracks_sent) + " rx=" + std::to_string(g_tracks_rx) + " set=" + std::to_string(g_tracks_set) + "\nhold fix=" + std::to_string((int)g_mirror_hold_fix) + " sent=" + std::to_string(g_hold_sent) + " rx=" + std::to_string(g_hold_rx) +
               " bound=" + std::to_string(g_hold_bound) + " item_sets=" + std::to_string(g_hold_item_sets) + " anim_plays=" + std::to_string(g_hold_anim_plays) + " queued=" + std::to_string(g_hold_queued) + "\ntheme fix=" + std::to_string((int)g_theme_fix) +
               " sent=" + std::to_string(g_theme_sent) + " rx=" + std::to_string(g_theme_rx) + " played=" + std::to_string(g_theme_played) +
               "\nparty fix=" + std::to_string((int)g_party_fix) + " sent=" + std::to_string(g_party_sent) + " rx=" +
               std::to_string(g_party_rx) + " played=" + std::to_string(g_party_played) + " stopped=" + std::to_string(g_party_stopped) + " outside=" + std::to_string(g_party_stops_outside) +
               "\nbaby fix=" + std::to_string((int)g_guest_baby_fix) + " sent=" + std::to_string(g_babies_sent) + " made=" + std::to_string(g_babies_made) + " paired=" + std::to_string(g_babies_paired) +
               " local=" + std::to_string(g_babies_local) + " from=" + [] { char b[16]; snprintf(b, sizeof b, "%X", (unsigned)g_baby_from); return std::string(b); }() +
               "\nbaby_pair fix=" + std::to_string((int)g_baby_pair_fix) + " seen=" + std::to_string(g_buys_seen) + " own=" +
               std::to_string(g_buys_own) + " other=" + std::to_string(g_buys_other) + " none=" + std::to_string(g_buys_none) +
               " waiting=" + std::to_string(g_buys.size()) + " last " + g_baby_last;
    }
    // form_species: tests (upstream BUG-1233 / 1238 / 1392, BUG-9382): the species list guard's switches, counts and its
    // reading of the NPC tribe controller now
    if (!a.empty() && (a[0] == "graduation" || a[0] == "gradcine")) // upstream BUG-1325 (BUG-9384)
        return graduation_cmd(a);
    if (!a.empty() && a[0] == "form_species") {
        void* ctrl = a_NpcCtrl ? skg::cdecl_call<void*>(a_NpcCtrl) : nullptr;
        FormSpecies s;
        const bool read = ctrl && form_species_state(ctrl, s);
        return "form_species fix=" + std::to_string((int)g_form_species_fix) + " held=" + std::to_string(g_forms_past) +
               " last_fix=" + std::to_string((int)g_last_species_fix) + " last=" + std::to_string(g_forms_last) +
               " fresh_fix=" + std::to_string((int)g_form_species_fresh_fix) + " fresh=" + std::to_string(g_forms_fresh) +
               " run=" + std::to_string(g_forms_run) + " now: " + (read ? g_form_species_last : std::string("no controller"));
    }
    if (!a.empty() && a[0] == "form_pace") // tests (BUG-0571): the last decision of tribe.form_pace
        return "form_pace fix=" + std::to_string((int)g_form_pace_fix) + " held=" + std::to_string(g_forms_paced) + " last: " +
               (g_pace_last.empty() ? "-" : g_pace_last);
    // form: tests (BUG-0483), this game's NPC tribe controller forms its next tribe now (what it does during play)
    if (!a.empty() && a[0] == "form" && o_Form && a_NpcCtrl) {
        void* ctrl = skg::cdecl_call<void*>(a_NpcCtrl);
        if (!ctrl)
            return "no NPC tribe controller";
        size_t before = all_tribes().size();
        // BUG-0587: the controller forms nothing while the next tribe's species model is not baked yet: it asks
        // IBakeManager to bake it and returns (0xCC6440: species = list +0xD0 [min(tribes - 1, size - 1)],
        // IBakeManager vt 0x1C(species + 0x504, 0) false). Said here, so a test sees why nothing was formed.
        std::string why;
        static uintptr_t a_Bake = H->sym("Editors::IBakeManager::Get");
        auto* lb = F<void**>(ctrl, 0xD0);
        auto* le = F<void**>(ctrl, 0xD4);
        if (a_Bake && lb && le > lb && before > 0) {
            size_t i = std::min(before - 1, (size_t)(le - lb) - 1);
            void* species = lb[i];
            void* bm = species ? skg::cdecl_call<void*>(a_Bake) : nullptr;
            if (bm) {
                bool baked = vcall<char>(bm, 0x1C / 4, (uint8_t*)species + 0x504, 0) != 0;
                char b[96];
                snprintf(b, sizeof b, " (next species %p %s)", species, baked ? "baked" : "not baked yet");
                why = b;
            }
        }
        // and what else it needs: fewer tribe nouns (alive or not) than its property list allows, a spawn marker
        // (noun 0x36BE27E with +0x108 == 0x57F09E5E) left
        struct Cnt {
            int nouns = 0, markers = 0;
        } cnt;
        game::for_each_object(
            [](void* o, uint32_t noun, void* u) {
                auto* c = (Cnt*)u;
                if (noun == kTribeNoun)
                    c->nouns++;
                else if (noun == 0x36BE27E && F<uint32_t>(o, 0x108) == 0x57F09E5E)
                    c->markers++;
                return true;
            },
            &cnt);
        why += " (tribe nouns " + std::to_string(cnt.nouns) + ", tribe spawn markers " + std::to_string(cnt.markers) + ")";
        uint32_t blocked0 = g_forms_blocked;
        h_Form(ctrl, 0);
        return "tribes " + std::to_string(before) + " -> " + std::to_string(all_tribes().size()) + why +
               (g_forms_blocked != blocked0 ? " (blocked: tribe.guest_tribes)" : "") +
               (g_pace_last.empty() ? "" : " (pace: " + g_pace_last + ")");
    }
    // markers: tests (BUG-0332), the NPC tribe spawn markers of this game (noun 0x36BE27E, +0x108 == 0x57F09E5E: where the
    // tribe controller forms the next tribes) with their positions
    if (!a.empty() && a[0] == "markers") {
        std::string out;
        game::for_each_object(
            [](void* o, uint32_t noun, void* u) {
                if (noun == 0x36BE27E && F<uint32_t>(o, 0x108) == 0x57F09E5E) {
                    // a placed planet object: its position at +0x1A8 (docs/re/host-centric.md, the activation pass)
                    const float* q = (const float*)((uint8_t*)o + 0x1A8);
                    char b[96];
                    snprintf(b, sizeof b, "marker %p pos=(%.2f %.2f %.2f)\n", o, q[0], q[1], q[2]);
                    *(std::string*)u += b;
                }
                return true;
            },
            &out);
        return (out.empty() ? "no markers\n" : out) + "markers_used=" + std::to_string(g_markers_used) + "\n";
    }
    if (!a.empty() && a[0] == "trees") { // trees near the village with their raw fields (RE)
        net::Vec3 at;
        center(at);
        std::vector<std::pair<float, std::string>> v;
        for_each_tree([&](void* t, const net::Vec3& p) {
            char b[256];
            float d = net::dist(p, at);
            snprintf(b, sizeof b, "%p d=%.0f pos=(%.1f %.1f %.1f) c=%04X e=%04X 1c=%.2f 48=%08X 4c=%08X 50=%08X 54=%08X 58=%08X 6c=%.2f 78=%08X 7c=%02X\n",
                     t, d, p.x, p.y, p.z, F<uint16_t>(t, 0xC), F<uint16_t>(t, 0xE), F<float>(t, 0x1C), F<uint32_t>(t, 0x48),
                     F<uint32_t>(t, 0x4C), F<uint32_t>(t, 0x50), F<uint32_t>(t, 0x54), F<uint32_t>(t, 0x58), F<float>(t, 0x6C),
                     F<uint32_t>(t, 0x78), F<uint8_t>(t, 0x7C));
            v.push_back({d, b});
        });
        std::sort(v.begin(), v.end());
        std::string out;
        for (size_t i = 0; i < v.size() && i < (a.size() > 1 ? (size_t)atoi(a[1].c_str()) : 25); i++)
            out += v[i].second;
        return out;
    }
    if (a.size() >= 2 && a[0] == "objs") { // objs <noun hex>: objects of a kind near the village, world positions
        struct Q {
            uint32_t noun;
            net::Vec3 at;
            std::vector<std::pair<float, std::string>> v;
        } q{(uint32_t)strtoul(a[1].c_str(), nullptr, 16), {}, {}};
        center(q.at);
        game::for_each_object(
            [](void* o, uint32_t n, void* u) {
                auto* q = (Q*)u;
                net::Vec3 p;
                if (n == q->noun && game::object_position(o, p)) {
                    char b[128];
                    float d = net::dist(p, q->at);
                    snprintf(b, sizeof b, "%p alive=%d pos=(%.1f %.1f %.1f) dist=%.1f\n", o, (int)game::object_alive(o), p.x,
                             p.y, p.z, d);
                    q->v.push_back({d, b});
                }
                return true;
            },
            &q);
        std::sort(q.v.begin(), q.v.end());
        std::string out;
        const size_t max = a.size() >= 3 ? std::clamp<size_t>(strtoul(a[2].c_str(), nullptr, 10), 1, 2000) : 40; // tests: objs <noun> [max]
        for (size_t i = 0; i < q.v.size() && i < max; i++)
            out += q.v[i].second;
        return out + std::to_string(q.v.size()) + " objects";
    }
    return "usage: coop.tribe select <id> <0|1> | select_own <n> <0|1> | walk <x> <y> <z> | act <action> <target id> | objs <noun hex> [max]";
}

// the citizen's current behaviour-tree node (ai = c+0xB4C, node id at ai+0x1D8; docs/re/tribe.md B)
static uint32_t bt_node(void* c)
{
    uint8_t* ai = F<uint8_t*>(c, 0xB4C);
    return ai && skg::readable(ai + 0x1D8, 4) ? *(uint32_t*)(ai + 0x1D8) : 0;
}

static uint32_t cur_anim(void* c)
{
    uint32_t an = 0;
    return game::drawn_state(c, nullptr, &an) ? an : 0;
}

std::string list()
{
    std::string out;
    char b[512];
    void* pt = player_tribe();
    auto tribes = all_tribes();
    for (size_t ti = 0; ti < tribes.size(); ti++) {
        net::Vec3 p = tribe_pos(tribes[ti]);
        auto ms = members(tribes[ti]);
        TribeInfo ti_info = tribe_info(tribes[ti]); // the members' species (BUG-0381 tests)
        uintptr_t hudp = tribes[ti] == pt ? H->sym("SporeCoop::TribeHud_ptr") : 0; // BUG-0645: the HUD's cap
        void* hud = hudp && skg::readable((void*)hudp, 4) ? *(void**)hudp : nullptr;
        snprintf(b, sizeof b, "tribe %u%s at (%.0f %.0f %.0f): %u members species=%08X archetype=%d made=%d level=%d cap=%d "
                 "hud_cap=%d obj=%p color=%08X stamp=%u\n",
                 (unsigned)ti, tribes[ti] == pt ? " (player)" : "", p.x, p.y, p.z, (unsigned)ms.size(), ti_info.key.instance,
                 ti_info.arch == 0xFF ? -1 : (int)ti_info.arch, (int)ours_in(g_ours_t, tribes[ti]), F<int>(tribes[ti], 0x38),
                 a_MaxPop ? thiscall<int>(a_MaxPop, tribes[ti]) : -1,
                 hud && skg::readable(hud, 0x14) ? F<int>(hud, 0x10) : -1, tribes[ti], F<uint32_t>(tribes[ti], 0x234),
                 F<uint32_t>(tribes[ti], kTribeStampOff)); // (BUG-0947: the tribe's ground stamp, 0 none)
        out += b;
        for (void* c : ms) {
            net::Vec3 cp = game::position(c);
            uint8_t ow = owner_of(c);
            uint16_t id = 0;
            if (C.sess && C.sess->role() == net::Role::Host) {
                auto it = g_hm.find(c);
                id = it == g_hm.end() ? 0 : it->second.id;
            } else {
                auto it = g_gid_of.find(c);
                id = it == g_gid_of.end() ? 0 : it->second;
            }
            net::Vec3 v = game::velocity(c), sv{};
            const drive::State* ds = nullptr;
            if (C.sess && C.sess->role() != net::Role::Host) { // the host's velocity in the snapshot
                auto it = g_gm.find(id);
                if (it != g_gm.end()) {
                    sv = it->second.vel;
                    ds = &it->second.ds;
                }
            }
            snprintf(b, sizeof b,
                     "  #%u %p owner=%d age=%u sel=%u hp=%.1f pos=(%.1f %.1f %.1f) speed=%.1f host_speed=%.1f dead=%d bt=%08X radius=%.2f ours=%d tool=%d leader=%d item=%d model=%d hold=%d iscale=%.3f scale=%.3f maxhp=%.1f hunger=%.2f/%.2f/%.2f idle=%08X anim=%08X revive=%.1f\n",
                     id, c, ow == 0xFF ? -1 : (int)ow, F<uint8_t>(c, kAgeOff), F<uint8_t>(c, kSelectedOff),
                     game::health(c), cp.x, cp.y, cp.z, drive::speed(v), drive::speed(sv), (int)game::is_dead(c),
                     bt_node(c), game::bounding_radius(c), (int)ours_in(g_ours_c, c), F<int>(c, kHeldToolOff), (int)is_leader(c),
                     F<int>(c, kHeldItemOff), hand_model(c), hold_modifier(c, false) ? 1 : 0, read_item_scale(c), game::scale(c), game::max_health(c),
                     F<float>(c, 0xBBC), F<float>(c, 0xBB8), F<float>(c, 0xB90), F<uint32_t>(c, 0xE3C), cur_anim(c), // (BUG-0906: what the hand holds,
                     revive_seconds(c)); // whether a model is attached, 1 while the item is still being taken: not in the resting grip)
            out += b;
            if (ds) { // guests: how the mirror is driven (drive::step)
                snprintf(b, sizeof b, "     drive err=%.2f nudges=%u kept=%u teleports=%u\n", ds->last_err, ds->nudges,
                         ds->nudges_kept, ds->teleports);
                out += b;
            }
        }
    }
    return out;
}

// BUG-0664 (docs/re/tribe.md#tribe-sync-bodies): the sync-check compares members, not bodies. tribe.member_body
// (BUG-0620) keeps a dead member's body in g_hm while the host's game keeps it, but a guest spawns no mirror for a body
// (it only lets a mirror it already has lie there): a guest that joined or loaded the world while a body lay on the
// host had none, and the check said "t: 1 missing on the guest" (long_tribe on rel/0.7.9, after its restart and its
// rejoin). With the fix both sides leave bodies out of the check; off: the host lists them (0.7.9 before the fix).
static bool g_sync_bodies_fix = true;
COOP_FIX("tribe.sync_bodies", "BUG-0664", g_sync_bodies_fix,
         "tribe: the sync-check leaves the bodies of dead members out (a guest that joined meanwhile has no copy)");

std::vector<syncdbg::Entry> sync_entries()
{
    std::vector<syncdbg::Entry> v;
    game::LiveScope live; // BUG-0919 (one walk of the object list)
    if (C.sess && C.sess->role() == net::Role::Host) {
        for (auto& [c, h] : g_hm)
            if ((npc::entries_listed() ? game::listed(c) : game::object_alive(c)) && !(g_sync_bodies_fix && h.body_since != 0))
                v.push_back({"t" + std::to_string(h.id), game::position(c), game::orientation(c)});
    } else {
        for (auto& [id, g] : g_gm)
            if (mirror_ok(g) && !(g_sync_bodies_fix && g.body)) // (BUG-0955)
                v.push_back({"t" + std::to_string(id), game::position(g.c), game::orientation(g.c)});
    }
    return v;
}

int own_selected()
{
    if (!C.sess || !C.sess->connected() || game::mode_id() != modes::kTribe)
        return 0;
    int n = 0;
    uint8_t me = C.sess->my_id();
    if (C.sess->role() == net::Role::Host) {
        for (auto& [c, hm] : g_hm)
            if (hm.owner == me && F<uint8_t>(c, kSelectedOff))
                n++;
    } else
        for (auto& [id, m] : g_gm)
            if (m.c && m.owner == me && F<uint8_t>(m.c, kSelectedOff))
                n++;
    return n;
}

int give_selected(uint8_t to)
{
    if (!C.sess || !C.sess->connected() || game::mode_id() != modes::kTribe || to == C.sess->my_id())
        return 0;
    uint8_t me = C.sess->my_id();
    std::vector<uint16_t> ids;
    if (C.sess->role() == net::Role::Host) {
        for (auto& [c, hm] : g_hm)
            if (hm.owner == me && F<uint8_t>(c, kSelectedOff))
                ids.push_back(hm.id);
        give_on_host(me, to, ids);
    } else {
        for (auto& [id, m] : g_gm)
            if (m.c && m.owner == me && F<uint8_t>(m.c, kSelectedOff))
                ids.push_back(id);
        send_cmd(CMD_GIVE, ids, to, {}, {});
    }
    return (int)ids.size();
}

void give_up_now() { g_give_up_now = true; }
} // namespace tribe
