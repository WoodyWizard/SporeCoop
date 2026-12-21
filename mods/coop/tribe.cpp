#include "tribe.h"
#include "tribe_internal.h"
#include "tribe_rivals.h"
#include "tribe_rivals_logic.h"

namespace tribe_rivals {
void request_away_baby_buy();
void note_local_baby_click();
void note_local_baby_born();
bool is_protected_npc_hit(void* npc_tribe, void* attacker, uint32_t attacker_pol); // BUG-1811 (GD-57)
}
#include "party_difficulty.h"
#include "tribe_logic.h"
#include "call_guard.h"
#include "lifecycle.h"
#include "mirror_registry.h"
#include "host_busy.h"
#include "busy_model.h"
#include "world_id.h"
#include "player_life.h"

#include <atomic>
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
#include "creature_rivals.h"
#include "driver.h"
#include "effects.h"
#include "game.h"
#include "gamefixes.h"
#include "history.h"
#include "history_logic.h"
#include "modes.h"
#include "npc.h"
#include "savestrip.h"
#include "social.h"
#include "space_ext.h"
#include "stage_epoch.h"
#include "world.h"
#include "owner_claims.h"
#include "own_world.h"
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

const SkHost* H;
SkMod* M;
Ctx C;
bool g_ok;

constexpr uintptr_t kTribePosOff = 0x124;  // cTribe spatial position
static uintptr_t a_CitizenVt; // Simulator::cCreatureCitizen::vftable
constexpr uint32_t kTreeNoun = 0x6ABEE7E;    // cTreeData (planet flora: fruit trees), not a cGameData
static uintptr_t a_TreeVt;    // Simulator::cTreeData::vftable (main vtable)

uintptr_t a_GetPlayerTribe, a_DoAction, a_SetValueVector3, a_BTTick, a_DoActionForObjects, a_WalkSelected,
    a_SetSelected, a_CreateCitizen, a_AddMember, a_SpawnNpcTribe, a_MaxPop;

bool is_host() { return C.sess && C.sess->role() == net::Role::Host && C.sess->connected(); }
bool is_guest() { return C.sess && C.sess->role() == net::Role::Client && C.sess->connected(); }
bool active() { return g_ok && C.sess && C.sess->connected() && game::mode_id() == modes::kTribe; }
// BUG-0151: while the host is away (main menu) nothing simulates or orders the guest's members (the
// host sends no states and drops orders outside Tribe): the guest's own game runs their AI and its
// orders until the host is back. `coop.tribe fix away 0`: the old frozen tribe (tests).
bool g_fix_away = true;
COOP_FIX("tribe.away", "BUG-0151", g_fix_away, "tribe: while the host is away the guest's own game runs its members");
static uint32_t g_away_orders;
bool local_play() { return g_fix_away && is_guest() && C.host_away && C.host_away(); }

// C7 of 0.7.15 (BUG-1160, wire/tribe_anim.h): the members' animations, holds, air height, the theme and party music and
// the game-over / pause waits go to a guest as MSG_TRIBE_ANIM when its HELLO listed the tribe family at minor 1 or later,
// else (0.7.14 and before, a 0.7.15 build before it) as MSG_NPC_ANIM's sub-kinds, as before: the same bytes after the
// type. Off (`coop.fix tribe.anim_msg off`): MSG_NPC_ANIM to everyone (0.7.14).
static bool g_anim_msg_fix = true;
COOP_FIX("tribe.anim_msg", "BUG-1160", g_anim_msg_fix,
         "tribe: the members' animations reach a guest of 0.7.15 or later as their own message type (MSG_NPC_ANIM for an older guest)");
static uint32_t g_anim_sent_new, g_anim_sent_old, g_anim_rx_new, g_anim_rx_bad; // (status: tribe anim msg)
void anim_send(uint8_t to, const net::Writer& w, bool reliable)
{
    bool has = false;
    std::vector<net::FamilyRev> fam;
    uint8_t type = C.sess->peer_families(to, has, fam) ? wire::tribe_anim::type_for(has, fam, g_anim_msg_fix) : net::MSG_NPC_ANIM;
    // BUG-1580: Split oversized list-format MSG_TRIBE_ANIM / MSG_NPC_ANIM payloads so unreliable UDP packets never
    // exceed net::kMaxPacket (1200 B) even with many tribe members.
    if (w.data.size() > tribe_logic::kAnimMaxPayload) {
        auto chunks = tribe_logic::split_anim_payload(w.data.data(), w.data.size(), tribe_logic::kAnimMaxPayload);
        for (const auto& ch : chunks) {
            net::Writer cw;
            cw.data = ch;
            (type == net::MSG_TRIBE_ANIM ? g_anim_sent_new : g_anim_sent_old)++;
            if (reliable)
                C.sess->send_reliable_to(to, type, cw);
            else
                C.sess->send_unreliable_to(to, type, cw);
        }
        return;
    }
    (type == net::MSG_TRIBE_ANIM ? g_anim_sent_new : g_anim_sent_old)++;
    if (reliable)
        C.sess->send_reliable_to(to, type, w);
    else
        C.sess->send_unreliable_to(to, type, w);
}

using GetPlayerTribe_t = void*(SK_THISCALL*)(void*);
static GetPlayerTribe_t o_GetPlayerTribe = nullptr;
static void* g_spoof_get_player_tribe = nullptr;

static void* SK_THISCALL h_GetPlayerTribe(void* nm)
{
    // BUG-1698: 0x00BFC730 is an MSVC ICF-folded [ecx+0x70] getter shared by 31+ unrelated classes
    // and 244+ call sites. Only return the spoofed tribe when `this` is actually cGameNounManager!
    if (g_spoof_get_player_tribe && nm && nm == game::noun_manager())
        return g_spoof_get_player_tribe;
    return o_GetPlayerTribe(nm);
}

uint32_t spoofed_player_pol_id()
{
    if (g_spoof_get_player_tribe && skg::readable((const uint8_t*)g_spoof_get_player_tribe + 0x30, 4))
        return F<uint32_t>(g_spoof_get_player_tribe, 0x30);
    return 0;
}

void* player_tribe()
{
    if (!g_ok && !o_GetPlayerTribe && !a_GetPlayerTribe) // BUG-1882: guard against uninitialized symbol pointers
        return nullptr;
    void* nm = game::noun_manager();
    if (!nm || !skg::readable(nm, 0x74))
        return nullptr;
    if (o_GetPlayerTribe)
        return o_GetPlayerTribe(nm);
    return a_GetPlayerTribe ? thiscall<void*>(a_GetPlayerTribe, nm) : nullptr;
}

static bool vtable_ok(const void* obj, size_t bytes)
{
    if (!obj || !skg::readable(obj, 4))
        return false;
    uintptr_t vt = *(const uintptr_t*)obj;
    return vt >= 0x10000u && skg::readable((const void*)vt, bytes);
}

bool is_citizen(void* c) { return c && !IsBadReadPtr(c, 8) && *(uintptr_t*)c == a_CitizenVt; }

std::vector<void*> members(void* t)
{
    std::vector<void*> v;
    if (!t || !skg::readable((const uint8_t*)t + kMembersOff, 8)) // BUG-1673
        return v;
    void** b = F<void**>(t, kMembersOff);
    void** e = F<void**>(t, kMembersOff + 4);
    if (!b || !e || e <= b)
        return v;
    size_t n = std::min<size_t>((size_t)(e - b), 256u);
    if (!skg::readable(b, n * sizeof(void*)))
        return v;
    for (size_t i = 0; i < n; ++i)
        if (b[i] && game::object_alive(b[i]))
            v.push_back(b[i]);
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

std::vector<void*> all_tribes()
{
    std::vector<void*> v;
    game::for_each_live_object(
        [](void* o, uint32_t noun, void* u) {
            if (noun == kTribeNoun)
                ((std::vector<void*>*)u)->push_back(o);
            return true;
        },
        &v);
    return v;
}

net::Vec3 tribe_pos(void* t)
{
    auto& p = F<float[3]>(t, kTribePosOff);
    return {p[0], p[1], p[2]};
}

// ---- planet trees (docs/re/tribe.md, "Trees"): the flora object keeps a sorted vector of patches,
// each patch has three fixed_vectors of intrusive_ptr<cTreeData>; a tree's position is at +0x10.
// Gather orders on a fruit tree name a cTreeData, which is no cGameData: it is found by position.
bool is_tree(void* t) { return t && !IsBadReadPtr(t, 0x20) && *(uintptr_t*)t == a_TreeVt; }

void* find_tree(const net::Vec3& pos, float max_dist)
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

// BUG-0951 (class BUG-0426): pointers the Tribe code keeps across frames were checked by their own memory (object_alive):
// the host's member table (a new citizen at a freed member's address took its id and its owner), the target ring of a
// guest's attack order (kept up to 120 s: drawn under whatever the game built at the address), the epic animal, the
// babies the host's game made. Now each keeps the object's serial and is used only while it is that object in the
// game's list (game::alive). Old (`coop.fix tribe.kept_refs off`): object_alive.
bool g_kept_refs_fix = true;
COOP_FIX("tribe.kept_refs", "BUG-0951", g_kept_refs_fix, "tribe: the attack ring, the epic animal, the babies and the host's member table never follow another object the game built where theirs was");
uint32_t g_kept_stale;
bool kept_alive(void* o, uint32_t serial, uint32_t noun)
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
// `Tribe:unmatched:citizen`). The host sends the body with its last tribe (health 0: the guest's mirror plays the
// death, tribe.ko) while the game keeps it, at most kBodyMax s (BUG-0620).
// BUG-0665 (docs/archive/known-issues-2026.md#issue-tribe-join-body): a guest made no mirror for a body entry, so a guest that joined
// or loaded the world while a dead member's body lay on the host had none (its own loaded member of it, alive in the
// shared save, was removed at the end of the cycle as unknown). With tribe.join_body a body entry without a mirror binds
// or spawns one as a live entry does; guest_tick then plays its death (tribe.ko) and takes it out of its tribe
// (detach_body) as for a member that died while the guest was there. Off: no mirror for a body (0.7.10).
bool g_join_body_fix = true;
COOP_FIX("tribe.join_body", "BUG-0665", g_join_body_fix,
         "tribe: a guest that joins while a dead member's body lies on the host gets a mirror of that body too");
uint32_t g_join_bodies;
// guest: mirrors taken out of their tribe as bodies -> dual LiveRef (citizen + tribe, BUG-1995)
std::unordered_map<void*, DetachedBody> g_detached;
uintptr_t a_BTTerminate; // BUG-0667: SporeCoop::Citizen_BTTerminate (optional)
static uint32_t g_bodies_detached;
// BUG-0667 (docs/re/tribe.md#tribe-body-teardown): a detached body's mirror was destroyed (DestroyInstance) with its
// +0x1014 cleared. The citizen's teardown (0xC1FFE0) shuts its behaviour tree down, and the exit of a node still active
// there reads the tribe: the eat node 0x0461300F's exit 0xDB0C40 releases its food mat spot through
// cTribe_ReleaseSlot(citizen+0x1014 = null) and faulted in cTribe_ToolLayout's map lookup (0xAC9C7D, data 0x39C). A
// mirror's tree runs only while the host is away (local_play), so the node stayed active from then until the destroy
// (long_tribe on rel/0.7.9, the guest froze after the fault). The game's own RemoveMember destroys a member with its
// tribe still set. The body gets its tribe back right before it is destroyed (when that tribe still exists), and a
// slot release with no tribe is skipped (BUG-0667).
uint32_t g_teardown_restored, g_slot_null_skipped;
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
static void body_card_off(void* c)
{
    static uintptr_t get = H->sym("SporeCoop::cTribeUI_Get"), off = H->sym("SporeCoop::TribeStage_RemoveMemberCard");
    void* stage = get ? skg::cdecl_call<void*>(get) : nullptr;
    if (!g_body_card_fix || !stage || !off || !skg::readable(stage, 0x244) || !F<void*>(stage, 0x240))
        return;
    thiscall<void>(off, stage, c);
    g_body_cards++;
}

void detach_body(void* c)
{
    void* t = F<void*>(c, 0x1014);
    if (!t || g_detached.count(c))
        return;
    body_card_off(c); // BUG-0961 (while it is still the tribe's member, as the game's message comes)
    if (skg::readable(t, 0x120) && F<void*>(t, 0x11C) == c)
        F<void*>(t, 0x11C) = nullptr; // BUG-1858: clear mpLeader when detaching KO'd/dead leader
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
    if (a_BTTerminate)
        skg::cdecl_call<void>(a_BTTerminate, c);
    F<void*>(c, 0x1014) = nullptr;
    game::LiveRef cr = game::live_ref(c, kMemberNoun);
    if (!cr)
        cr = {c, game::object_serial(c), kMemberNoun};
    game::LiveRef tr = game::live_ref(t, kTribeNoun);
    if (!tr)
        tr = {t, game::object_serial(t), kTribeNoun};
    g_detached[c] = {cr, tr};
    g_bodies_detached++;
}
bool hm_alive(const mirror::Ref& r) { return kept_alive(r.p, r.serial, r.noun); }
HostTable g_host;
// the entry of a member object (a pointer compare: no liveness check), null when the table has none
HEntry* hm_of(const void* c)
{
    uint16_t id;
    return c && g_host.members.id_of(c, id) ? g_host.members.find(id) : nullptr;
}
// the object the table has for an id (no liveness check), null when none
void* hm_obj(uint16_t id)
{
    HEntry* e = g_host.members.find(id);
    return e ? e->ref.p : nullptr;
}
// the entry's object is that member, listed now (BUG-0951's serial; its own memory with tribe.kept_refs off), uncounted
bool hm_ok(const HEntry& e)
{
    if (!e.ref.p)
        return false;
    return g_kept_refs_fix ? game::alive(game::LiveRef{e.ref.p, e.ref.serial, e.ref.noun}) : game::object_alive(e.ref.p);
}
// BUG-0671 (below, h_BabyBorn)
using BabyBorn_t = void(SK_THISCALL*)(void*, float, float, float);
static BabyBorn_t o_BabyBorn;
double g_last_send;
uint16_t g_cycle;
uint32_t g_cmds_done, g_cmds_rejected;
std::string g_last_cmd; // the last order (guest: sent, host: done or why it was rejected), tests
static std::string g_last_local; // the host's own last order (tests)
static uint32_t g_local_orders;
uint32_t g_gifts;

// ---------------- guest ----------------
float g_test_lift = 0.f; // tests (BUG-0329): `coop.tribe lift <m>` on a guest
// BUG-0844 (class BUG-0426): a mirror's citizen was kept across frames and checked by its own memory (object_alive):
// the game frees a removed citizen later and gives the block to the next citizen it makes (a member of any tribe,
// the guest's own too). While the host's states paused (its editor, the fork's graduation report) the mirror stayed
// bound to that address: the guest then drove a member of another tribe as the host's member, and the snapshot's end
// called RemoveMember through the citizen's owner field (garbage in a freed block: the fork's crash in
// remove_member). Now a mirror's citizen is used only while it is the object bound (the object list of the frame and
// its serial), and RemoveMember runs only on a live tribe that has it in its member vector; a citizen that is not is
// only forgotten. Old (`coop.fix tribe.mirror_member_lifetime off`): object_alive and the owner field.
bool g_member_lifetime_fix = true;
COOP_FIX("tribe.mirror_member_lifetime", "BUG-0844", g_member_lifetime_fix, "tribe: a guest never moves or removes another tribe's member that the game built where a removed copy of a host's member was");
// C1 (BUG-1140): the guest's mirrors (see g_hm); the liveness rule of BUG-0844 is the registry's
bool gm_alive(const mirror::Ref& r)
{
    if (!r.p)
        return false;
    if (!g_member_lifetime_fix)
        return game::object_alive(r.p);
    return game::alive(game::LiveRef{r.p, r.serial, kMemberNoun});
}
GuestMirrors g_guest;
// the mirror's object is the one bound and alive (no detach: guest_state forgets a dead one, with its air hold)
bool mirror_ok(const GEntry& e) { return gm_alive(e.ref); }
// the mirror entry a member object of this game is bound to (a pointer compare), null when none
static GEntry* gm_of(const void* c)
{
    uint16_t id;
    return c && g_guest.mirrors.id_of(c, id) ? g_guest.mirrors.find(id) : nullptr;
}
// the mirror bound to c forgets it (its entry stays: the next snapshot binds or spawns one)
static void gm_forget(const void* c)
{
    if (GEntry* g = gm_of(c))
        g_guest.mirrors.detach(g->id);
}
uint32_t g_mirror_logs;
// BUG-0365 (see mirror_drive)
uint32_t g_mirror_walks, g_mirror_timed;
// BUG-0444: the mirrors kept their own distance from the planet's centre (own_height, BUG-0329) and were never
// put onto this game's ground: that is the game's own locomotion, and a guest's game does not update its
// citizens for 20-40 s after a cold join (game time paused, no BehaviorTreeTick) or while it is paused. A member
// the host walked up a slope then was placed on the host's path at its old height, deeper and deeper under the
// guest's ground (2.6-3.3 m for ~20 s in tribe_coop's hunt; 9 m in 60 m up a hill, tribe_mirror_ground).
// The ground policy of the animal proxies (npc.proxy_ground, BUG-0399, driver.h): a new mirror is made on this
// game's ground when the host's position is under it, a walking one is placed onto it (WalkPlace::ground, and
// out_of_ground for a mirror deeper than its 3 m), a standing one found more than 0.25 m under it is teleported onto
// it (drive::step's ground).
uint32_t g_mirror_grounded; // diagnostics (coop.tribe): standing mirrors put out of the ground
// tests (BUG-0481): `coop.tribe delay <s>` on a guest: a planted late mirror (play_tribe's sync check must fail)
double g_test_delay = kMirrorDelay;
// BUG-0974: since the lead (BUG-0425) the mirrors are shown where the host has its members now and the buffer's
// delay is not read, so the planted delay changed nothing and play_tribe passed with it. Now the delay also holds the
// lead target back (net::SnapshotBuffer::test_lag). Off: the delay is the buffer's interpolation delay only (0.7.13).
bool g_test_lag_fix = true;
COOP_FIX("tribe.test_delay_lead", "BUG-0974", g_test_lag_fix, "tests: coop.tribe delay also delays the mirrors shown by the lead (play_tribe's planted desync)");
// BUG-0386 (`coop.fix tribe.mirror_keep`): a walked member mirror whose placing this game does not keep is moved by
// teleports with the mark until it is on its path again (WalkPlace::keep_lost, the NPC proxies' rule of BUG-0361).
// Observed (tribe_walk_mobile, fix/w45-remote-bodies-2 lab 20261106-172428 #2, track tribe_walk_guest_walks_173129,
// the guest's own member 2 on the guest): from the frame its game's walk took over (game speed 0 -> 11-12 m/s) every
// placing of 0.38-0.40 m was undone and the game moved it 0.03-0.04 m per frame for 0.9 s while its target walked on at
// 9 m/s; the error grew to 8 m and drive::step teleported it. The placing was never counted as lost (under 0.5 m a
// frame) and keep_lost was off for mirrors. Off: placed without the mark always (0.7.9).
bool g_mirror_keep_fix = true;
COOP_FIX("tribe.mirror_keep", "BUG-0386", g_mirror_keep_fix, "tribe: a member mirror the guest's game holds back (its placing undone) is moved on its path by marked teleports, not left to fall 8 m behind");
// BUG-0612 (the older-cycle part of BUG-0425's umbrella): a late chunk of an older snapshot cycle started that cycle
// again (the newer cycle's chunks forgotten, older states over newer ones). Off: 0.7.8 (any other cycle restarts).
bool g_cycle_order_fix = true;
COOP_FIX("net.cycle_order", "BUG-0612", g_cycle_order_fix, "net: a late chunk of an older Tribe / Civ snapshot or realign planet-list cycle is dropped, not taken as a new cycle (BUG-0886 too)");
static uint32_t g_cmds_sent;
// BUG-1051: the guest's cycle tracker of the host's Tribe snapshots belongs to that host's session and world: a guest
// that joined another host (or the same one after it restarted its game, whose counter starts at 1 again) dropped
// every snapshot as "older" until the new counter passed the old one (up to an hour). Reset on every session end and
// world change (lifecycle.h; the drop counter `older` stays for the status). Off: kept (0.7.13).
static bool g_cycle_reset_fix = true;
COOP_FIX("tribe.cycle_reset", "BUG-1051", g_cycle_reset_fix, "tribe: a guest's Tribe snapshot cycle starts over with every session and world, so a new or restarted host's snapshots are not dropped as older");
// C4 of 0.7.15 (BUG-1143, docs/01-architecture.md#arch-snapshot-rx): the chunked receive of the host's snapshot
// cycles (the older-cycle drop of BUG-0612, a cut chunk that counts for nothing, the sweep only after a complete
// cycle) is net::SnapshotReceiver's, shared with Civ and the squadron. One difference on purpose: a duplicate of a
// completed cycle's last chunk does not sweep a second time (sweep_once).
LIFECYCLE_STATE("tribe.cycle", lifecycle::kSession | lifecycle::kWorld, &g_cycle_reset_fix, [] {
    g_guest.snap.reset(); // (its counters stay)
}, []() -> size_t { return g_guest.snap.held(); });
// BUG-1055: the host tribe index -> local tribe map points into the old world after a load (its users check it
// against all_tribes, the test path frametool did not)
WORLD_STATE("tribe.world_map", nullptr, [] { g_guest.local_tribe_of.clear(); }, []() -> size_t {
    size_t n = 0;
    for (void* t : g_guest.local_tribe_of)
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
uint32_t g_map_stale_skipped;
bool g_state_hold; // tests (BUG-0672): the guest ignores the host's tribe states (the mapping is not renewed)

uint8_t owner_of(void* c)
{
    if (C.sess && C.sess->role() == net::Role::Host) {
        HEntry* e = hm_of(c);
        return e ? e->data.owner : 0xFF;
    }
    GEntry* g = gm_of(c);
    return g ? g->data.owner : 0xFF;
}

// ---------------- hooks ----------------
using BTTick_t = int(SK_CDECL*)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
static BTTick_t o_BTTick;
static uint32_t g_bt_skipped, g_bt_calls; // diagnostics (coop.tribe): mirrors' AI ticks skipped / all ticks
// tests (BUG-0667): `coop.tribe localbt <member id> 1|0` on a guest: that mirror's tree runs as while the host is away
std::unordered_set<void*> g_bt_local;
std::unordered_map<void*, FreezeAt> g_bt_freeze_at;
std::unordered_set<void*> g_bt_frozen;
// BUG-0667: cTribe_ReleaseSlot (a behaviour node's exit giving a layout spot back) with no tribe is skipped
using ReleaseSlot_t = void(SK_THISCALL*)(void*, int, int);
static ReleaseSlot_t o_ReleaseSlot;
static void SK_THISCALL h_ReleaseSlot(void* t, int type, int slot)
{
    if (!t) {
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

// BUG-1460 (`coop.fix tribe.makeway_null`): Creature_AskGroupToMakeWay 0xC28530 (cdecl(ctx, creature), plain ret,
// bool: the caller GroupLocomotion_Step pops 8 bytes) asks a blocked walker's group to step aside; for a citizen it
// calls Citizen_GetTribe(c)->PostStimulusNear(...) with no null check, so a walking citizen out of its tribe
// (+0x1014 null) faults at 0x00C8F6D3. A citizen without a tribe asks nobody (false: not made to wait); everything
// else goes to the game's own function. Called from the locomotion step for every moving creature: read-only, no
// lock, no allocation; the counter is atomic (any thread). Off: the game's function always (the fault)
static bool g_makeway_null_fix = true;
COOP_FIX("tribe.makeway_null", "BUG-1460", g_makeway_null_fix,
         "tribe: a walking member that is out of its tribe does not make the game fault when its way is blocked");
static std::atomic<uint32_t> g_makeway_null_skipped{0};
typedef bool(__cdecl* MakeWay_t)(void*, void*);
static MakeWay_t o_MakeWay;
static bool __cdecl h_MakeWay(void* ctx, void* c)
{
    const bool citizen = c && a_CitizenVt && *(uintptr_t*)c == a_CitizenVt;
    if (tribe_logic::makeway_skip(g_makeway_null_fix, citizen, citizen ? F<void*>(c, 0x1014) : c)) {
        g_makeway_null_skipped.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    return o_MakeWay(ctx, c);
}
static void SK_THISCALL h_SetTribe(void* c, void* t)
{
    if (is_guest()) {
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
                GEntry* gi = gm_of(c);
                H->log(M, SK_INFO, "tribe: SetTribe(null) on %p (mirror #%d, old tribe %p, dead %u, node %08X); stack:%s (BUG-0667)", c,
                       gi ? (int)gi->id : -1, old, F<uint8_t>(c, 0xB5E),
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
    if (!F<void*>(c, 0x1014) && (is_guest() || g_left_tribe.count(c) || g_detached.count(c))) {
        auto tribes = all_tribes();
        auto listed = [&](void* t) { return t && std::find(tribes.begin(), tribes.end(), t) != tribes.end(); };
        void* t = nullptr;
        bool add_ref = false;
        if (auto it = g_detached.find(c);
            it != g_detached.end() &&
            (!it->second.citizen.serial || it->second.citizen.serial == game::object_serial(c)) &&
            listed(it->second.tribe.p) &&
            (!it->second.tribe.serial || game::object_serial(it->second.tribe.p) == it->second.tribe.serial))
            t = it->second.tribe.p; // detach_body kept the reference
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
                // BUG-1985: Skipping BT_Fight (0x05218BB3) exit bypassed TribeTheme_Stop(mgr, slot), leaking
                // Tribal combat music on Host and Guests forever. Stop any active BT_Fight theme slot first.
                for (int k = 0; k < 6; ++k) {
                    uint8_t* frame = ai + 0x1E0 + k * 0xAC;
                    if (*(uint32_t*)(frame + 0x00) == 0x05218BB3u) {
                        int slot = *(int*)(frame + 0x2C + 0x0C);
                        if (slot > 0 && slot < 24)
                            stop_theme_slot(slot);
                    }
                }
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
// BUG-1580 / BUG-1677 / BUG-1643 / BUG-1660: Scoped IsPlayerOwned overrides for Tribe, Tool, and FoodMat.
// When g_spoof_player_tribe is set, return ONLY whether this object belongs to g_spoof_player_tribe (no Host fallthrough!).
using TribeIsPlayerOwned_t = bool(SK_THISCALL*)(void*);
static TribeIsPlayerOwned_t o_TribeIsPlayerOwned = nullptr;
static TribeIsPlayerOwned_t o_ToolIsPlayerOwned = nullptr;
static TribeIsPlayerOwned_t o_FoodMatIsPlayerOwned = nullptr;
static void* g_spoof_player_tribe = nullptr;
void* g_bt_current_tribe = nullptr;

// BUG-1700: RAII + lend-ledger (game::swap_open) guard for tribe spoof pointers so neither C++
// exceptions nor Win32 SEH unwinds inside native calls can leave spoof globals stuck.
static void undo_tribe_ptr_slot(void* p, uintptr_t v)
{
    if (p && skg::readable(p, 4))
        *(void**)p = (void*)v;
}
struct ScopedTribePtr {
    void** slot = nullptr;
    void* prev = nullptr;
    size_t mark = 0;
    bool active = false;
    ScopedTribePtr(void*& s, void* next, bool enable, const char* what)
    {
        if (!enable)
            return;
        slot = &s;
        prev = s;
        mark = game::swap_open(undo_tribe_ptr_slot, slot, (uintptr_t)prev, what);
        s = next;
        active = true;
    }
    ~ScopedTribePtr()
    {
        if (!active)
            return;
        *slot = prev;
        game::swap_close(mark);
    }
    ScopedTribePtr(const ScopedTribePtr&) = delete;
    ScopedTribePtr& operator=(const ScopedTribePtr&) = delete;
};

// BUG-1864: RAII + lend-ledger guard for temporarily swapping an int field (e.g., kHeldToolOff -> 0xB staff slot).
struct ScopedTribeInt {
    int* slot = nullptr;
    int prev = 0;
    size_t mark = 0;
    bool active = false;
    ScopedTribeInt(int& s, int next, bool enable, const char* what)
    {
        if (!enable)
            return;
        slot = &s;
        prev = s;
        mark = game::swap_open(game::swap_undo_u32, slot, (uintptr_t)(uint32_t)prev, what);
        s = next;
        active = true;
    }
    ~ScopedTribeInt()
    {
        if (!active)
            return;
        *slot = prev;
        game::swap_close(mark);
    }
    ScopedTribeInt(const ScopedTribeInt&) = delete;
    ScopedTribeInt& operator=(const ScopedTribeInt&) = delete;
};

static bool SK_THISCALL h_TribeIsPlayerOwned(void* tribe_spatial)
{
    if (g_spoof_player_tribe)
        return tribe_spatial && ((uint8_t*)tribe_spatial - 0x120) == g_spoof_player_tribe;
    return o_TribeIsPlayerOwned(tribe_spatial);
}

static bool SK_THISCALL h_ToolIsPlayerOwned(void* tool_spatial)
{
    if (g_spoof_player_tribe)
        return tool_spatial && skg::readable((const uint8_t*)tool_spatial + 0x1C4, 4) &&
               F<void*>(tool_spatial, 0x1C4) == g_spoof_player_tribe;
    return o_ToolIsPlayerOwned(tool_spatial);
}

static bool SK_THISCALL h_FoodMatIsPlayerOwned(void* foodmat_spatial)
{
    if (g_spoof_player_tribe)
        return foodmat_spatial && skg::readable((const uint8_t*)foodmat_spatial + 0xD8, 4) &&
               F<void*>(foodmat_spatial, 0xD8) == g_spoof_player_tribe;
    return o_FoodMatIsPlayerOwned(foodmat_spatial);
}

// BUG-1677: Prevent NPC autonomous tool-grab BT node (FUN_00DA9450, checks tribe+0x550) from dropping/swapping tools
// on human-owned rival tribes in Tribe Rivals.
using BTNpcAutoGrabTool_t = float(SK_CDECL*)(void*, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
static BTNpcAutoGrabTool_t o_BTNpcAutoGrabTool = nullptr;
static float SK_CDECL h_BTNpcAutoGrabTool(void* c, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4, uint32_t a5)
{
    if (is_host() && tribe_rivals::active() && is_citizen(c) && skg::readable((const uint8_t*)c + kOwnerTribeOff, 4)) {
        void* t = F<void*>(c, kOwnerTribeOff);
        if (t && tribe_rivals::is_player_owned_tribe(t))
            return 0.0f;
    }
    return o_BTNpcAutoGrabTool(c, a1, a2, a3, a4, a5);
}

// BUG-1643 / BUG-1644 / BUG-1661: Per-session social UI isolation, Traps, Fireworks, Dropped Gift Baskets,
// Beastmaster, and off-camera Flying Fish tracking.
struct SocialUiSnap {
    float progress = 0.0f;
    uint8_t failed = 0;
    void* performer_tribe = nullptr;
    double seen_at = 0.0;
};
static std::unordered_map<void*, SocialUiSnap> g_social_snaps;
static void* g_live_together_soc_ss = nullptr; // BUG-1863: primary Together SocialSession owning Host's live SocialMeterUI
constexpr size_t kMaxSocialSnaps = 256; // BUG-1699: cap social session snapshot cache

static void put_social_snap(void* session, const SocialUiSnap& snap)
{
    if (!session)
        return;
    if (!g_social_snaps.count(session) && g_social_snaps.size() >= kMaxSocialSnaps) {
        double now = snap.seen_at;
        for (auto it = g_social_snaps.begin(); it != g_social_snaps.end();) {
            if (now > 0.0 && now - it->second.seen_at > 120.0)
                it = g_social_snaps.erase(it);
            else
                ++it;
        }
        if (g_social_snaps.size() >= kMaxSocialSnaps) {
            auto oldest = g_social_snaps.begin();
            for (auto it = std::next(oldest); it != g_social_snaps.end(); ++it)
                if (it->second.seen_at < oldest->second.seen_at)
                    oldest = it;
            g_social_snaps.erase(oldest);
        }
    }
    g_social_snaps[session] = snap;
}

struct TrapOwnerRec {
    void* tribe = nullptr;
    uint32_t tribe_serial = 0;
    uint32_t trap_serial = 0;
    double at = 0.0;
};
static std::unordered_map<void*, TrapOwnerRec> g_trap_owners;
static std::vector<game::LiveRef> g_guest_trap_proxies;

struct RecentTribeEvent {
    void* tribe = nullptr;
    uint32_t serial = 0;
    net::Vec3 pos{};
    double until = 0.0;
};
static std::vector<RecentTribeEvent> g_recent_fireworks;
static std::vector<RecentTribeEvent> g_recent_gift_drops;

struct PendingFishSpawn {
    net::Vec3 pos{};
    double trigger_at = 0.0;
    bool spawned = false;
};
static std::vector<PendingFishSpawn> g_pending_fish_spawns;

struct BeastmasterState {
    std::vector<game::LiveRef> animals;
    game::LiveRef chief;
    game::LiveRef tribe;
    double expires_at = 0.0;
};
static BeastmasterState g_beastmaster[8];
struct PendingBmUnenchant {
    game::LiveRef animal;
    game::LiveRef tribe;
};
static std::vector<PendingBmUnenchant> g_pending_bm_unenchant;
static std::vector<game::LiveRef> g_pending_bm_chief_fx;
static bool g_bm_unenchant_queued = false;
static bool g_traps_had_any = false;
static std::vector<net::Vec3> g_pending_fish_tasks;
static bool g_fish_task_queued = false;

static void* g_bm_stashed_ui = nullptr;
static std::vector<void*> g_bm_stashed_host;
static float g_bm_stashed_timer = 0.0f;

static void undo_bm_ui_stash(void* ui, uintptr_t)
{
    if (!ui || ui != g_bm_stashed_ui)
        return;
    g_bm_stashed_ui = nullptr;
    if (skg::readable(ui, 0x1A4)) {
        void** new_b = F<void**>(ui, 0x94);
        void** new_e = F<void**>(ui, 0x98);
        if (new_b && new_e && new_e > new_b && (size_t)(new_e - new_b) <= 64 &&
            skg::readable(new_b, (size_t)(new_e - new_b) * sizeof(void*))) {
            for (void** it = new_b; it < new_e; ++it) {
                if (*it && vtable_ok(*it, 0x08))
                    vcall<void>(*it, 1);
                *it = nullptr;
            }
            F<void**>(ui, 0x98) = new_b;
        }
        void** cur_b = F<void**>(ui, 0x94);
        void** cur_cap = F<void**>(ui, 0x9C);
        if (cur_b && cur_cap && (size_t)(cur_cap - cur_b) >= g_bm_stashed_host.size()) {
            for (size_t i = 0; i < g_bm_stashed_host.size(); i++)
                cur_b[i] = g_bm_stashed_host[i];
            F<void**>(ui, 0x98) = cur_b + g_bm_stashed_host.size();
        }
        F<float>(ui, 0x1A0) = g_bm_stashed_timer;
    }
    g_bm_stashed_host.clear();
    g_bm_stashed_timer = 0.0f;
}

LIFECYCLE_STATE(
    "tribe.rivals_abilities_state", lifecycle::kSession | lifecycle::kWorld, nullptr,
    [] {
        g_social_snaps.clear();
        g_live_together_soc_ss = nullptr;
        g_trap_owners.clear();
        for (const auto& ref : g_guest_trap_proxies) {
            if (game::mode_id() == modes::kTribe && game::alive(ref))
                game::destroy_instance(ref.p); // BUG-1778 (TRIBE-18): destroy live trap proxies on reset
        }
        g_guest_trap_proxies.clear();
        g_recent_fireworks.clear();
        g_recent_gift_drops.clear();
        g_pending_fish_spawns.clear();
        g_pending_fish_tasks.clear();
        g_fish_task_queued = false;
        g_traps_had_any = false;
        for (auto& b : g_beastmaster)
            b = BeastmasterState{};
        g_pending_bm_unenchant.clear();
        g_pending_bm_chief_fx.clear();
        g_bm_unenchant_queued = false;
        g_bm_stashed_ui = nullptr;
        g_bm_stashed_host.clear();
        g_bm_stashed_timer = 0.0f;
    },
    []() -> size_t {
        size_t bm_n = g_pending_bm_unenchant.size() + g_pending_bm_chief_fx.size();
        for (const auto& b : g_beastmaster)
            bm_n += b.animals.size();
        return g_social_snaps.size() + g_trap_owners.size() + g_guest_trap_proxies.size() +
               g_recent_fireworks.size() + g_recent_gift_drops.size() + g_pending_fish_spawns.size() +
               g_pending_fish_tasks.size() + bm_n;
    });

static void record_recent_tribe_event(std::vector<RecentTribeEvent>& list, void* tribe, const net::Vec3& pos,
                                      double now, double ttl)
{
    if (!tribe || !std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z))
        return;
    uint32_t ser = game::object_serial(tribe);
    list.erase(std::remove_if(list.begin(), list.end(), [&](const RecentTribeEvent& e) { return now >= e.until; }),
               list.end());
    for (auto& e : list) {
        if (e.tribe == tribe && e.serial == ser && net::dist(e.pos, pos) < 12.0f) {
            e.pos = pos;
            e.until = std::max(e.until, now + ttl);
            return;
        }
    }
    if (list.size() >= 32)
        list.erase(list.begin());
    list.push_back({tribe, ser, pos, now + ttl});
}

static void* find_recent_tribe_event(std::vector<RecentTribeEvent>& list, const net::Vec3& pos, double now,
                                     float max_dist)
{
    void* best = nullptr;
    float best_d = max_dist;
    for (auto it = list.begin(); it != list.end();) {
        if (now >= it->until || !game::alive(game::LiveRef{it->tribe, it->serial, kTribeNoun})) {
            it = list.erase(it);
            continue;
        }
        float d = net::dist(it->pos, pos);
        if (d < best_d) {
            best_d = d;
            best = it->tribe;
        }
        ++it;
    }
    return best;
}

using TribeTrapCreate_t = void*(SK_THISCALL*)(void*);
static TribeTrapCreate_t o_TribeTrapCreate = nullptr;
static void* SK_THISCALL h_TribeTrapCreate(void* nm)
{
    void* trap = o_TribeTrapCreate(nm);
    if (is_host() && trap && g_bt_current_tribe && game::listed(g_bt_current_tribe, kTribeNoun)) {
        g_trap_owners[trap] = {g_bt_current_tribe, game::object_serial(g_bt_current_tribe), game::object_serial(trap),
                               H ? H->time_seconds() : 0.0};
    }
    return trap;
}

using TribeTrapTrigger_t = void(SK_THISCALL*)(void*);
static TribeTrapTrigger_t o_TribeTrapTrigger = nullptr;
static void SK_THISCALL h_TribeTrapTrigger(void* trap)
{
    // BUG-1643: On Guests, trap proxies are purely visual; Host authoritatively triggers and deals damage.
    if (is_guest() && active() && !local_play())
        return;
    void* spoof = nullptr;
    bool erase_after = false;
    uint32_t expected_serial = 0;
    if (is_host() && tribe_rivals::active() && trap) {
        auto it = g_trap_owners.find(trap);
        if (it != g_trap_owners.end()) {
            uint32_t cur_serial = game::object_serial(trap);
            if (cur_serial != 0 && cur_serial == it->second.trap_serial) {
                if (game::alive(game::LiveRef{it->second.tribe, it->second.tribe_serial, kTribeNoun}) &&
                    it->second.tribe != player_tribe())
                    spoof = it->second.tribe;
                erase_after = true;
                expected_serial = cur_serial;
            } else {
                // BUG-1716: Stale ABA pointer entry; discard without spoofing.
                g_trap_owners.erase(it);
            }
        }
    }
    {
        ScopedTribePtr pt_guard(g_spoof_get_player_tribe, spoof, spoof != nullptr, "tribe.trap_pt");
        ScopedTribePtr own_guard(g_spoof_player_tribe, spoof, spoof != nullptr, "tribe.trap_own");
        o_TribeTrapTrigger(trap);
    }
    if (erase_after) {
        auto it = g_trap_owners.find(trap);
        if (it != g_trap_owners.end() && it->second.trap_serial == expected_serial)
            g_trap_owners.erase(it);
    }
}

using BTCallback_t = int(SK_CDECL*)(void*, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
static BTCallback_t o_BTFireworksReaction = nullptr;
static int SK_CDECL h_BTFireworksReaction(void* c, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4, uint32_t a5)
{
    void* spoof = nullptr;
    if (is_host() && tribe_rivals::active() && is_citizen(c)) {
        double now = H ? H->time_seconds() : 0.0;
        void* caster = find_recent_tribe_event(g_recent_fireworks, game::position(c), now, 90.0f);
        if (caster && caster != player_tribe())
            spoof = caster;
    }
    ScopedTribePtr pt_guard(g_spoof_get_player_tribe, spoof, spoof != nullptr, "tribe.fw_pt");
    ScopedTribePtr own_guard(g_spoof_player_tribe, spoof, spoof != nullptr, "tribe.fw_own");
    return o_BTFireworksReaction(c, a1, a2, a3, a4, a5);
}

static BTCallback_t o_BTBundleNodeTick = nullptr;
static int SK_CDECL h_BTBundleNodeTick(void* c, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4, uint32_t a5)
{
    // BUG-1644 / BUG-1717: When any other tribe's citizen (NPC, Guest 2, or Host) picks up a dropped gift basket
    // in BT_BundleNodeTick, spoof GetPlayerTribe to the Guest giver (giver != recipient ct && giver != player_tribe()).
    void* spoof = nullptr;
    if (is_host() && tribe_rivals::active() && is_citizen(c) && !g_recent_gift_drops.empty()) {
        void* ct = skg::readable((const uint8_t*)c + kOwnerTribeOff, 4) ? F<void*>(c, kOwnerTribeOff) : nullptr;
        if (ct) {
            double now = H ? H->time_seconds() : 0.0;
            void* giver = find_recent_tribe_event(g_recent_gift_drops, game::position(c), now, 25.0f);
            if (giver && giver != ct && giver != player_tribe())
                spoof = giver;
        }
    }
    ScopedTribePtr pt_guard(g_spoof_get_player_tribe, spoof, spoof != nullptr, "tribe.bundle_pt");
    ScopedTribePtr own_guard(g_spoof_player_tribe, spoof, spoof != nullptr, "tribe.bundle_own");
    return o_BTBundleNodeTick(c, a1, a2, a3, a4, a5);
}

static void unenchant_beastmaster_animal(void* a, void* guest_tribe)
{
    if (!a || !game::listed(a, 0x18EB45Eu) || !skg::readable(a, 0xE40))
        return;
    if (F<uint8_t>(a, 0x135) == 0 || game::is_dead(a))
        return;
    // Replicate cTribeUI::Update (0x00CDF840..0x00CDF8C1) expiry cleanup.
    if (a_BTTerminate)
        skg::cdecl_call<void>(a_BTTerminate, a);
    bool is_dom_flag = skg::readable((const uint8_t*)a + 0xB65, 1) && F<uint8_t>(a, 0xB65) != 0;
    void* dom_h = (guest_tribe && skg::readable((const uint8_t*)guest_tribe + 0x19CC, 4))
                      ? F<void*>(guest_tribe, 0x19CC)
                      : nullptr;
    void* ah = game::herd_of(a);
    // BUG-1777 (TRIBE-11): Never wipe a domesticated pet's (+0xB65 != 0 or in tribe dom herd) political ID.
    if (!is_dom_flag && (!dom_h || ah != dom_h))
        game::set_political_id(a, 0xFFFFFFFFu);
    F<uint32_t>(a, 0xB58) &= ~0x4000u;
    F<int>(a, 0xE3C) = -1;
    game::idle_refresh(a, true);
    game::stop_effect(a, 0x0ADFF412u);
}

static BTCallback_t o_BTBeastmaster = nullptr;
static uintptr_t a_TribeUIGet_early = 0;
static int SK_CDECL h_BTBeastmaster(void* c, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4, uint32_t a5)
{
    // BUG-1643 / BUG-1716: Isolate Guest Beastmaster enchanted animal vector (TribeUI+0x94) and timer (+0x1A0)
    // from Host's list under an RAII/lend-ledger guard and enforce the native 4-animal cap per owner.
    if (!is_host() || !tribe_rivals::active() || !is_citizen(c) || !a_TribeUIGet_early)
        return o_BTBeastmaster(c, a1, a2, a3, a4, a5);
    void* ct = skg::readable((const uint8_t*)c + kOwnerTribeOff, 4) ? F<void*>(c, kOwnerTribeOff) : nullptr;
    uint8_t owner = ct ? tribe_rivals::owner_of_tribe(ct) : 0xFF;
    if (owner == 0 || owner >= 8)
        return o_BTBeastmaster(c, a1, a2, a3, a4, a5);
    void* ui = skg::cdecl_call<void*>(a_TribeUIGet_early);
    if (!ui || !skg::readable((const uint8_t*)ui + 0x94, 12) || !skg::readable((const uint8_t*)ui + 0x1A0, 4))
        return o_BTBeastmaster(c, a1, a2, a3, a4, a5);

    // Prune dead/destroyed animals from this Guest's active Beastmaster list before enforcing cap.
    auto& bm = g_beastmaster[owner];
    bm.animals.erase(
        std::remove_if(bm.animals.begin(), bm.animals.end(),
                       [](const game::LiveRef& ref) { return !game::alive(ref) || game::is_dead(ref.p); }),
        bm.animals.end());

    void** vec_b = F<void**>(ui, 0x94);
    void** vec_e = F<void**>(ui, 0x98);
    g_bm_stashed_host.clear();
    if (vec_b && vec_e && vec_e > vec_b && (size_t)(vec_e - vec_b) <= 64 &&
        skg::readable(vec_b, (size_t)(vec_e - vec_b) * sizeof(void*))) {
        g_bm_stashed_host.assign(vec_b, vec_e);
    }
    g_bm_stashed_timer = F<float>(ui, 0x1A0);
    g_bm_stashed_ui = ui;

    size_t mark = game::swap_open(undo_bm_ui_stash, ui, 0, "tribe.bm_ui");
    struct BmGuard {
        void* ui = nullptr;
        size_t mark = 0;
        bool committed = false;
        ~BmGuard()
        {
            if (!committed)
                undo_bm_ui_stash(ui, 0);
            game::swap_close(mark);
        }
    } bm_guard{ui, mark, false};

    if (!g_bm_stashed_host.empty())
        F<void**>(ui, 0x98) = vec_b; // clear count without freeing Spore's capacity
    F<float>(ui, 0x1A0) = 0.0f;

    int r = 0;
    {
        ScopedTribePtr pt_guard(g_spoof_get_player_tribe, ct, true, "tribe.bm_pt");
        ScopedTribePtr own_guard(g_spoof_player_tribe, ct, true, "tribe.bm_own");
        r = o_BTBeastmaster(c, a1, a2, a3, a4, a5);
    }

    // Capture newly added animals up to the native 4-animal cap, un-enchanting any overflow immediately.
    void** new_b = F<void**>(ui, 0x94);
    void** new_e = F<void**>(ui, 0x98);
    if (new_b && new_e && new_e > new_b && (size_t)(new_e - new_b) <= 64 &&
        skg::readable(new_b, (size_t)(new_e - new_b) * sizeof(void*))) {
        double now = H ? H->time_seconds() : 0.0;
        for (void** it = new_b; it < new_e; ++it) {
            void* a = *it;
            if (a) {
                uint32_t ser = game::object_serial(a);
                bool already = false;
                for (const auto& existing : bm.animals) {
                    if (existing.p == a && existing.serial == ser) {
                        already = true;
                        break;
                    }
                }
                if (!already) {
                    if (tribe_logic::beastmaster_cap_room(bm.animals.size()) > 0) {
                        bm.animals.push_back(game::LiveRef{a, ser, 0x18EB45Eu});
                    } else {
                        // BUG-1716: Enforce native 4-animal cap; un-enchant overflow animal immediately.
                        unenchant_beastmaster_animal(a, ct);
                    }
                }
                // BUG-1698: Release each popped intrusive_ptr<cCreatureAnimal> (Object::Release = vt slot 1)
                // before rewinding cTribeUI+0x98 mpEnd so enchanted creatures never leak refs.
                if (vtable_ok(a, 0x08))
                    vcall<void>(a, 1);
                *it = nullptr;
            }
        }
        float nt = F<float>(ui, 0x1A0);
        bm.chief = game::live_ref(c, kMemberNoun);
        bm.tribe = game::live_ref(ct, kTribeNoun);
        bm.expires_at = now + ((std::isfinite(nt) && nt > 1.0f) ? (double)nt : 30.0);
        F<void**>(ui, 0x98) = new_b;
    }

    // Restore Host's saved entries and timer cleanly.
    void** cur_b = F<void**>(ui, 0x94);
    void** cur_cap = F<void**>(ui, 0x9C);
    if (cur_b && cur_cap && (size_t)(cur_cap - cur_b) >= g_bm_stashed_host.size()) {
        for (size_t i = 0; i < g_bm_stashed_host.size(); i++)
            cur_b[i] = g_bm_stashed_host[i];
        F<void**>(ui, 0x98) = cur_b + g_bm_stashed_host.size();
    }
    F<float>(ui, 0x1A0) = g_bm_stashed_timer;
    g_bm_stashed_ui = nullptr;
    g_bm_stashed_host.clear();
    g_bm_stashed_timer = 0.0f;
    bm_guard.committed = true;
    return r;
}

static BTCallback_t o_BTFlyingFish = nullptr;
static int SK_CDECL h_BTFlyingFish(void* c, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4, uint32_t a5)
{
    int st_before = (a5 && skg::readable((const uint8_t*)a5 + 4, 4)) ? *(const int*)((const uint8_t*)a5 + 4) : -1;
    int r = o_BTFlyingFish(c, a1, a2, a3, a4, a5);
    int st_after = (a5 && skg::readable((const uint8_t*)a5 + 4, 4)) ? *(const int*)((const uint8_t*)a5 + 4) : -1;
    // BUG-1661 / BUG-1716: Only state 3 spawns Swarm effect 0x3F370771; track only when state[1] leaves 3 so
    // walk/windup (states 0..2) and cancelled casts never cause double or phantom fish bundles.
    if (is_host() && active() && is_citizen(c) && st_before == 3 && st_after != 3) {
        double now = H ? H->time_seconds() : 0.0;
        net::Vec3 p = game::position(c);
        if (a5 && skg::readable((const uint8_t*)a5 + 8, 12)) {
            net::Vec3 sp{*(const float*)((const uint8_t*)a5 + 8), *(const float*)((const uint8_t*)a5 + 12),
                         *(const float*)((const uint8_t*)a5 + 16)};
            if (std::isfinite(sp.x) && std::isfinite(sp.y) && std::isfinite(sp.z) &&
                (sp.x * sp.x + sp.y * sp.y + sp.z * sp.z) > 1.0f)
                p = sp;
        }
        bool exists = false;
        for (const auto& pf : g_pending_fish_spawns)
            if (net::dist(pf.pos, p) < 20.0f && now < pf.trigger_at + 10.0) {
                exists = true;
                break;
            }
        if (!exists && g_pending_fish_spawns.size() < 8)
            g_pending_fish_spawns.push_back({p, now + 2.5, false});
    }
    return r;
}

void note_host_flying_fish_drop(const net::Vec3& pos)
{
    if (!std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z))
        return;
    // BUG-1716: Match only the nearest non-spawned entry within 25 m so concurrent rival casts are not cancelled.
    PendingFishSpawn* best = nullptr;
    float best_d = 25.0f;
    for (auto& pf : g_pending_fish_spawns) {
        if (pf.spawned)
            continue;
        float d = net::dist(pf.pos, pos);
        if (d < best_d) {
            best_d = d;
            best = &pf;
        }
    }
    if (best)
        best->spawned = true;
}

using TribeAllianceCelebration_t = void(SK_CDECL*)(void*);
static TribeAllianceCelebration_t o_TribeAllianceCelebration = nullptr;
static void SK_CDECL h_TribeAllianceCelebration(void* target_tribe)
{
    // BUG-1644: When a Guest's rival tribe completes a social alliance on Host, skip the Host-only
    // TRG_TotemPole_Social cinematic/camera hijack (Guest's alliance & influence are already tracked via h_ApplyRel).
    if (is_host() && tribe_rivals::active() && g_bt_current_tribe && g_bt_current_tribe != player_tribe())
        return;
    o_TribeAllianceCelebration(target_tribe);
}

static int tribe_social_ui_vis(void* ui);
static void tribe_social_ui_set_visible(void* ui, bool show);
static uintptr_t a_SessionGet = 0;

// BUG-1863: Element layout of SocialMeterUI's pending progress eastl::vector at [ui+0x10..0x18]
// (verified against SocialMeterUI::AddProgress 0x00E315B0 and Update 0x00E31380: 8-byte {delta, rate}).
struct SocialProgressChunk {
    float delta;
    float rate;
};
static_assert(sizeof(SocialProgressChunk) == 8);

static float social_ui_pending_delta_sum(void* ui)
{
    if (!ui || !skg::readable(ui, 0x1C))
        return 0.0f;
    auto* b = F<SocialProgressChunk*>(ui, 0x10);
    auto* e = F<SocialProgressChunk*>(ui, 0x14);
    if (!b || !e || e <= b)
        return 0.0f;
    size_t cnt = (size_t)(e - b);
    if (cnt > 256 || !skg::readable(b, cnt * sizeof(SocialProgressChunk)))
        return 0.0f;
    float sum = 0.0f;
    for (size_t i = 0; i < cnt; i++) {
        if (std::isfinite(b[i].delta))
            sum += b[i].delta;
    }
    return sum;
}

// BUG-1719 & BUG-1778 & BUG-1863: RAII + lend-ledger guard for shared TribeGameUI social meter
// (+0x10..0x18 pending progress queue, +0x68 progress, +0x7C fail flag, UILayout & widget visibility).
struct ScopedSocialUi {
    static constexpr uintptr_t kWidgetOffs[7] = {0x84u, 0x88u, 0x8Cu, 0x90u, 0x94u, 0x98u, 0xA4u};
    void* ui = nullptr;
    uint32_t saved_prog_bits = 0;
    uint8_t saved_fail = 0;
    int saved_vis = -1;
    int saved_w_vis[7] = {-1, -1, -1, -1, -1, -1, -1};
    std::vector<SocialProgressChunk> saved_pending;
    bool had_pending_vec = false;
    size_t mark = 0;
    bool active = false;
    ScopedSocialUi(void* target_ui, bool enable, const char* what)
    {
        if (!enable || !target_ui || !skg::readable(target_ui, 0xA8))
            return;
        ui = target_ui;
        saved_prog_bits = F<uint32_t>(ui, 0x68);
        saved_fail = F<uint8_t>(ui, 0x7C);
        saved_vis = tribe_social_ui_vis(ui);
        for (size_t i = 0; i < 7; i++) {
            uint8_t* w = F<uint8_t*>(ui, kWidgetOffs[i]);
            if (w && skg::readable(w + 0x8C, 1))
                saved_w_vis[i] = (int)w[0x8C];
        }
        // BUG-1863: Save Host's pending progress chunks by value and clear mpEnd = mpBegin (zero allocs) so
        // AddProgress / Reset / Fail during an isolated session never corrupt or steal Host's pending queue.
        auto* b = F<SocialProgressChunk*>(ui, 0x10);
        auto* e = F<SocialProgressChunk*>(ui, 0x14);
        auto* cap = F<SocialProgressChunk*>(ui, 0x18);
        if (e >= b && cap >= e) {
            size_t cnt = (size_t)(e - b);
            if (cnt <= 256 && (cnt == 0 || (b && skg::readable(b, cnt * sizeof(SocialProgressChunk))))) {
                if (cnt > 0)
                    saved_pending.assign(b, b + cnt);
                had_pending_vec = true;
                F<SocialProgressChunk*>(ui, 0x14) = b;
            }
        }
        mark = game::swap_open(game::swap_undo_u32, (uint8_t*)ui + 0x68, (uintptr_t)saved_prog_bits, what);
        game::swap_open(game::swap_undo_u8, (uint8_t*)ui + 0x7C, (uintptr_t)saved_fail, what);
        active = true;
    }
    float drain_pending_delta()
    {
        if (!active || !had_pending_vec || !skg::readable(ui, 0x1C))
            return 0.0f;
        float sum = social_ui_pending_delta_sum(ui);
        auto* b = F<SocialProgressChunk*>(ui, 0x10);
        F<SocialProgressChunk*>(ui, 0x14) = b;
        return sum;
    }
    ~ScopedSocialUi()
    {
        if (!active)
            return;
        if (skg::readable(ui, 0xA8)) {
            F<uint32_t>(ui, 0x68) = saved_prog_bits;
            F<uint8_t>(ui, 0x7C) = saved_fail;
            if (had_pending_vec) {
                // Capacity only grows on push_back (0x00E63D60), so current [mpBegin..mpCapacity] always fits saved_pending.
                auto* b = F<SocialProgressChunk*>(ui, 0x10);
                auto* cap = F<SocialProgressChunk*>(ui, 0x18);
                if (cap >= b) {
                    if (saved_pending.empty()) {
                        F<SocialProgressChunk*>(ui, 0x14) = b;
                    } else if (b && (size_t)(cap - b) >= saved_pending.size() &&
                               skg::readable(b, saved_pending.size() * sizeof(SocialProgressChunk))) {
                        for (size_t i = 0; i < saved_pending.size(); i++)
                            b[i] = saved_pending[i];
                        F<SocialProgressChunk*>(ui, 0x14) = b + saved_pending.size();
                    }
                }
            }
            if (saved_vis >= 0 && tribe_social_ui_vis(ui) != saved_vis)
                tribe_social_ui_set_visible(ui, saved_vis != 0);
            for (size_t i = 0; i < 7; i++) {
                if (saved_w_vis[i] < 0)
                    continue;
                uint8_t* w = F<uint8_t*>(ui, kWidgetOffs[i]);
                if (w && vtable_ok(w, 0x80) && skg::readable(w + 0x8C, 1) && (int)w[0x8C] != saved_w_vis[i])
                    vcall<void>(w, 0x7C / 4, 1, (saved_w_vis[i] & 1) ? 1 : 0);
            }
        }
        game::swap_close(mark, 2);
    }
    ScopedSocialUi(const ScopedSocialUi&) = delete;
    ScopedSocialUi& operator=(const ScopedSocialUi&) = delete;
};

static void together_live_session_info(void* skip_session, bool& live_active, bool& live_has_host)
{
    live_active = false;
    live_has_host = false;
    if (!g_live_together_soc_ss || g_live_together_soc_ss == skip_session || !a_SessionGet)
        return;
    void* pt = player_tribe();
    if (!pt)
        return;
    for (void* c : members(pt)) {
        if (!c || game::is_dead(c) || !skg::readable((const uint8_t*)c + 0xB4C, 4))
            continue;
        uint8_t* ai = F<uint8_t*>(c, 0xB4C);
        if (!ai || !skg::readable(ai, 0x604) || F<uint32_t>(ai, 0x1D8) != 0xB46E8803u)
            continue;
        uint8_t* blk = F<uint8_t*>(ai, 0x600);
        if (!blk || !skg::readable(blk, 0x1AC))
            continue;
        void* ss = skg::cdecl_call<void*>(a_SessionGet, F<int>(blk, 0x1A8));
        if (ss == g_live_together_soc_ss) {
            live_active = true;
            if (owner_of(c) == 0)
                live_has_host = true;
        }
    }
}

using SocialSessionInit_t = void(SK_THISCALL*)(void*, void*, void*, void*, void*);
static SocialSessionInit_t o_SocialSessionInit = nullptr;
static void* tribe_social_ui();
static void SK_THISCALL h_SocialSessionInit(void* session, void* perf_tribe, void* target_tribe, void* target_chief,
                                            void* actor)
{
    // BUG-1644 / BUG-1719 / BUG-1863: Isolate concurrent SocialSessions on the shared [TribeGameUI+0x50] meter
    // in both Tribe Rivals (any non-Host tribe) and Tribe Together (simultaneous performances at different villages).
    bool isolate = false;
    if (is_host() && active()) {
        if (tribe_rivals::active()) {
            isolate = (perf_tribe && perf_tribe != player_tribe());
        } else if (session) {
            bool live_active = false, live_has_host = false;
            together_live_session_info(session, live_active, live_has_host);
            if (!live_active) {
                g_live_together_soc_ss = session;
                isolate = false;
            } else if (actor && owner_of(actor) == 0 && !live_has_host) {
                if (void* cur_ui = tribe_social_ui(); cur_ui && skg::readable(cur_ui, 0xA8)) {
                    float snap_prog =
                        tribe_logic::accumulate_social_progress(F<float>(cur_ui, 0x68), social_ui_pending_delta_sum(cur_ui));
                    put_social_snap(g_live_together_soc_ss,
                                    {snap_prog, F<uint8_t>(cur_ui, 0x7C), perf_tribe, H ? H->time_seconds() : 0.0});
                }
                g_live_together_soc_ss = session;
                isolate = false;
            } else {
                isolate = true;
            }
        }
    }
    void* ui = isolate ? tribe_social_ui() : nullptr;
    ScopedSocialUi ui_guard(ui, ui != nullptr, "tribe.soc_init");
    o_SocialSessionInit(session, perf_tribe, target_tribe, target_chief, actor);
    if (is_host() && session && isolate)
        put_social_snap(session, {0.0f, 0, perf_tribe, H ? H->time_seconds() : 0.0});
}

struct ActiveConsAbility {
    game::LiveRef chief;
    game::LiveRef tribe;
    double until = 0.0;
    bool together = false;
};
static ActiveConsAbility g_cons_active[8];
LIFECYCLE_STATE("tribe.cons_active", lifecycle::kSession | lifecycle::kWorld, nullptr,
                [] {
                    for (auto& ac : g_cons_active)
                        ac = ActiveConsAbility{};
                },
                []() -> size_t {
                    size_t n = 0;
                    for (const auto& ac : g_cons_active)
                        if (ac.chief || ac.tribe)
                            n++;
                    return n;
                });

static void* cons_spoof_tribe_for_citizen(void* c)
{
    if (!is_host() || !tribe_rivals::active() || !is_citizen(c) || game::is_dead(c))
        return nullptr;
    if (!skg::readable((uint8_t*)c + kOwnerTribeOff, 4) || !skg::readable((uint8_t*)c + 0xB4C, 4))
        return nullptr;
    void* t = F<void*>(c, kOwnerTribeOff);
    if (!t || t == player_tribe() || !tribe_rivals::is_player_owned_tribe(t))
        return nullptr;
    uint8_t* ai = F<uint8_t*>(c, 0xB4C);
    if (!ai || !skg::readable(ai, 0x620))
        return nullptr;
    uint32_t node = *(uint32_t*)(ai + 0x1D8);
    // Never spoof during chieftain knockout (0x05CA7FA7) so Host's HUD doesn't react to Guest's knockout.
    if (node == 0x05CA7FA7u)
        return nullptr;
    int active_action = -1;
    uint8_t* head = ai + 0x60C;
    uint8_t* first = *(uint8_t**)head;
    if (first && first != head && skg::readable(first, 0x10))
        active_action = *(int*)(first + 8);
    // BUG-1644: Record Guest gift basket drop location so BT_BundleNodeTick attributes dropped baskets to Guest.
    if (active_action == 9 || node == 0x0462855Eu)
        record_recent_tribe_event(g_recent_gift_drops, t, game::position(c), H ? H->time_seconds() : 0.0, 120.0);
    if (tribe_logic::should_spoof_rivals_citizen_bt(active_action, node))
        return t;
    double now = H ? H->time_seconds() : 0.0;
    for (const auto& ac : g_cons_active) {
        if (!ac.together && ac.chief.p == c && ac.tribe.p == t && now < ac.until && game::alive(ac.chief) &&
            game::alive(ac.tribe))
            return t;
    }
    return nullptr;
}

// behaviour tree tick (shared by every creature kind): skipped for citizen mirrors on guests
static int SK_CDECL h_BTTick(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t self, uint32_t a5, uint32_t a6,
                             uint32_t a7, uint32_t a8)
{
    skg::ReadRegionScope readable_scope(gamefixes::readable_cache_enabled()); // BUG-1821: cheap nested cache reuse
    g_bt_calls++;
    if (g_detached.count((void*)self)) { // BUG-0667: a detached body's tree stays ended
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
        if (HEntry* e = hm_of((void*)self))
            e->data.bt_ticks++;
    void* bt_tribe = (is_host() && is_citizen((void*)self) && skg::readable((const uint8_t*)self + kOwnerTribeOff, 4))
                         ? F<void*>((void*)self, kOwnerTribeOff)
                         : nullptr;
    void* st = cons_spoof_tribe_for_citizen((void*)self);
    // BUG-1716 & BUG-1775 & BUG-1864: During an active Guest consequence ability BT tick, temporarily point
    // target_tribe+0x11C at Guest's co-chieftain (Together) and grant a temporary 0xB staff tool slot if the
    // citizen's held tool has 0 tool slots so GetAbilityCount (0x00C24DB0) includes Beastmaster (type 57).
    void* together_swap_tribe = nullptr;
    bool cons_staff_swap = false;
    int self_held_tool = (is_citizen((void*)self) && skg::readable((const uint8_t*)self + kHeldToolOff, 4))
                             ? F<int>((void*)self, kHeldToolOff)
                             : 0;
    if (is_host() && bt_tribe && skg::readable(bt_tribe, 0x120) && !(self_held_tool >= 1 && self_held_tool <= 6)) {
        double now = H ? H->time_seconds() : 0.0;
        for (const auto& ac : g_cons_active) {
            if (ac.chief.p == (void*)self && ac.tribe.p == bt_tribe && now < ac.until &&
                game::alive(ac.chief) && game::alive(ac.tribe)) {
                if (ac.together && !tribe_rivals::active() && F<void*>(bt_tribe, 0x11C) != (void*)self)
                    together_swap_tribe = bt_tribe;
                if (tribe_logic::needs_staff_slot_for_consequence(self_held_tool))
                    cons_staff_swap = true;
                break;
            }
        }
    }
    int r = 0;
    {
        void* dummy_chief = nullptr;
        void*& chief_slot = together_swap_tribe ? F<void*>(together_swap_tribe, 0x11C) : dummy_chief;
        ScopedTribePtr together_chief_guard(chief_slot, (void*)self, together_swap_tribe != nullptr,
                                            "tribe.bt_together_chief");
        int dummy_held = 0;
        int& held_slot = (cons_staff_swap && skg::readable((const uint8_t*)self + kHeldToolOff, 4))
                             ? F<int>((void*)self, kHeldToolOff)
                             : dummy_held;
        ScopedTribeInt cons_staff_guard(held_slot, 0xB, cons_staff_swap, "tribe.bt_cons_staff");
        ScopedTribePtr bt_guard(g_bt_current_tribe, bt_tribe, bt_tribe != nullptr, "tribe.bt_tribe");
        ScopedTribePtr spoof_guard(g_spoof_player_tribe, st, st != nullptr, "tribe.bt_spoof");
        // BUG-1644 / BUG-1719 / BUG-1863: Isolate concurrent SocialSession progress + pending queue on [TribeGameUI+0x50]
        // in both Tribe Rivals and Tribe Together simultaneous village performances.
        void* soc_ss = nullptr;
        void* soc_ui = nullptr;
        bool soc_swap_ui = false;
        if (is_host() && active() && a_SessionGet && is_citizen((void*)self) &&
            skg::readable((const uint8_t*)self + 0xB4C, 4)) {
            uint8_t* ai = F<uint8_t*>((void*)self, 0xB4C);
            if (ai && skg::readable(ai, 0x604) && F<uint32_t>(ai, 0x1D8) == 0xB46E8803u) {
                uint8_t* blk = F<uint8_t*>(ai, 0x600);
                if (blk && skg::readable(blk, 0x1AC)) {
                    uint8_t* ss = skg::cdecl_call<uint8_t*>(a_SessionGet, F<int>(blk, 0x1A8));
                    if (ss && skg::readable(ss, 0xF0)) {
                        void* ui = F<void*>(ss, 0xE8);
                        if (ui && skg::readable(ui, 0xA8)) {
                            soc_ss = ss;
                            soc_ui = ui;
                            bool rivals_on = tribe_rivals::active();
                            if (!rivals_on && !g_live_together_soc_ss)
                                g_live_together_soc_ss = ss;
                            soc_swap_ui = tribe_logic::should_isolate_social_session(
                                rivals_on, g_bt_current_tribe == player_tribe(), g_live_together_soc_ss != nullptr,
                                ss == g_live_together_soc_ss);
                        }
                    }
                }
            }
        }
        {
            ScopedSocialUi soc_ui_guard(soc_ui, soc_swap_ui, "tribe.bt_soc_ui");
            if (soc_swap_ui && soc_ss && soc_ui && skg::readable(soc_ui, 0xA8)) {
                auto it = g_social_snaps.find(soc_ss);
                if (it != g_social_snaps.end()) {
                    F<float>(soc_ui, 0x68) = it->second.progress;
                    F<uint8_t>(soc_ui, 0x7C) = it->second.failed;
                } else {
                    // BUG-1719: Zero shared social UI before ticking an unseen isolated session so Host progress never leaks.
                    F<float>(soc_ui, 0x68) = 0.0f;
                    F<uint8_t>(soc_ui, 0x7C) = 0;
                }
            }
            r = o_BTTick(a0, a1, a2, a3, self, a5, a6, a7, a8);
            if (soc_swap_ui && soc_ss && soc_ui && skg::readable(soc_ui, 0xA8)) {
                // BUG-1863: Drain newly pushed [ui+0x10..0x14] progress chunks directly into this session's snapshot
                // before ~ScopedSocialUi restores Host's pending queue.
                float added = soc_ui_guard.drain_pending_delta();
                float next_prog = tribe_logic::accumulate_social_progress(F<float>(soc_ui, 0x68), added);
                put_social_snap(soc_ss, {next_prog, F<uint8_t>(soc_ui, 0x7C), g_bt_current_tribe,
                                         H ? H->time_seconds() : 0.0});
            }
        }
    }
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
static unsigned g_foreign_n;                      // refused members since the last note
static unsigned g_own_sel_n;                      // BUG-1987: own members selected in the same tick/bulk select
static double g_foreign_told_at = -100;
static void foreign_note_tick(double now)
{
    if (!g_foreign_n && !g_own_sel_n)
        return;
    // BUG-1987: Bulk selections that include own members (Select Entire Tribe, row header, mixed marquee)
    // select own members silently instead of spamming the foreign-ownership toast.
    if (!tribe_logic::should_notify_foreign_selection(g_foreign_note_fix, g_own_sel_n, g_foreign_n) || !C.sess || !C.feed) {
        g_foreign_n = 0;
        g_own_sel_n = 0;
        return;
    }
    if (now - g_foreign_told_at < 5.0) { // (the refusals of the same click spree)
        g_foreign_n = 0;
        g_own_sel_n = 0;
        return;
    }
    if (g_foreign_owner < 0xFE) {
        char b[256];
        std::string nm = C.sess->name_of(g_foreign_owner);
        snprintf(b, sizeof b,
                 g_foreign_n == 1 ? i18n::tr("That member is %s's: you lead only your own members")
                                  : i18n::tr("Those members are %s's: you lead only your own members"),
                 nm.c_str());
        C.feed(b);
    } else {
        C.feed(g_foreign_n == 1 ? i18n::tr("That member is not yours: you lead only your own members")
                                : i18n::tr("Those members are not yours: you lead only your own members"));
    }
    g_foreign_told++;
    g_foreign_told_at = now;
    g_foreign_n = 0;
    g_own_sel_n = 0;
}

// BUG-1854: Shared Chieftain fallback when total living tribe members < players.size() and local player has 0 living members.
static double g_shared_chief_notice_at = -1e9;
static bool g_shared_chief_noticed = false;
LIFECYCLE_STATE(
    "tribe.shared_chief", lifecycle::kSession | lifecycle::kWorld, nullptr,
    [] {
        g_shared_chief_notice_at = -1e9;
        g_shared_chief_noticed = false;
    },
    []() -> size_t { return 0; });

static bool can_share_chieftain(uint8_t me, uint8_t target_owner)
{
    if (!active() || !C.sess || !C.sess->connected() || tribe_rivals::active() ||
        target_owner >= tribe_logic::kNobody)
        return false;
    void* pt = player_tribe();
    if (!pt)
        return false;
    size_t total_living = 0, own_living = 0;
    for (void* m : members(pt)) {
        if (!m || game::is_dead(m) || g_detached.count(m))
            continue;
        total_living++;
        if (owner_of(m) == me)
            own_living++;
    }
    if (own_living > 0 && me == C.sess->my_id())
        g_shared_chief_noticed = false;
    return tribe_logic::allow_shared_chieftain(false, total_living, C.sess->players().size(), own_living, target_owner);
}

static void note_shared_chieftain()
{
    if (!H || !C.feed)
        return;
    double now = H->time_seconds();
    if (!g_shared_chief_noticed || now - g_shared_chief_notice_at >= 30.0) {
        g_shared_chief_noticed = true;
        g_shared_chief_notice_at = now;
        C.feed(i18n::tr("Shared Chieftain control until new tribe members are born",
                        "Общее управление вождём, пока не появятся новые соплеменники"));
    }
}

// a player may select only their own members of the player tribe
using SetSelected_t = int(SK_THISCALL*)(void*, int);
static SetSelected_t o_SetSelected;
static int SK_THISCALL h_SetSelected(void* spatial, int sel)
{
    if ((sel & 0xFF) && active()) {
        void* c = (uint8_t*)spatial - 0xC0;
        uint8_t owner = owner_of(c);
        uint8_t me = C.sess->my_id();
        if (owner != 0xFF && owner != me) {
            if (can_share_chieftain(me, owner)) {
                note_shared_chieftain();
                g_own_sel_n++;
            } else {
                sel = 0;
                g_foreign_clicks++;
                g_foreign_owner = owner;
                g_foreign_n++;
            }
        } else if (owner == me) {
            g_own_sel_n++;
        }
    }
    return o_SetSelected(spatial, sel);
}

// BUG-1987: Fix right-side Tribe roster UI visual desync and "Select Entire Tribe" toggle in Tribe Together.
// Layer 2: cTribeRosterUI::SyncCitizenCard (0x00CCB270) short-circuits when cached entry+0x18 == 0 == IsSelected(),
// leaving a partner's roster card visually glowing (card+0x94 == 2) after h_SetSelected refused selection.
// Layer 3: cTribeRosterUI::HandleMessage (0x00CCB5A0) on 0x061ED580 ("Select Entire Tribe") cleanly selects or
// deselects ONLY the local player's living adult villagers with zero foreign-card flash and zero error toast.
static bool g_roster_sel_fix = true;
COOP_FIX("tribe.roster_select_own", "BUG-1987", g_roster_sel_fix,
         "tribe: Select Entire Tribe toggles only own villagers and keeps partner roster cards visually deselected");
static uintptr_t a_TribeRosterPostCard = 0;
static uintptr_t a_TerrainCursorGet_sel = 0;
using TribeRosterSyncCard_t = void(SK_THISCALL*)(void*, void*);
static TribeRosterSyncCard_t o_TribeRosterSyncCard = nullptr;
static void SK_THISCALL h_TribeRosterSyncCard(void* roster, void* citizen)
{
    o_TribeRosterSyncCard(roster, citizen);
    if (!g_roster_sel_fix || !a_TribeRosterPostCard || !roster || !citizen || !active() || tribe_rivals::active())
        return;
    if (!is_citizen(citizen))
        return;
    uint8_t me = C.sess->my_id();
    uint8_t owner = owner_of(citizen);
    if (owner != 0xFF && owner != me && !can_share_chieftain(me, owner) && F<uint8_t>(citizen, kSelectedOff) == 0)
        thiscall<void>(a_TribeRosterPostCard, roster, citizen, 0);
}

using TribeRosterHandleMsg_t = int(SK_THISCALL*)(void*, uint32_t, void*);
static TribeRosterHandleMsg_t o_TribeRosterHandleMsg = nullptr;
static int SK_THISCALL h_TribeRosterHandleMsg(void* self_plus_38, uint32_t msg_id, void* msg)
{
    if (g_roster_sel_fix && msg_id == 0x061ED580u && self_plus_38 && active() && !tribe_rivals::active() &&
        o_TribeRosterSyncCard && a_TribeRosterPostCard) {
        void* pt = player_tribe();
        if (pt) {
            void* roster = (uint8_t*)self_plus_38 - 0x38;
            uint8_t me = C.sess->my_id();
            std::vector<void*> own_adults, foreign_all;
            for (void* m : members(pt)) {
                if (!m || game::is_dead(m) || g_detached.count(m))
                    continue;
                uint8_t o = owner_of(m);
                bool can_sel = (o == me) || (o != 0xFF && can_share_chieftain(me, o));
                if (can_sel) {
                    if (F<int>(m, kAgeOff) != 0) // rows 0..4 (0x00CC9374 skips row 5 = babies)
                        own_adults.push_back(m);
                } else if (o != 0xFF) {
                    foreign_all.push_back(m);
                }
            }
            bool all_sel = !own_adults.empty();
            for (void* m : own_adults) {
                if (F<uint8_t>(m, kSelectedOff) == 0) {
                    all_sel = false;
                    break;
                }
            }
            int target_sel = all_sel ? 0 : 1;
            for (void* m : own_adults) {
                vcall<int>((uint8_t*)m + 0xC0, 0x54 / 4, target_sel);
                o_TribeRosterSyncCard(roster, m);
            }
            for (void* fm : foreign_all) {
                if (F<uint8_t>(fm, kSelectedOff) != 0)
                    vcall<int>((uint8_t*)fm + 0xC0, 0x54 / 4, 0);
                thiscall<void>(a_TribeRosterPostCard, roster, fm, 0);
            }
            if (a_TerrainCursorGet_sel) {
                if (void* tc = skg::cdecl_call<void*>(a_TerrainCursorGet_sel)) {
                    vcall<void>(tc, 0x74 / 4);
                    vcall<void>(tc, 0xC8 / 4);
                }
            }
            return 1;
        }
    }
    return o_TribeRosterHandleMsg(self_plus_38, msg_id, msg);
}

// BUG-1856: Normalize raw DoActionGeneric target pointers (cSpatialObject* or cHitSphere 0x02E72CAE)
// to their real cGameData* / cCreatureCitizen* owner so baby attack orders encode cleanly as kind=1.
static void* unwrap_target_obj(void* t)
{
    if (!t || is_tree(t))
        return t;
    if (gm_of(t))
        return t;
    if (gm_of((uint8_t*)t - 0xC0))
        return (uint8_t*)t - 0xC0;
    void* gd = game::cast(t, 0x17F243Bu);
    if (!gd)
        gd = t;
    if (game::noun_id(gd) == 0x02E72CAEu && skg::readable((const uint8_t*)gd + 0x24C, 4)) {
        void* owner = F<void*>(gd, 0x24C);
        if (owner) {
            void* ogd = game::cast(owner, 0x17F243Bu);
            gd = ogd ? ogd : owner;
        }
    }
    return gd;
}

static Target encode_target(void* t)
{
    Target r;
    if (!t)
        return r;
    t = unwrap_target_obj(t);
    if (GEntry* g = gm_of(t)) {
        r.kind = 1;
        r.id = g->id;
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

void write_target(net::Writer& w, const Target& t)
{
    w.u8(t.kind);
    w.u16(t.id);
    w.u32(t.noun);
    w.f32(t.pos.x); w.f32(t.pos.y); w.f32(t.pos.z);
}

Target read_target(net::Reader& r)
{
    Target t;
    t.kind = r.u8();
    t.id = r.u16();
    t.noun = r.u32();
    t.pos.x = r.f32(); t.pos.y = r.f32(); t.pos.z = r.f32();
    return t;
}

// BUG-0879: while the host is away the guest's own game plays (tribe.away): a raid of its members can end an NPC
// village there (the hut's fall, the village's conquered flag +0x556, the conquest cinematic), and nothing told the
// host: when it was back its state stood the village up again. A village this guest's game conquers while the host
// is away now goes to the host as CMD_CONQUER (its position; held there until the host is back in Tribe, BUG-0693),
// and the host's game fells that village's hut with the game's own blow by a member of that player.
// `coop.fix tribe.away_conquest off`: 0.7.12.
bool g_away_conquest_fix = true;
COOP_FIX("tribe.away_conquest", "BUG-0879", g_away_conquest_fix,
         "tribe: a village a guest conquers while the host is away is conquered in the host's game when it is back");
uint32_t g_conquests_sent, g_conquests_done, g_conquests_refused;

static void send_cmd(uint8_t kind, const std::vector<uint16_t>& ids, int action, const Target& tgt, const net::Vec3& pos)
{
    if (ids.empty())
        return;
    net::Writer w;
    w.u8(kind);
    w.u8((uint8_t)std::min<size_t>(ids.size(), 64));
    for (size_t i = 0; i < ids.size() && i < 64; i++)
        w.u16(ids[i]);
    w.u32((uint32_t)action);
    write_target(w, tgt);
    w.f32(pos.x); w.f32(pos.y); w.f32(pos.z);
    C.sess->send_reliable_to(0, net::MSG_TRIBE_CMD, w);
    g_cmds_sent++;
    char b[128];
    snprintf(b, sizeof b, "kind=%u n=%u action=%d target=%u/%u/%X (%.1f %.1f %.1f)", kind, (unsigned)ids.size(), action,
             tgt.kind, tgt.id, tgt.noun, tgt.pos.x, tgt.pos.y, tgt.pos.z);
    g_last_cmd = b;
}

static void ring_order(int action, void* target, const std::vector<uint16_t>& ids); // BUG-0570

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
        if (is_host() && game::mode_id() == modes::kTribe) {
            if (action == 7 && target) {
                // BUG-1856: Unwrap baby cHitSphere (0x02E72CAE) on Host too so spearmen can directly attack enemy babies.
                void* ut = unwrap_target_obj(target);
                if (ut && ut != target && is_citizen(ut))
                    target = ut;
            }
            if (action == 26 && target && !tribe_rivals::active()) {
                // BUG-1986: Merge Host's Action 26 into an existing active Together SocialSession on the same enemy tribe.
                if (void* merged = find_together_social_merge_target(target))
                    target = merged;
            }
            char lb[96];
            snprintf(lb, sizeof lb, "action=%d n=%d obj=%p noun=%X", action,
                     vec ? (int)(F<void**>(vec, 4) - F<void**>(vec, 0)) : -1, target, target ? game::noun_id(target) : 0);
            g_last_local = lb;
            g_local_orders++;
            void** hb = vec ? F<void**>(vec, 0) : nullptr;
            void** he = vec ? F<void**>(vec, 4) : nullptr;
            bool handled_ff = false;
            for (void** it = hb; it && it < he; ++it) {
                if (!*it) // BUG-1882: guard null spatial object before -0xC0 pointer arithmetic
                    continue;
                void* c = (uint8_t*)*it - 0xC0;
                if (HEntry* hm = hm_of(c)) {
                    if (ff_try_order(hm->id, hm->data.owner, target, action))
                        handled_ff = true;
                }
            }
            if (handled_ff)
                return 0;
        }
        return o_DoActionForObjects(self, vec, action, target, prop);
    }
    std::vector<uint16_t> ids;
    void** b = vec ? F<void**>(vec, 0) : nullptr;
    void** e = vec ? F<void**>(vec, 4) : nullptr;
    for (void** it = b; it && it < e; ++it) {
        if (!*it) // BUG-1882: guard null spatial object before -0xC0 pointer arithmetic
            continue;
        if (GEntry* g = gm_of((uint8_t*)*it - 0xC0))
            ids.push_back(g->id);
    }
    net::Vec3 extra_pos{};
    if (action == 1 && prop && skg::readable(prop, 0x14) && *(uint16_t*)((uint8_t*)prop + 0x12) == 0x31) {
        // BUG-1642: Fishing Action 1 carries the clicked water hotspot Vector3 in App::Property (type 0x31).
        uint16_t flags = *(uint16_t*)((uint8_t*)prop + 0x10);
        const float* vp = (flags & 4u) ? *(const float* const*)prop : (const float*)prop;
        if (vp && skg::readable(vp, 12) && std::isfinite(vp[0]) && std::isfinite(vp[1]) && std::isfinite(vp[2]))
            extra_pos = {vp[0], vp[1], vp[2]};
    }
    void* utarget = unwrap_target_obj(target);
    send_cmd(CMD_ACTION, ids, action, encode_target(utarget), extra_pos);
    ring_order(action, utarget, ids); // BUG-0570 / BUG-1856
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
static constexpr int kActionAttack = 7; // DoActionForAllSelected(7, target) of a right click on an enemy
Ring g_ring;
uint32_t g_rings_drawn = 0;
// BUG-1055: the guest's own attack order (its ring) ends with its session and its world
LIFECYCLE_STATE("tribe.ring", lifecycle::kSession | lifecycle::kWorld, nullptr, [] {
    g_ring.target = nullptr;
    g_ring.ids.clear();
}, []() -> size_t { return g_ring.target ? 1 : 0; });
static uintptr_t a_RingDraw;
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
    if (!t || !a_RingDraw || !is_guest() || game::mode_id() != modes::kTribe)
        return;
    if (H->time_seconds() - g_ring.since > 120 || !kept_alive(t, g_ring.serial, 0) || game::is_destroyed(t) || game::is_dead(t) ||
        F<float>(t, 0x5E0) <= 0) {
        g_ring.target = nullptr;
        return;
    }
    void* by = nullptr;
    for (uint16_t id : g_ring.ids) {
        GEntry* g = g_guest.mirrors.find(id);
        if (g && mirror_ok(*g) && F<uint8_t>(g->ref.p, kSelectedOff)) { // (BUG-0955)
            by = g->ref.p;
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
bool ring_shown(void* t)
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
            g_host.members.for_each([&](HEntry& e) {
                if (e.ref.p && F<uint8_t>(e.ref.p, kSelectedOff))
                    ff_cancel_member(e.id);
            });
        }
        return o_WalkSelected(self, pos);
    }
    std::vector<uint16_t> ids;
    uint8_t my = C.sess->my_id();
    g_guest.mirrors.for_each([&](GEntry& e) {
        if (e.ref.p && F<uint8_t>(e.ref.p, kSelectedOff) &&
            (e.data.owner == my || can_share_chieftain(my, e.data.owner)))
            ids.push_back(e.id);
    });
    send_cmd(CMD_WALK, ids, 4, {}, {pos[0], pos[1], pos[2]});
    g_ring.target = nullptr; // a walk ends the attack (BUG-0570)
    char b[64];
    snprintf(b, sizeof b, " to (%.1f %.1f %.1f)", pos[0], pos[1], pos[2]);
    g_last_cmd += b;
    return 0;
}

static void coop_init();
using ChooseAction_t = int(SK_CDECL*)(void*, const void*);
static ChooseAction_t o_ChooseAction;
static int SK_CDECL h_ChooseAction(void* obj, const void* pos);

// BUG-0475: a member's size is its own game's pick (cCreatureCitizen GetDesiredScale vt 0x80: a random
// size per member, the chief's bigger): the guest's mirror (bound to a local member or spawned) kept a
// size of its own (3.79 host, 4.47 guest). The members are one kind of the field replication (fields.h):
// the guest sets the host member's scale on its mirror.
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
// BUG-1856: Do not replicate fields::kScale on cCreatureCitizen; native spawn_member(age) + GrowUp set exact
// species-appropriate adult/baby scale without clobbering baby scale or own_species scale.
static const fields::Field kMemberFields[] = {kLeader};

static void member_each(void (*cb)(uint16_t, void*, void*), void* u)
{
    // the tribes' own member lists now (a g_hm entry can be a member freed since the last cycle)
    for (void* t : all_tribes())
        for (void* c : members(t))
            if (HEntry* e = hm_of(c))
                cb(e->id, c, u);
}

void* member_mirror(uint16_t id)
{
    GEntry* g = g_guest.mirrors.find(id);
    return g && mirror_ok(*g) ? g->ref.p : nullptr; // (BUG-0955)
}

AnimStats g_anim;

uintptr_t a_SetChieftain; // BUG-0652
uint16_t member_id(void* c);
uintptr_t a_SetSpecializedTool, a_ToolModelReset, a_SetToolPurchased, a_ToolLayout, a_IsLeader;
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
uint32_t g_tool_sets, g_leader_tools_kept;
bool is_leader(void* c) { return a_IsLeader && is_citizen(c) && thiscall<bool>(a_IsLeader, c); }
// BUG-1335 (creature.fx_bone): a hand item (the chief's staff, a tool) is attached at the member's hand bone (+0xFC4):
// CreateEffect reads that bone of its body's bone array without a check, and a member made a moment ago (a guest's
// new mirror) has its hand bone from its species before its body has the bones (lab 20261119-214823 late_species:
// the mirror made chief 0.65 s after its spawn faulted). Ready: the body has the bone (or the hand is -1, "none").
uint32_t g_hand_waits, g_hand_repairs;
bool hand_ready(void* c)
{
    if (!game::fx_bone_fix())
        return true;
    return has_body(c) && game::creature_bone(c, F<int>(c, kHandOff)) != bone_rules::Bone::Out;
}
static float read_held_tool(void* c) { return is_citizen(c) ? (float)F<int>(c, kHeldToolOff) : 0.f; }
void apply_held_tool(void* c, float v)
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
static bool g_leader_scale_fix = true;
COOP_FIX("tribe.leader_scale", "BUG-1940", g_leader_scale_fix, "tribe: update both citizen sizes when a guest changes native leader");

// SetChieftain applies the new leader's native size only. The old leader
// needs an adult size, and either member may also have a co-op marker.
static void refresh_leader_scale(const game::LiveRef& ref, void* tribe, bool leader)
{
    void* c = game::live(ref);
    if (!c || F<void*>(c, kOwnerTribeOff) != tribe || F<uint8_t>(c, kAgeOff) != 1 ||
        game::is_dead(c) || is_leader(c) != leader)
        return;
    auto it = g_chief_scale.find(c);
    const bool marked = it != g_chief_scale.end() && it->second.serial == ref.serial;
    if (leader && !marked)
        return;
    const float base = vcall<float>(c, 0x80 / 4, 0);
    if (!std::isfinite(base) || base <= 0.01f || base > 10.f)
        return;
    if (marked)
        it->second.base = base;
    vcall<void>((uint8_t*)c + 0xC0, 0x40 / 4, marked ? base * 1.3f : base);
}

static float read_leader(void* c) { return is_leader(c) ? 2.f : 1.f; }
static void apply_leader(void* c, float v)
{
    if (!g_leader_sync_fix || !a_SetChieftain || v < 1.5f || !is_citizen(c) || is_leader(c))
        return;
    void* tribe = F<void*>(c, 0x1014); // cCreatureCitizen: its tribe (+0x1010 its city: Civ, not here)
    if (F<void*>(c, 0x1010) || !tribe || !skg::readable(tribe, 0x120))
        return;
    if (!hand_ready(c)) { // BUG-1335: its staff goes onto its hand: not before its body has that bone
        g_hand_waits++;
        return;
    }
    const auto old = game::live_ref(F<void*>(tribe, 0x11C), kMemberNoun);
    const auto next = game::live_ref(c, kMemberNoun);
    const auto owner = game::live_ref(tribe, kTribeNoun);
    if (!next || !owner)
        return;
    const auto old_id = old ? member_id(old.p) : 0;
    thiscall<void>(a_SetChieftain, tribe, c);
    if (!game::alive(owner) || !game::alive(next) || F<void*>(tribe, 0x11C) != c)
        return;
    if (g_leader_scale_fix) {
        refresh_leader_scale(old, tribe, false);
        refresh_leader_scale(next, tribe, true);
    }
    if (g_leaders_set++ < 5)
        H->log(M, SK_INFO, "tribe: member #%u leads its tribe here too, as in the host's game (the leader was %s, BUG-0652)",
               member_id(c), old_id ? ("#" + std::to_string(old_id)).c_str() : "none");
}
static const fields::Field kHeldTool{fields::F_TOOL, "tool", read_held_tool, apply_held_tool, 0.01f, 0.f, 32.f}; // (0: no tool, BUG-1043)
static const fields::Field kToolFields[] = {kHeldTool};

constexpr uint32_t kHandKeyBase = 0x2735300; // the attachment key of hand h (0xC250A0)
uintptr_t a_SetHandheldItem, a_AttachmentOf;
uintptr_t a_ClearPending; // BUG-0992
static bool g_held_item_fix = true;
COOP_FIX("tribe.held_item", "BUG-0906", g_held_item_fix, "tribe: a guest's mirror of a member holds what the host's member holds (the chief's staff, a weapon, an instrument)");
uint32_t g_item_sets;
// the member's animated body exists (+0xB54: null once the game cleaned the citizen up)
bool has_body(void* c) { return is_citizen(c) && F<void*>(c, 0xB54) != nullptr; }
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
constexpr double kHoldMax = 1.5;
static uintptr_t a_ModifierRemove;
uint32_t g_item_holds_ended;
struct HoldSeen {
    uint32_t handle;
    double since;
};
static std::unordered_map<uint16_t, HoldSeen> g_hold_seen; // mirror id -> its started modifier, first seen
// BUG-1347: a mirror's hold that hold_try bound with the attach (T with hold 0, then SetHandheldItem) in the frame the
// host's animation was started on it (P) or a relayed restart came (R) did not start: hold 0 until the host's
// once-a-second resend bound it again (T, then O 0.02 s later). Guest hold traces of tribe_chief_still's FAILs (lab
// 20261113-060910 twice, 20261117-154911, 20261119-214823, 20261120-041304): the chief's staff in the hand on the host and
// in the resting grip on the guest for 1.0-1.4 s. On: an attach whose hold has not started kHoldRetry s later, while the
// mirror still draws that animation and holds the item, is made again (its pending starts of that id ended first, the
// BUG-0992 call), at most kHoldRetries times per bind. Off: it waits for the resend (as before).
static bool g_hold_retry_fix = true;
COOP_FIX("tribe.hold_retry", "BUG-1347", g_hold_retry_fix,
         "tribe: a guest's copy of a member takes its item into the hand again when the first take in the host's animation did not start");
bool g_hold_track_fix = true;
COOP_FIX("tribe.hold_track", "BUG-1347", g_hold_track_fix,
         "tribe: rebind a mirror's kind-5 hold modifier from pending/fading tracks to the live main track and retry holds promptly");
bool g_hand_side_fix = true;
COOP_FIX("tribe.hand_side", "BUG-1458", g_hand_side_fix,
         "tribe: replicate each member's primary hand slot so mirrors hold staffs and tools in the same hand as the host");
uint32_t g_hand_side_sets = 0;
// the hand's started modifier of c: its handle (u16 serial | index << 16), 0 none; end: remove it
uint32_t hold_modifier(void* c, bool end)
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
void set_hand(void* c, int item) { thiscall<void>(a_SetHandheldItem, c, item, -1); } // -1: its own hand (+0xFC4)
// BUG-0914: a member's staff or instrument is held in its hand while the animation it was taken in plays (the kind 5
// timed modifier the attach 0xC240E0 adds with that animation's handle; #tribe-held-item), else in the resting grip.
// The host's game takes the item inside its behaviour animations (a chief swinging its staff: `hold=1`); the guest's
// mirror plays the same animation (the relay) but its hand never takes the item again: the staff stayed upright. The
// host sends each start of a member's hold with the animation playing then (kind 11: u8 n, n x {u16 id, u32 anim}; anim 0:
// the hold ended, and a mirror's hold taken for it ends too); a
// guest attaches the item again on its mirror while it plays that animation (Citizen_SetHandheldItem, its own hand:
// the modifier is bound to the mirror's animation and ends with it, as on the host), and held_items_tick leaves such
// a hold to its animation (8 s at most). `coop.fix tribe.mirror_hold off`: nothing sent or done.
bool g_mirror_hold_fix = true;
COOP_FIX("tribe.mirror_hold", "BUG-0914", g_mirror_hold_fix, "tribe: a guest's mirror swings its staff or instrument when the host's member does (it stood with the item in the resting grip)");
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
constexpr double kHoldUnsent = 1.0; // BUG-1855: increased from 0.35 s so combat/tool holds survive UDP jitter
// BUG-0971: the change animation 0x02C39200 (Citizen's animated change 0xC255E0) is where a member takes an item into
// its hand (or another one): the host's member has it at the animation's event, the hold starts with it, and the
// mirror's item (the replicated field, a few frames later) is still 0 or the old one when the host's start comes:
// hold_try found no item and the mirror played the change empty-handed (lab: `coop.tribe holdtrace`, the start came
// 0.1-0.3 s after the host's hold began, the mirror's item 0 until it ended). The host sends the item with the start
// (kind 12: kind 11's entries + u8 item) and the mirror takes that item. `coop.fix tribe.hold_item off`: kind 11, the
// mirror's own item.
bool g_hold_item_fix = true;
COOP_FIX("tribe.hold_item", "BUG-0971", g_hold_item_fix,
         "tribe: a guest's mirror takes the item the host's member takes in its change animation (it played the change with the hand empty)");
// BUG-0968: a host's hold whose animation the mirror does not play could never bind (hold_try waits for the mirror to
// play it): lab, `coop.tribe holdtrace` of the guest's chief: the host went from its gesture 0x04C6CB02 straight into
// the change 0x02C39200 and held, the relay brought no start of it (or the mirror's gesture went on), and every start
// (again once a second) found the mirror in the gesture until the host's end; the same_view still showed the host's
// chief with the torch raised in its hand and the guest's copy in another pose without it. The host's start says what
// its member plays now: a mirror that plays another animation starts that one (at most once a second) and binds the
// hold to it. `coop.fix tribe.hold_anim off`: it waits for the relay as before.
bool g_hold_anim_fix = true;
COOP_FIX("tribe.hold_anim", "BUG-0968", g_hold_anim_fix,
         "tribe: a guest's mirror plays the animation the host's member holds its item in when it played another one (the chief raised its torch on one game only)");
// BUG-0992: a start over a non-looping animation (a gesture 0x04C6CB02, 2-46 s) waits until that one ends, on the
// host too (its change began 1.1 s after its own start call). (a) The mirror's gesture began later than the host's, so
// it ended later: the host's change and its 0.35-0.43 s hold were over before the mirror's change began (0.7.13 final
// check, holdtrace `P 02C39200 04C6CB02`, `t` until `E`). Now a fresh host hold whose animation the mirror still does
// not play 0.2 s after hold_try started it is held in the animation the mirror plays (trace Q). (b) A relayed restart
// of the gesture the mirror plays waited as a pending track of the same id, and the attach bound the hold to that
// pending track (0xC240E0 looks there first): no hold for the host's 2.7-4.2 s. Now the pending tracks are ended
// first (the game's 0xA02B00, trace W) and the hold binds to the running one. docs/re/tribe.md#tribe-anim-queued-start.
// `coop.fix tribe.hold_queued off`: neither.
bool g_hold_queued_fix = true;
COOP_FIX("tribe.hold_queued", "BUG-0992", g_hold_queued_fix,
         "tribe: a guest's mirror holds its item while the host's member does even when the mirror's own gesture still runs (a short hold in the change animation was missed)");
static uint32_t g_hold_only_ended;
void hold_try(GEntry& e, double now);
HoldEv g_hold_ev[4096];
uint32_t g_hold_ev_n;
void hold_ev(uint16_t id, char what, uint32_t a, uint32_t b)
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
uint16_t g_hand_probe_id;
uint32_t g_hand_probe_handle;
double g_hand_probe_until;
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
// BUG-1335: a hand item whose effect creature.fx_bone did not make (the bone was not in the body yet): the game wrote
// the item (+0xFFC) and attached nothing; once the body has the bone the item is attached again with the game's call
// (the fields' sync sees the item as the host's and never sends it again). Every game, in Tribe; 30 s at most.
struct HandRepair {
    void* c;
    uint32_t serial;
    double since;
};
static std::vector<HandRepair> g_hand_repair;
HandPlant g_hand_plant;
static void hand_repair_tick(double now)
{
    if (g_hand_plant.c) { // (tests: the planted call faulted and unwound past the command)
        if (kept_alive(g_hand_plant.c, g_hand_plant.serial, kMemberNoun))
            F<int>(g_hand_plant.c, kHandOff) = g_hand_plant.hand;
        g_hand_plant = {};
    }
    for (auto& [c, serial] : game::take_fx_bone_skipped()) {
        bool known = false;
        for (auto& r : g_hand_repair)
            known |= r.c == c && r.serial == serial;
        if (!known && g_hand_repair.size() < 64)
            g_hand_repair.push_back({c, serial, now});
    }
    for (auto it = g_hand_repair.begin(); it != g_hand_repair.end();) {
        void* c = it->c;
        if (now - it->since > 30 || !a_SetHandheldItem || !kept_alive(c, it->serial, kMemberNoun) || !is_citizen(c)) {
            it = g_hand_repair.erase(it);
            continue;
        }
        if (!hand_ready(c)) {
            ++it;
            continue;
        }
        int item = F<int>(c, kHeldItemOff);
        if (item > 0 && item <= 0x17 && hand_model(c) == 0) {
            set_hand(c, item);
            g_hand_repairs++;
            H->log(M, SK_INFO, "tribe: member #%u's item %d is in its hand now that its body has the bone (%.1f s later, BUG-1335)",
                   member_id(c), item, now - it->since);
        }
        it = g_hand_repair.erase(it);
    }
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
    g_guest.mirrors.for_each([&](GEntry& e_) {
        const uint16_t id = e_.id;
        GMember& m = e_.data;
        void* c = e_.ref.p;
        if (slow && m.hold_anim && g_mirror_hold_fix) // BUG-0914: a hold that came before the mirror had the item or the animation
            hold_try(e_, now);
        uint32_t h = mirror_ok(e_) && has_body(c) && F<int>(c, kHeldItemOff) ? hold_modifier(c, false) : 0; // (BUG-0955)
        if (h)
            m.hold_set_at = 0; // (BUG-1347: started)
        else {
            // BUG-1347: if a previously started bound hold dropped early while the host's hold is still fresh, re-arm
            if (g_hold_track_fix && g_hold_retry_fix && g_mirror_hold_fix && m.hold_bound && m.hold_set_at == 0 &&
                now - m.hold_at >= 0.0 && now - m.hold_at < 2.0 && m.hold_retries < 4)
                m.hold_set_at = now;
            if (g_hold_retry_fix && g_mirror_hold_fix && m.hold_bound && m.hold_set_at > 0 && now >= m.hold_set_at &&
                a_SetHandheldItem && mirror_ok(e_) && has_body(c) && !game::is_dead(c)) {
                uint32_t cur = 0;
                int item = F<int>(c, kHeldItemOff);
                bool drawn = game::drawn_state(c, nullptr, &cur);
                auto act = tribe_logic::hold_retry_action(
                    g_hold_retry_fix, g_hold_track_fix, m.hold_bound, h != 0, now - m.hold_set_at, now - m.hold_at,
                    m.hold_retries, item > 0 && drawn, drawn && cur == m.hold_anim_bound, slow);
                if (act == tribe_logic::HoldRetryAction::Clear) {
                    m.hold_set_at = 0;
                } else if ((act == tribe_logic::HoldRetryAction::Retry ||
                            act == tribe_logic::HoldRetryAction::RestartAndRetry) &&
                           hand_ready(c)) {
                    if (act == tribe_logic::HoldRetryAction::RestartAndRetry && m.hold_anim_bound) {
                        game::play_behaviour_anim(c, m.hold_anim_bound, 0, 1, -1);
                        m.relayed_anim = m.hold_anim_bound;
                        m.anim_rx_at = now;
                        cur = m.hold_anim_bound;
                    }
                    float sc = read_item_scale(c);
                    clear_pending_same(c, cur);
                    set_hand(c, item);
                    if (g_hold_track_fix)
                        rebind_hold_to_main(c);
                    if (g_item_scale_fix && sc != 1.f)
                        apply_item_scale(c, sc);
                    m.hold_retries++;
                    m.hold_set_at = now;
                    g_anim.hold_retried++;
                    hold_ev(id, 'A', cur, m.hold_retries);
                }
            }
        }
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
                return; // BUG-0914: taken in the host's animation, it ends with it
            m.hold_bound = false;
            hold_ev(id, 'M', 0, 0);
            hold_modifier(c, true);
            g_hold_seen.erase(it);
        }
    });
    if (g_hold_seen.size() > 512)
        g_hold_seen.clear();
}
static void apply_held_item(void* c, float v)
{
    int item = (int)std::lround(v) - 1, cur = has_body(c) ? F<int>(c, kHeldItemOff) : -1;
    if (cur < 0 || !a_SetHandheldItem || item < 0 || item > 0x17 || cur == item)
        return;
    if (!hand_ready(c)) { // BUG-1335 (the next round tries again)
        g_hand_waits++;
        return;
    }
    set_hand(c, item);
    if (g_item_sets++ < 20)
        H->log(M, SK_INFO, "tribe: member #%u's hand: item %d -> %d as in the host's game (BUG-0906)", member_id(c), cur, item);
}
// tests: 1 when the game has a model attached to the member's hand (what is drawn), 0 none, -1 unknown
int hand_model(void* c)
{
    if (!has_body(c) || !a_AttachmentOf)
        return -1;
    uint8_t* rec = thiscall<uint8_t*>(a_AttachmentOf, c, kHandKeyBase + F<uint32_t>(c, kHandOff));
    return rec && skg::readable(rec + 0x8C, 4) && *(void**)(rec + 0x8C) ? 1 : 0;
}
static const fields::Field kHeldItem{fields::F_HELD_ITEM, "item", read_held_item, apply_held_item, 0.01f};
static const fields::Field kItemFields[] = {kHeldItem};

// BUG-1458: Citizen_PickHandBone (0x00C24270) chooses a citizen's primary hand slot by `mObjectId % num_hands`,
// so a guest's mirror picks the opposite hand ~50% of the time. Read the citizen's 0x24-byte hand limb entries
// at c+0xE40..+0xE44 (+0x00 bone index, +0x18 side) and replicate the 1-based slot index to mirrors.
static int read_hand_limbs(void* c, tribe_logic::HandLimb* out, int max_n)
{
    if (!has_body(c))
        return 0;
    uint8_t* b = F<uint8_t*>(c, kHandLimbsOff);
    uint8_t* e = F<uint8_t*>(c, kHandLimbsOff + 4);
    if (!b || e <= b || (size_t)(e - b) % 0x24 != 0)
        return 0;
    int n = (int)((size_t)(e - b) / 0x24);
    if (n <= 0 || n > max_n || !skg::readable(b, (size_t)n * 0x24))
        return 0;
    for (int i = 0; i < n; i++) {
        out[i].bone = *(int*)(b + (size_t)i * 0x24);
        out[i].side = *(uint8_t*)(b + (size_t)i * 0x24 + 0x18);
    }
    return n;
}
int hand_slot_of(void* c, int* count, uint8_t* side)
{
    tribe_logic::HandLimb limbs[32];
    int n = read_hand_limbs(c, limbs, 32);
    if (count)
        *count = n;
    if (side)
        *side = 0;
    if (n <= 0)
        return -1;
    int slot = tribe_logic::find_hand_slot(limbs, n, F<int>(c, kHandOff));
    if (slot >= 0 && side)
        *side = limbs[slot].side;
    return slot;
}
bool set_hand_slot(void* c, int want_slot)
{
    tribe_logic::HandLimb limbs[32];
    int n = read_hand_limbs(c, limbs, 32);
    if (n <= 0 || want_slot < 0 || want_slot >= n)
        return false;
    int want_bone = limbs[want_slot].bone;
    int sec_slot = tribe_logic::pick_secondary_slot(limbs, n, want_slot);
    int want_other = sec_slot >= 0 ? limbs[sec_slot].bone : want_bone;
    if (F<int>(c, kHandOff) == want_bone && F<int>(c, kHandOff + 4) == want_other)
        return false;
    if (game::creature_bone(c, want_bone) == bone_rules::Bone::Out)
        return false; // BUG-1335 safety: never point +0xFC4 past the body's bone array
    int item = F<int>(c, kHeldItemOff);
    float sc = item > 0 ? read_item_scale(c) : 1.f;
    if (item > 0 && a_SetHandheldItem)
        thiscall<void>(a_SetHandheldItem, c, 0, -1); // detach from old hand before changing +0xFC4
    F<int>(c, kHandOff) = want_bone;
    F<int>(c, kHandOff + 4) = want_other;
    if (item > 0 && a_SetHandheldItem) {
        set_hand(c, item);
        if (g_hold_track_fix)
            rebind_hold_to_main(c);
        if (g_item_scale_fix && sc != 1.f)
            apply_item_scale(c, sc);
    }
    return true;
}
static float read_hand_slot(void* c)
{
    int slot = hand_slot_of(c);
    return slot >= 0 ? (float)(slot + 1) : 0.f;
}
static void apply_hand_slot(void* c, float v)
{
    int want_slot = (int)std::lround(v) - 1;
    if (want_slot < 0)
        return;
    if (set_hand_slot(c, want_slot)) {
        if (g_hand_side_sets++ < 20)
            H->log(M, SK_INFO, "tribe: member #%u's hand slot -> %d (bone=%d) as on host (BUG-1458)",
                   member_id(c), want_slot + 1, F<int>(c, kHandOff));
    }
}
static const fields::Field kHandSlot{fields::F_HAND_SLOT, "hand_slot", read_hand_slot, apply_hand_slot, 0.01f, 0.f, 32.f};
static const fields::Field kHandFields[] = {kHandSlot};

// BUG-0912: the game sizes the item's model when it attaches it (0xC250A0: the scale of the model's transform = the
// height of the member's bounding box, spatial vt 0x68 [+0x14] - [+8], times the tuning float 0x1581334) and never
// again. The host's chief got its staff at its own size and was made 1.3x by the mod afterwards (chiefs_tick); its
// mirror gets the staff when it already has the host's 1.3x size: the staff was 1.3x bigger on the guest's screen
// (tribe_held_item's key frames, lab 20261110-214352). The size of the held model is a replicated field of the
// members (its own kind and switch): the guest sets the host's on its mirror's item, the way the attach does (the
// model's transform read, its scale set, written back). 1 stands for "no model". `coop.fix tribe.item_scale off`:
// the mirror's own item size.
bool g_item_scale_fix = true;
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
float read_item_scale(void* c)
{
    void* m = hand_item_model(c);
    if (!m)
        return 1.f;
    ItemXf t{};
    vcall<void>(m, 0x20 / 4, &t); // the model's transform (as 0xC2553E)
    return std::isfinite(t.scale) && t.scale > 0.001f && t.scale < 1000.f ? t.scale : 1.f;
}
void apply_item_scale(void* c, float v)
{
    void* m = hand_item_model(c);
    if (!m || !(v > 0.01f && v < 200.f))
        return;
    ItemXf t{};
    vcall<void>(m, 0x20 / 4, &t);
    t.scale = v;
    t.count++; // (as 0xC25556: the transform's change count)
    vcall<void>(m, 0x18 / 4, &t);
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
bool g_hunger_fix = true;
COOP_FIX("tribe.mirror_hunger", "BUG-0935", g_hunger_fix, "tribe: a guest's mirror of a member is as hungry as the host's member (the roster's cards were red, starving, on the guest)");
uintptr_t a_SetHunger;
uint32_t g_hunger_sets;
static float read_hunger(void* c) { return has_body(c) ? F<float>(c, kHungerOff) : 100.f; }
// BUG-1187: a member that is full (hunger 100, an adult) starts its "full" clock (+0xB90, the game's clock: +0x18
// running) and the hunger update 0xC0D5A0 sets 100 again every frame until that clock passes the member's delay
// (+0xB8C ms); then it stops the clock and the hunger runs down. A mirror the guest's game spawned is full when it is
// made (and so is one the host's value made full): for its own delay the update put 100 back over the host's value
// every frame (lab: "member #3's hunger 100.0 -> 0.0" applied 8 times, the mirror at 100 while the host's member
// starved). The host's member is the one that ate or is full: below 100 on the host, the mirror's full clock ends
// (the game's own stop 0xBC3280, as the update does when the delay is over) before the setter.
// `coop.fix tribe.mirror_hunger_full off`: the mirror's own full delay (0.7.14).
bool g_hunger_full_fix = true;
COOP_FIX("tribe.mirror_hunger_full", "BUG-1187", g_hunger_full_fix, "tribe: a guest's mirror that is full in its own game (a mirror just made) is as hungry as the host's member at once, not 100 for its own full time");
uintptr_t a_ClockStop, a_ClockElapsed;
uint32_t g_hunger_full_ended;
bool end_full_delay(void* c)
{
    uint8_t* clk = (uint8_t*)c + kHungerClockOff;
    if (!a_ClockStop || !clk[0x18])
        return false;
    thiscall<void>(a_ClockStop, clk);
    g_hunger_full_ended++;
    return true;
}
static void apply_hunger(void* c, float v)
{
    if (!has_body(c) || !a_SetHunger || !(v >= 0.f && v <= 100.f))
        return;
    if (g_hunger_sets++ < 10)
        H->log(M, SK_INFO, "tribe: member #%u's hunger %.1f -> %.1f as in the host's game (BUG-0935)", member_id(c),
               F<float>(c, kHungerOff), v);
    if (g_hunger_full_fix && v < 100.f && end_full_delay(c) && g_hunger_full_ended <= 10) // BUG-1187
        H->log(M, SK_INFO, "tribe: member #%u's full time ends as in the host's game (hunger %.1f, BUG-1187)", member_id(c), v);
    thiscall<void>(a_SetHunger, c, v);
}
static const fields::Field kHunger{fields::F_HUNGER, "hunger", read_hunger, apply_hunger, 0.02f, 0.f, 100.f}; // (0: starving, BUG-1043)
static const fields::Field kHungerFields[] = {kHunger};

int tool_type(void* tool) { return vcall<int>(tool, 0x58 / 4); }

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
net::Quat upright(const net::Vec3& p)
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
    if (skg::readable(tool, 0xA4)) {
        F<uint32_t>(tool, 0x84) |= 8u; // BUG-1858: mark placed tool rack state bits as native placement does
        F<uint8_t>(tool, 0xA2) = 1;
    }
    return tool;
}

std::vector<void*> tribe_tools(void* t)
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
void* g_test_dragged; // tests: the tool `coop.tribe buy` drags

// this game's tribe of the host's index i (the host: its own list; a guest: the mapping of the last tribe state)
void* tribe_of_index(int i)
{
    if (i < 0)
        return nullptr;
    if (is_host()) {
        auto ts = all_tribes();
        return i < (int)ts.size() && i < 32 ? ts[i] : nullptr;
    }
    void* t = i < (int)g_guest.local_tribe_of.size() ? g_guest.local_tribe_of[i] : nullptr;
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
            for (size_t i = 0; i < g_guest.local_tribe_of.size(); i++)
                if (g_guest.local_tribe_of[i] == t) {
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

static void queue_bar_rebuild(); // BUG-1561: rebuild Tribe HUD ability bar when tool racks arrive

void* make_tool_in(void* t, int type, const net::Vec3& pos)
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
    if (skg::readable(tool, 0xA4)) {
        F<uint32_t>(tool, 0x84) |= 8u; // BUG-1858: mark placed tool rack state bits as native placement does
        F<uint8_t>(tool, 0xA2) = 1;
    }
    if (t == player_tribe() && type >= 1 && type <= 6)
        queue_bar_rebuild();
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

// GD-56 (BUG-1810): Track Tribe Together tool shack buyer/owner on Host so non-owner Guests cannot sell/move others' shacks.
struct TogetherToolOwner {
    uint32_t serial = 0;
    std::string owner_key;
    uint8_t owner_id = 0;
};
static std::unordered_map<void*, TogetherToolOwner> g_together_tool_owner;
static std::unordered_map<uint8_t, double> g_tool_owner_notice_at;
LIFECYCLE_STATE(
    "tribe.tool_owner", lifecycle::kSession | lifecycle::kWorld, nullptr,
    [] {
        g_together_tool_owner.clear();
        g_tool_owner_notice_at.clear();
    },
    []() -> size_t { return g_together_tool_owner.size(); });

static std::string stable_player_key(uint8_t pid)
{
    std::string k = store::key_of(pid);
    if (!k.empty())
        return k;
    return pid == 0 ? std::string("host") : ("slot:" + std::to_string((unsigned)pid));
}

static bool together_tool_can_modify(uint8_t from, void* tool)
{
    if (!tool || from == 0)
        return true;
    std::string actor_key = stable_player_key(from);
    auto it = g_together_tool_owner.find(tool);
    if (it != g_together_tool_owner.end() && it->second.serial == game::object_serial(tool)) {
        bool owner_present = false;
        if (C.sess) {
            for (const auto& pl : C.sess->players()) {
                if (stable_player_key(pl.id) == it->second.owner_key ||
                    (it->second.owner_key.empty() && pl.id == it->second.owner_id)) {
                    owner_present = true;
                    break;
                }
            }
        }
        return tribe_logic::can_modify_together_tool_shack(from, actor_key, it->second.owner_id, it->second.owner_key,
                                                           owner_present);
    }
    // Untracked shack in player_tribe() was placed by Host (or came from Host's save): Host is present.
    return tribe_logic::can_modify_together_tool_shack(from, actor_key, 0, stable_player_key(0), true);
}

static void notify_tool_shack_denied(uint8_t from)
{
    if (!C.notice || !C.sess)
        return;
    double now = H ? H->time_seconds() : 0.0;
    double last = g_tool_owner_notice_at.count(from) ? g_tool_owner_notice_at[from] : -1e9;
    if (now - last < 4.0)
        return;
    g_tool_owner_notice_at[from] = now;
    C.notice(C.sess->name_of(from) + ": " +
             i18n::tr("you can only sell or move your own tool shacks",
                      "вы можете продавать или перемещать только свои хижины инструментов"));
}

bool remove_tool(void* tool)
{
    if (!g_ok || !tool)
        return false;
    g_together_tool_owner.erase(tool);
    int kind = tool_type(tool);
    for (void* t : all_tribes())
        for (void* x : tribe_tools(t))
            if (x == tool) {
                vcall<void>(t, 0xB8 / 4, tool);
                if (t == player_tribe() && kind >= 1 && kind <= 6)
                    queue_bar_rebuild(); // BUG-1778 (TRIBE-15): drop removed tool slot from ability bar
                return true;
            }
    return false;
}

uint32_t g_tools_bought;
bool buy_player_tool_for(uint8_t from, int type, const net::Vec3& pos)
{
    const bool rivals_on = tribe_rivals::active();
    void* pt = g_ok ? (rivals_on ? tribe_rivals::tribe_of_player(from) : player_tribe()) : nullptr;
    if (!std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z))
        return false;
    float d = pt ? net::dist(tribe_pos(pt), pos) : 1e9f;
    bool replacing = false;
    if (pt) {
        for (void* tool : tribe_tools(pt)) {
            net::Vec3 p;
            if (tool_type(tool) != type || !game::object_position(tool, p))
                continue;
            if (net::dist(p, pos) < 2.f)
                return false; // there already
            if (tool_dragged(tool))
                return false; // this game's player is placing one of the type now
            if (!rivals_on && !together_tool_can_modify(from, tool)) {
                notify_tool_shack_denied(from);
                return false; // GD-56: non-owner Guest cannot replace/move another player's shack
            }
            replacing = true;
        }
    }
    int32_t food = rivals_on ? tribe_rivals::player_food(from) : 0;
    auto plan = tribe_rivals::plan_tool_buy(rivals_on, from, type, d, replacing, food, pt != nullptr);
    if (!plan.ok) {
        if (rivals_on && from != 0 && plan.food_cost > 0)
            tribe_rivals::sync_player_food(from);
        return false;
    }
    // the palette's placement of a type the tribe has: the old one goes (0xD13C05: RemoveObject, RemoveTool)
    for (void* tool : tribe_tools(pt))
        if (tool_type(tool) == type) {
            g_together_tool_owner.erase(tool);
            vcall<void>(pt, 0xB8 / 4, tool);
        }
    void* tool = make_tool_in(pt, type, pos);
    if (tool) {
        if (!rivals_on)
            g_together_tool_owner[tool] = {game::object_serial(tool), stable_player_key(from), from};
        if (plan.food_cost > 0)
            tribe_rivals::spend_player_food(from, plan.food_cost);
        g_tools_bought++;
    }
    return tool != nullptr;
}

bool buy_player_tool(int type, const net::Vec3& pos)
{
    return buy_player_tool_for(0, type, pos);
}
// BUG-0505: what a member does in its game (docs/re/tribe.md#tribe-orders): the order record (ai+0x60C list,
// rec+0 action, +0x28 target, +0x38 has target), the behaviour node (ai+0x1D8) with its depth (ai+0x1DC) and
// the leaf node's memory (ai+0x1D0 + 4 * (0xF + 0x2B * (depth - 1)), the 6th argument of a node's enter /
// tick), the walk (spatial c+0xC0: goal mode +0x250, flags +0x270, goal = last of the list +0x1F4..+0x1F8
// minus 0x3C, or +0x208)
// BUG-0531: the food a member carries (its cGameBundleContainer at c+0x34: bundle vector +4..+8, amount at
// bundle +0x134), what the gather node's 0xCEE4E0 sums. CORRECTION (2026-11-19, BUG-1317): read at c+0x3C..+0x40
// before (the container taken at +0x38): `carry=` was 0.0 while a member carried food home (gather state 19,
// docs/re/tribe.md#tribe-gather-block); the container is at +0x34 (0xCEE490(c+0x34), #tribe-carried-bundles)
static float carried(void* c)
{
    void** b = F<void**>(c, 0x38);
    void** e = F<void**>(c, 0x3C);
    float sum = 0;
    if (!b || e < b || e - b > 32 || !skg::readable(b, (e - b) * 4))
        return 0;
    for (void** it = b; it < e; ++it)
        if (*it && skg::readable(*it, 0x138))
            sum += *(float*)((uint8_t*)*it + 0x134);
    return sum;
}
std::string ai_line(void* c)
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
        HEntry* hm = hm_of(c);
        uint32_t an = 0;
        game::drawn_state(c, nullptr, &an);
        // (cCreatureCitizen::Update 0xC24A30 ticks the tree only with +0x135 set, the tree *ai set and no city +0x1010)
        snprintf(e, sizeof e, " path=%d bt=%u anim=%08X upd=%u tree=%d city=%d", lb && le >= lb ? (int)((le - lb) / 0x3C) : -1,
                 !hm ? 0u : hm->data.bt_ticks, an, F<uint8_t>(c, 0x135), *(void**)ai != nullptr,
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
void* SK_THISCALL h_Form(void* self, int arg); // BUG-0483 (below)
Form_t o_Form;
uintptr_t a_Form, a_NpcCtrl;
void theme_hooks_install(); // BUG-0568 (the Tribe theme music relay, below)
void party_hooks_install(); // BUG-0646 (the fire pit party music relay, below)
void party_forget();
static void SK_THISCALL h_BabyBorn(void*, float, float, float); // BUG-0671 (below)
void baby_tick(double now);
static void baby_forget();
static void on_world_effect_start(uint8_t from, uint32_t id, void* fx, const net::Vec3& pos); // BUG-0824 (below)
static void save_start();
static void save_end();

void on_idle_anim(void* c, uint32_t anim);
static uintptr_t a_TribeGroundStamp; // BUG-0947 (village_stamps_tick)

// ---------------- BUG-1856: Block autonomous Guest mirror GrowUp unless triggered by flush_mirror_grows_task ----------------
extern bool g_allow_mirror_grow; // defined in tribe_mirrors.cpp
void on_tribe_max_hp_msg(net::Reader& r); // defined in tribe_mirrors.cpp

using CitizenGrowUp_t = void(SK_THISCALL*)(void*);
static CitizenGrowUp_t o_CitizenGrowUp;
static void SK_THISCALL h_CitizenGrowUp(void* c)
{
    if (!g_allow_mirror_grow && is_guest() && active() && !local_play() && game::mode_id() == modes::kTribe)
        return;
    o_CitizenGrowUp(c);
}

// ---------------- BUG-1855: Relay Host Tribal spear/torch projectiles (cosmetic, 0 damage on Guest) ----------------
static uintptr_t a_CreateInstance;
using LaunchProj_t = void(SK_THISCALL*)(void*, const float*);
static LaunchProj_t o_LaunchProj;
static bool g_proj_relaying = false;
CALL_GUARD("tribe.proj_relaying", g_proj_relaying);

struct PendingTribeProj {
    uint16_t shooter_id = 0;
    net::Vec3 pos{};
    net::Vec3 vel{};
    float scale = 1.0f;
};
static std::vector<PendingTribeProj> g_pending_projs;
static bool g_pending_projs_queued = false;
LIFECYCLE_STATE(
    "tribe.pending_projs", lifecycle::kSession | lifecycle::kWorld, nullptr,
    [] {
        g_pending_projs.clear();
        g_pending_projs_queued = false;
    },
    []() -> size_t { return g_pending_projs.size(); });

// BUG-1862: cThrownSpear::Update (0x00C91E30 -> 0x00C92357) casts [proj+0x524] (ownerCombatant = citizen+0x5A8)
// to cCreatureCitizen (0x4F176642) and calls GetTribe() ([c+0x1014]) unconditionally on impact. Always validate a
// live cCreatureCitizen* with readable cCombatant + cTribe before spawning noun 0x024270C9 on Guests.
static bool is_valid_proj_owner_citizen(void* c)
{
    if (!c || !is_citizen(c) || !game::listed(c, kMemberNoun) || !skg::readable(c, 0x1018))
        return false;
    void* comb = (uint8_t*)c + 0x5A8;
    if (!vtable_ok(comb, 0x68))
        return false;
    if (vcall<void*>(comb, 0x5C / 4, 0x4F176642u) != c)
        return false;
    void* tr = F<void*>(c, kOwnerTribeOff);
    if (!tr || !skg::readable(tr, 0x124) || !vtable_ok((uint8_t*)tr + 0x120, 0x5C))
        return false;
    return true;
}

static void* resolve_proj_owner_citizen(uint16_t shooter_id, const net::Vec3& pos)
{
    if (shooter_id) {
        void* sc = member_mirror(shooter_id);
        if (is_valid_proj_owner_citizen(sc))
            return sc;
    }
    void* best_live_near = nullptr;
    float best_live_d = 1e9f;
    void* best_any_near = nullptr;
    float best_any_d = 1e9f;
    for (void* t : all_tribes()) {
        for (void* c : members(t)) {
            if (!is_valid_proj_owner_citizen(c))
                continue;
            float d = net::dist(game::position(c), pos);
            if (!game::is_dead(c) && d < best_live_d) {
                best_live_d = d;
                best_live_near = c;
            }
            if (d < best_any_d) {
                best_any_d = d;
                best_any_near = c;
            }
        }
    }
    if (best_live_near && best_live_d <= 40.0f)
        return best_live_near;
    if (void* pt = player_tribe()) {
        for (void* c : members(pt)) {
            if (!game::is_dead(c) && is_valid_proj_owner_citizen(c))
                return c;
        }
    }
    return best_live_near ? best_live_near : best_any_near;
}

static void flush_pending_projs_task(void*)
{
    g_pending_projs_queued = false;
    if (!g_ok || !is_guest() || !active() || local_play() || game::mode_id() != modes::kTribe || !o_LaunchProj ||
        !a_CreateInstance) {
        g_pending_projs.clear();
        return;
    }
    auto list = std::move(g_pending_projs);
    g_pending_projs.clear();
    void* nm = game::noun_manager();
    if (!nm)
        return;
    for (const auto& item : list) {
        void* owner_citizen = resolve_proj_owner_citizen(item.shooter_id, item.pos);
        if (!owner_citizen)
            continue; // BUG-1862: never spawn 0x024270C9 with null ownerCombatant (crashes at 0x00C92357)
        void* owner_comb = (uint8_t*)owner_citizen + 0x5A8;
        void* raw = thiscall<void*>(a_CreateInstance, nm, 0x024270C9u);
        if (!raw || !vtable_ok(raw, 0x10))
            continue;
        void* proj = vcall<void*>(raw, 0xC / 4, 0x024270C8u);
        if (!proj || !vtable_ok(proj, 0x60) || !skg::readable(proj, 0x540))
            continue;
        // Zero-damage cosmetic setup (dmgType = 3 -> Explode 0x00CB9960 skips TakeDamage loops at 0x00CB99F9;
        // mDamage = 0.0f at +0x538 and mTarget = nullptr at +0x53C skip all TakeDamage/stimulus paths at
        // 0x00C921DE & 0x00C92A15; valid refcounted ownerCombatant at +0x524 satisfies GetTribe at 0x00C92357).
        vcall<void>(proj, 0x58 / 4, (void*)nullptr, 0, 0, 3, owner_comb);
        F<float>(proj, 0x538) = 0.0f;
        uint8_t* loco = (uint8_t*)proj + 0x34;
        if (vtable_ok(loco, 0x44)) {
            float p[3] = {item.pos.x, item.pos.y, item.pos.z};
            vcall<void>(loco, 0x38 / 4, (const float*)p);
        }
        uint32_t pol = skg::readable((const uint8_t*)owner_citizen + 0x30, 4) ? F<uint32_t>(owner_citizen, 0x30) : 0u;
        if (pol)
            vcall<void>(proj, 0x48 / 4, pol);
        {
            callguard::Hold hold(g_proj_relaying);
            float v[3] = {item.vel.x, item.vel.y, item.vel.z};
            o_LaunchProj(proj, v);
        }
        if (vtable_ok(loco, 0x44))
            vcall<void>(loco, 0x40 / 4, std::clamp(item.scale, 0.25f, 4.0f));
    }
}

static void on_tribe_projectile_msg(net::Reader& r)
{
    PendingTribeProj p;
    p.shooter_id = r.u16();
    p.pos.x = r.f32(); p.pos.y = r.f32(); p.pos.z = r.f32();
    p.vel.x = r.f32(); p.vel.y = r.f32(); p.vel.z = r.f32();
    p.scale = r.f32();
    auto v3_ok = [](const net::Vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); };
    if (!r.ok() || !v3_ok(p.pos) || !v3_ok(p.vel) || !std::isfinite(p.scale))
        return;
    if (!g_ok || !is_guest() || !active() || local_play() || game::mode_id() != modes::kTribe || !H)
        return;
    if (g_pending_projs.size() < 32)
        g_pending_projs.push_back(p);
    if (!g_pending_projs_queued) {
        g_pending_projs_queued = true;
        H->run_outside_frame(flush_pending_projs_task, nullptr);
    }
}

static void SK_THISCALL h_LaunchProj(void* proj, const float* vel)
{
    o_LaunchProj(proj, vel);
    if (g_proj_relaying || !g_ok || !is_host() || !active() || !C.sess || game::mode_id() != modes::kTribe)
        return;
    if (!proj || !vel || !skg::readable(vel, 12) || !skg::readable(proj, 0x540))
        return;
    net::Vec3 pos{F<float>(proj, 0x518), F<float>(proj, 0x51C), F<float>(proj, 0x520)};
    net::Vec3 v{vel[0], vel[1], vel[2]};
    if (!std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z) || !std::isfinite(v.x) ||
        !std::isfinite(v.y) || !std::isfinite(v.z))
        return;
    uint16_t shooter_id = 0;
    float scale = 1.0f;
    void* owner_comb = F<void*>(proj, 0x524);
    if (owner_comb) {
        void* shooter = (uint8_t*)owner_comb - 0x5A8;
        if (HEntry* hm = hm_of(shooter)) {
            shooter_id = hm->id;
            float sc = read_item_scale(shooter);
            if (std::isfinite(sc) && sc > 0.1f)
                scale = std::clamp(sc, 0.25f, 4.0f);
        }
    }
    net::Writer w;
    w.u8(tribe_logic::kAnimTribeProjectile);
    w.u16(shooter_id);
    w.f32(pos.x); w.f32(pos.y); w.f32(pos.z);
    w.f32(v.x); w.f32(v.y); w.f32(v.z);
    w.f32(scale);
    for (auto& pl : C.sess->players())
        if (pl.id != 0)
            C.sess->send_reliable_to(pl.id, net::MSG_TRIBE_ANIM, w);
}

// ---------------- BUG-1855: Relay whitelisted Host Tribal cUIEventLog::ShowEvent alerts to Guests ----------------
static uintptr_t a_EventLogGet;
static uintptr_t a_TribeHudPtr;
using ShowEvent_t = uint32_t(SK_THISCALL*)(void*, uint32_t, uint32_t, const float*, float, int, int);
static ShowEvent_t o_ShowEvent;
static bool g_event_relaying = false;
CALL_GUARD("tribe.event_relaying", g_event_relaying);

struct PendingTribeEvent {
    uint32_t inst = 0;
    uint32_t grp = 0;
    bool has_pos = false;
    bool has_tribe_pos = false;
    net::Vec3 pos{};
    net::Vec3 tribe_pos{};
    float a4 = 0.0f;
    int a5 = 1;
    int a6 = 0;
};
static std::vector<PendingTribeEvent> g_pending_events;
static bool g_pending_events_queued = false;
LIFECYCLE_STATE(
    "tribe.pending_events", lifecycle::kSession | lifecycle::kWorld, nullptr,
    [] {
        g_pending_events.clear();
        g_pending_events_queued = false;
    },
    []() -> size_t { return g_pending_events.size(); });

static void flush_pending_events_task(void*)
{
    g_pending_events_queued = false;
    if (!g_ok || !is_guest() || !active() || game::mode_id() != modes::kTribe || !a_EventLogGet || !o_ShowEvent) {
        g_pending_events.clear();
        return;
    }
    auto list = std::move(g_pending_events);
    g_pending_events.clear();
    void* log = skg::cdecl_call<void*>(a_EventLogGet);
    if (!log)
        return;
    auto tribes = all_tribes();
    void* hud = (a_TribeHudPtr && skg::readable((const void*)a_TribeHudPtr, 4)) ? *(void**)a_TribeHudPtr : nullptr;
    for (const auto& ev : list) {
        void* best = nullptr;
        if (ev.has_tribe_pos && hud && skg::readable(hud, 0x20)) {
            float bd = 40.f;
            for (void* t : tribes) {
                float d = net::dist(tribe_pos(t), ev.tribe_pos);
                if (d < bd) {
                    bd = d;
                    best = t;
                }
            }
        }
        void* dummy_hud_tribe = nullptr;
        void*& hud_tribe_slot = (best && hud && skg::readable(hud, 0x20)) ? F<void*>(hud, 0x1C) : dummy_hud_tribe;
        ScopedTribePtr hud_tribe_guard(hud_tribe_slot, best, best != nullptr && hud != nullptr, "tribe.ev_hud");
        float p[3] = {ev.pos.x, ev.pos.y, ev.pos.z};
        callguard::Hold hold(g_event_relaying);
        o_ShowEvent(log, ev.inst, ev.grp, ev.has_pos ? p : nullptr, ev.a4, ev.a5, ev.a6);
    }
}

static void on_tribe_event_msg(net::Reader& r)
{
    PendingTribeEvent ev;
    ev.inst = r.u32();
    ev.grp = r.u32();
    uint8_t flags = r.u8();
    ev.has_pos = (flags & 1u) != 0;
    ev.has_tribe_pos = (flags & 2u) != 0;
    if (ev.has_pos) {
        ev.pos.x = r.f32(); ev.pos.y = r.f32(); ev.pos.z = r.f32();
    }
    if (ev.has_tribe_pos) {
        ev.tribe_pos.x = r.f32(); ev.tribe_pos.y = r.f32(); ev.tribe_pos.z = r.f32();
    }
    ev.a4 = r.f32();
    ev.a5 = (int)r.u32();
    ev.a6 = (int)r.u32();
    auto v3_ok = [](const net::Vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); };
    if (!r.ok() || !tribe_logic::is_relayed_tribe_event(ev.grp, ev.inst) || !std::isfinite(ev.a4) ||
        (ev.has_pos && !v3_ok(ev.pos)) || (ev.has_tribe_pos && !v3_ok(ev.tribe_pos)))
        return;
    if (!g_ok || !is_guest() || !active() || game::mode_id() != modes::kTribe || !H)
        return;
    if (g_pending_events.size() < 16)
        g_pending_events.push_back(ev);
    if (!g_pending_events_queued) {
        g_pending_events_queued = true;
        H->run_outside_frame(flush_pending_events_task, nullptr);
    }
}

static uint32_t SK_THISCALL h_ShowEvent(void* self, uint32_t inst, uint32_t grp, const float* pos, float a4, int a5,
                                        int a6)
{
    if (g_event_relaying || !g_ok || !is_host() || !active() || !C.sess || game::mode_id() != modes::kTribe)
        return o_ShowEvent(self, inst, grp, pos, a4, a5, a6);
    if (!tribe_logic::is_relayed_tribe_event(grp, inst))
        return o_ShowEvent(self, inst, grp, pos, a4, a5, a6);
    bool has_pos = pos && skg::readable(pos, 12) && std::isfinite(pos[0]) && std::isfinite(pos[1]) && std::isfinite(pos[2]);
    net::Vec3 ev_pos = has_pos ? net::Vec3{pos[0], pos[1], pos[2]} : net::Vec3{};
    bool has_tribe_pos = false;
    net::Vec3 tok_pos{};
    void* hud = (a_TribeHudPtr && skg::readable((const void*)a_TribeHudPtr, 4)) ? *(void**)a_TribeHudPtr : nullptr;
    if (hud && skg::readable(hud, 0x20)) {
        void* tt = F<void*>(hud, 0x1C);
        auto ts = all_tribes();
        if (tt && std::find(ts.begin(), ts.end(), tt) != ts.end()) {
            tok_pos = tribe_pos(tt);
            has_tribe_pos = std::isfinite(tok_pos.x) && std::isfinite(tok_pos.y) && std::isfinite(tok_pos.z);
        }
    }
    net::Writer w;
    w.u8(tribe_logic::kAnimTribeEvent);
    w.u32(inst);
    w.u32(grp);
    w.u8((has_pos ? 1u : 0u) | (has_tribe_pos ? 2u : 0u));
    if (has_pos) {
        w.f32(ev_pos.x); w.f32(ev_pos.y); w.f32(ev_pos.z);
    }
    if (has_tribe_pos) {
        w.f32(tok_pos.x); w.f32(tok_pos.y); w.f32(tok_pos.z);
    }
    w.f32(std::isfinite(a4) ? a4 : 0.f);
    w.u32((uint32_t)a5);
    w.u32((uint32_t)a6);
    if (tribe_rivals::active()) {
        // BUG-1855 / BUG-1864: In Tribe Rivals, resolve target owner BEFORE calling o_ShowEvent so rival Guest
        // raid/food-steal alerts route ONLY to that Guest and never leak into Host's Event Log.
        uint8_t target_owner = tribe_logic::kNobody;
        if (g_spoof_player_tribe)
            target_owner = tribe_rivals::owner_of_tribe(g_spoof_player_tribe);
        else if (has_pos) {
            float bd = 60.f;
            for (void* t : all_tribes()) {
                uint8_t o = tribe_rivals::owner_of_tribe(t);
                if (o < tribe_logic::kNobody) {
                    float d = net::dist(tribe_pos(t), ev_pos);
                    if (d < bd) {
                        bd = d;
                        target_owner = o;
                    }
                }
            }
        } else if (g_bt_current_tribe)
            target_owner = tribe_rivals::owner_of_tribe(g_bt_current_tribe);
        if (target_owner != 0 && target_owner < tribe_logic::kNobody) {
            if (net::is_player(*C.sess, target_owner))
                C.sess->send_reliable_to(target_owner, net::MSG_TRIBE_ANIM, w);
            return 0;
        }
        return o_ShowEvent(self, inst, grp, pos, a4, a5, a6);
    }
    uint32_t ret = o_ShowEvent(self, inst, grp, pos, a4, a5, a6);
    for (auto& pl : C.sess->players())
        if (pl.id != 0)
            C.sess->send_reliable_to(pl.id, net::MSG_TRIBE_ANIM, w);
    return ret;
}

// BUG-1882: Totem_AddSegment (0x00C8DDA0, ret 8) writes the new segment model into slot <pieces> of the
// totem's model vector (+0x108/+0x10C, 5 slots) without a bounds check; a 6th piece corrupts past the vector
// and crashes in Graphics::Model::Release. Skip adding another segment once the totem is full.
static bool g_totem_full_fix = true;
COOP_FIX("tribe.totem_full", "BUG-1882", g_totem_full_fix,
         "tribe: skip adding a totem segment when all model slots are already full");
static uint32_t g_totem_guarded;
using AddSegment_t = void(SK_THISCALL*)(void*, int, const void*);
static AddSegment_t o_AddSegment;
static void SK_THISCALL h_AddSegment(void* totem, int kind, const void* color)
{
    if (g_totem_full_fix && totem && skg::readable((const uint8_t*)totem + 0x108, 0x20)) {
        const uintptr_t p_beg = F<uintptr_t>(totem, 0x11C);
        const uintptr_t p_end = F<uintptr_t>(totem, 0x120);
        const uintptr_t s_beg = F<uintptr_t>(totem, 0x108);
        const uintptr_t s_end = F<uintptr_t>(totem, 0x10C);
        if (p_end >= p_beg && s_end >= s_beg) {
            const uintptr_t pieces = (p_end - p_beg) / 4;
            const uintptr_t slots = (s_end - s_beg) / 4;
            if (slots > 0 && slots < 64 && pieces >= slots) {
                if (g_totem_guarded++ < 8)
                    H->log(M, SK_WARN,
                           "tribe: totem %p is full (%u pieces, %u slots): skipping extra segment (BUG-1882)",
                           totem, (unsigned)pieces, (unsigned)slots);
                return;
            }
        }
    }
    o_AddSegment(totem, kind, color);
}

bool init(const SkHost* host, SkMod* mod, Ctx ctx)
{
    H = host;
    M = mod;
    C = std::move(ctx);
    fields::add_kind({fields::K_TRIBE_MEMBER, "tribe_member", nullptr, kMemberFields, 1, member_each, member_mirror,
                      [] { return active(); }});
    fields::add_kind({fields::K_TRIBE_TOOL, "tribe_member_tool", nullptr, kToolFields, 1, member_each, member_mirror,
                      [] { return active(); }});
    fields::add_kind({fields::K_TRIBE_ITEM, "tribe_member_item", &g_held_item_fix, kItemFields, 1, member_each, member_mirror,
                      [] { return active(); }});
    fields::add_kind({fields::K_TRIBE_ITEM_SCALE, "tribe_member_item_scale", &g_item_scale_fix, kItemScaleFields, 1, member_each,
                      member_mirror, [] { return active(); }});
    fields::add_kind({fields::K_TRIBE_HUNGER, "tribe_member_hunger", &g_hunger_fix, kHungerFields, 1, member_each, member_mirror,
                      [] { return active(); }});
    fields::add_kind({fields::K_TRIBE_HAND, "tribe_member_hand", &g_hand_side_fix, kHandFields, 1, member_each, member_mirror,
                      [] { return active(); }});
    a_SetHunger = H->sym("SporeCoop::Creature_SetHunger");
    a_ClockStop = H->sym("SporeCoop::Clock_Stop"); // BUG-1187
    a_ClockElapsed = H->sym("SporeCoop::Clock_Elapsed"); // BUG-1187 (coop.tribe hunger)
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
    a_PropInitVec3 = H->sym("SporeCoop::Property_InitVector3"); // BUG-1642
    a_BTTick = H->sym("Simulator::BehaviorTreeTick");
    a_DoActionForObjects = H->sym("Simulator::cTribeInputStrategy::DoActionForObjects");
    a_WalkSelected = H->sym("Simulator::cTribeInputStrategy::WalkSelectedTo");
    a_SetSelected = H->sym("Simulator::cCreatureCitizen::SetSelected");
    a_CreateCitizen = H->sym("Simulator::cTribe::CreateCitizen");
    a_AddMember = H->sym("Simulator::cTribe::AddMember");
    a_CitizenVt = H->sym("Simulator::cCreatureCitizen::vftable");
    a_TreeVt = H->sym("Simulator::cTreeData::vftable");
    a_SpawnNpcTribe = H->sym("Simulator::SpawnNpcTribe"); // BUG-0381 (optional)
    a_MaxPop = H->sym("SporeCoop::cTribe_MaxPopulation"); // BUG-0645 (optional)
    g_ok = a_GetPlayerTribe && a_DoAction && a_SetValueVector3 && a_BTTick && a_DoActionForObjects && a_WalkSelected &&
           a_SetSelected && a_CreateCitizen && a_AddMember && a_CitizenVt && a_TreeVt;
    if (!g_ok) {
        H->log(M, SK_WARN, "tribe: symbols missing, tribe co-op disabled");
        return false;
    }
    H->hook_create(M, (void*)a_GetPlayerTribe, (void*)h_GetPlayerTribe, (void**)&o_GetPlayerTribe);
    H->hook_create(M, (void*)a_BTTick, (void*)h_BTTick, (void**)&o_BTTick);
    if (uintptr_t a = H->sym("SporeCoop::Totem_AddSegment")) // BUG-1882
        H->hook_create(M, (void*)a, (void*)h_AddSegment, (void**)&o_AddSegment);
    H->hook_create(M, (void*)a_SetSelected, (void*)h_SetSelected, (void**)&o_SetSelected);
    a_TribeRosterPostCard = H->sym("SporeCoop::TribeRoster_PostCardState"); // BUG-1987
    a_TerrainCursorGet_sel = H->sym("SporeCoop::TerrainCursor_Get");
    if (uintptr_t a = H->sym("SporeCoop::TribeRoster_SyncCitizenCard")) // BUG-1987
        H->hook_create(M, (void*)a, (void*)h_TribeRosterSyncCard, (void**)&o_TribeRosterSyncCard);
    if (uintptr_t a = H->sym("SporeCoop::TribeRoster_HandleMessage")) // BUG-1987
        H->hook_create(M, (void*)a, (void*)h_TribeRosterHandleMsg, (void**)&o_TribeRosterHandleMsg);
    H->hook_create(M, (void*)a_DoActionForObjects, (void*)h_DoActionForObjects, (void**)&o_DoActionForObjects);
    H->hook_create(M, (void*)a_WalkSelected, (void*)h_WalkSelected, (void**)&o_WalkSelected);
    if (uintptr_t ipo = H->sym("SporeCoop::Tribe_IsPlayerOwned")) // BUG-1580 / BUG-1677
        H->hook_create(M, (void*)ipo, (void*)h_TribeIsPlayerOwned, (void**)&o_TribeIsPlayerOwned);
    if (uintptr_t ipo = H->sym("SporeCoop::cTribeTool_IsPlayerOwned")) // BUG-1677
        H->hook_create(M, (void*)ipo, (void*)h_ToolIsPlayerOwned, (void**)&o_ToolIsPlayerOwned);
    if (uintptr_t ipo = H->sym("SporeCoop::cFoodMat_IsPlayerOwned")) // BUG-1677
        H->hook_create(M, (void*)ipo, (void*)h_FoodMatIsPlayerOwned, (void**)&o_FoodMatIsPlayerOwned);
    if (uintptr_t a = H->sym("SporeCoop::BT_NpcAutoGrabTool")) // BUG-1677
        H->hook_create(M, (void*)a, (void*)h_BTNpcAutoGrabTool, (void**)&o_BTNpcAutoGrabTool);
    if (uintptr_t a = H->sym("SporeCoop::cTribeTrap_Create")) // BUG-1643
        H->hook_create(M, (void*)a, (void*)h_TribeTrapCreate, (void**)&o_TribeTrapCreate);
    if (uintptr_t a = H->sym("SporeCoop::cTribeTrap_Trigger")) // BUG-1643
        H->hook_create(M, (void*)a, (void*)h_TribeTrapTrigger, (void**)&o_TribeTrapTrigger);
    if (uintptr_t a = H->sym("SporeCoop::BT_FireworksReaction")) // BUG-1643
        H->hook_create(M, (void*)a, (void*)h_BTFireworksReaction, (void**)&o_BTFireworksReaction);
    if (uintptr_t a = H->sym("SporeCoop::BT_BundleNodeTick")) // BUG-1644
        H->hook_create(M, (void*)a, (void*)h_BTBundleNodeTick, (void**)&o_BTBundleNodeTick);
    a_TribeUIGet_early = H->sym("SporeCoop::cTribeUI_Get");
    if (uintptr_t a = H->sym("SporeCoop::BT_Beastmaster")) // BUG-1643
        H->hook_create(M, (void*)a, (void*)h_BTBeastmaster, (void**)&o_BTBeastmaster);
    if (uintptr_t a = H->sym("SporeCoop::BT_FlyingFish")) // BUG-1661
        H->hook_create(M, (void*)a, (void*)h_BTFlyingFish, (void**)&o_BTFlyingFish);
    if (uintptr_t a = H->sym("SporeCoop::Tribe_AllianceCelebration")) // BUG-1644
        H->hook_create(M, (void*)a, (void*)h_TribeAllianceCelebration, (void**)&o_TribeAllianceCelebration);
    if (uintptr_t a = H->sym("SporeCoop::SocialSession_Init")) // BUG-1644
        H->hook_create(M, (void*)a, (void*)h_SocialSessionInit, (void**)&o_SocialSessionInit);
    if (uintptr_t ca = H->sym("Simulator::cTribeInputStrategy::ChooseInputActionID")) // BUG-0899
        H->hook_create(M, (void*)ca, (void*)h_ChooseAction, (void**)&o_ChooseAction);
    a_RingDraw = H->sym("SporeCoop::TribeTargetRing_Draw"); // BUG-0570 (optional)
    if (uintptr_t a = H->sym("SporeCoop::TribeTargetRings_Update"))
        H->hook_create(M, (void*)a, (void*)h_RingsUpdate, (void**)&o_RingsUpdate);
    a_BTTerminate = H->sym("SporeCoop::Citizen_BTTerminate"); // BUG-0667 (optional)
    if (uintptr_t a = H->sym("SporeCoop::cTribe_ReleaseSlot")) // BUG-0667 (optional)
        H->hook_create(M, (void*)a, (void*)h_ReleaseSlot, (void**)&o_ReleaseSlot);
    if (uintptr_t a = H->sym("Simulator::cCreatureCitizen::SetTribe")) // BUG-0667 (optional)
        H->hook_create(M, (void*)a, (void*)h_SetTribe, (void**)&o_SetTribe);
    if (uintptr_t a = H->sym("SporeCoop::Creature_AskGroupToMakeWay")) // BUG-1460 (optional)
        H->hook_create(M, (void*)a, (void*)h_MakeWay, (void**)&o_MakeWay);
    if (uintptr_t a = H->sym("SporeCoop::cCreatureCitizen_Teardown")) // BUG-0667 (optional)
        H->hook_create(M, (void*)a, (void*)h_CitizenTeardown, (void**)&o_CitizenTeardown);
    a_Form = H->sym("SporeCoop::NpcTribeController_FormTribe"); // BUG-0483 (optional)
    a_NpcCtrl = H->sym("Simulator::cNpcTribeController::Get");
    if (a_Form)
        H->hook_create(M, (void*)a_Form, (void*)h_Form, (void**)&o_Form);
    theme_hooks_install(); // BUG-0568 (optional)
    party_hooks_install(); // BUG-0646 (optional)
    if (uintptr_t a = H->sym("SporeCoop::TribeStage_BabyBorn")) // BUG-0671 (optional)
        H->hook_create(M, (void*)a, (void*)h_BabyBorn, (void**)&o_BabyBorn);
    if (uintptr_t a = H->sym("Simulator::cCreatureCitizen::GrowUp")) // BUG-1856 (optional)
        H->hook_create(M, (void*)a, (void*)h_CitizenGrowUp, (void**)&o_CitizenGrowUp);
    a_CreateInstance = H->sym("Simulator::cGameNounManager::CreateInstance"); // BUG-1855
    if (uintptr_t a = H->sym("Simulator::cArtilleryProjectile::LaunchProjectile")) // BUG-1855 (optional)
        H->hook_create(M, (void*)a, (void*)h_LaunchProj, (void**)&o_LaunchProj);
    a_EventLogGet = H->sym("Simulator::cUIEventLog::Get"); // BUG-1855
    a_TribeHudPtr = H->sym("SporeCoop::TribeHud_ptr");     // BUG-1855
    if (uintptr_t a = H->sym("Simulator::cUIEventLog::ShowEvent")) // BUG-1855 (optional)
        H->hook_create(M, (void*)a, (void*)h_ShowEvent, (void**)&o_ShowEvent);
    effects::set_world_start_observer(on_world_effect_start); // BUG-0824
    coop_init();
    savestrip::add_filter(save_filter); // BUG-0495
    savestrip::add_save_hooks(save_start, save_end);
    species_init(); // BUG-1271
    graduation_init(); // BUG-1325 (optional)
    tribe_rivals::init(host, mod, C.sess); // WP-R4 (BUG-1548)
    return true;
}

// ---------------- host: snapshots + orders ----------------
// BUG-0340 (second part, the owner's request): at a player's arrival in Tribe and after a rejoin each
// player's chief gets its own spot: a chief closer to another than the sum of their sizes + 1 m goes to
// its ring spot round the village. Only then (not on later chief changes: no jump in a fight).
// `coop.fix tribe.place_chiefs off`: chiefs stay where the game put them.
static bool g_place_fix = true;
COOP_FIX("tribe.place_chiefs", "BUG-0340", g_place_fix, "tribe: at arrival and after a rejoin every player's chief too close to another gets its own spot round the village");
// BUG-0610: place_chiefs looked at every chief for 60 s after an arrival, also one that walked past another chief: a
// member walking at 6-9 m/s on its player's order was teleported 9-22 m onto its spot (both games saw the jump). Only a
// chief that stands is put on its spot now (as spread_chiefs).
static uint32_t g_place_walking = 0; // chiefs left alone because they walked
static double g_place_due = 0, g_place_until = 0;
static uint32_t g_placed;
static std::unordered_set<void*> g_placed_now; // chiefs placed in this arrival's window
static std::unordered_map<void*, net::Vec3> g_place_first; // BUG-0610: where each chief stood at its first look
void arrival_place_due(double now)
{
    g_placed_now.clear();
    g_place_first.clear();
    g_place_due = now + 3.0;   // the split and the chiefs settle first
    g_place_until = now + 60.0; // a player still loading: the guests' games come in later
}

constexpr uintptr_t kTribeArchetypeOff = 0x550; // cTribe: the archetype SpawnNpcTribe stores (< 0x20)
static uint32_t g_npc_tribes_made, g_npc_tribes_failed;
TribeInfo tribe_info(void* t)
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
bool player_tribe_out(void* t);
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
    std::string host = C.sess ? C.sess->name_of(0) : std::string(i18n::tr("the host"));
    char b[256];
    if (g_go_why == kGoHostPaused) {
        snprintf(b, sizeof b, i18n::tr("%s paused the game: yours waits, your orders run when %s goes on"),
                 host.c_str(), host.c_str());
        return b;
    }
    snprintf(b, sizeof b,
             g_go_why == kGoHutDown
                 ? i18n::tr("The tribal hut is destroyed: waiting for %s (host) to answer the caption")
                 : i18n::tr("The tribe is out: waiting for %s (host) to answer the caption"),
             host.c_str());
    return b;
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
            C.feed(C.sess->name_of(0) + i18n::tr(" (host) goes on: so does your game"));
        if (!on)
            g_hp_note_at = 0;
        return;
    }
    g_hp_note_at = 0;
    C.feed(on ? gameover_note() : C.sess->name_of(0) + i18n::tr(" (host) answered: the game goes on"));
}

// host, every send cycle: its caption is up (the input lock and the stood time in Tribe, entered with the player
// tribe out: a knocked-out chief may stand up again under the caption, BUG-0922)
void gameover_host_tick(double now)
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
        wire::tribe_anim::Wait{kind, v}.write(w); // (C7: u8 kind, u8 why)
        for (auto& p : C.sess->players())
            if (p.id != 0)
                anim_send(p.id, w, true);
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
    if (game::mode_id() != modes::kTribe || world::cinematic_playing() || g_go_paused || host_busy::waiting())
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
    bool held = world::cinematic_playing() || coop_ui::input_lock_now() > 0 || coop_ui::game_modal_up() || g_go_paused ||
                host_busy::waiting(); // C3 (BUG-1142): the wait for the host's pause is ours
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

// BUG-1495 (audit TR-9 part 2): MSG_TRIBE_ANIM / MSG_NPC_ANIM are class Module (not dropped at dispatch for a guest
// elsewhere: the module gates them per place) and on_member_anims had no place check: a guest playing another Tribe
// world stood under the host's game-over caption ("The tribe is out: waiting for <host>", kind 20) and heard the host's
// theme and party music (kinds 4, 5, 7) in its own world. Now such a guest drops the plays and a wait's start; the
// stops and a wait's end pass (tribe_logic::elsewhere_drops). `coop.fix tribe.elsewhere_anims off`: 0.7.16.1.
static bool g_elsewhere_anims_fix = true;
COOP_FIX("tribe.elsewhere_anims", "BUG-1495", g_elsewhere_anims_fix,
         "tribe: a guest playing another world is not paused by the host's game-over caption and does not hear the host's music");
static uint32_t g_elsewhere_anims_dropped;
static bool elsewhere_drop(uint8_t kind, bool up)
{
    if (!tribe_logic::elsewhere_drops(g_elsewhere_anims_fix, is_guest() && own_world::elsewhere(), kind, up))
        return false;
    if (g_elsewhere_anims_dropped++ % 50 == 0)
        H->log(M, SK_INFO, "tribe: the host's news (kind %u%s) not applied: this guest plays another world (BUG-1495, %u)", kind,
               up ? ", up" : "", g_elsewhere_anims_dropped);
    return true;
}

// 0.7.17 WP-B1 (audit TR items, BUG-1522): one status line of their counters (tests read it)
static std::string audit_status();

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
        if (elsewhere_drop(kind, up)) // BUG-1495
            return;
        bool fix = kind == kGameOverKind ? g_gameover_wait_fix : g_host_pause_wait_fix;
        // C3 (BUG-1142): a 0.7.15 host's pause comes as MSG_HOST_BUSY (host_busy.cpp waits for it): kind 21 is the
        // 0.7.14 host's (its end still ends a wait it started)
        if (kind == kHostPauseKind && up && host_busy::takes_tribe_pause())
            return;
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
    if (g_ok && (kind == 4 || kind == 5 || kind == 7) && elsewhere_drop(kind, true)) // BUG-1495
        return;
    if (kind == 6 && g_ok && is_guest() && game::mode_id() != modes::kTribe) { // BUG-1496: the stop comes back later
        theme_stop_outside(r);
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
            g_anim.hold_rx++;
            GEntry* it = g_guest.mirrors.find(id);
            if (!g_mirror_hold_fix || !it)
                continue;
            hold_ev(id, anim ? 'S' : 'E', anim, 0);
            if (!anim) { // the host's member put the item back into the grip: so does a mirror that took it for it
                GMember& g = it->data;
                g.hold_anim = 0;
                g.hold_end_at = now;
                if (g.hold_bound && mirror_ok(*it) && has_body(it->ref.p))
                    hold_modifier(it->ref.p, true);
                g.hold_bound = false;
                continue;
            }
            if (now - it->data.hold_end_at < 0.4)
                continue; // (an unreliable start sent before the end, arriving after it)
            it->data.hold_anim = anim;
            it->data.hold_at = now;
            it->data.hold_item = item;
            hold_try(*it, now);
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
            g_anim.tracks_rx++;
            GEntry* it = g_guest.mirrors.find(id);
            if (!it || !mirror_ok(*it) || !std::isfinite(t) || t < 0 || !std::isfinite(a0) ||
                game::is_dead(it->ref.p))
                continue;
            uint8_t* tr = nullptr;
            playing_tracks(it->ref.p, [&](uint8_t* x, bool) {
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
                g_anim.tracks_set++;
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
            g_anim.phase_rx++;
            GEntry* it = g_guest.mirrors.find(id);
            if (!g_mirror_phase_fix || !it || !mirror_ok(*it) || !std::isfinite(t) || t < 0 ||
                !std::isfinite(a0))
                continue;
            uint8_t* tr = main_track(it->ref.p);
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
                g_anim.phase_unlooped++;
            }
            double& tm = *(double*)(tr + 0xA8), want = t + d;
            // (BUG-1069: any difference with kind 15: the chief's looping staff gesture ran 30 s+ on the host)
            if (std::fabs(tm - want) > 0.1 && (kind == 15 || std::fabs(tm - want) < 5.0)) {
                g_phase_last_off = tm - want;
                tm = want;
                g_anim.phase_set++;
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
            GEntry* it = g_guest.mirrors.find(id);
            if (!g_mirror_idle_fix || !it || !mirror_ok(*it) || game::is_dead(it->ref.p))
                continue;
            GMember& g = it->data;
            uint32_t cur = 0;
            if (now - g.anim_fix_at < 2.0 || now - g.anim_rx_at < 1.5 || !game::drawn_state(it->ref.p, nullptr, &cur) || cur == anim)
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
                    uint8_t* ac = has_body(it->ref.p) ? F<uint8_t*>(it->ref.p, 0xB54) : nullptr;
                    if (ac)
                        thiscall<void>(a_ClearPending, ac);
                    g_anim.stale_cut++;
                }
                game::idle_refresh(it->ref.p, true);
                g_anim.idle_refreshed++;
            } else if (game::play_behaviour_anim(it->ref.p, anim, 0, 1, -1)) {
                g.relayed_anim = anim;
                g_anim.idle_played++;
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
            g_anim.air_rx++;
            GEntry* it = g_guest.mirrors.find(id);
            if (it && std::isfinite(agl)) {
                it->data.air_agl = agl;
                it->data.air_at = now;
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
        g_anim.anim_relay_rx++;
        GEntry* it = g_guest.mirrors.find(id);
        void* c = !it ? nullptr : it->ref.p;
        if (!c || !mirror_ok(*it) || game::is_dead(c)) // (BUG-0955)
            continue;
        GMember& g = it->data;
        if (kind == 3) { // BUG-1855: lower throttle on anim_id change from 1.5-2.0 s to 0.25 s
            uint32_t cur = 0;
            bool anim_changed = (anim != g.relayed_anim);
            double fix_gap = anim_changed ? 0.25 : 2.0;
            double rx_gap = anim_changed ? 0.25 : 1.5;
            if (now - g.anim_fix_at < fix_gap || now - g.anim_rx_at < rx_gap || !game::drawn_state(c, nullptr, &cur) ||
                cur == anim)
                continue;
            g.anim_fix_at = now;
            if (game::play_behaviour_anim(c, anim, 0, 1, -1)) {
                g_anim.anim_snap_played++;
                g.relayed_anim = anim; // (BUG-0936)
                hold_try(*it, now);      // (BUG-0914)
            }
            continue;
        }
        g.anim_rx_at = now;
        const bool combat_start = tribe_logic::is_combat_anim_start(how, anim); // BUG-1855
        if (!combat_start && g_hold_anim_fix && now - g.hold_play_at < 0.5 && g.relayed_anim == anim) {
            uint32_t cur = 0;
            if (game::drawn_state(c, nullptr, &cur) && cur == anim) {
                // BUG-0968: hold_try started it for the host's hold just now (the start and the relay came together);
                // started again, the hold bound to the first start ended and the item never came back (lab trace:
                // P, T, R at one moment, then no hold for the host's 2.7 s)
                hold_ev(id, 'D', anim, cur);
                continue;
            }
        }
        if (!combat_start && g_hold_restart_fix && g_mirror_hold_fix && g.hold_bound && g.hold_anim_bound == anim &&
            now - g.hold_at < 0.5) {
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
            g_anim.anim_relay_played++;
            g.relayed_anim = anim; // (BUG-0936)
            hold_try(*it, now);      // (BUG-0914: the hold came before the animation)
        } else
            g_anim.anim_relay_failed++;
    }
}

std::unordered_map<void*, TestVel> g_test_vel;
void test_vel_tick(double now)
{
    for (auto it = g_test_vel.begin(); it != g_test_vel.end();) {
        if (now > it->second.until || !game::alive(it->second.ref)) {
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
bool g_guest_baby_fix = true;
COOP_FIX("tribe.guest_baby", "BUG-0671", g_guest_baby_fix, "tribe: a tribe member the guest buys at its hut is born in the host's game and is the guest's");
// BUG-1345: the host makes a guest's baby itself when its own game made none for the guest's ask within kBabyPair s (no
// relayed hut effect, or its message never came: baby_tick). That call named no owner, so tribe.birth_species (BUG-1299)
// gave it the tribe's species and baby_give named the guest only afterwards; tribe.kid_species (BUG-1313) never changes
// a kid, so the guest's kid wore the tribe's species on the host until it grew up while the guest's mirror of it was
// born in the guest's (lab 20261120-041304 tribe_kid_species: first seen 9.1 s after the click, 5.2 s + 4 s). On: the
// asking guest is the owner at the birth. Off: as before.
static bool g_ask_baby_species_fix = true;
COOP_FIX("tribe.ask_baby_species", "BUG-1345", g_ask_baby_species_fix,
         "tribe: a member a guest buys that the host's game makes for its ask is born in that guest's own species");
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
uint32_t g_babies_sent, g_babies_made, g_babies_paired, g_babies_local;
uintptr_t g_baby_from; // the last caller (tests: which path made it)
static bool baby_near(const net::Vec3& a, const net::Vec3& b)
{
    float dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
    return dx * dx + dy * dy + dz * dz < kBabyNear * kBabyNear;
}
void member_claim(void* c, uint8_t owner, uint8_t flag);
static void bonus_food(int n);
static std::unordered_map<uint8_t, double> g_baby_quota_refund_at; // GD-56: deduplicate 10-food refund per refused click

static bool together_baby_quota_allows(uint8_t buyer, double now)
{
    if (!is_host() || !active() || tribe_rivals::active() || !C.sess)
        return true;
    void* pt = player_tribe();
    if (!pt)
        return true;
    std::vector<uint8_t> players;
    for (const auto& pl : C.sess->players())
        players.push_back(pl.id);
    if (players.size() <= 1)
        return true;
    int pop_cap = a_MaxPop ? thiscall<int>(a_MaxPop, pt) : 6;
    if (pop_cap <= 0)
        pop_cap = 6;
    std::map<uint8_t, int> owned;
    int total_live = 0;
    for (void* c : members(pt)) {
        if (!c || game::is_dead(c))
            continue;
        total_live++;
        uint8_t o = owner_of(c);
        if (o < tribe_logic::kNobody)
            owned[o]++;
    }
    if (tribe_logic::allow_together_baby_quota(buyer, owned, players, total_live, pop_cap))
        return true;
    double last = g_baby_quota_refund_at.count(buyer) ? g_baby_quota_refund_at[buyer] : -1e9;
    if (now - last > 4.0) {
        g_baby_quota_refund_at[buyer] = now;
        bonus_food(10);
        if (C.notice)
            C.notice(C.sess->name_of(buyer) + ": " +
                     i18n::tr("population slot reserved for a teammate (min quota reached)",
                              "место в племени зарезервировано для союзника (достигнута квота)"));
    }
    return false;
}

static void baby_give(void* c, uint8_t from)
{
    if (HEntry* it = hm_of(c))
        it->data.owner = from;
    else
        g_host.born_for[c] = from;
    member_claim(c, from, 1); // E1 (BUG-1154): the buyer's
}
// host: the new members of the player tribe that one call of the game's function made
// (owner: the buyer when known before the call: BUG-1299, the baby is born in its line species)
static std::vector<void*> baby_call(void* stage, const net::Vec3& p, uint8_t owner = 0xFF)
{
    std::vector<void*> out;
    void* pt = player_tribe();
    auto before = pt ? members(pt) : std::vector<void*>{};
    ScopedBirth birth(pt, owner); // BUG-1719: RAII + lend-ledger guard around o_BabyBorn
    o_BabyBorn(stage, p.x, p.y, p.z);
    if (pt)
        for (void* c : members(pt))
            if (std::find(before.begin(), before.end(), c) == before.end())
                out.push_back(c);
    birth.finish(out);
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
bool g_baby_pair_fix = true;
COOP_FIX("tribe.baby_pair", "BUG-0824", g_baby_pair_fix, "tribe: a member a player buys at the hut is that player's, the host's own purchase too; a guest asks only for its own");
static constexpr uint32_t kHutBuyFx = 0xDB6F2233u; // the effect a click on the own hut starts (lab 20261112-084158)
static constexpr double kBuyKeep = 12.0;           // the baby comes 5.2 s after the effect
static constexpr float kBuyNear = 25.0f;           // the baby is born ~10 m from the effect's place
std::vector<Buy> g_buys; // the purchases (hut effects) of this world whose baby did not come yet, oldest first
uint32_t g_buys_seen, g_buys_own, g_buys_other, g_buys_none;
static void on_world_effect_start(uint8_t from, uint32_t id, void* fx, const net::Vec3& pos)
{
    if (id != kHutBuyFx || !g_ok || game::mode_id() != modes::kTribe)
        return;
    if (tribe_rivals::active() && C.sess && from != C.sess->my_id())
        return; // RTS-02: never track a foreign relayed hut buy effect in Tribe Rivals
    double now = H->time_seconds();
    g_buys.erase(std::remove_if(g_buys.begin(), g_buys.end(), [&](const Buy& b) { return now - b.t > kBuyKeep; }), g_buys.end());
    for (auto& b : g_buys)
        if (b.fx == fx && now - b.t < 1.0) // the same effect reported by a second creator hook (lab 20261112-084503)
            return;
    if (g_buys.size() >= 16)
        g_buys.erase(g_buys.begin());
    g_buys.push_back({from, pos, now, fx});
    g_buys_seen++;
    if (is_guest() && tribe_rivals::active() && C.sess && from == C.sess->my_id())
        tribe_rivals::note_local_baby_click();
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
static bool g_outfitter_baby_fix = true;
COOP_FIX("tribe.outfitter_baby", "BUG-1580", g_outfitter_baby_fix,
         "tribe: block stage re-entry (Outfitter return) TribeStage_BabyBorn calls from spawning extra babies on Host or Guest");
static uint32_t g_outfitter_babies_blocked = 0;

std::string g_baby_last; // tests: how the last baby went
static void SK_THISCALL h_BabyBorn(void* stage, float x, float y, float z)
{
    g_baby_from = (uintptr_t)__builtin_return_address(0);
    static uintptr_t a_msg_ret = H->sym("SporeCoop::TribeStage_BabyBornMsg_Ret");
    const bool from_hut_msg = !a_msg_ret || g_baby_from == a_msg_ret;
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
    // BUG-1580: TribeStage_Enter (0xCD7B21) calls TribeStage_BabyBorn when stage+0x3A3 == 0 (e.g. returning from
    // Tribal Outfitter). Never allow non-hut-buy calls to send CMD_BABY on Guest or duplicate babies on Host/Guest.
    if (on) {
        void* pt = player_tribe();
        bool has_members = pt && !members(pt).empty();
        if (!tribe_logic::allow_baby_born_call(g_outfitter_baby_fix, is_guest(), from_hut_msg, has_members,
                                               tribe_rivals::active())) {
            if (skg::readable(stage, 0x3A4))
                F<uint8_t>(stage, 0x3A3) = 1;
            g_outfitter_babies_blocked++;
            H->log(M, SK_INFO,
                   "tribe: blocked non-hut-buy BabyBorn from %p (Outfitter/stage re-entry, count=%u, BUG-1580)",
                   (void*)g_baby_from, g_outfitter_babies_blocked);
            return;
        }
    }
    if (on && is_guest() && (!g_guest.mirrors.empty() || tribe_rivals::wipe_recovery_active())) {
        if (bought && buyer != C.sess->my_id()) { // BUG-0824: another player's purchase: the host makes it
            g_buys_other++;
            return;
        }
        if (skg::readable(stage, 0x3A4))
            F<uint8_t>(stage, 0x3A3) = 1; // BUG-1571 / BUG-1573: keep Add Baby enabled when guest skips local o_BabyBorn
        if (tribe_rivals::active() && !tribe_rivals::can_local_buy_baby()) {
            tribe_rivals::note_local_baby_born();
            H->log(M, SK_INFO, "tribe: guest skipped CMD_BABY at pop cap or insufficient food (BUG-1580)");
            return;
        }
        if (local_play()) {
            // Host is temporarily away (e.g. in an editor): queue the baby on Host so it persists on Host return
            // AND run o_BabyBorn locally so Guest can use the baby immediately while Host is away.
            if (tribe_rivals::active()) {
                tribe_rivals::request_away_baby_buy();
            } else {
                net::Writer w;
                w.u8(CMD_BABY); w.u8(0); w.u32(0);
                write_target(w, Target{});
                w.f32(x); w.f32(y); w.f32(z);
                C.sess->send_reliable_to(0, net::MSG_TRIBE_CMD, w);
                g_babies_sent++;
                g_cmds_sent++;
            }
            g_babies_local++;
            o_BabyBorn(stage, x, y, z);
            return;
        }
        if (tribe_rivals::active())
            tribe_rivals::note_local_baby_born();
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
        if (!tribe_rivals::active() && !together_baby_quota_allows(buyer, now)) // GD-56
            return;
        for (void* c : baby_call(stage, p, buyer))
            baby_give(c, buyer);
        g_buys_own++;
        return;
    }
    if (bought) { // BUG-0824: the relayed effect of guest `buyer`: its member; its ask (before or after) pairs with it
        if (tribe_rivals::active())
            return; // RTS-02: guest babies in Tribe Rivals come strictly via CMD_BABY -> tribe_rivals::handle_guest_baby
        if (!together_baby_quota_allows(buyer, now)) { // GD-56
            g_baby_asks.erase(
                std::remove_if(g_baby_asks.begin(), g_baby_asks.end(), [&](const BabyAsk& k) { return k.from == buyer; }),
                g_baby_asks.end());
            return;
        }
        g_buys_other++;
        for (void* c : baby_call(stage, p, buyer)) {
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
    auto asked = std::find_if(g_baby_asks.begin(), g_baby_asks.end(), [&](const BabyAsk& k) { return baby_near(k.pos, p); });
    if (!tribe_rivals::active() && asked != g_baby_asks.end() && !together_baby_quota_allows(asked->from, now)) { // GD-56
        g_baby_asks.erase(asked);
        return;
    }
    for (void* c : baby_call(stage, p, asked != g_baby_asks.end() ? asked->from : (uint8_t)0xFF)) {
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
void baby_on_host(uint8_t from, const net::Vec3& pos)
{
    if (tribe_rivals::handle_guest_baby(from, pos.x, pos.y, pos.z)) // WP-R4 (BUG-1548)
        return;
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
    if (!tribe_rivals::active() && !together_baby_quota_allows(from, H ? H->time_seconds() : 0.0)) // GD-56
        return;
    g_baby_asks.push_back({from, pos, H->time_seconds()});
}
void baby_tick(double now)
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
        if (!tribe_rivals::active() && !together_baby_quota_allows(k.from, now)) // GD-56
            continue;
        // none came: the host's game makes it (null at the cap: none). BUG-1345: born for the guest that asked (its line
        // species, tribe.birth_species), not named its owner only afterwards
        for (void* c : baby_call(stage, k.pos, g_ask_baby_species_fix ? k.from : (uint8_t)0xFF)) {
            baby_give(c, k.from);
            g_babies_made++;
        }
    }
}
static void baby_forget()
{
    g_buys.clear(); // BUG-0824
    g_host.born_for.clear();
    g_baby_asks.clear();
    g_baby_made.clear();
    g_baby_quota_refund_at.clear();
}

void conquer_on_host(uint8_t from, const net::Vec3& p); // BUG-0879 (below)

// BUG-0495: the objects the mod makes on a guest (the members it spawns as mirrors of the host's, and the
// NPC tribes it makes for the host's with SpawnNpcTribe, BUG-0381) are the host's world, not the guest's:
// they never go into the guest's saves (CLAUDE.md 2). A savestrip filter writes a null reference for them,
// and while the save is written they leave the lists that hold them (a tribe's member vector +0x340 and
// selectable vector +0x354, citizen+0xC0) so no null is read back there on load (BUG-0470's rule). A made
// tribe goes out with its hut (+0x368), its tools (+0x36C, +0x380) and its food mat. Members of the guest's
// own game bound as mirrors stay (they came with the loaded world).
constexpr uint32_t kCitizenNoun = 0x18EB4B7, kHutNoun = 0x1E4DAAE, kToolNoun = 0x18C8F0C, kFoodMatNoun = 0x629BAFE;
std::unordered_map<void*, game::LiveRef> g_ours_c, g_ours_t; // spawned mirrors / made tribes -> LiveRef (BUG-1995)
static std::unordered_set<void*> g_strip_now;                  // this save's objects of ours
static uint32_t g_save_stripped, g_save_saves;
void note_ours(std::unordered_map<void*, game::LiveRef>& m, void* o, uint32_t noun)
{
    if (m.size() > 512) // (old worlds' pointers)
        for (auto it = m.begin(); it != m.end();)
            it = game::alive(it->second) ? std::next(it) : m.erase(it);
    m[o] = game::LiveRef{o, game::object_serial(o), noun};
}
bool ours_in(const std::unordered_map<void*, game::LiveRef>& m, void* o)
{
    auto it = m.find(o);
    return it != m.end() && game::alive(it->second);
}
struct TookT {
    void* t;
    uintptr_t off;
    void* p;
    void* c;         // the citizen (p is c + 0xC0 in the selectable vector)
    uint32_t serial; // its cGameData serial when it was taken out
};
static std::vector<TookT> g_took_t;
// BUG-1522 (CIV-1's bug, BUG-1416, in Tribe): save_start runs inside the save's first write, save_end only on the next
// frame's savestrip::tick, after that frame's network receive. A host state in between that no longer names a mirror
// called remove_member: the mirror was out of every member vector, so tribe_holding found no tribe and the mirror was
// only forgotten (BUG-0844's refusal; with tribe.member_lifetime off RemoveMember(c, destroy) freed it), and save_end
// put it back: an orphan member nobody mirrors (or a freed pointer in the member and selectable vectors). Now a member
// the host removes during the window goes back first and is then removed the usual way (took_return), and save_end puts
// back only a member still listed as the same object, of a tribe still listed, not in the vector already
// (tribe_logic::took_goes_back). World change and session end clear the list. `coop.fix tribe.save_took_listed off`
// (unsafe): every taken entry back, a removal in the window refused (0.7.16.1).
static bool g_took_listed_fix = true;
COOP_FIX_UNSAFE("tribe.save_took_listed", "BUG-1522", g_took_listed_fix,
                "tribe: a guest's save puts back only the members the game still has (one the host removed during the save goes)");
static bool g_debug_save_kill; // tests (coop.tribe savekill): the next save_end first removes a taken mirror, as a host state
static uint32_t g_took_back, g_took_gone, g_took_returned, g_took_cleared, g_took_killed;
static bool in_vector(void* t, uintptr_t off, void* p)
{
    void** b = F<void**>(t, off);
    void** e = F<void**>(t, off + 4);
    for (void** it = b; it && it < e && e - b < 1024; ++it)
        if (*it == p)
            return true;
    return false;
}
static void took_put(const TookT& t)
{
    void**& e = F<void**>(t.t, t.off + 4);
    if (e < F<void**>(t.t, t.off + 8))
        *e++ = t.p;
}
// a member the host removes while a save has it out of its tribe's vectors: back first (true: it was taken)
bool took_return(void* c)
{
    if (!g_took_listed_fix || g_took_t.empty())
        return false;
    bool any = false;
    for (auto it = g_took_t.begin(); it != g_took_t.end();)
        if (it->c == c) {
            if (game::listed(c, kCitizenNoun) && game::object_serial(c) == it->serial && !in_vector(it->t, it->off, it->p))
                took_put(*it);
            it = g_took_t.erase(it);
            any = true;
        } else
            ++it;
    if (any) {
        g_took_returned++;
        H->log(M, SK_INFO, "tribe: member %p removed while a save has it out of its tribe: back first, then removed (BUG-1522)", c);
    }
    return any;
}
static void took_clear()
{
    if (!g_took_listed_fix || g_took_t.empty())
        return;
    g_took_cleared += (uint32_t)g_took_t.size();
    g_took_t.clear();
}
void took_debug_kill(bool on) { g_debug_save_kill = on; }
std::string took_status()
{
    char b[200];
    snprintf(b, sizeof b, "save_took: fix=%d taken=%u back=%u gone=%u returned=%u cleared=%u killed=%u armed=%d\n",
             (int)g_took_listed_fix, (unsigned)g_took_t.size(), g_took_back, g_took_gone, g_took_returned, g_took_cleared,
             g_took_killed, (int)g_debug_save_kill);
    return b;
}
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
// BUG-1935: the spatial scale is serialized. A shared world can bind a
// different citizen as chief, leaving the old bonus on an ordinary adult.
static bool g_chief_save_fix = true;
COOP_FIX("tribe.chief_save", "BUG-1935", g_chief_save_fix, "tribe: keep co-op chief size bonuses out of saves");
struct SavedChief {
    game::LiveRef ref;
    float scale;
};
static std::vector<SavedChief> g_saved_chiefs;
// BUG-1988: Strip g_epic in-place during SaveGame (Ctrl+S quicksave, Pause->Save, autosave, world-share, Outfitter)
// via savestrip compaction instead of destroying the live co-op epic in before_save().
struct SavedEpic {
    game::LiveRef herd{};
    game::LiveRef epic{};
    uint8_t prev_enabled = 0;
    bool valid = false;
};
static SavedEpic g_saved_epic;
static bool epic_save_strip_start();
static void epic_save_strip_end();

static void save_start()
{
    g_strip_now.clear();
    g_saved_chiefs.clear();
    g_saved_epic = {};
    if (g_chief_save_fix && !g_chief_scale.empty() && game::mode_id() == modes::kTribe) {
        for (const auto& [c, state] : g_chief_scale) {
            game::LiveRef ref{c, state.serial, kMemberNoun};
            if (!game::alive(ref))
                continue;
            const float scale = game::scale(c);
            if (!std::isfinite(scale) || scale <= 0.f || !std::isfinite(state.base))
                continue;
            g_saved_chiefs.push_back({ref, scale});
            vcall<void>((uint8_t*)c + 0xC0, 0x40 / 4, state.base);
        }
    }
    if (is_host() && game::mode_id() == modes::kTribe)
        (void)epic_save_strip_start(); // BUG-1988: strip live co-op epic from .spo in-place without destroying it
    if (!is_guest() || game::mode_id() != modes::kTribe)
        return;
    // BUG-1625: tribe::save_start runs before tribe_rivals::save_start restores perspective, so check the
    // real world player tribe rather than the guest's swapped g_my_tribe (otherwise g_my_tribe leaks half-stripped).
    void* world_pt = tribe_rivals::perspective_swapped() ? tribe_rivals::orig_player_tribe() : player_tribe();
    std::vector<void*> made;
    for (void* t : all_tribes()) {
        bool whole = t != world_pt && ours_in(g_ours_t, t);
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
                    g_took_t.push_back({t, off, *it, c, game::object_serial(c)});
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
    // BUG-1778 (TRIBE-18): Strip Guest visual trap proxies (0x061494BE) from saves.
    for (const auto& ref : g_guest_trap_proxies) {
        if (game::alive(ref))
            g_strip_now.insert(ref.p);
    }
    if (!g_strip_now.empty()) {
        g_save_saves++;
        H->log(M, SK_INFO, "tribe: %u objects of ours (%u made tribes) leave this save (tribe.save_strip)",
               (unsigned)g_strip_now.size(), (unsigned)made.size());
    }
}
static void save_end()
{
    epic_save_strip_end(); // BUG-1988: restore live co-op epic back into its quiet herd immediately after o_SaveGame
    // Never reapply a bonus after a load, demotion or address reuse.
    for (const auto& saved : g_saved_chiefs) {
        auto it = g_chief_scale.find(saved.ref.p);
        if (it != g_chief_scale.end() && it->second.serial == saved.ref.serial &&
            game::mode_id() == modes::kTribe && game::alive(saved.ref))
            vcall<void>((uint8_t*)saved.ref.p + 0xC0, 0x40 / 4, saved.scale);
    }
    g_saved_chiefs.clear();
    if (g_debug_save_kill && !g_took_t.empty()) { // tests: as if this frame's host state removed a taken mirror first
        g_debug_save_kill = false;
        for (auto& t : g_took_t) {
            uint16_t id;
            if (t.off != kMembersOff || !g_guest.mirrors.id_of(t.c, id))
                continue;
            H->log(M, SK_INFO, "tribe: savekill: the taken mirror #%u %p removed before the save's end (tests, BUG-1522)", id, t.c);
            g_test_gone.insert(id); // (the host's states skip it from now on: no new mirror binds the member again)
            g_guest.mirrors.detach(id);
            remove_member(t.c); // (as guest_state's sweep: may change g_took_t)
            g_took_killed++;
            break;
        }
    }
    std::vector<void*> tribes;
    if (g_took_listed_fix && !g_took_t.empty() && game::mode_id() == modes::kTribe)
        tribes = all_tribes();
    for (auto& t : g_took_t) { // back at the end of the list (the capacity is the one they left)
        if (g_took_listed_fix) {
            bool tribe_here = std::find(tribes.begin(), tribes.end(), t.t) != tribes.end();
            bool listed = tribe_here && game::listed(t.c, kCitizenNoun);
            if (!tribe_logic::took_goes_back(true, tribe_here, listed, listed && game::object_serial(t.c) == t.serial,
                                             listed && in_vector(t.t, t.off, t.p))) {
                g_took_gone++;
                H->log(M, SK_INFO, "tribe: a member %p taken out for the save is gone or back already: not put back (BUG-1522)", t.c);
                continue;
            }
            took_put(t);
            g_took_back++;
            continue;
        }
        void**& e = F<void**>(t.t, t.off + 4);
        if (game::object_alive(t.t) && e < F<void**>(t.t, t.off + 8))
            *e++ = t.p;
    }
    g_took_t.clear();
    g_strip_now.clear();
}
static bool save_filter(void* o, uint32_t noun)
{
    if (g_strip_now.empty() ||
        (noun != kCitizenNoun && noun != kTribeNoun && noun != kHutNoun && noun != kToolNoun &&
         noun != kFoodMatNoun && noun != 0x061494BEu && noun != 0x18EB45Eu) ||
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
uint32_t g_markers_used;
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

// BUG-0381: a guest makes each host NPC tribe that has no tribe of this game
// within the mapping's 40 m (guest_state). `p`: the tribe table after the trailer (tag, count,
// count x kTribeInfo). One try per host tribe every 5 s (an unknown species is asked for first).
static std::map<std::pair<int, int>, double> g_npc_tribe_tried; // host tribe position (2 m grid) -> last try
// BUG-1375: a try that found the species missing (asked from the host) waited the full 5 s, though the host's answer
// comes within a round trip: the guest's copy of a new village came 5 s late (campaign_civ_jump: the sync-check's two
// checks 3 s apart saw its five members missing). On: such a try is made again 0.5 s later (want_species asks once per
// 30 s: no flood). Off: 5 s (0.7.15).
static bool g_species_retry_fix = true;
COOP_FIX("tribe.copy_species_retry", "BUG-1375", g_species_retry_fix,
         "tribe: a guest makes its copy of the host's new village right after the host sent the village's species");
constexpr double kNpcTribeRetry = 5.0, kNpcTribeSpeciesRetry = 0.5;
uint32_t g_species_miss_test; // tests (`coop.tribe species_miss <n>`): the next n tries read their species as missing
static std::map<std::pair<int, int>, void*> g_npc_tribe_made;   // ... -> the tribe made for it here
void make_npc_tribes(const uint8_t* p, size_t len, const std::vector<std::pair<net::Vec3, bool>>& htribes,
                            const std::vector<void*>& locals)
{
    uint32_t tag;
    memcpy(&tag, p, 4);
    if (!a_SpawnNpcTribe || tag != kTribeInfoTag || p[4] != htribes.size() || len < 5)
        return;
    double now = H->time_seconds();
    for (size_t i = 0; i < htribes.size() && i < g_guest.local_tribe_of.size(); i++) {
        if (htribes[i].second || g_guest.local_tribe_of[i])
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
                g_guest.local_tribe_of[i] = made->second;
                continue;
            }
            g_npc_tribe_made.erase(made); // gone (a raid, a load): may be made again
        }
        if (g_npc_tribes_made >= 64)
            continue; // a bound against a loop of tribes made and lost
        auto tried = g_npc_tribe_tried.find(cell);
        if (tried != g_npc_tribe_tried.end() && now - tried->second < kNpcTribeRetry)
            continue;
        g_npc_tribe_tried[cell] = now;
        creations::Key lk = creations::local_species({k.instance, k.type, k.group});
        void* species = game::species_by_key({lk.instance, lk.type, lk.group});
        if (species && g_species_miss_test) { // tests: as if this game lacked it (its answer is here at once)
            g_species_miss_test--;
            species = nullptr;
            H->log(M, SK_INFO, "tribe: the species %08X of the host's NPC tribe %u reads as missing (test)", k.instance, (unsigned)i);
        }
        if (!species) { // a species of the host's world this game lacks: the host sends it
            creations::want_species({k.instance, k.type, k.group});
            g_npc_tribes_failed++;
            if (g_species_retry_fix) // BUG-1375: again as soon as the answer can be here
                g_npc_tribe_tried[cell] = now - kNpcTribeRetry + kNpcTribeSpeciesRetry;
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
        g_guest.local_tribe_of[i] = t;
        note_ours(g_ours_t, t, kTribeNoun); // BUG-0495
        g_npc_tribe_made[cell] = t;
        use_marker_at(hp); // BUG-0741
        net::Vec3 lp = tribe_pos(t);
        H->log(M, SK_INFO,
               "tribe: the host's NPC tribe %u at (%.0f %.0f %.0f) is not in this game: made it (species %08X, archetype %d) "
               "(%.1f m from host)",
               (unsigned)i, hp.x, hp.y, hp.z, k.instance, arch == 0xFF ? -1 : (int)arch, net::dist(lp, hp));
    }
    if (g_npc_tribe_tried.size() > 256)
        g_npc_tribe_tried.clear();
    if (g_npc_tribe_made.size() > 64)
        g_npc_tribe_made.clear();
}

// BUG-0483: a whole village (tribe, hut, tools, food mat, members) stood in a guest's game only (the
// detector's Tribe:guest_only:tribe and the rest, after the live Creature -> Tribe change of campaign_ct).
// Two ways a guest's game keeps a tribe the host's has not:
// * the guest's own cNpcTribeController forms one (its vt 0x24, 0xCC6440: the nearest spawn marker, the
//   next species of its list, SpawnNpcTribe; docs/re/tribe.md#tribe-npc-forming): the host forms its own at
//   its own time and place and the guests make each of the host's (BUG-0381), so a guest's own
//   forming only adds a village nobody else has. On a guest in a session it does not run.
// * the host's game no longer has the tribe the guest's was mapped to (a tribe gone on the host, or one the
//   guest's game had in its world and the host's not): its members were never touched (the end of a cycle
//   removes only the unknown members of mapped tribes). After 5 s unmapped in complete cycles they go too.
// `coop.fix tribe.guest_tribes off`: the guest's game forms and keeps its own tribes (0.7.4).
static bool g_guest_tribes_fix = true;
COOP_FIX("tribe.guest_tribes", "BUG-0483", g_guest_tribes_fix,
         "tribe: a guest's game forms no NPC tribe of its own, and empties tribes the host no longer has");
uint32_t g_forms_blocked, g_forms_run, g_unmapped_removed;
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
bool g_form_pace_fix = true;
COOP_FIX("tribe.form_pace", "BUG-0571", g_form_pace_fix,
         "tribe: new villages appear when the party's food reaches what one player's tribe needs alone, times the players");
uint32_t g_forms_paced;
static double g_pace_checked = -10;
static bool g_pace_hold;
std::string g_pace_last; // tests: the last decision
static bool pace_holds(double now)
{
    if (tribe_rivals::active()) // WP-R4 (BUG-1548): Tribe Rivals uses per-player food, not shared party food
        return false;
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
    size_t tribes = 0;
    game::for_each_object(
        [](void* o, uint32_t noun, void* u) {
            if (noun == kTribeNoun)
                ++*(size_t*)u;
            return true;
        },
        &tribes);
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
bool g_form_species_fix = true;
COOP_FIX("tribe.form_species", "BUG-1233", g_form_species_fix,
         "tribe: the NPC tribe controller forms no village once its list of species for new villages is used up (it "
         "read past the list and the game could crash)");
uint32_t g_forms_past;
std::string g_form_species_last;

bool form_species_state(void* ctrl, FormSpecies& s)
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
void form_species_recheck() { g_species_checked = -10; }

// BUG-1392 (lab 20261121-003202 tribe_form_species): the decision above is kept for a second, and the game's own update
// calls FormTribe one second (of game time: the timer 0x157E940 FormTribe sets to 1.0, counted down by the frames' dt)
// after the last call. A call that formed a village kept its "in the list" answer, made with one tribe fewer: when the
// next call came 0.998 s of our clock later, it took that answer and the game read past the list once (the host's fault
// at 0x406EFF, FormTribe+0x119, the same signature as BUG-1233). Now a call that reached the game's FormTribe drops the
// answer: the next call decides with the tribes it has (a held call does not reach it: the update's every-frame calls
// still use the second's answer). `coop.fix tribe.form_species_fresh off`: the answer kept for its second (0.7.14).
bool g_form_species_fresh_fix = true;
COOP_FIX("tribe.form_species_fresh", "BUG-1392", g_form_species_fresh_fix,
         "tribe: the check that stops the NPC tribe controller reading past its list of species is made again after each "
         "village it forms (the next call less than a second later could still read past it and the game could crash)");
uint32_t g_forms_fresh; // tests: answers dropped after a call that reached FormTribe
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
bool g_last_species_fix = true;
COOP_FIX("tribe.form_last_species", "BUG-1238", g_last_species_fix,
         "tribe: once the list of species for new villages is used up, the next village takes its last species (the "
         "stage's last villages never came and the goal bar could not be filled)");
uint32_t g_forms_last;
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

void* SK_THISCALL h_Form(void* self, int arg)
{
    if (g_guest_tribes_fix && is_guest() && game::mode_id() == modes::kTribe) {
        if (g_forms_blocked++ < 5)
            H->log(M, SK_INFO, "tribe: this game's NPC tribe controller would form a tribe: not on a guest (tribe.guest_tribes)");
        return nullptr;
    }
    if (species_holds(self, H->time_seconds())) {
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
    form_species_formed(); // BUG-1392: the tribes may have changed
    return r;
}
void* form_npc_tribe(void* ctrl, int arg)
{
    if (!ctrl || !o_Form || is_guest())
        return nullptr;
    // RTS-01: always drop cached species_holds, reuse form_last_species when species list is exhausted
    // (unblocks 4p Tribe Rivals on 4-species planets), and drop cache again after forming (prevents 0x406EFF OOB).
    form_species_recheck();
    FormSpecies s;
    if (g_form_species_fix && form_species_state(ctrl, s) && s.past) {
        if (g_last_species_fix && s.species > 0)
            return form_last_species(ctrl, arg, s.species, s.tribes);
        return nullptr;
    }
    g_forms_run++;
    void* r = o_Form(ctrl, arg);
    form_species_formed(); // BUG-1392
    return r;
}
void unmapped_tick(const std::vector<void*>& locals, void* pt, double now)
{
    if (!g_guest_tribes_fix)
        return;
    std::unordered_map<void*, double> keep;
    for (void* t : locals) {
        if (t == pt || std::find(g_guest.local_tribe_of.begin(), g_guest.local_tribe_of.end(), t) != g_guest.local_tribe_of.end())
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
            gm_forget(c);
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
    if (std::find(g_guest.local_tribe_of.begin(), g_guest.local_tribe_of.end(), t) != g_guest.local_tribe_of.end())
        return 0;
    if (game::cinematic_playing())
        return -1;
    for (auto it = g_npc_tribe_made.begin(); it != g_npc_tribe_made.end();) // made for a host tribe gone since
        it = it->second == t ? g_npc_tribe_made.erase(it) : std::next(it);
    for (void* c : members(t)) {
        gm_forget(c);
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
    // BUG-1677: In Tribe Rivals when owner < 0 (realign guest fallback), use a neutral attacker (nullptr) instead of
    // Guest's swapped player_tribe() so Guest 1 is never falsely credited with Host or Guest 2's NPC conquest.
    void* pt = tribe_rivals::active()
                   ? (owner >= 0 ? tribe_rivals::tribe_of_player((uint8_t)owner) : nullptr)
                   : player_tribe();
    void* att = nullptr;
    if (pt)
        for (void* c : members(pt))
            if (is_citizen(c) && !game::is_dead(c) &&
                (!att || tribe_rivals::active() || (owner >= 0 && owner_of(c) == owner))) {
                att = c;
                if (owner < 0 || tribe_rivals::active() || owner_of(c) == owner)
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
    bool riv = tribe_rivals::active();
    std::unordered_map<void*, uint8_t> seen;
    for (void* t : all_tribes()) {
        if (t == pt || (riv && tribe_rivals::is_player_owned_tribe(t)) || !skg::readable(t, 0x557))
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
            if (C.feed) {
                char b[256];
                snprintf(b, sizeof b,
                         i18n::tr("your conquest waits: %s (host) is away, it is made when the host is back"),
                         C.sess->name_of(0).c_str());
                C.feed(b);
            }
        }
        seen[t] = f;
    }
    g_conq_seen.swap(seen);
}

// BUG-0879: host, a guest's game conquered the NPC village at p while this game was away: its hut falls here
static void* village_near(const net::Vec3& p)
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
    return best;
}
// 1 conquered here, 0 refused, -1 not now (a cinematic plays) and `last` is false: not counted, tried again
static int conquer_now(uint8_t from, const net::Vec3& p, bool last)
{
    void* best = village_near(p);
    if (tribe_rivals::active() && best && tribe_rivals::is_player_owned_tribe(best)) {
        g_conquests_refused++;
        return 0; // never conquer a player-owned rival tribe via away conquest
    }
    void* hut = best && skg::readable(best, 0x36C) ? F<void*>(best, 0x368) : nullptr;
    int r = best && !F<uint8_t>(best, 0x556) ? fell_hut_by(hut, from) : 0;
    if (r < 0 && !last)
        return -1;
    if (r > 0) {
        g_conquests_done++;
        H->log(M, SK_INFO, "tribe: player %u conquered the village at (%.0f %.0f %.0f) while this game was away: conquered here (BUG-0879)",
               (unsigned)from, p.x, p.y, p.z);
    } else {
        g_conquests_refused++;
        H->log(M, SK_INFO, "tribe: player %u's conquest of the village at (%.0f %.0f %.0f) not made here: %s (BUG-0879)", (unsigned)from,
               p.x, p.y, p.z, !best ? "no village there" : F<uint8_t>(best, 0x556) ? "already conquered" : r < 0 ? "a cinematic plays" : "no standing hut");
    }
    return r;
}
// BUG-1492 (audit TR-5): the village a guest conquered while the host was away fell here without counting for the stage's
// goal: the goal bar counts a village when its cTribeToTribeMission ends, and only the host's own input or a guest's raid
// order (BUG-1068, tribe.guest_mission) makes that mission; the away raid ran in the guest's own game. Now the conquest
// first makes the village's mission (wsync::goal_target, SetTargetTribe outside the frame, as BUG-1068 does at the order)
// and the hut falls 0.5 s later, once the mission is there (its update ends it from the conquered flag: lab
// 20261113-072313-2). The audit's part 2 on the way: a fall refused for a playing cinematic is tried again every second
// for 30 s instead of being dropped (the held commands run all at once). `coop.fix tribe.away_goal off`: at once, no
// mission, a cinematic drops it (0.7.16.1).
static bool g_away_goal_fix = true;
COOP_FIX("tribe.away_goal", "BUG-1492", g_away_goal_fix,
         "tribe: a village a guest conquered while the host was away counts for the stage's goal when the host is back");
struct AwayConquest {
    uint8_t from;
    net::Vec3 p;
    double at, until;
};
static std::vector<AwayConquest> g_away_pending;
static uint32_t g_away_goals, g_away_retries;
void conquer_on_host(uint8_t from, const net::Vec3& p)
{
    bool riv = tribe_rivals::active();
    void* best = village_near(p);
    if (riv && (!best || tribe_rivals::is_player_owned_tribe(best))) {
        g_conquests_refused++;
        return; // in Tribe Rivals only NPC villages may be conquered on host return
    }
    if (!g_away_goal_fix) {
        conquer_now(from, p, true);
        return;
    }
    if (!riv && best && !F<uint8_t>(best, 0x556) && wsync::goal_target(best)) {
        g_away_goals++;
        H->log(M, SK_INFO, "tribe: the village at (%.0f %.0f %.0f) player %u conquered while this game was away gets its goal mission first (BUG-1492)",
               p.x, p.y, p.z, (unsigned)from);
    }
    double now = H->time_seconds();
    g_away_pending.push_back({from, p, now + (riv ? 0.1 : 0.5), now + 30.0});
}
// host, every tick in Tribe: the conquests whose mission had its time
static void away_goal_tick(double now)
{
    for (size_t i = 0; i < g_away_pending.size();) {
        AwayConquest& a = g_away_pending[i];
        if (now < a.at) {
            i++;
            continue;
        }
        if (conquer_now(a.from, a.p, now >= a.until) < 0) {
            g_away_retries++;
            a.at = now + 1.0;
            i++;
            continue;
        }
        g_away_pending.erase(g_away_pending.begin() + i);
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
static uintptr_t a_CitizenTD, a_HealTick, a_PatientOf, a_AddFood, a_FoodFx, a_CreateHerd,
    a_HerdEnable, a_CreatureCreate;
static std::unordered_map<void*, std::unordered_map<uint8_t, double>> g_pincer; // enemy tribe -> owner -> time
static std::unordered_map<void*, double> g_pincer_told;
std::unordered_map<uint8_t, void*> g_chief;                              // owner -> chief citizen
std::unordered_map<void*, ChiefScale> g_chief_scale; // BUG-1933: base size belongs to one citizen incarnation
static std::unordered_map<uint8_t, double> g_cons_unequip_notice_at; // GD-13: throttle unequip tool notice
// BUG-0422: the departed player's chief (a pointer into this game) and its pincer hits stayed under its id
PLAYER_STATE(
    "tribe",
    [](uint8_t id) {
        g_chief.erase(id);
        for (auto& [t, m] : g_pincer)
            m.erase(id);
        g_tool_owner_notice_at.erase(id);
        g_baby_quota_refund_at.erase(id);
        g_cons_unequip_notice_at.erase(id);
    },
    [](uint8_t id) -> size_t {
        size_t n = g_chief.count(id) + g_tool_owner_notice_at.count(id) + g_baby_quota_refund_at.count(id) +
                   g_cons_unequip_notice_at.count(id);
        for (auto& [t, m] : g_pincer)
            n += m.count(id);
        return n;
    });
static std::unordered_map<std::string, double> g_chief_saved;   // GD-31: owner stable key -> last rescue timestamp
static std::unordered_map<uint16_t, double> g_chief_invuln_until; // GD-31: rescued chief id -> 1.5s invuln expiry
static std::unordered_map<uint16_t, double> g_member_last_dmg;    // GD-31: member id -> last damage timestamp
static tribe_logic::HealerFoodLimiter g_healer_limiter;           // GD-11: anti-infinite-food healer guard
static std::unordered_map<void*, float> g_duet_prev_prog;         // GD-30: target tribe -> last observed social progress
static int g_host_cons_bypass_type = 0;                              // GD-13: avoid self-blocking Host click in h_BarStatus
static double g_host_cons_bypass_until = -1e9;

void note_healer_ff_damage(uint16_t victim_id, double now) { g_healer_limiter.note_ff_damage(victim_id, now); }
double member_last_damaged_at(uint16_t id)
{
    auto it = g_member_last_dmg.find(id);
    return it == g_member_last_dmg.end() ? -1e9 : it->second;
}
double chief_last_saved_at(uint8_t owner)
{
    auto it = g_chief_saved.find(stable_player_key(owner));
    return it == g_chief_saved.end() ? -1e9 : it->second;
}

// BUG-1052: the chief aura's rescue left the saved chief 30 % of +0x5D4 (combatant +0x2C, 1.0: BUG-0745), i.e. 0.3 hit
// points, so it fell at the next blow. Now 30 % of cCombatant::GetMaxHitPoints (game::max_health).
// `coop.fix tribe.rescue_max off`: the field +0x5D4 (0.7.13)
static bool g_fix_rescue_max = true;
COOP_FIX("tribe.rescue_max", "BUG-1052", g_fix_rescue_max, "tribe: a chief saved by a partner's member keeps 30 % of its real maximum health");
uint32_t g_pincer_hits, g_aura_hits, g_chief_rescues, g_duet_ticks, g_heals, g_epics, g_epic_kills;
void* g_epic;
static uint32_t g_epic_serial; // BUG-0951
static uint32_t g_epic_herd_serial; // BUG-1926: a herd address can be reused independently of its animal
void* g_epic_herd; // the herd g_epic lives in (ours: quieted when the epic is gone)
static std::unordered_set<uint8_t> g_epic_hitters;
static std::map<uint8_t, float> g_epic_player_dmg; // GD-34: player id -> real damage dealt to g_epic
static float g_epic_max_hp = 0.0f;
static float g_epic_last_hp = 0.0f;
static uint8_t g_epic_last_hitter = 0xFF;
static uint8_t g_epic_retired_hitter = 0x80; // BUG-1989: preserve departed player's credit without leaking to reused slot ID
PLAYER_STATE(
    "tribe.epic_dmg",
    [](uint8_t id) {
        if (auto it = g_epic_player_dmg.find(id); it != g_epic_player_dmg.end()) {
            uint8_t slot = g_epic_retired_hitter;
            g_epic_retired_hitter = (g_epic_retired_hitter >= 0xFC) ? 0x80 : (uint8_t)(g_epic_retired_hitter + 1);
            g_epic_player_dmg[slot] += it->second;
            g_epic_player_dmg.erase(it);
        }
        g_epic_hitters.erase(id);
        if (g_epic_last_hitter == id)
            g_epic_last_hitter = 0xFF;
    },
    [](uint8_t id) -> size_t { return g_epic_player_dmg.count(id) + g_epic_hitters.count(id); });
// BUG-0146: only the players' members count as hitters (an NPC tribe's member is owner 0xFE).
// BUG-0121: the epic's herd is reused and quieted, a live epic never goes into a save.
// BUG-1542: co-op epic skips domesticated pets and friendly/allied species and is explicitly hostile to the player tribe.
// `coop.tribe fix epic_players|epic_herd 0`: the old behaviour (tests).
bool g_fix_epic_players = true, g_fix_epic_herd = true, g_fix_epic_hostile = true;
COOP_FIX("tribe.epic_players", "BUG-0146", g_fix_epic_players, "tribe: only players' members count as epic hitters");
COOP_FIX("tribe.epic_herd", "BUG-0121", g_fix_epic_herd, "tribe: the epic's herd is reused and quieted, a live epic is not saved");
COOP_FIX("tribe.epic_hostile", "BUG-1542", g_fix_epic_hostile,
         "tribe: co-op epic skips domesticated pets and friendly species and is hostile to the player tribe");
static uintptr_t a_SpecRelMgrGet, a_SpecRelGet, a_SpecRelRecord, a_RelIs2or5, a_GetDomHerd, a_Domesticate;
using SpecRelGet_t = int(SK_THISCALL*)(void*, const void*, void*, void*);
static SpecRelGet_t o_SpecRelGet;
static int SK_THISCALL h_SpecRelGet(void* mgr, const void* key, void* a, void* b)
{
    skg::ReadRegionScope readable_scope(gamefixes::readable_cache_enabled()); // BUG-1821: cheap nested cache reuse
    if (g_fix_epic_hostile && g_epic && game::mode_id() == modes::kTribe && (a == g_epic || b == g_epic) &&
        epic_listed())
        return 5; // hostile: the co-op epic is always hostile to the player tribe (BUG-1542)
    int cr_rel = 0;
    if (creature_rivals::override_relationship(a, b, cr_rel))
        return cr_rel;
    return o_SpecRelGet(mgr, key, a, b);
}
static uint32_t g_epic_herd_reused;
uint32_t g_epic_saved_out;
static double g_epic_next, g_last_duet, g_duet_told;

uint16_t member_id(void* c)
{
    if (C.sess && C.sess->role() == net::Role::Host) {
        HEntry* it = hm_of(c);
        return it ? it->id : 0;
    }
    GEntry* it = gm_of(c);
    return it ? it->id : 0;
}

uint16_t id_of(void* c) { return member_id(c); }
void* member_of(uint16_t id) // host (tests): the member of this id, listed now
{
    void* c = hm_obj(id);
    return c && game::listed(c) ? c : nullptr;
}
void* mirror_of(uint16_t id) { return member_mirror(id); } // (BUG-0955)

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

static bool current_chief_ref(void* c)
{
    auto it = g_chief_scale.find(c);
    return it != g_chief_scale.end() && game::alive({c, it->second.serial, kMemberNoun});
}

bool is_chief(void* c)
{
    for (auto& [o, ch] : g_chief)
        if (ch == c)
            return !g_fix_chiefs || current_chief_ref(c);
    return false;
}

// health as the host has it: guests keep the last snapshot value (a mirror is never set to 0, so a
// knocked-out member would still look alive there and the machines would pick different chiefs)
static float host_health(void* c)
{
    if (C.sess && C.sess->role() == net::Role::Host)
        return game::health(c);
    GEntry* g = gm_of(c);
    return g ? g->data.hp : game::health(c);
}

// A former chief gets its own size back (spatial vt 0x40 SetScale). BUG-0081: it is called only
// for a citizen that is still a member of the player tribe in the game's own list; before, the only
// check was object_alive, which reads the citizen's own memory and cannot tell a freed one (a guest
// mirror removed by guest_state, a load): the call went through a vtable read from freed memory.
// keep: the chiefs that stay (nullptr: none, the session ends). `coop.tribe fix chiefs 0`: the old check.
bool g_fix_chiefs = true;
COOP_FIX_UNSAFE("tribe.chiefs", "BUG-0081", g_fix_chiefs, "tribe: chiefs checked against the player tribe's own list, not freed memory");
static uint32_t g_chief_restores, g_chief_gone, g_chief_bad_calls;
// BUG-1554: In Tribe Rivals, every player owns a separate cTribe; walk all player-owned tribes for chiefs & tags.
static std::vector<void*> owned_tribes()
{
    std::vector<void*> out;
    if (tribe_rivals::active()) {
        for (void* t : all_tribes())
            if (tribe_rivals::is_player_owned_tribe(t))
                out.push_back(t);
    }
    if (out.empty()) {
        if (void* pt = player_tribe())
            out.push_back(pt);
    }
    return out;
}

static void restore_chief_scales(const std::unordered_map<uint8_t, void*>* keep)
{
    std::unordered_set<void*> mem;
    if (g_ok && game::mode_id() == modes::kTribe) {
        auto add_members = [&](void* t) {
            if (!t || !skg::readable(t, kMembersOff + 8))
                return;
            void** b = F<void**>(t, kMembersOff);
            void** e = F<void**>(t, kMembersOff + 4);
            if (!b || !e || e <= b || e - b > 256 || !skg::readable(b, (size_t)(e - b) * sizeof(void*)))
                return;
            for (void** it = b; it < e && mem.size() < 512; ++it)
                if (*it)
                    mem.insert(*it);
        };
        for (void* t : all_tribes())
            add_members(t);
    }
    for (auto it = g_chief_scale.begin(); it != g_chief_scale.end();) {
        bool still = false;
        if (keep)
            for (auto& [o, c] : *keep)
                if (c == it->first)
                    still = true;
        // BUG-1933: The address may already belong to a new citizen, even a new chief.
        // Discard its predecessor's base before deciding which chiefs to keep.
        bool member = mem.count(it->first) && game::alive({it->first, it->second.serial, kMemberNoun});
        if (still && (!g_fix_chiefs || member)) {
            ++it;
            continue;
        }
        if (g_fix_chiefs ? member : game::object_alive(it->first)) {
            if (!member)
                g_chief_bad_calls++; // the old check let a call into a non-member through (test)
            vcall<void>((uint8_t*)it->first + 0xC0, 0x40 / 4, it->second.base);
            g_chief_restores++;
        } else
            g_chief_gone++; // gone from the tribe: nothing to restore
        it = g_chief_scale.erase(it);
    }
}

// every machine picks the same chiefs (ids, owners and health come from the host)
static void chiefs_tick()
{
    std::unordered_map<uint8_t, void*> want;
    std::unordered_map<uint8_t, uint16_t> best;
    for (void* t : owned_tribes())
        for (void* c : members(t)) {
            if (g_fix_chiefs && !game::listed(c, kMemberNoun))
                continue;
            uint8_t o = owner_of(c);
            uint16_t id = member_id(c);
            // a knocked-out member (the game's chieftain waits for its respawn with 0 health) leads nobody
            if (o >= 0xFE || !id || F<uint8_t>(c, kAgeOff) != 1 || (!g_fix_chiefs && !game::listed(c, kMemberNoun)) ||
                host_health(c) <= 0)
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
            g_chief_scale[c] = {sc, game::object_serial(c)};
            vcall<void>((uint8_t*)c + 0xC0, 0x40 / 4, sc * 1.3f);
        }
    g_chief = want;
}

static bool near_own_chief(void* c, uint8_t owner)
{
    auto it = g_chief.find(owner);
    if (it == g_chief.end() || !it->second || it->second == c)
        return false;
    // BUG-1053: g_chief is chiefs_tick's table; a hit in the game's update before the next tick may come after the
    // chief left (a fall, drop_chief): its position is read only while the game's list has it (walked here: a hook)
    if (g_cmd_listed_fix && !current_chief_ref(it->second)) {
        g_cmd_gone++;
        return false;
    }
    return net::dist(game::position(it->second), game::position(c)) < 15.f;
}

// cCreatureCitizen TakeDamage 0xC26920 (this = citizen+0x5A8): every hit on a citizen
using CTD_t = int(SK_THISCALL*)(void*, float, uint32_t, int, const void*, void*);
static CTD_t o_CitizenTD;
std::unordered_map<void*, EpicBlows> g_epic_blows; // BUG-0515 (diagnostics): an epic -> its blows on members
bool is_epic_animal(void* a)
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
// BUG-0899: Tribe friendly fire (all.friendly_fire)
bool g_ff_fix = true;
COOP_FIX("tribe.friendly_fire", "BUG-0899", g_ff_fix,
         "tribe: with all.friendly_fire on, players can attack and hurt each other's tribe members");
static bool g_ff_stance_fix = true;
COOP_FIX("tribe.ff_stance", "BUG-1948", g_ff_stance_fix,
         "tribe: only offer friendly fire against a teammate in Attack mode");
static uint32_t g_ff_hits, g_ff_blocked;
bool ff_on() { return g_ff_fix && settings::on(settings::kFriendlyFire); }

// BUG-1561: Tribal guest social befriending (ChooseInputActionID 0x2B -> 0x27, AbilityBar rebuild on tool racks,
// SocialSession state + native [TribeGameUI+0x50] meter sync, guest instrument play via AbilityBar_Status/Use).
bool g_guest_social_fix = true;
COOP_FIX("tribe.guest_social", "BUG-1561", g_guest_social_fix,
         "tribe: guests can start, see, and play Tribal social performances to befriend NPC villages (including without the host's chieftain)");
// BUG-1587: Extend guest social instruments & meter UI to Tribe Rivals (per-player SocialSession sync + AbilityBar rebuild).
bool g_rivals_social_fix = true;
COOP_FIX("tribe.rivals_social", "BUG-1587", g_rivals_social_fix,
         "tribe: enable guest musical instruments, social performance meter UI, and per-player SocialSession sync in Tribe Rivals");
static bool guest_social_allowed() { return g_guest_social_fix && (!tribe_rivals::active() || g_rivals_social_fix); }
static uint32_t g_guest_social_choose_over = 0;

static int SK_CDECL h_ChooseAction(void* obj, const void* pos)
{
    int r = o_ChooseAction(obj, pos);
    if (int rv = tribe_rivals::override_choose_action(obj, r); rv != 0) // WP-R4 (BUG-1548)
        return rv > 0 ? rv : 0;
    if (r == 0x2B && active() && guest_social_allowed()) { // BUG-1561 / BUG-1587
        void* pt = player_tribe();
        if (pt) {
            uint8_t my = C.sess->my_id();
            void* leader = skg::readable((uint8_t*)pt + 0x11C, 4) ? F<void*>(pt, 0x11C) : nullptr;
            bool owns_leader = leader && !game::is_dead(leader) && owner_of(leader) == my;
            bool own_sel = false;
            bool has_inst_sel = false;
            for (void* m : members(pt))
                if (F<uint8_t>(m, kSelectedOff) && (owner_of(m) == my || can_share_chieftain(my, owner_of(m))) &&
                    !game::is_dead(m)) {
                    own_sel = true;
                    int tool = skg::readable((const uint8_t*)m + kHeldToolOff, 4) ? F<int>(m, kHeldToolOff) : 0;
                    if (tool == 4 || tool == 5 || tool == 6)
                        has_inst_sel = true;
                }
            // In Rivals, override 0x2B only if the guest has no living chieftain; in Together, allow guests
            // and allow Host when holding instruments or joining an active Together performance (BUG-1986).
            bool allow_without_leader = !tribe_rivals::active() || !owns_leader;
            bool host_joint = !tribe_rivals::active() && !is_guest() &&
                              (has_inst_sel || (g_live_together_soc_ss != nullptr));
            int nr = tribe_logic::choose_social_override(g_guest_social_fix, true, !allow_without_leader, r, own_sel,
                                                         owns_leader, is_guest(), host_joint);
            if (nr != r) {
                g_guest_social_choose_over++;
                return nr;
            }
        }
    }
    if (r != 0 || !obj || !active() || !ff_on() || !vtable_ok(obj, 0x10)) // BUG-1673
        return r;
    void* gd = vcall<void*>(obj, 0xC / 4, (uint32_t)0x17F243Bu);
    if (!gd || !is_citizen(gd) || game::is_dead(gd))
        return r;
    void* pt = player_tribe();
    if (!pt || F<void*>(gd, kOwnerTribeOff) != pt)
        return r;
    uint8_t my = C.sess->my_id();
    uint8_t vo = owner_of(gd);
    if (!tribe_logic::can_ff_target(true, my, vo) || (g_ff_stance_fix && ui_mode() != 1))
        return r;
    bool have_sel = false;
    for (void* m : members(pt))
        if (F<uint8_t>(m, kSelectedOff) && owner_of(m) == my && !game::is_dead(m)) {
            have_sel = true;
            break;
        }
    return have_sel ? 0x0A : r;
}
int choose_action_for(void* obj) { return o_ChooseAction ? h_ChooseAction(obj, nullptr) : -1; }

static int SK_THISCALL h_CitizenTD(void* comb, float dmg, uint32_t pol, int type, const void* pos, void* att)
{
    if (civ::hit_is_cosmetic(att)) // BUG-0477: a Civ guest's copy of a host's shot hurts nobody
        return 0;
    if (g_mirror_blow_fix && is_guest() && active() && !local_play()) { // BUG-0685
        void* victim = (uint8_t*)comb - 0x5A8;
        GEntry* it = gm_of(victim);
        float hp = it ? F<float>(victim, 0x5E0) : 0.f;
        if (it && hp > 0 && dmg > hp - kMirrorBlowFloor) {
            if (g_mirror_blows_kept++ < 5)
                H->log(M, SK_INFO, "tribe: a blow of this game on mirror #%u (%.1f of its %.1f health) leaves it %.1f: the host's "
                       "game decides when it falls (tribe.mirror_blow, BUG-0685)", it->id, dmg, hp, std::min(hp, kMirrorBlowFloor));
            dmg = std::max(0.f, hp - kMirrorBlowFloor);
        }
    }
    if (is_host() && active()) {
        void* victim = (uint8_t*)comb - 0x5A8;
        void* pt = player_tribe();
        void* vt = F<void*>(victim, kOwnerTribeOff);
        void* ac = vtable_ok(att, 0x10) ? vcall<void*>(att, 0xC / 4) : nullptr; // BUG-1673
        HEntry* ah = hm_of(ac);
        if (ac && !ah && is_epic_animal(ac)) {
            auto& b = g_epic_blows[ac];
            b.n++;
            b.last = dmg;
            b.max = std::max(b.max, dmg);
        }
        uint8_t ao = ah ? ah->data.owner : 0xFF;
        double now = H->time_seconds();
        // WP-R4 (BUG-1548) & BUG-1776 (TRIBE-03): Tribe Rivals war/neutral/shield damage gate (pass pol for traps/bombs/pets)
        if (tribe_rivals::active() && !tribe_rivals::filter_citizen_damage(victim, ac, pol))
            return 0;
        // GD-57 (BUG-1811): Protected NPC tribe villagers take 50% reduced damage from rival players.
        if (tribe_rivals::active() && vt && !tribe_rivals::is_player_owned_tribe(vt) &&
            tribe_rivals::is_protected_npc_hit(vt, ac, pol))
            dmg = tribe_rivals::scale_protected_npc_damage(dmg, true);
        // BUG-0899 / BUG-1719: friendly fire between two different players' members inside the shared player tribe
        bool is_ff_hit = false;
        if (vt == pt && pt && ac && is_citizen(ac) && skg::readable((const uint8_t*)ac + kOwnerTribeOff, 4) &&
            F<void*>(ac, kOwnerTribeOff) == pt) {
            uint8_t vo = owner_of(victim);
            auto gate = tribe_logic::ff_damage_gate(ff_on(), ao, vo);
            if (gate == tribe_logic::FfGate::Block) {
                g_ff_blocked++;
                return 0;
            }
            if (gate == tribe_logic::FfGate::Allow) {
                pol = 0xFFFFFFFFu;
                g_ff_hits++;
                is_ff_hit = true;
                g_healer_limiter.note_ff_damage(member_id(victim), now); // GD-11: exclude FF damage from healer food
            }
        }
        // WP-D1 (BUG-1473) & GD-34 (BUG-1810): all.party_difficulty scales fights between players and NPCs;
        // cap epic attacker amplification at 1.25x so 200% party_difficulty cannot cause 30x one-shots.
        if (!is_ff_hit) {
            using party::Side;
            const bool rivals_on = tribe_rivals::active();
            bool vic_is_player = vt && (rivals_on ? tribe_rivals::is_player_owned_tribe(vt) : (pt && vt == pt));
            void* act = ac && is_citizen(ac) ? F<void*>(ac, kOwnerTribeOff) : nullptr;
            bool att_is_player = ac && (rivals_on ? tribe_rivals::is_player_owned_tribe(act)
                                                  : (ah && pt && act == pt));
            Side vs = vic_is_player ? Side::Player : vt ? Side::Npc : Side::Other;
            Side as = !ac ? Side::Other : att_is_player ? Side::Player : Side::Npc;
            float raw_dmg = dmg;
            dmg = party::hit(dmg, vs, as);
            bool epic_att = ac && ((ac == g_epic && epic_listed()) || (!ah && is_epic_animal(ac)));
            dmg = tribe_logic::cap_epic_party_damage(raw_dmg, dmg, epic_att && vs == Side::Player && as == Side::Npc);
        }
        if (!tribe_rivals::active() && ao < 0xFE && vt && vt != pt) { // our member hits another tribe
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
                    C.notice(i18n::tr("pincer attack: +50% damage"));
                }
            }
            if (settings::on(settings::kTribeAura) && near_own_chief(ac, ao)) { // tribe.chief_aura
                dmg *= 1.2f;
                g_aura_hits++;
            }
        }
        uint16_t vid = member_id(victim);
        // GD-31: Post-rescue 1.5s invulnerability window on a recently saved chief.
        if (!is_ff_hit && !tribe_rivals::active() && vt == pt && vid) {
            auto inv = g_chief_invuln_until.find(vid);
            if (inv != g_chief_invuln_until.end()) {
                if (now < inv->second)
                    return 0;
                g_chief_invuln_until.erase(inv);
            }
        }
        // a chief about to fall next to a partner's member: the tribe protects it (not from a partner's FF hit)
        if (!is_ff_hit && !tribe_rivals::active() && vt == pt && is_chief(victim) && settings::on(settings::kTribeAura)) {
            // BUG-1052 & GD-31 (BUG-1810): keyed by owner player (not void* victim), explicit heal to 30% HP + 1.5s invuln.
            float hp = F<float>(victim, 0x5E0), mx = g_fix_rescue_max ? game::max_health(victim) : F<float>(victim, 0x5D4);
            uint8_t o = owner_of(victim);
            std::string okey = stable_player_key(o);
            double last_saved = g_chief_saved.count(okey) ? g_chief_saved[okey] : -1e9;
            uint8_t rescuer = 0xFF;
            if (dmg >= hp && mx > 0.f && (now - last_saved > tribe_logic::kChiefRescueCooldownSec)) {
                for (void* m : members(pt)) {
                    uint8_t mo = owner_of(m);
                    // BUG-1719: Dead or KO partner members cannot rescue chiefs.
                    if (tribe_logic::can_rescue_chief(mo, o, game::is_dead(m), game::health(m),
                                                      net::dist(game::position(m), game::position(victim)))) {
                        rescuer = mo;
                        break;
                    }
                }
            }
            auto rd = tribe_logic::decide_chief_rescue(false, hp, mx, dmg, now, last_saved, rescuer != 0xFF);
            if (rd.triggered) {
                g_chief_saved[okey] = now;
                if (vid)
                    g_chief_invuln_until[vid] = now + tribe_logic::kChiefRescueInvulnSec;
                g_chief_rescues++;
                // GD-69: rescue CD visibility in feed notice
                if (C.notice)
                    C.notice(C.sess->name_of(rescuer) + " " + i18n::tr("saved", "спас вождя") + " " +
                             C.sess->name_of(o) +
                             i18n::tr("'s chief (60s cooldown)", " (перезарядка 60 с)"));
                if (rd.set_hp > 0.f)
                    game::set_health(victim, rd.set_hp);
                if (rd.block_hit) {
                    if (vid)
                        g_member_last_dmg[vid] = now;
                    return 0;
                }
                dmg = rd.new_dmg;
            }
        }
        if (vt == pt && dmg > 0.f) {
            extern double g_member_any_dmg_at;
            g_member_any_dmg_at = now; // BUG-1854: defer autosave for 15 s after any player tribe member takes damage
            if (!tribe_rivals::active() && vid)
                g_member_last_dmg[vid] = now; // GD-31: track damage timestamp to block mid-combat member gifting
        }
    }
    return o_CitizenTD(comb, dmg, pol, type, pos, att);
}

void ff_deal_hit(void* victim, void* attacker, float dmg)
{
    if (!victim || !attacker)
        return;
    static const float zero[3] = {0, 0, 0};
    vcall<int>((uint8_t*)victim + 0x5A8, 0x18 / 4, dmg, 0xFFFFFFFFu, 0, zero, (uint8_t*)attacker + 0x5A8);
}

static uint32_t g_ff_orders_set, g_ff_orders_active;
void ff_note_counts(uint32_t set_n, uint32_t active_n)
{
    g_ff_orders_set = set_n;
    g_ff_orders_active = active_n;
}

std::string ff_status()
{
    char b[160];
    snprintf(b, sizeof b, "tribe_ff: on=%d fix=%d orders=%u active=%u hits=%u blocked=%u\n",
             (int)ff_on(), (int)g_ff_fix, g_ff_orders_set, g_ff_orders_active, g_ff_hits, g_ff_blocked);
    return b;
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
    game::LiveRef pat_ref;
    float hp0 = 0, mx = 0;
    if (is_host() && active() && target && a_PatientOf) {
        pat = skg::cdecl_call<void*>(a_PatientOf, *target);
        // BUG-1719: Verify patient is listed, readable, and has a valid cCombatant vtable before dereferencing.
        if (pat && game::listed(pat) && skg::readable(pat, 0x5E4) && vtable_ok((uint8_t*)pat + 0x5A8, 0x28)) {
            pat_ref = game::live_ref(pat);
            hp0 = F<float>(pat, 0x5E0);
            mx = g_fix_heal_max ? game::max_health(pat) : F<float>(pat, 0x5D4);
        } else {
            pat = nullptr;
        }
    }
    bool r = o_HealTick(healer, a2, a3, a4, a5, target, a7, a8, a9, a10, a11, a12);
    if (!tribe_rivals::active() && pat && game::alive(pat_ref) && skg::readable(pat, 0x5E4) && mx > 0) {
        uint8_t ho = owner_of(healer), po = owner_of(pat);
        if (ho < 0xFE && po < 0xFE && ho != po) {
            float hp1 = F<float>(pat, 0x5E0);
            double now = H ? H->time_seconds() : 0.0;
            // GD-11 (BUG-1810): Require >= 25% max HP healed, exclude FF taint, 35s patient CD, +20 food / 60s party cap.
            int award = g_healer_limiter.on_cross_player_heal_tick(member_id(pat), hp0, hp1, mx, now);
            if (award > 0) {
                bonus_food(award);
                if (g_heals++ % 4 == 0 && C.notice) {
                    char b[200];
                    snprintf(b, sizeof b, i18n::tr("%s healed %s's tribe member: +5 food"),
                             C.sess->name_of(ho).c_str(), C.sess->name_of(po).c_str());
                    C.notice(b);
                }
            }
        }
    }
    return r;
}

// duet: performances (BT node 0xB46E8803) of both players for the same tribe
// BUG-0748 (the duet's test): `coop.fix tribe.duet off` leaves the performances to the game alone (the test's twin)
bool g_duet_fix = true;
COOP_FIX("tribe.duet", "BUG-0748", g_duet_fix, "tribe: performances of two players' members for the same village fill its social mini-game faster (the duet)");
std::vector<Performer> performers()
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
        HEntry* h = hm_of(c);
        v.push_back({h ? h->id : (uint16_t)0, o, F<void*>(ss, 0xC), F<void*>(ss, 0xE8), F<int>(ss, 4)});
    }
    return v;
}
static void duet_tick(double now)
{
    if (tribe_rivals::active() || !g_duet_fix || now - g_last_duet < 0.25 || !a_SessionGet || !settings::on(settings::kTribeDuet)) // F3: tribe.duet
        return;
    g_last_duet = now;
    void* pt = player_tribe();
    if (!pt)
        return;
    std::unordered_map<void*, std::unordered_set<uint8_t>> perf; // target tribe -> owners
    std::unordered_map<void*, void*> ui_of;
    std::unordered_map<void*, void*> ss_of;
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
        ss_of[target] = ss;
    }
    // Prune targets whose social performance has ended so a later performance starts cleanly from 0.
    for (auto it = g_duet_prev_prog.begin(); it != g_duet_prev_prog.end();)
        it = perf.count(it->first) ? std::next(it) : g_duet_prev_prog.erase(it);
    for (auto& [target, owners] : perf) {
        void* ui = ui_of[target];
        void* ss = ss_of[target];
        bool isolated = tribe_logic::should_isolate_social_session(false, true, g_live_together_soc_ss != nullptr,
                                                                   ss == g_live_together_soc_ss);
        float* prog_ptr = nullptr;
        if (isolated) {
            if (auto sit = g_social_snaps.find(ss); sit != g_social_snaps.end())
                prog_ptr = &sit->second.progress;
        } else if (ui && !IsBadReadPtr(ui, 0x6C)) {
            prog_ptr = &F<float>(ui, 0x68);
        }
        if (!prog_ptr)
            continue;
        float& p = *prog_ptr;
        auto pit = g_duet_prev_prog.find(target);
        bool has_prev = pit != g_duet_prev_prog.end();
        float prev = has_prev ? pit->second : p;
        // GD-30 (BUG-1810): Apply +35% duet bonus ONLY on real positive progress (cur > prev), never passive auto-fill.
        if (owners.size() >= 2) {
            auto step = tribe_logic::step_duet_progress(p, prev, has_prev);
            if (step.boosted) {
                p = step.new_progress;
                g_duet_ticks++;
                if (now - g_duet_told > 60 && C.notice) {
                    g_duet_told = now;
                    C.notice(i18n::tr("duet: friendship grows faster"));
                }
            }
        }
        g_duet_prev_prog[target] = p;
    }
}

// ---------------- BUG-1561: Tribal guest social befriending ----------------
// In Together mode, guests previously could not befriend NPC villages:
// 1. ChooseInputActionID (0xCCF130) returned 0x2B ("Select your Chieftain") whenever playerTribe->mpLeader was not
//    selected (guests cannot select the host's mpLeader).
// 2. AbilityBar_Rebuild (0xD49400) was never called on guests when the host bought/synced instrument racks, leaving
//    row 0 empty (-1) so keys 1/2/3 and HUD instrument buttons did nothing.
// 3. AbilityBar_Status (0xD49220 -> 0xD1FB30) and AbilityBar_Use (0xD49560 -> 0xD1FE00) inspected local mirrors' AI
//    (node 0xB46E8803 + SocialSession), which never runs on guests (h_BTTick skips mirrors).
// 4. The native Tribal social progress meter ([TribeGameUI+0x50]) was never synced or shown on guests.
static uintptr_t a_TribeAbilities, a_CreatureAbilityIndex, a_BTPostStimulus, a_BarPtr, a_BarRebuild, a_BarAbility,
    a_BarStatus, a_SocialMeterVis, a_PerfSucceeded, a_TribeUIGet, a_RelMgrGet, a_RelCalc, a_RelLevel;
static uintptr_t a_AbilityUse; // BUG-1564
using BarStatus_t = int(SK_CDECL*)(int);
static BarStatus_t o_BarStatus;

// ---------------- BUG-1564: Guest Tribe consequence abilities ----------------
static bool g_guest_cons_fix = true;
COOP_FIX("tribe.guest_consequence", "BUG-1564", g_guest_cons_fix,
         "tribe: route guest Tribe consequence abilities (Traps, Refreshing Storm, Flying Fish, Fire Bombs, Fireworks, Beastmaster) to host validated against own cards and tribe");
static uint32_t g_cons_ab_tx = 0, g_cons_ab_rx = 0, g_cons_ab_ran = 0, g_cons_ab_denied = 0;
static tribe_logic::ConsCooldowns g_cons_cd;       // host per-player guard cooldown
static tribe_logic::ConsCooldowns g_guest_cons_cd; // guest local HUD feedback cooldown
// BUG-1674 & GD-13 (BUG-1810): Clear persistent consequence cooldowns ONLY on session/world reset (never on kPlayerLeave);
// clear slot-indexed active spoof pointers and local guest HUD cooldowns on kPlayerLeave.
LIFECYCLE_STATE(
    "tribe.cons_cd", lifecycle::kSession | lifecycle::kWorld, nullptr,
    [] {
        g_cons_cd.clear();
        g_guest_cons_cd.clear();
    },
    []() -> size_t { return g_cons_cd.active_entries() + g_guest_cons_cd.active_entries(); });
PLAYER_STATE(
    "tribe.cons_cd",
    [](uint8_t id) {
        g_guest_cons_cd.clear_player(id);
        if (id < 8)
            g_cons_active[id] = ActiveConsAbility{};
    },
    [](uint8_t id) -> size_t {
        if (id >= 8)
            return 0;
        size_t n = (g_cons_active[id].chief || g_cons_active[id].tribe) ? 1 : 0;
        for (int s = 0; s < tribe_logic::kConsAbilitySlots; s++)
            if (g_guest_cons_cd.ready_at[id][s] > 0.0)
                n++;
        return n;
    });

static uint32_t local_cplayer_card(int stage)
{
    if (stage < 0 || stage >= history::kStages)
        return 0;
    void* nm = game::noun_manager();
    if (!nm || !skg::readable((uint8_t*)nm + 0x74, 4))
        return 0;
    void* p = F<void*>(nm, 0x74);
    if (!p || !skg::readable((uint8_t*)p + history::kCardsOff + 4 * stage, 4))
        return 0;
    uint32_t v = F<uint32_t>(p, history::kCardsOff + 4 * stage);
    return history::valid_card(stage, v) ? v : 0;
}

static int tribe_consequence_ability_type(int bar_idx)
{
    if (game::mode_id() != modes::kTribe || !a_BarAbility || bar_idx < 0)
        return 0;
    void* ab = skg::cdecl_call<void*>(a_BarAbility, bar_idx);
    if (!ab || !skg::readable(ab, 0x10))
        return 0;
    if (F<int>(ab, 0x0C) != 4)
        return 0;
    int t = F<int>(ab, 0x08);
    return tribe_logic::is_consequence_ability_type(t) ? t : 0;
}

static int chieftain_ability_index_for_type(void* chief, int ab_type)
{
    if (!chief || !tribe_logic::is_consequence_ability_type(ab_type) || !skg::readable(chief, 4))
        return -1;
    // BUG-1864: Temporarily grant 0xB staff slot when held tool has 0 tool slots so GetAbilityCount (0x00C24DB0)
    // includes species_count + 6 (Beastmaster type 57) in addition to 52..56.
    int dummy_held = 0;
    bool need_staff = is_citizen(chief) && skg::readable((const uint8_t*)chief + kHeldToolOff, 4) &&
                      tribe_logic::needs_staff_slot_for_consequence(F<int>(chief, kHeldToolOff));
    int& held_slot = need_staff ? F<int>(chief, kHeldToolOff) : dummy_held;
    ScopedTribeInt staff_guard(held_slot, 0xB, need_staff, "tribe.cons_idx_staff");
    int n = vcall<int>(chief, 0xB0 / 4);
    if (n <= 0 || n > 64)
        return -1;
    for (int i = 0; i < n; i++) {
        void* ab = vcall<void*>(chief, 0xB4 / 4, i);
        if (ab && skg::readable(ab, 0x10) && F<int>(ab, 0x08) == ab_type)
            return i;
    }
    return -1;
}

static bool chieftain_ability_on_native_cd(void* chief, int ab_idx)
{
    // BUG-1580: Bounds-check against the +0xC28..+0xC2C vector length and check the playing (+0xBEC) / recharging
    // (+0xBF8) bitmasks so uninitialized/stale 0.0f entries (which cCreatureBase::Update 0xC15540 never recharges)
    // do not cause permanent false OnCooldown denials.
    if (!chief || ab_idx < 0 || ab_idx >= 88 || !skg::readable((uint8_t*)chief + 0xBEC, 0x44))
        return false;
    uint8_t* cd = F<uint8_t*>(chief, 0xC28);
    uint8_t* cd_end = F<uint8_t*>(chief, 0xC2C);
    if (!cd || !cd_end || cd_end < cd)
        return false;
    size_t count = (size_t)(cd_end - cd) / 0x10u;
    if ((size_t)ab_idx >= count || !skg::readable(cd + (size_t)ab_idx * 0x10u, 8))
        return false;
    size_t word = (size_t)ab_idx >> 5;
    uint32_t playing = F<uint32_t>(chief, 0xBEC + word * 4);
    uint32_t recharging = F<uint32_t>(chief, 0xBF8 + word * 4);
    float& pct = *(float*)(cd + (size_t)ab_idx * 0x10u + 4);
    bool on_cd = tribe_logic::native_ability_on_cooldown(ab_idx, count, playing, recharging, pct);
    if (!on_cd && (!std::isfinite(pct) || pct < 1.0f))
        pct = 1.0f; // repair stale 0.0f cooldown slot so PlayAbility (0xC19881) accepts it
    return on_cd;
}

static float chieftain_ability_recharge_sec(void* chief, int ab_idx)
{
    if (!chief || ab_idx < 0 || !skg::readable(chief, 4))
        return 0.0f;
    void* ab = vcall<void*>(chief, 0xB4 / 4, ab_idx);
    if (!ab || !skg::readable((uint8_t*)ab + 0x9C, 4))
        return 0.0f;
    return F<float>(ab, 0x9C);
}

bool guest_request_consequence_ability(int ab_type)
{
    if (!g_guest_cons_fix || !is_guest() || !active() || !tribe_logic::is_consequence_ability_type(ab_type))
        return false;
    void* pt = player_tribe();
    net::Vec3 pos = pt ? tribe_pos(pt) : net::Vec3{};
    net::Writer w;
    w.u8(tribe_logic::kCmdConsequenceAbility);
    w.u8(0); // no member ids needed: host resolves sender's own tribe chieftain
    w.u32((uint32_t)ab_type);
    write_target(w, {});
    w.f32(pos.x);
    w.f32(pos.y);
    w.f32(pos.z);
    C.sess->send_reliable_to(0, net::MSG_TRIBE_CMD, w);
    g_cmds_sent++;
    g_cons_ab_tx++;
    if (H)
        g_guest_cons_cd.mark_used(C.sess ? C.sess->my_id() : 1, ab_type, H->time_seconds(), 2.0);
    return true;
}

static void host_send_combat_and_cd(uint8_t pid, double now);

static bool citizen_knocked_out(void* c)
{
    if (!c || !game::listed(c, kMemberNoun))
        return true;
    bool dead = game::is_dead(c);
    float hp = game::health(c);
    uint32_t flags = skg::readable((const uint8_t*)c + 0xB58, 4) ? F<uint32_t>(c, 0xB58) : 0u;
    uint32_t node = 0;
    if (skg::readable((const uint8_t*)c + 0xB4C, 4)) {
        uint8_t* ai = F<uint8_t*>(c, 0xB4C);
        if (ai && skg::readable(ai + 0x1D8, 4))
            node = *(uint32_t*)(ai + 0x1D8);
    }
    return tribe_rivals::is_citizen_knocked_out(dead, hp, flags, node);
}

static size_t citizen_cd_count(void* c)
{
    if (!c || !skg::readable((const uint8_t*)c + 0xC28, 8))
        return 0;
    uint8_t* b = F<uint8_t*>(c, 0xC28);
    uint8_t* e = F<uint8_t*>(c, 0xC2C);
    if (!b || !e || e < b)
        return 0;
    size_t bytes = (size_t)(e - b);
    if (bytes > 128u * 0x10u)
        return 0;
    return bytes / 0x10u;
}

static int citizen_held_tool_safe(void* c)
{
    return (c && skg::readable((const uint8_t*)c + kHeldToolOff, 4)) ? F<int>(c, kHeldToolOff) : 0;
}

bool host_consequence_ability(uint8_t from, int ab_type, const net::Vec3& /*pos*/)
{
    g_cons_ab_rx++;
    if (!g_guest_cons_fix || !is_host() || from == 0 || game::mode_id() != modes::kTribe) {
        g_cons_ab_denied++;
        return false;
    }
    uint32_t cell_card = history::player_card(from, history::kCell);
    uint32_t creat_card = history::player_card(from, history::kCreature);
    // BUG-1778 (TRIBE-16): Fall back Cell and Creature cards independently when one stage has no per-player record.
    if (cell_card == 0)
        cell_card = history::player_card(0, history::kCell);
    if (creat_card == 0)
        creat_card = history::player_card(0, history::kCreature);
    const bool rivals_on = tribe_rivals::active();
    void* target_tribe = rivals_on ? tribe_rivals::tribe_of_player(from) : player_tribe();
    void* chief = nullptr;
    void* orig_tribe_chief = nullptr;
    bool temp_swap_chief = false;
    bool any_held_tool = false;
    int ab_idx = -1;
    if (target_tribe && skg::readable(target_tribe, 0x120)) {
        orig_tribe_chief = F<void*>(target_tribe, 0x11C);
        if (!rivals_on) {
            // BUG-1643 / BUG-1661 / BUG-1716 / BUG-1775 (TRIBE-02): In Tribe Together, only point tribe+0x11C at a
            // non-leader citizen if it is NOT holding tool 1..6 (Citizen_GetAbility NULL+8) AND its +0xC28 cooldown
            // vector already contains ab_idx (avoids OOB write in PlayAbility); GD-13 never hijacks orig_tribe_chief.
            auto try_together_cand = [&](void* cand) -> bool {
                if (!cand || !game::listed(cand, kMemberNoun) || citizen_knocked_out(cand) ||
                    F<void*>(cand, kOwnerTribeOff) != target_tribe)
                    return false;
                int held = citizen_held_tool_safe(cand);
                if (held >= 1 && held <= 6) {
                    any_held_tool = true;
                    return false;
                }
                int dummy_held = 0;
                bool need_staff = skg::readable((const uint8_t*)cand + kHeldToolOff, 4) &&
                                  tribe_logic::needs_staff_slot_for_consequence(held);
                int& held_slot = need_staff ? F<int>(cand, kHeldToolOff) : dummy_held;
                if (cand == orig_tribe_chief) {
                    int idx = -1;
                    {
                        ScopedTribeInt staff_guard(held_slot, 0xB, need_staff, "tribe.cons_probe_staff");
                        idx = chieftain_ability_index_for_type(cand, ab_type);
                        if (idx >= 0 && (size_t)idx >= citizen_cd_count(cand) && has_body(cand) && vtable_ok(cand, 0xB0))
                            vcall<bool>(cand, 0xAC / 4, 1); // BUG-1857 / BUG-1864: resize +0xC28 via native allocator
                    }
                    if (!tribe_logic::can_temp_lead_for_consequence(held, idx, citizen_cd_count(cand)))
                        return false;
                    chief = cand;
                    ab_idx = idx;
                    temp_swap_chief = false;
                    return true;
                }
                int idx = -1;
                {
                    ScopedTribePtr probe(F<void*>(target_tribe, 0x11C), cand, true, "tribe.cons_probe");
                    ScopedTribeInt staff_guard(held_slot, 0xB, need_staff, "tribe.cons_probe_staff");
                    idx = chieftain_ability_index_for_type(cand, ab_type);
                    // BUG-1857 / BUG-1864: Non-leader citizens allocate +0xC28 only for species_count (omitting the 6
                    // chieftain consequence slots). Ask cCreatureBase vt 0xAC (0x00C1CDE0) to grow +0xC28 while cand
                    // holds tribe+0x11C + temporary 0xB staff slot so all 6 slots (including Beastmaster 57) fit.
                    if (idx >= 0 && (size_t)idx >= citizen_cd_count(cand) && has_body(cand) && vtable_ok(cand, 0xB0))
                        vcall<bool>(cand, 0xAC / 4, 1);
                }
                if (!tribe_logic::can_temp_lead_for_consequence(held, idx, citizen_cd_count(cand)))
                    return false;
                chief = cand;
                ab_idx = idx;
                temp_swap_chief = true;
                return true;
            };
            auto it = g_chief.find(from);
            if (it != g_chief.end())
                try_together_cand(it->second);
            if (!chief) {
                for (void* c : members(target_tribe)) {
                    if (c && owner_of(c) == from && skg::readable((const uint8_t*)c + kAgeOff, 1) &&
                        F<uint8_t>(c, kAgeOff) == 1 && try_together_cand(c))
                        break;
                }
            }
            if (!chief) {
                // BUG-1864: Shared Chieftain fallback when total living < players and `from` has 0 living members.
                for (void* c : members(target_tribe)) {
                    if (c && can_share_chieftain(from, owner_of(c)) &&
                        skg::readable((const uint8_t*)c + kAgeOff, 1) && F<uint8_t>(c, kAgeOff) == 1 &&
                        try_together_cand(c))
                        break;
                }
            }
        } else {
            chief = orig_tribe_chief;
            if (!chief || !game::listed(chief, kMemberNoun) || game::is_dead(chief)) {
                chief = nullptr;
                for (void* c : members(target_tribe)) {
                    if (c && game::listed(c, kMemberNoun) && !citizen_knocked_out(c) &&
                        skg::readable((const uint8_t*)c + kAgeOff, 1) && F<uint8_t>(c, kAgeOff) == 1) {
                        if (a_SetChieftain) {
                            thiscall<void>(a_SetChieftain, target_tribe, c);
                            chief = F<void*>(target_tribe, 0x11C);
                        }
                        break;
                    }
                }
            } else if (citizen_knocked_out(chief)) {
                chief = nullptr; // BUG-1778 (TRIBE-16): reject KO'd chieftain without replacing them
            }
            if (chief) {
                int held = citizen_held_tool_safe(chief);
                if (held >= 1 && held <= 6) {
                    chief = nullptr;
                } else {
                    int dummy_held = 0;
                    bool need_staff = skg::readable((const uint8_t*)chief + kHeldToolOff, 4) &&
                                      tribe_logic::needs_staff_slot_for_consequence(held);
                    int& held_slot = need_staff ? F<int>(chief, kHeldToolOff) : dummy_held;
                    ScopedTribeInt staff_guard(held_slot, 0xB, need_staff, "tribe.cons_probe_staff");
                    ab_idx = chieftain_ability_index_for_type(chief, ab_type);
                    if (ab_idx >= 0 && (size_t)ab_idx >= citizen_cd_count(chief) && has_body(chief) && vtable_ok(chief, 0xB0))
                        vcall<bool>(chief, 0xAC / 4, 1); // BUG-1857 / BUG-1864: ensure +0xC28 covers consequence slot
                    if (!tribe_logic::can_temp_lead_for_consequence(held, ab_idx, citizen_cd_count(chief)))
                        ab_idx = -1;
                }
            }
        }
    }
    void* dummy_chief_slot = nullptr;
    void*& tribe_chief_slot = (temp_swap_chief && target_tribe && skg::readable(target_tribe, 0x120))
                                  ? F<void*>(target_tribe, 0x11C)
                                  : dummy_chief_slot;
    ScopedTribePtr chief_swap_guard(tribe_chief_slot, chief, temp_swap_chief && target_tribe != nullptr,
                                    "tribe.cons_chief");
    int dummy_use_held = 0;
    bool chief_need_staff = chief && skg::readable((const uint8_t*)chief + kHeldToolOff, 4) &&
                            tribe_logic::needs_staff_slot_for_consequence(F<int>(chief, kHeldToolOff));
    int& chief_use_held_slot = chief_need_staff ? F<int>(chief, kHeldToolOff) : dummy_use_held;
    ScopedTribeInt chief_staff_guard(chief_use_held_slot, 0xB, chief_need_staff, "tribe.cons_use_staff");
    double now = H ? H->time_seconds() : 0.0;
    // GD-13 (BUG-1810): Key host cooldowns by persistent store::key_of(from) (survives DC-rejoin) and apply
    // a shared party-scaled cooldown across the shared tribe in Together mode to prevent 4x stacking.
    std::string pkey = stable_player_key(from);
    bool on_cd = g_cons_cd.on_cooldown_key(pkey, ab_type, now) ||
                 (!rivals_on && g_cons_cd.shared_on_cooldown(ab_type, now)) ||
                 (rivals_on && ab_idx >= 0 && chieftain_ability_on_native_cd(chief, ab_idx));
    auto res = tribe_logic::validate_consequence_ability(g_guest_cons_fix, ab_type, cell_card, creat_card,
                                                         target_tribe != nullptr, chief != nullptr && ab_idx >= 0,
                                                         on_cd);
    if (res != tribe_logic::ConsAbilityResult::Allow || !a_AbilityUse) {
        g_cons_ab_denied++;
        // GD-13 (BUG-1810): Never hijack Host's orig_tribe_chief when Guest's own members are all holding tools;
        // show a throttled localized hint only when the denial was specifically due to lacking an unarmed member.
        if (res == tribe_logic::ConsAbilityResult::NoChieftain && !rivals_on && !chief && any_held_tool) {
            double last_hint = g_cons_unequip_notice_at.count(from) ? g_cons_unequip_notice_at[from] : -1e9;
            if (C.notice && C.sess && now - last_hint >= 5.0) {
                g_cons_unequip_notice_at[from] = now;
                C.notice(C.sess->name_of(from) + ": " +
                         i18n::tr("unequip a tool from one of your tribe members to use this ability",
                                  "снимите инструмент с одного из ваших соплеменников, чтобы использовать способность"));
            }
        }
        H->log(M, SK_INFO,
               "tribe: denied guest %u consequence ability %d (%s): reason=%u cards=(%08X,%08X) tribe=%p chief=%p idx=%d (BUG-1564)",
               (unsigned)from, ab_type, tribe_logic::consequence_ability_name(ab_type), (unsigned)res, cell_card,
               creat_card, target_tribe, chief, ab_idx);
        return false;
    }
    if (from < 8)
        g_cons_active[from] = {game::live_ref(chief, kMemberNoun), game::live_ref(target_tribe, kTribeNoun),
                               now + 20.0, temp_swap_chief};
    if (temp_swap_chief && ab_idx >= 0 && ab_idx < 88 && skg::readable((uint8_t*)chief + 0xBF8, 0x38)) {
        // BUG-1864: Non-leader citizens are not recharged on consequence slots by cCreatureBase::Update (0x00C15540),
        // so clear stale native recharging bit/pct once g_cons_cd already approved this cast.
        size_t word = (size_t)ab_idx >> 5;
        uint32_t bit = 1u << ((size_t)ab_idx & 31u);
        F<uint32_t>(chief, 0xBF8 + word * 4) &= ~bit;
        uint8_t* cd = F<uint8_t*>(chief, 0xC28);
        uint8_t* cd_end = F<uint8_t*>(chief, 0xC2C);
        if (cd && cd_end && cd_end > cd && (size_t)ab_idx < (size_t)(cd_end - cd) / 0x10u &&
            skg::readable(cd + (size_t)ab_idx * 0x10u, 8))
            *(float*)(cd + (size_t)ab_idx * 0x10u + 4) = 1.0f;
    }
    if (ab_type == tribe_logic::kConsAbilityFireworks && target_tribe && chief) // BUG-1643
        record_recent_tribe_event(g_recent_fireworks, target_tribe, game::position(chief), now, 25.0);
    {
        ScopedTribePtr spoof_guard(g_spoof_player_tribe, target_tribe,
                                   rivals_on && target_tribe && target_tribe != player_tribe(), "tribe.cons_spoof");
        skg::cdecl_call<void>(a_AbilityUse, chief, ab_idx);
    }
    double cd_sec = tribe_logic::consequence_guard_cooldown(chieftain_ability_recharge_sec(chief, ab_idx));
    g_cons_cd.mark_used_key(pkey, ab_type, now, cd_sec);
    g_cons_ab_ran++;
    if (!rivals_on) {
        size_t n_players = C.sess ? C.sess->players().size() : 2;
        double shared_cd = cd_sec * tribe_logic::together_shared_cd_factor(n_players);
        g_cons_cd.mark_shared_used(ab_type, now, shared_cd);
        if (C.sess)
            for (const auto& pl : C.sess->players())
                if (pl.id != 0 && pl.id < 8)
                    host_send_combat_and_cd(pl.id, now);
    } else {
        host_send_combat_and_cd(from, now); // BUG-1643 / BUG-1683: sync real cooldown immediately to Guest HUD
    }
    H->log(M, SK_INFO,
           "tribe: ran guest %u consequence ability %d (%s) on tribe %p chief %p ab_idx=%d cd=%.1fs (BUG-1564/BUG-1643)",
           (unsigned)from, ab_type, tribe_logic::consequence_ability_name(ab_type), target_tribe, chief, ab_idx, cd_sec);
    return true;
}

static std::string guest_consequence_status()
{
    char b[220];
    snprintf(b, sizeof b,
             "tribe consequence: fix=%d cons_ab_tx=%u cons_ab_rx=%u cons_ab_ran=%u cons_ab_denied=%u (BUG-1564)\n",
             (int)g_guest_cons_fix, g_cons_ab_tx, g_cons_ab_rx, g_cons_ab_ran, g_cons_ab_denied);
    return b;
}

static bool g_bar_rebuild_queued = false;
static uint32_t g_bar_rebuilds = 0;
static uint32_t g_guest_social_plays_sent = 0, g_guest_social_plays_host = 0, g_guest_social_tx = 0,
                g_guest_social_rx = 0;

static void bar_rebuild_task(void*)
{
    g_bar_rebuild_queued = false;
    if (!g_guest_social_fix || !a_BarRebuild || !a_BarPtr || game::mode_id() != modes::kTribe)
        return;
    uint8_t* bar = *(uint8_t**)a_BarPtr;
    if (!bar || !skg::readable(bar, 0xD8))
        return;
    skg::cdecl_call<void>(a_BarRebuild);
    g_bar_rebuilds++;
}

static void queue_bar_rebuild()
{
    if (!g_guest_social_fix || g_bar_rebuild_queued || !a_BarRebuild || !H || game::mode_id() != modes::kTribe)
        return;
    g_bar_rebuild_queued = true;
    H->run_outside_frame(bar_rebuild_task, nullptr);
}

static int tribe_tool_ability_slot(int idx)
{
    if (game::mode_id() != modes::kTribe || !a_BarAbility || !a_TribeAbilities || idx < 0)
        return -1;
    void* ab = skg::cdecl_call<void*>(a_BarAbility, idx);
    if (!ab)
        return -1;
    void** tbl = (void**)a_TribeAbilities;
    if (!skg::readable(tbl, 6 * sizeof(void*)))
        return -1;
    // BUG-1683 / BUG-1873: Slots 0..2 = weapons (1=Flaming Torches, 2=Stone Axes, 3=Throwing Spears),
    // slots 3..5 = instruments (4=Wooden Horns, 5=Maracas, 6=Didgeridoos).
    for (int s = 0; s <= 5; s++)
        if (tbl[s] == ab)
            return s;
    return -1;
}

static bool member_tool_ability_ready(void* c, uint32_t slot, int* out_ab_idx = nullptr)
{
    if (!c || !a_TribeAbilities || !a_CreatureAbilityIndex || slot > 5u)
        return false;
    void** tbl = (void**)a_TribeAbilities;
    if (!skg::readable(tbl, 6 * sizeof(void*)) || !tbl[slot])
        return false;
    int ab_idx = skg::cdecl_call<int>(a_CreatureAbilityIndex, c, tbl[slot]);
    if (ab_idx < 0 || ab_idx >= 64 || !skg::readable((uint8_t*)c + 0xC28, 8))
        return false;
    uint8_t* cd = F<uint8_t*>(c, 0xC28);
    uint8_t* cd_end = F<uint8_t*>(c, 0xC2C);
    if (!cd || !cd_end || cd_end < cd || (size_t)ab_idx >= (size_t)(cd_end - cd) / 0x10u ||
        !skg::readable(cd + (size_t)ab_idx * 0x10u, 8))
        return false;
    if (out_ab_idx)
        *out_ab_idx = ab_idx;
    return *(float*)(cd + (size_t)ab_idx * 0x10u + 4) >= 1.0f;
}

static bool g_combatant_alive_fix = true;
COOP_FIX("tribe.combatant_alive", "BUG-1982", g_combatant_alive_fix,
         "tribe: check cCombatant::mState (+0x34 != 2) on combat target +0xE7C instead of creature death flag +0xB5E");

static bool member_in_combat(void* c)
{
    if (!c || game::is_dead(c) || !skg::readable((const uint8_t*)c + 0xB4C, 4) ||
        !skg::readable((const uint8_t*)c + 0xE7C, 4))
        return false;
    uint8_t* ai = F<uint8_t*>(c, 0xB4C);
    if (!ai || !skg::readable(ai + 0x1D8, 4) || F<uint32_t>(ai, 0x1D8) != 0x05218BB3u)
        return false;
    void* tgt = F<void*>(c, 0xE7C);
    if (!tgt)
        return false;
    if (!g_combatant_alive_fix)
        return !game::is_dead(tgt);
    return skg::readable((const uint8_t*)tgt + tribe_logic::kCombatantStateOff, 4) &&
           tribe_logic::combatant_state_alive(F<int>(tgt, tribe_logic::kCombatantStateOff));
}

// Host: execute a guest's weapon (slot 0..2 -> tools 1..3, BUG-1683) or instrument (slot 3..5 -> tools 4..6, BUG-1561)
// ability on their matching active members via BT_PostStimulus(ai + 8, 0x10000000, 0, 10.0f, nullptr).
bool host_social_play(uint8_t from, uint32_t slot, const std::vector<uint16_t>& ids)
{
    if (!guest_social_allowed() || from == 0 || !is_host() || game::mode_id() != modes::kTribe)
        return false;
    int want_tool = tribe_logic::tribe_tool_for_ability_slot(slot);
    bool is_weapon = slot <= 2u;
    if (!want_tool || !a_BTPostStimulus || !a_TribeAbilities || !a_CreatureAbilityIndex)
        return false;
    if (!is_weapon && !a_SessionGet)
        return false;
    const bool rivals_on = tribe_rivals::active();
    void* pt = rivals_on ? tribe_rivals::tribe_of_player(from) : player_tribe();
    if (!pt)
        return false;
    std::vector<void*> cands;
    {
        game::LiveScope live;
        cands = tribe_logic::tool_ability_targets(ids, [&](uint16_t id) -> void* {
            HEntry* hm = g_host.members.find(id);
            void* c = hm ? hm->ref.p : nullptr;
            if (c && (hm->data.owner == from || rivals_on || can_share_chieftain(from, hm->data.owner)) &&
                game::alive(game::LiveRef{c, hm->ref.serial, kMemberNoun}) && !game::is_dead(c) &&
                F<void*>(c, kOwnerTribeOff) == pt)
                return c;
            return nullptr;
        });
    }
    int fired = 0;
    for (void* c : cands) {
        uint8_t* ai = F<uint8_t*>(c, 0xB4C);
        if (!ai || !skg::readable(ai, 0x604))
            continue;
        if (is_weapon) {
            if (!member_in_combat(c))
                continue;
        } else {
            if (F<uint32_t>(ai, 0x1D8) != 0xB46E8803u)
                continue;
            uint8_t* blk = F<uint8_t*>(ai, 0x600);
            if (!blk || !skg::readable(blk, 0x1AC))
                continue;
            uint8_t* ss = skg::cdecl_call<uint8_t*>(a_SessionGet, F<int>(blk, 0x1A8));
            if (!ss || !skg::readable(ss, 0xF0) || F<uint8_t>(ss, 0x51) == 0)
                continue;
        }
        if (F<int>(c, kHeldToolOff) != want_tool)
            continue;
        int ab_idx = -1;
        if (!member_tool_ability_ready(c, slot, &ab_idx))
            continue;
        void* stim = thiscall<void*>(a_BTPostStimulus, ai + 8, 0x10000000u, 0u, 10.0f, (void*)nullptr);
        if (!stim || !skg::readable((uint8_t*)stim + 0xC, 4))
            continue;
        F<int>(stim, 0xC) = ab_idx;
        fired++;
        g_guest_social_plays_host++;
    }
    return fired > 0;
}

// Host -> Guest Tribal social session state snapshot (MSG_TRIBE_ANIM sub-kind kAnimTribeSocial = 22)
struct GuestTribePerf {
    uint16_t id = 0;
    uint8_t owner = 0xFE;
    uint8_t tool = 0;
    uint8_t ready = 0;
};
struct GuestTribeSocial {
    bool active = false;
    uint8_t state = 0;
    uint8_t can_play = 0;
    uint8_t rel_level = 2;
    int8_t req_inst = -1;
    uint8_t outcome = 0; // 0 running, 1 won, 2 failed
    float progress = 0.f;
    double rx_at = -100.0;
    std::vector<GuestTribePerf> perfs;
};
static GuestTribeSocial g_gsoc;
static bool g_gsoc_ui_open = false;
static uint8_t g_gsoc_ui_outcome = 0;
static double g_gsoc_ui_end_at = -1.0;
static bool g_gsoc_ui_task_queued = false;
struct HostSocialEdge {
    double sent_at = -100.0;
    bool was_active = false;
    uint8_t last_can = 0;
    uint8_t last_out = 0;
    void* last_ss = nullptr;
};
static HostSocialEdge g_hsoc_riv[8];
static void* g_guest_bar_tribe = nullptr;
static uint32_t g_guest_bar_tool_mask = 0xFFFFFFFFu;
static uint32_t g_guest_bar_cell_card = 0xFFFFFFFFu;  // BUG-1857: rebuild AbilityBar when Guest cards arrive
static uint32_t g_guest_bar_creat_card = 0xFFFFFFFFu;

static void* tribe_social_ui()
{
    if (!a_TribeUIGet || game::mode_id() != modes::kTribe)
        return nullptr;
    void* tui = skg::cdecl_call<void*>(a_TribeUIGet);
    if (!tui || !skg::readable(tui, 4))
        return nullptr;
    void* game_ui = vcall<void*>(tui, 0x6C / 4);
    if (!game_ui || !skg::readable((uint8_t*)game_ui + 0x50, 4))
        return nullptr;
    void* ui = F<void*>(game_ui, 0x50);
    return ui && skg::readable(ui, 0xA8) ? ui : nullptr;
}

static int tribe_social_ui_vis(void* ui)
{
    if (!ui || !skg::readable((uint8_t*)ui + 0xC, 4))
        return -1;
    uint8_t* lay = F<uint8_t*>(ui, 0xC);
    if (!lay || !skg::readable(lay + 0x14, 4))
        return -1;
    uint8_t* w = F<uint8_t*>(lay, 0x14);
    return w && skg::readable(w + 0x8C, 1) ? (int)w[0x8C] : -1;
}

static void tribe_social_ui_set_visible(void* ui, bool show)
{
    if (!ui || !a_SocialMeterVis || !skg::readable((uint8_t*)ui + 0xC, 4))
        return;
    uint8_t* lay = F<uint8_t*>(ui, 0xC);
    if (!lay)
        return;
    // SocialMeter_SetVisible (0xE319D0) is: ADD ECX, 0xC; JMP UTFWin::UILayout::SetVisible (0x810630)
    thiscall<void>(a_SocialMeterVis, lay - 0xC, show ? 1 : 0);
}

static void tribe_social_ui_reset(void* ui, uint8_t rel_level)
{
    if (!ui || !skg::readable(ui, 0xA8))
        return;
    // Matches 0xE31510 (reset bar & icons) + 0xE31170 (relation faces)
    if (void* w = F<void*>(ui, 0x84); w && skg::readable(w, 4))
        vcall<void>(w, 0x7C / 4, 1, 1);
    for (uintptr_t off : {0x88u, 0x8Cu, 0x90u, 0x94u, 0x98u, 0xA4u})
        if (void* w = F<void*>(ui, off); w && skg::readable(w, 4))
            vcall<void>(w, 0x7C / 4, 1, 0);
    F<float>(ui, 0x68) = 0.f;
    F<uint8_t>(ui, 0x7C) = 0;
    int left_face = rel_level == 3 ? 3 : 2;
    int right_face = left_face + 1;
    if (void* w = F<void*>(ui, 0x9C); w && skg::readable(w, 4))
        vcall<void>(w, 0x14 / 4, left_face);
    if (void* w = F<void*>(ui, 0xA0); w && skg::readable(w, 4))
        vcall<void>(w, 0x14 / 4, right_face);
}

static void tribe_social_ui_apply_task(void*)
{
    g_gsoc_ui_task_queued = false;
    void* ui = tribe_social_ui();
    if (!ui) {
        if (!g_gsoc.active)
            g_gsoc_ui_open = false;
        return;
    }
    double now = H ? H->time_seconds() : 0.0;
    bool want_open = guest_social_allowed() && is_guest() && active() &&
                     (g_gsoc.active || (g_gsoc_ui_end_at > 0.0 && now < g_gsoc_ui_end_at));
    if (want_open) {
        if (!g_gsoc_ui_open) {
            tribe_social_ui_reset(ui, g_gsoc.rel_level);
            tribe_social_ui_set_visible(ui, true);
            g_gsoc_ui_open = true;
            g_gsoc_ui_outcome = 0;
        }
        F<float>(ui, 0x68) = std::clamp(g_gsoc.progress, 0.f, 1.f);
        if (g_gsoc.outcome == 1 && g_gsoc_ui_outcome != 1) {
            F<float>(ui, 0x68) = 1.f;
            if (void* w = F<void*>(ui, 0xA4); w && skg::readable(w, 4))
                vcall<void>(w, 0x7C / 4, 1, 1); // win icon (0xE31150)
            g_gsoc_ui_outcome = 1;
            g_gsoc_ui_end_at = now + 1.5;
        } else if (g_gsoc.outcome == 2 && g_gsoc_ui_outcome != 2) {
            F<uint8_t>(ui, 0x7C) = 1; // fail drain (0xE31610)
            g_gsoc_ui_outcome = 2;
            g_gsoc_ui_end_at = now + 1.5;
        }
    } else if (g_gsoc_ui_open) {
        tribe_social_ui_set_visible(ui, false);
        g_gsoc_ui_open = false;
        g_gsoc_ui_outcome = 0;
        g_gsoc_ui_end_at = -1.0;
    }
}

static void queue_tribe_social_ui()
{
    if (g_gsoc_ui_task_queued || !H)
        return;
    g_gsoc_ui_task_queued = true;
    H->run_outside_frame(tribe_social_ui_apply_task, nullptr);
}

static void tribe_social_clear(bool hide_ui)
{
    g_gsoc = GuestTribeSocial{};
    g_gsoc_ui_end_at = -1.0;
    g_gsoc_ui_outcome = 0;
    for (auto& e : g_hsoc_riv)
        e = HostSocialEdge{};
    g_guest_bar_tribe = nullptr;
    g_guest_bar_tool_mask = 0xFFFFFFFFu;
    g_guest_bar_cell_card = 0xFFFFFFFFu;
    g_guest_bar_creat_card = 0xFFFFFFFFu;
    if (hide_ui && g_gsoc_ui_open)
        queue_tribe_social_ui();
    else if (!hide_ui)
        g_gsoc_ui_open = false;
}
LIFECYCLE_STATE("tribe.guest_social", lifecycle::kSession | lifecycle::kWorld, &g_guest_social_fix,
                [] { tribe_social_clear(true); }, []() -> size_t { return g_gsoc.active ? 1 : 0; });

struct ActiveSocialSession {
    uint8_t* ss = nullptr;
    void* target_tribe = nullptr;
    std::vector<GuestTribePerf> perfs;
};

static void tribe_social_send_session(double now, void* pt, uint8_t target_pid, bool rivals_on,
                                      const ActiveSocialSession* sess, HostSocialEdge& st)
{
    uint8_t* ss = sess ? sess->ss : nullptr;
    void* target_tribe = sess ? sess->target_tribe : nullptr;
    bool active_now = ss != nullptr;
    uint8_t state = active_now ? (uint8_t)std::clamp(F<int>(ss, 4), 0, 255) : 0;
    uint8_t can_play = active_now ? F<uint8_t>(ss, 0x51) : 0;
    int8_t req_inst = active_now ? (int8_t)std::clamp(F<int>(ss, 0x1DC), -1, 10) : -1;
    void* ui = active_now ? F<void*>(ss, 0xE8) : nullptr;
    float progress = (ui && skg::readable(ui, 0x80)) ? F<float>(ui, 0x68) : 0.f;
    uint8_t ui_failed = (ui && skg::readable(ui, 0x80)) ? F<uint8_t>(ui, 0x7C) : 0;
    const bool use_snap = active_now && tribe_logic::should_isolate_social_session(
                                            rivals_on, pt == player_tribe(), g_live_together_soc_ss != nullptr,
                                            ss == g_live_together_soc_ss);
    if (use_snap) {
        // BUG-1644 / BUG-1863: Read this isolated session's own progress snapshot (never Host's live [ui+0x68]).
        if (auto sit = g_social_snaps.find(ss); sit != g_social_snaps.end()) {
            progress = sit->second.progress;
            ui_failed = sit->second.failed;
        } else {
            progress = 0.0f;
            ui_failed = 0;
        }
    }
    uint8_t outcome = 0;
    if (active_now) {
        // Note: SocialSession state 4 is the pre-performance intro before state 5 (playing), NOT win.
        bool won = (progress >= 1.0f) || (!use_snap && ui && a_PerfSucceeded && thiscall<bool>(a_PerfSucceeded, ui));
        bool failed = (state == 6) || (ui_failed != 0);
        outcome = won ? 1 : failed ? 2 : 0;
    }
    uint8_t rel_level = 2;
    if (active_now && target_tribe && pt && a_RelMgrGet && a_RelCalc && a_RelLevel &&
        skg::readable((uint8_t*)pt + 0x30, 4) && skg::readable((uint8_t*)target_tribe + 0x30, 4)) {
        if (void* rm = skg::cdecl_call<void*>(a_RelMgrGet)) {
            uint32_t pa = F<uint32_t>(pt, 0x30), pb = F<uint32_t>(target_tribe, 0x30);
            float rv = thiscall<float>(a_RelCalc, rm, pb, pa, 0);
            int lv = thiscall<int>(a_RelLevel, rm, rv);
            if (lv == 3)
                rel_level = 3;
        }
    }
    bool edge = (active_now != st.was_active) || (can_play != st.last_can) || (outcome != st.last_out) ||
                (ss != st.last_ss);
    if (!active_now && !st.was_active)
        return;
    if (!edge && now - st.sent_at < 0.1)
        return;
    st.was_active = active_now;
    st.last_can = can_play;
    st.last_out = outcome;
    st.last_ss = ss;
    st.sent_at = now;
    net::Writer w;
    w.u8(tribe_logic::kAnimTribeSocial);
    w.u8(active_now ? 1 : 0);
    w.u8(state);
    w.u8(can_play);
    w.u8(rel_level);
    w.u8((uint8_t)req_inst);
    w.u8(outcome);
    w.f32(progress);
    if (sess) {
        w.u8((uint8_t)sess->perfs.size());
        for (const auto& p : sess->perfs) {
            w.u16(p.id);
            w.u8(p.owner);
            w.u8(p.tool);
            w.u8(p.ready);
        }
    } else {
        w.u8(0);
    }
    // BUG-1720 & BUG-1778 (TRIBE-09): Always route to target_pid so concurrent Together sessions never lock out a 2nd Guest.
    if (edge)
        C.sess->send_reliable_to(target_pid, net::MSG_TRIBE_ANIM, w);
    else
        C.sess->send_unreliable_to(target_pid, net::MSG_TRIBE_ANIM, w);
    g_guest_social_tx++;
}

static void collect_tribe_social_sessions(void* pt, uint8_t default_owner, bool rivals_on,
                                          std::vector<ActiveSocialSession>& out)
{
    out.clear();
    if (!pt)
        return;
    for (void* c : members(pt)) {
        uint8_t o = owner_of(c);
        if (rivals_on && o >= 0xFE)
            o = default_owner;
        uint8_t* ai = (o < 0xFE && skg::readable((uint8_t*)c + 0xB4C, 4)) ? F<uint8_t*>(c, 0xB4C) : nullptr;
        if (!ai || !skg::readable(ai, 0x604) || F<uint32_t>(ai, 0x1D8) != 0xB46E8803u)
            continue;
        uint8_t* blk = F<uint8_t*>(ai, 0x600);
        if (!blk || !skg::readable(blk, 0x1AC))
            continue;
        uint8_t* s = skg::cdecl_call<uint8_t*>(a_SessionGet, F<int>(blk, 0x1A8));
        if (!s || !skg::readable(s, 0x1E4))
            continue;
        ActiveSocialSession* slot = nullptr;
        for (auto& e : out) {
            if (e.ss == s) {
                slot = &e;
                break;
            }
        }
        if (!slot) {
            if (out.size() >= 8)
                continue;
            out.push_back({s, F<void*>(s, 0xC), {}});
            slot = &out.back();
        }
        HEntry* hm = hm_of(c);
        if (!hm || slot->perfs.size() >= 16)
            continue;
        int tool = F<int>(c, kHeldToolOff);
        uint32_t ability_slot = tool == 4 ? 3u : tool == 5 ? 4u : tool == 6 ? 5u : 0u;
        uint8_t ready = ability_slot ? (member_tool_ability_ready(c, ability_slot) ? 1u : 0u) : 0u;
        slot->perfs.push_back({hm->id, o, (uint8_t)std::clamp(tool, 0, 255), ready});
    }
}

// BUG-1986: Find an existing active Together SocialSession on the target's enemy tribe and return a target
// villager within <20 m of session->pos so Spore's 0x00D9F000 merges both players into ONE shared SocialSession.
void* find_together_social_merge_target(void* target)
{
    if (!target || !is_host() || !active() || tribe_rivals::active() || !a_SessionGet)
        return nullptr;
    void* pt = player_tribe();
    if (!pt)
        return nullptr;
    void* target_tribe = nullptr;
    if (is_citizen(target))
        target_tribe = F<void*>(target, kOwnerTribeOff);
    else if (game::noun_id(target) == kTribeNoun)
        target_tribe = target;
    else if (game::noun_id(target) == kHutNoun && skg::readable((const uint8_t*)target + 0x164, 4))
        target_tribe = F<void*>(target, 0x164);
    if (!target_tribe || target_tribe == pt)
        return nullptr;
    std::vector<ActiveSocialSession> sessions;
    collect_tribe_social_sessions(pt, 0, false, sessions);
    for (const auto& sess : sessions) {
        if (!sess.ss || sess.target_tribe != target_tribe || !skg::readable((const uint8_t*)sess.ss, 0xEC))
            continue;
        void* tchief = F<void*>(sess.ss, 0xE4);
        if (tchief && is_citizen(tchief) && !game::is_dead(tchief) && F<void*>(tchief, kOwnerTribeOff) == target_tribe)
            return tchief;
        net::Vec3 spos{F<float>(sess.ss, 0x10), F<float>(sess.ss, 0x14), F<float>(sess.ss, 0x18)};
        void* best = nullptr;
        float best_d = 18.0f;
        for (void* m : members(target_tribe)) {
            if (!m || game::is_dead(m))
                continue;
            float d = net::dist(game::position(m), spos);
            if (d < best_d) {
                best_d = d;
                best = m;
            }
        }
        if (best)
            return best;
    }
    return nullptr;
}

struct SessionAudioCounts {
    int horns = 0;
    int maracas = 0;
    int didg = 0;
};
static std::unordered_map<void*, SessionAudioCounts> g_together_audio_counts;

static void tribe_social_host_tick(double now)
{
    if (!guest_social_allowed() || !is_host() || !C.sess || !C.sess->connected() || !a_SessionGet ||
        game::mode_id() != modes::kTribe)
        return;
    if (tribe_rivals::active()) {
        g_together_audio_counts.clear();
        std::vector<ActiveSocialSession> sessions;
        for (const auto& pl : C.sess->players()) {
            if (pl.id == 0 || pl.id >= 8)
                continue;
            void* gt = tribe_rivals::tribe_of_player(pl.id);
            collect_tribe_social_sessions(gt, pl.id, true, sessions);
            const ActiveSocialSession* pick = sessions.empty() ? nullptr : &sessions[0];
            tribe_social_send_session(now, gt, pl.id, true, pick, g_hsoc_riv[pl.id]);
        }
        return;
    }
    // BUG-1778 (TRIBE-09): Collect all concurrent Together SocialSessions and send each Guest the session
    // containing that Guest's own performers (falling back to the first active session if none match).
    void* pt = player_tribe();
    std::vector<ActiveSocialSession> sessions;
    collect_tribe_social_sessions(pt, 0, false, sessions);
    if (sessions.empty()) {
        g_live_together_soc_ss = nullptr; // BUG-1863: release primary HUD slot once all Together sessions end
        g_together_audio_counts.clear();
    } else {
        // BUG-1986: If a late-joining player brings a new instrument type into an active Together session
        // (state >= 4), re-emit updated EA Snd stem counts so the new instrument joins the mix immediately.
        std::unordered_set<void*> seen_ss;
        for (const auto& sess : sessions) {
            if (!sess.ss || !skg::readable((const uint8_t*)sess.ss + 0x4C, 4))
                continue;
            seen_ss.insert(sess.ss);
            int state = F<int>(sess.ss, 0x4C);
            if (state < 4)
                continue;
            SessionAudioCounts cur{};
            for (const auto& perf : sess.perfs) {
                if (perf.tool == 4)
                    cur.horns++;
                else if (perf.tool == 5)
                    cur.maracas++;
                else if (perf.tool == 6)
                    cur.didg++;
            }
            auto it = g_together_audio_counts.find(sess.ss);
            if (it == g_together_audio_counts.end()) {
                g_together_audio_counts[sess.ss] = cur;
            } else {
                if (cur.horns > it->second.horns)
                    social_audio_emit_prop(0xE491E7A0u, (float)cur.horns);
                if (cur.maracas > it->second.maracas)
                    social_audio_emit_prop(0x40F3A3B0u, (float)cur.maracas);
                if (cur.didg > it->second.didg)
                    social_audio_emit_prop(0x71D8757Fu, (float)cur.didg);
                it->second = cur;
            }
        }
        for (auto it = g_together_audio_counts.begin(); it != g_together_audio_counts.end();)
            it = seen_ss.count(it->first) ? std::next(it) : g_together_audio_counts.erase(it);
    }
    for (const auto& pl : C.sess->players()) {
        if (pl.id == 0 || pl.id >= 8)
            continue;
        const ActiveSocialSession* pick = nullptr;
        for (const auto& sess : sessions) {
            for (const auto& perf : sess.perfs) {
                if (perf.owner == pl.id) {
                    pick = &sess;
                    break;
                }
            }
            if (pick)
                break;
        }
        if (!pick && !sessions.empty())
            pick = &sessions[0];
        tribe_social_send_session(now, pt, pl.id, false, pick, g_hsoc_riv[pl.id]);
    }
}

static void on_tribe_social_msg(net::Reader& r)
{
    uint8_t act = r.u8(), st = r.u8(), can = r.u8(), rel = r.u8(), req = r.u8(), out = r.u8();
    float prog = r.f32();
    uint8_t n = r.u8();
    std::vector<GuestTribePerf> perfs;
    for (int i = 0; i < n && i < 16 && r.ok(); i++) {
        GuestTribePerf p;
        p.id = r.u16();
        p.owner = r.u8();
        p.tool = r.u8();
        p.ready = r.u8();
        perfs.push_back(p);
    }
    if (!r.ok() || !guest_social_allowed() || game::mode_id() != modes::kTribe)
        return;
    g_guest_social_rx++;
    g_gsoc.active = act != 0;
    g_gsoc.state = st;
    g_gsoc.can_play = can;
    g_gsoc.rel_level = rel;
    g_gsoc.req_inst = (int8_t)req;
    g_gsoc.outcome = out;
    g_gsoc.progress = std::isfinite(prog) ? prog : 0.f;
    g_gsoc.rx_at = H->time_seconds();
    g_gsoc.perfs = std::move(perfs);
    queue_tribe_social_ui();
}

static void tribe_social_guest_tick(double now)
{
    if (!guest_social_allowed() || !is_guest() || !active() || game::mode_id() != modes::kTribe)
        return;
    if (g_gsoc.active && now - g_gsoc.rx_at > 2.5) {
        g_gsoc.active = false;
        queue_tribe_social_ui();
    }
    if (g_gsoc_ui_open) {
        if (!g_gsoc.active && (g_gsoc_ui_end_at <= 0.0 || now >= g_gsoc_ui_end_at))
            queue_tribe_social_ui();
        else if (void* ui = tribe_social_ui())
            F<float>(ui, 0x68) = std::clamp(g_gsoc.progress, 0.f, 1.f);
    }
    // BUG-1683 & BUG-1778 (TRIBE-15): Rebuild Guest AbilityBar once whenever (tribe, owned_weap_mask, owned_inst_mask)
    // changes (covering both additions and removals, without churning on misaligned bar + si * 8).
    static double s_bar_check = 0;
    if (now - s_bar_check >= 0.5 && a_BarPtr && a_BarRebuild) {
        s_bar_check = now;
        void* pt = player_tribe();
        if (pt) {
            uint32_t owned_weap_mask = 0;
            uint32_t owned_inst_mask = 0;
            for (void* tool : tribe_tools(pt)) {
                int tt = tool_type(tool);
                if (tt >= 1 && tt <= 3)
                    owned_weap_mask |= (1u << (tt - 1));
                else if (tt >= 4 && tt <= 6)
                    owned_inst_mask |= (1u << (tt - 4));
            }
            uint32_t mask = (owned_weap_mask & 0x7u) | ((owned_inst_mask & 0x7u) << 3);
            uint32_t cell_c = local_cplayer_card(history::kCell);
            uint32_t creat_c = local_cplayer_card(history::kCreature);
            if (pt != g_guest_bar_tribe || mask != g_guest_bar_tool_mask || cell_c != g_guest_bar_cell_card ||
                creat_c != g_guest_bar_creat_card) {
                g_guest_bar_tribe = pt;
                g_guest_bar_tool_mask = mask;
                g_guest_bar_cell_card = cell_c;
                g_guest_bar_creat_card = creat_c;
                queue_bar_rebuild();
            }
        }
    }
}

// ---------------- BUG-1683 / BUG-1643: Guest combat weapon abilities (slots 0..2) & real cooldown sync ----------------
struct GuestCombatState {
    double rx_at = -100.0;
    std::vector<GuestTribePerf> fighters; // tool in 1..3, in_combat implied
};
static GuestCombatState g_gcomb;
static double g_last_combat_cd_tx = 0.0;
LIFECYCLE_STATE(
    "tribe.guest_combat", lifecycle::kSession | lifecycle::kWorld, nullptr,
    [] {
        g_gcomb = GuestCombatState{};
        g_last_combat_cd_tx = 0.0;
    },
    []() -> size_t { return g_gcomb.fighters.size(); });

static float chieftain_native_remaining_cd(void* chief, int ab_type)
{
    int ab_idx = chieftain_ability_index_for_type(chief, ab_type);
    if (ab_idx < 0 || !chieftain_ability_on_native_cd(chief, ab_idx))
        return 0.0f;
    uint8_t* cd = F<uint8_t*>(chief, 0xC28);
    float pct = *(float*)(cd + (size_t)ab_idx * 0x10u + 4);
    float total = chieftain_ability_recharge_sec(chief, ab_idx);
    if (!std::isfinite(pct) || !std::isfinite(total) || total <= 0.0f)
        return 0.0f;
    return std::max(0.0f, (1.0f - std::clamp(pct, 0.0f, 1.0f)) * total);
}

static void host_send_combat_and_cd(uint8_t pid, double now)
{
    if (!is_host() || !active() || pid == 0 || pid >= 8 || !C.sess)
        return;
    const bool rivals_on = tribe_rivals::active();
    void* pt = rivals_on ? tribe_rivals::tribe_of_player(pid) : player_tribe();
    std::vector<GuestTribePerf> fighters;
    if (pt) {
        for (void* c : members(pt)) {
            uint8_t o = owner_of(c);
            if (rivals_on && o >= 0xFE)
                o = pid;
            if (!rivals_on && o != pid && !can_share_chieftain(pid, o))
                continue;
            int tool = F<int>(c, kHeldToolOff);
            if (tool < 1 || tool > 3 || !member_in_combat(c))
                continue;
            HEntry* hm = hm_of(c);
            if (!hm || fighters.size() >= 16)
                continue;
            uint8_t ready = member_tool_ability_ready(c, (uint32_t)(tool - 1)) ? 1u : 0u;
            fighters.push_back({hm->id, o, (uint8_t)tool, ready});
        }
    }
    void* chief = (rivals_on && pt && skg::readable(pt, 0x120)) ? F<void*>(pt, 0x11C) : nullptr;
    net::Writer w;
    w.u8(tribe_logic::kAnimTribeCombat);
    std::string pkey = stable_player_key(pid);
    for (int s = 0; s < tribe_logic::kConsAbilitySlots; s++) {
        int ab_type = tribe_logic::kConsAbilityMin + s;
        float rem = (float)g_cons_cd.remaining_key(pkey, ab_type, now);
        if (!rivals_on)
            rem = std::max(rem, (float)g_cons_cd.shared_remaining(ab_type, now));
        if (rivals_on && chief)
            rem = std::max(rem, chieftain_native_remaining_cd(chief, ab_type));
        w.f32(rem);
    }
    w.u8((uint8_t)fighters.size());
    for (const auto& f : fighters) {
        w.u16(f.id);
        w.u8(f.owner);
        w.u8(f.tool);
        w.u8(f.ready);
    }
    C.sess->send_unreliable_to(pid, net::MSG_TRIBE_ANIM, w);
}

static void tribe_combat_host_tick(double now)
{
    if (!is_host() || !active() || !C.sess || now - g_last_combat_cd_tx < 0.25)
        return;
    g_last_combat_cd_tx = now;
    for (const auto& pl : C.sess->players())
        if (pl.id != 0 && pl.id < 8)
            host_send_combat_and_cd(pl.id, now);
}

static void on_tribe_combat_msg(net::Reader& r)
{
    float cds[tribe_logic::kConsAbilitySlots] = {};
    for (int s = 0; s < tribe_logic::kConsAbilitySlots; s++)
        cds[s] = r.f32();
    uint8_t n = r.u8();
    std::vector<GuestTribePerf> fighters;
    for (uint8_t i = 0; i < n && i < 16 && r.ok(); i++) {
        GuestTribePerf f;
        f.id = r.u16();
        f.owner = r.u8();
        f.tool = r.u8();
        f.ready = r.u8();
        fighters.push_back(f);
    }
    if (!r.ok() || !is_guest() || game::mode_id() != modes::kTribe)
        return;
    double now = H ? H->time_seconds() : 0.0;
    uint8_t me = C.sess ? C.sess->my_id() : 1;
    for (int s = 0; s < tribe_logic::kConsAbilitySlots; s++) {
        float rem = std::isfinite(cds[s]) ? std::clamp(cds[s], 0.0f, 300.0f) : 0.0f;
        int ab_type = tribe_logic::kConsAbilityMin + s;
        if (rem > 0.05f)
            g_guest_cons_cd.mark_used(me, ab_type, now, (double)rem);
        else if (me < tribe_logic::ConsCooldowns::kPlayers)
            g_guest_cons_cd.ready_at[me][s] = 0.0;
    }
    g_gcomb.rx_at = now;
    g_gcomb.fighters = std::move(fighters);
}

static void guest_matching_tool_users(int want_tool, std::vector<uint16_t>& out_ids, bool& has_match, bool& any_ready)
{
    out_ids.clear();
    has_match = any_ready = false;
    if (!C.sess || want_tool < 1 || want_tool > 6)
        return;
    const bool weapon = want_tool <= 3;
    if (weapon && (!H || H->time_seconds() - g_gcomb.rx_at > 2.0))
        return;
    const uint8_t my = C.sess->my_id();
    has_match = tribe_logic::ready_tool_users(
        weapon ? g_gcomb.fighters : g_gsoc.perfs, want_tool,
        [my](uint8_t owner) { return owner == my || can_share_chieftain(my, owner); },
        [](uint16_t id) {
            void* m = member_mirror(id);
            return m && F<uint8_t>(m, kSelectedOff);
        },
        out_ids);
    any_ready = !out_ids.empty();
}

static int SK_CDECL h_BarStatus(int idx)
{
    if (local_play())
        return o_BarStatus(idx);
    if (g_guest_cons_fix && is_host() && active() && !tribe_rivals::active()) {
        int cons_type = tribe_consequence_ability_type(idx);
        if (cons_type) {
            int st = o_BarStatus(idx);
            double now = H ? H->time_seconds() : 0.0;
            bool in_host_click = (cons_type == g_host_cons_bypass_type && now <= g_host_cons_bypass_until);
            if (st == 0 && !in_host_click && g_cons_cd.shared_on_cooldown(cons_type, now))
                return 0xF; // GD-13: cooling down under shared Together party cooldown
            return st;
        }
    }
    if (g_guest_cons_fix && is_guest() && active()) {
        int cons_type = tribe_consequence_ability_type(idx);
        if (cons_type) {
            uint32_t cell_c = local_cplayer_card(history::kCell);
            uint32_t creat_c = local_cplayer_card(history::kCreature);
            void* pt = player_tribe();
            bool has_ch = false;
            if (pt) {
                if (tribe_rivals::active()) {
                    void* ch = skg::readable(pt, 0x120) ? F<void*>(pt, 0x11C) : nullptr;
                    int held = ch ? citizen_held_tool_safe(ch) : 0;
                    has_ch = ch && game::listed(ch, kMemberNoun) && !citizen_knocked_out(ch) &&
                             !(held >= 1 && held <= 6);
                } else {
                    // BUG-1778 / BUG-1857 / BUG-1864: Align Guest bar eligibility with Host's actual check (living non-KO
                    // adult owned by Guest or shared via Shared Chieftain that is NOT holding tool 1..6).
                    uint8_t my = C.sess ? C.sess->my_id() : 0;
                    for (void* m : members(pt)) {
                        uint8_t mo = m ? owner_of(m) : tribe_logic::kNobody;
                        if (m && game::listed(m, kMemberNoun) && (mo == my || can_share_chieftain(my, mo)) &&
                            skg::readable((const uint8_t*)m + kAgeOff, 1) && F<uint8_t>(m, kAgeOff) == 1 &&
                            !citizen_knocked_out(m)) {
                            int held = citizen_held_tool_safe(m);
                            if (!(held >= 1 && held <= 6)) {
                                has_ch = true;
                                break;
                            }
                        }
                    }
                }
            }
            double now = H ? H->time_seconds() : 0.0;
            bool on_cd = g_guest_cons_cd.on_cooldown(C.sess ? C.sess->my_id() : 1, cons_type, now);
            auto res = tribe_logic::validate_consequence_ability(true, cons_type, cell_c, creat_c, pt != nullptr,
                                                                 has_ch, on_cd);
            if (res == tribe_logic::ConsAbilityResult::Allow)
                return 0;
            if (res == tribe_logic::ConsAbilityResult::CardMismatch)
                return 0xA;
            if (res == tribe_logic::ConsAbilityResult::OnCooldown)
                return 0xF;
            return 0xB;
        }
    }
    if (guest_social_allowed() && is_guest() && active()) {
        int slot = tribe_tool_ability_slot(idx);
        if (slot >= 0 && slot <= 2) { // BUG-1683 / BUG-1873: combat weapon abilities (1=Flaming Torches, 2=Stone Axes, 3=Throwing Spears)
            std::vector<uint16_t> ids;
            bool has_match = false, any_ready = false;
            guest_matching_tool_users(tribe_logic::weapon_tool_for_slot((uint32_t)slot), ids, has_match, any_ready);
            return (int)tribe_logic::tribe_weapon_ability_status(true, has_match, any_ready);
        }
        if (g_gsoc.active && slot >= 3 && slot <= 5) {
            std::vector<uint16_t> ids;
            bool has_match = false, any_ready = false;
            guest_matching_tool_users(tribe_logic::instrument_tool_for_slot((uint32_t)slot), ids, has_match, any_ready);
            return (int)tribe_logic::tribe_social_ability_status(true, true, g_gsoc.can_play != 0, has_match, any_ready);
        }
    }
    return o_BarStatus(idx);
}

static bool on_tribe_bar_use(int idx)
{
    if (local_play())
        return false; // while host is away/in editor, execute Consequence abilities and instruments locally
    if (g_guest_cons_fix && is_host() && active() && !tribe_rivals::active()) {
        int cons_type = tribe_consequence_ability_type(idx);
        if (cons_type) {
            double now = H ? H->time_seconds() : 0.0;
            if (g_cons_cd.shared_on_cooldown(cons_type, now))
                return true; // GD-13: block Host activation while shared Together party cooldown is active
            if (o_BarStatus && o_BarStatus(idx) == 0) {
                void* pt = player_tribe();
                void* ch = (pt && skg::readable(pt, 0x120)) ? F<void*>(pt, 0x11C) : nullptr;
                int ab_idx = ch ? chieftain_ability_index_for_type(ch, cons_type) : -1;
                double cd_sec = tribe_logic::consequence_guard_cooldown(chieftain_ability_recharge_sec(ch, ab_idx));
                size_t n_players = C.sess ? C.sess->players().size() : 1;
                double shared_cd = cd_sec * tribe_logic::together_shared_cd_factor(n_players);
                g_cons_cd.mark_used_key(stable_player_key(0), cons_type, now, cd_sec);
                g_cons_cd.mark_shared_used(cons_type, now, shared_cd);
                g_host_cons_bypass_type = cons_type;
                g_host_cons_bypass_until = now + 0.05;
                if (C.sess)
                    for (const auto& pl : C.sess->players())
                        if (pl.id != 0 && pl.id < 8)
                            host_send_combat_and_cd(pl.id, now);
            }
            return false; // allow native Host activation to proceed
        }
    }
    if (g_guest_cons_fix && is_guest() && active()) {
        int cons_type = tribe_consequence_ability_type(idx);
        if (cons_type) {
            (void)guest_request_consequence_ability(cons_type);
            return true;
        }
    }
    if (!guest_social_allowed() || !is_guest() || !active())
        return false;
    int slot = tribe_tool_ability_slot(idx);
    if (slot >= 0 && slot <= 2) { // BUG-1683: Guest combat weapon ability activation
        std::vector<uint16_t> ids;
        bool has_match = false, any_ready = false;
        guest_matching_tool_users(tribe_logic::weapon_tool_for_slot((uint32_t)slot), ids, has_match, any_ready);
        uint32_t st = tribe_logic::tribe_weapon_ability_status(true, has_match, any_ready);
        if (st == 0 && !ids.empty()) {
            send_cmd(tribe_logic::kCmdSocialPlay, ids, slot, {}, {});
            g_guest_social_plays_sent++;
        }
        return true;
    }
    if (!g_gsoc.active || slot < 3 || slot > 5)
        return false;
    std::vector<uint16_t> ids;
    bool has_match = false, any_ready = false;
    guest_matching_tool_users(tribe_logic::instrument_tool_for_slot((uint32_t)slot), ids, has_match, any_ready);
    uint32_t st = tribe_logic::tribe_social_ability_status(true, true, g_gsoc.can_play != 0, has_match, any_ready);
    if (st == 0 && !ids.empty()) {
        send_cmd(tribe_logic::kCmdSocialPlay, ids, slot, {}, {});
        g_guest_social_plays_sent++;
    }
    return true;
}

static std::string guest_social_status()
{
    char b[320];
    void* ui = tribe_social_ui();
    snprintf(b, sizeof b,
             "tribe guest social: fix=%d active=%d state=%u can_play=%u req_inst=%d outcome=%u progress=%.3f "
             "ui_vis=%d perfs=%zu choose_over=%u plays_sent=%u plays_host=%u tx=%u rx=%u bar_rebuilds=%u (BUG-1561)\n",
             (int)g_guest_social_fix, (int)g_gsoc.active, (unsigned)g_gsoc.state, (unsigned)g_gsoc.can_play,
             (int)g_gsoc.req_inst, (unsigned)g_gsoc.outcome, g_gsoc.progress, tribe_social_ui_vis(ui),
             g_gsoc.perfs.size(), g_guest_social_choose_over, g_guest_social_plays_sent, g_guest_social_plays_host,
             g_guest_social_tx, g_guest_social_rx, g_bar_rebuilds);
    return b;
}

// a herd of ours for epics: the epic archetype, no nest, not the avatar's, target size 0 (the
// game's own herds have a target size). prof: of this species (null: any). Checked in the object list.
bool is_epic_herd_of_ours(void* o)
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

// the epic is gone (killed, removed before a save, the session ended): its herd spawns nothing.
// Target size 0 holds; the game enables the herd again after its member died (lane 7: disabled at
// the kill, enabled again within seconds; a disable later stayed), so `enabled` is best effort.
static void epic_herd_release()
{
    if (g_fix_epic_herd && game::alive({g_epic_herd, g_epic_herd_serial, game::kHerdNoun}))
        game::herd_quiet(g_epic_herd);
    g_epic_herd = nullptr;
    g_epic_herd_serial = 0;
}

// epic: a giant of a species on the planet comes to the village (host)
// BUG-0515 (players: "giants only deal 8 damage"): the co-op epic's herd was made by CreateHerd with the
// epic archetype and nothing else: its mDamageMultiplier (+0x158) stayed 1.0, while the game's own epic herd
// of the planet has 15.0 (lab, the 'tribe' fixture's epic, archetype 0xEC4C89F8): the co-op epic hit members
// for 1.5-8 (a normal animal's blows). The herd gets the game's epic herd's multiplier (15 when the planet has
// no epic of its own).
// BUG-0563: the co-op epic took the species of the animal nearest the village: after the live Creature -> Tribe
// change that was the guest's own creature (its puppet of the Creature stage, species of the guest's creation, near
// the host's village where the guest stood): the host fought the guest's creature as an epic monster. The epic's
// species is never a puppet's, a proxy's or a player's creature.
uint32_t g_epic_skipped;
constexpr float kEpicDamageMult = 15.f;
static float game_epic_damage_mult()
{
    struct U {
        float m = 0;
    } u;
    game::for_each_live_object(
        [](void* o, uint32_t noun, void* up) {
            auto* u = (U*)up;
            if (noun != 0x18EB45E || o == g_epic || !is_epic_animal(o))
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

static void* tribe_dom_herd(void* pt)
{
    if (!pt || !skg::readable((uint8_t*)pt + 0x19CC, 4))
        return nullptr;
    return a_GetDomHerd ? thiscall<void*>(a_GetDomHerd, pt) : F<void*>(pt, 0x19CC);
}

bool is_domesticated_animal(void* a, void* pt)
{
    if (!a || !skg::readable(a, 0xB68))
        return false;
    void* h = game::herd_of(a);
    void* dom_h = tribe_dom_herd(pt);
    if (h && dom_h && h == dom_h)
        return true;
    if (h && skg::readable(h, 0x160) &&
        (F<uint32_t>(h, 0x88) == kDomesticatedArchetype || F<int32_t>(h, 0x15C) == kDomesticatedPersonality))
        return true;
    if (F<uint8_t>(a, 0xB65) != 0)
        return true;
    uint32_t pt_pol = pt && skg::readable((uint8_t*)pt + 0x30, 4) ? F<uint32_t>(pt, 0x30) : 0u;
    if (pt_pol && F<uint32_t>(a, 0x30) == pt_pol)
        return true;
    return false;
}

int animal_species_rel(void* a)
{
    if (!a || !a_SpecRelMgrGet || (!o_SpecRelGet && !a_SpecRelGet) || !skg::readable((uint8_t*)a + game::kSpeciesKeyOff, 12))
        return 0;
    void* mgr = skg::cdecl_call<void*>(a_SpecRelMgrGet);
    if (!mgr)
        return 0;
    const void* key = (const uint8_t*)a + game::kSpeciesKeyOff;
    return o_SpecRelGet ? o_SpecRelGet(mgr, key, nullptr, nullptr)
                        : thiscall<int>(a_SpecRelGet, mgr, key, (void*)nullptr, (void*)nullptr);
}

int animal_rel_to_member(void* a, void* member)
{
    if (!a || !a_SpecRelMgrGet || !a_SpecRelGet || !skg::readable((uint8_t*)a + game::kSpeciesKeyOff, 12))
        return 0;
    void* mgr = skg::cdecl_call<void*>(a_SpecRelMgrGet);
    if (!mgr)
        return 0;
    return thiscall<int>(a_SpecRelGet, mgr, (const uint8_t*)a + game::kSpeciesKeyOff, a, member);
}

bool animal_is_hostile_to(void* a, void* member)
{
    if (!a || !member || !a_RelIs2or5)
        return false;
    return thiscall<bool>(a_RelIs2or5, a, member);
}

bool domesticate_animal(void* a, void* pt)
{
    if (!a || !pt || !a_Domesticate)
        return false;
    return skg::cdecl_call<bool>(a_Domesticate, a, pt);
}

bool set_animal_species_rel(void* a, int rel)
{
    if (!a || !a_SpecRelMgrGet || !a_SpecRelRecord || !skg::readable((uint8_t*)a + game::kSpeciesKeyOff, 12))
        return false;
    void* mgr = skg::cdecl_call<void*>(a_SpecRelMgrGet);
    if (!mgr)
        return false;
    uint32_t* rec = thiscall<uint32_t*>(a_SpecRelRecord, (uint8_t*)mgr + 0x20, (const uint8_t*)a + game::kSpeciesKeyOff);
    if (!rec)
        return false;
    rec[0] = (uint32_t)rel;
    return true;
}

static bool herd_marked_friendly(void* h)
{
    return h && skg::readable(h, 0x194) && (F<uint8_t>(h, 0x190) != 0 || F<uint8_t>(h, 0x191) != 0);
}

bool spawn_epic()
{
    void* pt = player_tribe();
    if (!pt || !a_CreateHerd || !a_HerdEnable || !a_CreatureCreate || g_epic)
        return false;
    net::Vec3 tp = tribe_pos(pt);
    // a species already on the planet (the guests have its model): prefer wild non-friendly species (BUG-1542)
    void* prof = nullptr;
    struct Cand {
        void* sp;
        float dist;
        bool dom;
        bool hfr;
        int rel;
    };
    struct Pick {
        net::Vec3 tp;
        void* pt = nullptr;
        std::vector<void*> players;     // BUG-0563: the players' own species (their creatures of the Creature stage)
        std::vector<void*> dom_species; // BUG-1542: species of domesticated pets in the village pen
        std::vector<Cand> cands;
        uint32_t skipped = 0;
    } pick{tp, pt};
    for (auto& pl : C.sess->players())
        if (void* sp = creations::player_species(pl.id))
            pick.players.push_back(sp);
    game::for_each_live_object(
        [](void* a, uint32_t noun, void* u) {
            auto* pk = (Pick*)u;
            if (noun != 0x18EB45E)
                return true;
            void* sp = game::species_profile(a);
            if (!sp)
                return true;
            bool dom = g_fix_epic_hostile && is_domesticated_animal(a, pk->pt);
            if (dom && std::find(pk->dom_species.begin(), pk->dom_species.end(), sp) == pk->dom_species.end())
                pk->dom_species.push_back(sp);
            if (game::is_puppet(a) || npc::is_proxy(a) ||
                std::find(pk->players.begin(), pk->players.end(), sp) != pk->players.end()) {
                pk->skipped++; // a puppet / proxy of ours, or a player's species: never the epic (BUG-0563)
                return true;
            }
            int rel = g_fix_epic_hostile ? animal_species_rel(a) : 0;
            bool hfr = g_fix_epic_hostile && herd_marked_friendly(game::herd_of(a));
            pk->cands.push_back({sp, net::dist(game::position(a), pk->tp), dom, hfr, rel});
            return true;
        },
        &pick);
    int best_tier = 99;
    float bd = 1e9f;
    int best_rel = 0;
    uint32_t skipped_friendly = 0;
    for (const auto& cd : pick.cands) {
        bool dom = cd.dom || (g_fix_epic_hostile &&
                              std::find(pick.dom_species.begin(), pick.dom_species.end(), cd.sp) != pick.dom_species.end());
        int tier = tribe_logic::epic_candidate_tier(g_fix_epic_hostile, dom, cd.hfr, cd.rel);
        if (tier >= 2)
            skipped_friendly++;
        if (tribe_logic::epic_candidate_better(tier, cd.dist, best_tier, bd)) {
            best_tier = tier;
            bd = cd.dist;
            prof = cd.sp;
            best_rel = cd.rel;
        }
    }
    if (!prof)
        return false;
    g_epic_skipped += pick.skipped + (best_tier < 2 ? skipped_friendly : 0u);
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
    F<float>(herd, 0x158) = game_epic_damage_mult(); // mDamageMultiplier, BUG-0515
    if (g_fix_epic_hostile && skg::readable(herd, 0x194)) {
        // BUG-1542: ensure the epic herd is wild and hostile (never domesticated personality 7 or friendly flags)
        F<uint8_t>(herd, 0x84) = 0;
        F<int32_t>(herd, 0x15C) = 0;
        F<uint8_t>(herd, 0x190) = 0;
        F<uint8_t>(herd, 0x191) = 0;
    }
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
    if (g_fix_epic_hostile && skg::readable(c, 0xB68)) {
        F<uint8_t>(c, 0xB65) = 0; // never domesticated
        uint32_t pt_pol = skg::readable((uint8_t*)pt + 0x30, 4) ? F<uint32_t>(pt, 0x30) : 0u;
        if (pt_pol && F<uint32_t>(c, 0x30) == pt_pol)
            F<uint32_t>(c, 0x30) = 0;
        // For wild non-friendly species (tier <= 1) whose unhooked relation to a player tribe member is not already
        // hostile (2 or 5), explicitly set the species relation record to 5 (hostile) so even null-creature callers
        // (e.g. TribeInputStrategy) see the epic's species as hostile without touching friendly/pet species records.
        auto ms = members(pt);
        void* m0 = ms.empty() ? nullptr : ms[0];
        void* rmgr = a_SpecRelMgrGet ? skg::cdecl_call<void*>(a_SpecRelMgrGet) : nullptr;
        const void* key = (const uint8_t*)c + game::kSpeciesKeyOff;
        int unhooked = (rmgr && (o_SpecRelGet || a_SpecRelGet))
                           ? (o_SpecRelGet ? o_SpecRelGet(rmgr, key, c, m0)
                                           : thiscall<int>(a_SpecRelGet, rmgr, key, c, m0))
                           : best_rel;
        if (tribe_logic::epic_should_force_species_hostile(g_fix_epic_hostile, best_tier, unhooked) && rmgr &&
            a_SpecRelRecord) {
            if (uint32_t* rec = thiscall<uint32_t*>(a_SpecRelRecord, (uint8_t*)rmgr + 0x20, key))
                rec[0] = 5;
        }
    }
    g_epic = c;
    g_epic_serial = game::object_serial(c); // BUG-0951
    g_epic_herd = herd;
    g_epic_herd_serial = game::object_serial(herd);
    g_epic_hitters.clear();
    g_epic_player_dmg.clear();
    float cur_hp = std::max(0.0f, game::health(c));
    g_epic_max_hp = std::max(game::max_health(c), cur_hp);
    g_epic_last_hp = cur_hp;
    g_epic_last_hitter = 0xFF;
    g_epics++;
    H->log(M, SK_INFO, "tribe: co-op epic spawned %p species=%08X tier=%d rel=%d skipped_friendly=%u (tribe.epic_hostile=%d)",
           c, game::species_key(c).instance, best_tier, best_rel, skipped_friendly, (int)g_fix_epic_hostile);
    if (C.notice)
        C.notice(i18n::tr("an epic creature comes! together: 80 food"));
    return true;
}

// GD-34 (BUG-1810): Settle HP drop since last check into g_epic_player_dmg for the last valid player attacker.
static void flush_epic_damage(bool dead_now)
{
    if (!g_epic)
        return;
    float cur_hp = dead_now ? 0.0f : std::max(0.0f, game::health(g_epic));
    if (!dead_now) {
        float mh = game::max_health(g_epic);
        if (std::isfinite(mh) && mh > g_epic_max_hp)
            g_epic_max_hp = mh;
        if (std::isfinite(cur_hp) && cur_hp > g_epic_max_hp)
            g_epic_max_hp = cur_hp;
    }
    if (std::isfinite(cur_hp) && std::isfinite(g_epic_last_hp) && cur_hp < g_epic_last_hp) {
        float delta = g_epic_last_hp - cur_hp;
        if (delta > 0.0f && g_epic_last_hitter < tribe_logic::kNobody)
            g_epic_player_dmg[g_epic_last_hitter] += delta;
    }
    if (std::isfinite(cur_hp))
        g_epic_last_hp = cur_hp;
}

// BUG-1926: Save, teardown and damage callbacks can run before the next epic tick.
// Never destroy or credit a new object that happens to occupy the same address.
bool epic_listed()
{
    return game::alive({g_epic, g_epic_serial, 0x18EB45Eu});
}

static void epic_tick(double now)
{
    if (tribe_rivals::active()) // BUG-1554: co-op epic spawning is Together-only
        return;
    if (g_epic) {
        bool listed_now = g_kept_refs_fix ? kept_alive(g_epic, g_epic_serial, 0x18EB45Eu) // (BUG-0951: listed, same object)
                                          : (epic_listed() && game::object_alive(g_epic));
        bool dead_now = listed_now && game::is_dead(g_epic);
        if (listed_now && !dead_now) {
            flush_epic_damage(false);
            g_epic_last_hitter = 0xFF; // HP settled after last TakeDamage
        } else {
            if (dead_now)
                flush_epic_damage(true);
            bool died_in_world = dead_now || g_epic_last_hp <= 0.0f;
            int food = g_fix_epic_players ? tribe_logic::epic_reward_food(g_epic_player_dmg, g_epic_max_hp, died_in_world)
                                          : (g_epic_hitters.size() >= 2 ? 80 : 30);
            if (food > 0) {
                bonus_food(food);
                g_epic_kills++;
                autosave::milestone("an epic killed"); // E2 (BUG-0864)
                if (C.notice) {
                    char b[160];
                    snprintf(b, sizeof b, i18n::tr("epic creature down: +%d food"), food);
                    C.notice(b);
                }
            }
            g_epic = nullptr;
            g_epic_hitters.clear();
            g_epic_player_dmg.clear();
            g_epic_max_hp = 0.0f;
            g_epic_last_hp = 0.0f;
            g_epic_last_hitter = 0xFF;
            epic_herd_release();
            g_epic_next = now + 600;
        }
    }
    if (!g_epic_next)
        g_epic_next = now + 480; // the first one after 8 minutes together
    if (!g_epic && now > g_epic_next && C.sess->players().size() >= 2 && settings::on(settings::kTribeEpic)) { // F3
        g_epic_next = now + 600;
        spawn_epic();
    }
}

// BUG-1858: Stash live co-op epic across Host Tribal Outfitter visits (before_save strips it for save safety,
// and epic_stash_tick restores it seamlessly once Host returns from kEditor/kEdit to kTribe without a 300 s CD
// or "the epic creature went away" toast).
struct StashedEpic {
    bool valid = false;
    bool saw_editor = false;
    game::Key species{};
    net::Vec3 pos{};
    float hp = 0.0f;
    float max_hp = 0.0f;
    std::unordered_set<uint8_t> hitters;
    std::map<uint8_t, float> player_dmg;
    double prev_epic_next = 0.0;
    double stashed_at = 0.0;
    double returned_at = 0.0;
};
static StashedEpic g_epic_stash;
static StashedEpic g_epic_restore_pending;
static bool g_epic_restore_queued = false;
LIFECYCLE_STATE(
    "tribe.epic_stash", lifecycle::kSession, nullptr,
    [] {
        g_epic_stash = StashedEpic{};
        g_epic_restore_pending = StashedEpic{};
        g_epic_restore_queued = false;
    },
    []() -> size_t {
        return (g_epic_stash.valid ? 1 : 0) + (g_epic_restore_pending.valid ? 1 : 0) +
               (g_epic_restore_queued ? 1 : 0);
    });

static bool restore_stashed_epic(const StashedEpic& st)
{
    void* pt = player_tribe();
    if (!pt || !a_CreateHerd || !a_HerdEnable || !a_CreatureCreate || g_epic)
        return false;
    void* prof = st.species.instance ? game::species_by_key(st.species) : nullptr;
    if (!prof && st.species.instance) {
        struct FindSp {
            uint32_t inst;
            void* prof = nullptr;
        } fs{st.species.instance, nullptr};
        game::for_each_object(
            [](void* a, uint32_t noun, void* u) {
                auto* f = (FindSp*)u;
                if (noun == 0x18EB45Eu && game::species_key(a).instance == f->inst) {
                    f->prof = game::species_profile(a);
                    return f->prof == nullptr;
                }
                return true;
            },
            &fs);
        prof = fs.prof;
    }
    if (!prof)
        return false;
    float pp[3] = {st.pos.x, st.pos.y, st.pos.z};
    void* nmgr = game::noun_manager();
    void* herd = g_fix_epic_herd ? epic_herd_find(prof) : nullptr;
    if (herd)
        g_epic_herd_reused++;
    else
        herd = nmgr ? thiscall<void*>(a_CreateHerd, nmgr, pp, prof, 0, false, 0, false) : nullptr;
    if (!herd)
        return false;
    F<uint32_t>(herd, 0x88) = kEpicArchetype;
    F<uint32_t>(herd, 0xF0) = 0;
    F<float>(herd, 0x158) = game_epic_damage_mult();
    if (g_fix_epic_hostile && skg::readable(herd, 0x194)) {
        F<uint8_t>(herd, 0x84) = 0;
        F<int32_t>(herd, 0x15C) = 0;
        F<uint8_t>(herd, 0x190) = 0;
        F<uint8_t>(herd, 0x191) = 0;
    }
    if (g_fix_epic_herd)
        F<float>(herd, 0x34) = pp[0], F<float>(herd, 0x38) = pp[1], F<float>(herd, 0x3C) = pp[2];
    thiscall<void>(a_HerdEnable, herd, true);
    void* c = skg::cdecl_call<void*>(a_CreatureCreate, pp, prof, 1, herd, false, false);
    if (g_fix_epic_herd)
        F<int32_t>(herd, 0xF4) = 0;
    if (!c) {
        if (g_fix_epic_herd)
            game::herd_quiet(herd);
        return false;
    }
    if (g_fix_epic_hostile && skg::readable(c, 0xB68)) {
        F<uint8_t>(c, 0xB65) = 0;
        uint32_t pt_pol = skg::readable((uint8_t*)pt + 0x30, 4) ? F<uint32_t>(pt, 0x30) : 0u;
        if (pt_pol && F<uint32_t>(c, 0x30) == pt_pol)
            F<uint32_t>(c, 0x30) = 0;
    }
    float mh = std::max(game::max_health(c), st.max_hp);
    float want_hp = std::clamp(st.hp, 1.0f, mh > 0.f ? mh : st.hp);
    game::set_health(c, want_hp);
    g_epic = c;
    g_epic_serial = game::object_serial(c);
    g_epic_herd = herd;
    g_epic_herd_serial = game::object_serial(herd);
    g_epic_hitters = st.hitters;
    g_epic_player_dmg = st.player_dmg;
    g_epic_max_hp = mh;
    g_epic_last_hp = want_hp;
    g_epic_last_hitter = 0xFF;
    g_epic_next = st.prev_epic_next;
    H->log(M, SK_INFO, "tribe: restored co-op epic %p after Outfitter visit (hp=%.0f/%.0f, BUG-1858)", c, want_hp, mh);
    return true;
}

static void restore_stashed_epic_task(void*)
{
    g_epic_restore_queued = false;
    if (!g_epic_restore_pending.valid)
        return;
    StashedEpic st = std::move(g_epic_restore_pending);
    g_epic_restore_pending = StashedEpic{};
    if (!is_host() || !C.sess || !C.sess->connected() || game::mode_id() != modes::kTribe)
        return;
    if (world::save_busy() || world::cinematic_playing()) {
        g_epic_stash = std::move(st);
        return;
    }
    if (!restore_stashed_epic(st) && C.notice)
        C.notice(i18n::tr("the epic creature went away"));
}

static void epic_stash_tick(double now)
{
    if (!g_epic_stash.valid)
        return;
    if (!is_host() || !C.sess || !C.sess->connected()) {
        g_epic_stash = StashedEpic{};
        return;
    }
    uint32_t mode = game::mode_id();
    if (mode == modes::kEditor || mode == modes::kEdit) {
        g_epic_stash.saw_editor = true;
        g_epic_stash.returned_at = 0.0;
        return;
    }
    if (mode != modes::kTribe)
        return;
    if (g_epic_stash.saw_editor) {
        if (g_epic_stash.returned_at <= 0.0) {
            g_epic_stash.returned_at = now;
            return;
        }
        if (now - g_epic_stash.returned_at < 0.5 || world::save_busy() || world::cinematic_playing() ||
            g_epic_restore_queued || !H)
            return;
        // BUG-1864: Dispatch epic respawn via run_outside_frame (never synchronously inside Present()).
        g_epic_restore_pending = std::move(g_epic_stash);
        g_epic_stash = StashedEpic{};
        g_epic_restore_queued = true;
        H->run_outside_frame(restore_stashed_epic_task, nullptr);
        return;
    }
    if (now - g_epic_stash.stashed_at >= tribe_logic::kEpicOutfitterGraceSec) {
        g_epic_stash = StashedEpic{};
        if (C.notice)
            C.notice(i18n::tr("the epic creature went away"));
    }
}

// the epic's hitters (animals go through the game's creature damage filter)
void note_animal_hit(void* animal, void* attacker_creature)
{
    if (!animal || animal != g_epic || !epic_listed())
        return;
    flush_epic_damage(false);
    HEntry* ah = hm_of(attacker_creature);
    if (ah) {
        uint8_t o = ah->data.owner;
        if (!g_fix_epic_players || (o < 0xFE && net::is_player(*C.sess, o))) {
            g_epic_hitters.insert(o);
            g_epic_last_hitter = o;
            return;
        }
    }
    g_epic_last_hitter = 0xFE; // NPC/non-player damage: never credit a player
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
    if (!g_spread_fix || !pt || tribe_rivals::active())
        return;
    net::Vec3 centre = tribe_pos(pt);
    std::vector<std::pair<uint8_t, void*>> ch(g_chief.begin(), g_chief.end());
    std::sort(ch.begin(), ch.end());
    for (size_t i = 0; i < ch.size(); i++)
        for (size_t j = i + 1; j < ch.size(); j++) {
            auto key = std::make_pair(ch[i].first, ch[j].first);
            void *a = ch[i].second, *b = ch[j].second;
            bool stacked = current_chief_ref(a) && current_chief_ref(b) &&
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
    if (!g_place_fix || !pt || tribe_rivals::active() || g_place_due == 0 || now < g_place_due)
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
        if (!current_chief_ref(b))
            continue;
        g_place_first.emplace(b, game::position(b)); // (the first look of this window)
        bool close = false;
        for (size_t i = 0; i < ch.size() && !close; i++) {
            void* a = ch[i].second;
            if (i == j || !current_chief_ref(a))
                continue;
            close = net::dist(game::position(a), game::position(b)) <
                    game::bounding_radius(a) + game::bounding_radius(b) + 1.f;
        }
        if (!close)
            continue;
        // a chief that walks, or walked since it was first looked at in this window, moves by its player's
        // orders: not a chief stacked at the arrival (seen: walked next to the host's chief and put 13.8 m away)
        if (drive::speed(game::velocity(b)) >= 0.3f || net::dist(game::position(b), g_place_first[b]) > 1.5f) {
            if (g_placed_now.insert(b).second)
                g_place_walking++;
            continue;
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
uint32_t bt_node(void* c);
uint32_t cur_anim(void* c);
bool g_grab_spot_fix = true;
COOP_FIX("tribe.grab_spot", "BUG-0505", g_grab_spot_fix,
         "tribe: a member that cannot reach its spot at a tool rack is set onto it and takes the tool");
constexpr uint32_t kGrabNode = 0x0462854D;
uint32_t g_grab_spot_moves;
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
    std::vector<void*> watch_tribes;
    if (tribe_rivals::active()) { // BUG-1644: cover all player-owned tribes in Tribe Rivals, not just Host
        for (uint8_t p = 0; p < 8; p++)
            if (void* t = tribe_rivals::tribe_of_player(p))
                if (std::find(watch_tribes.begin(), watch_tribes.end(), t) == watch_tribes.end())
                    watch_tribes.push_back(t);
    } else if (void* pt = player_tribe()) {
        watch_tribes.push_back(pt);
    }
    std::vector<void*> all_m;
    for (void* t : watch_tribes) {
        auto ms = members(t);
        all_m.insert(all_m.end(), ms.begin(), ms.end());
    }
    std::unordered_set<void*> seen;
    for (void* c : all_m) {
        if (game::is_dead(c) || bt_node(c) != kGrabNode)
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
uint32_t g_race_msg;
bool g_race_post, g_race_before;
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
        if (host && guests && C.notice && !chained && !tribe_rivals::active()) { // BUG-1691
            char b[256];
            std::string who = C.sess->name_of(C.sess->my_id());
            if (g_conquer_caption_fix)
                snprintf(b, sizeof b, i18n::tr("%s watches a cinematic: the tribe waits for the OK (or %d s)"),
                         who.c_str(), (int)kVillageCaptionWait);
            else
                snprintf(b, sizeof b, i18n::tr("%s watches a cinematic: the tribe waits for the OK"), who.c_str());
            C.notice(b);
        }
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
            if (C.notice && !tribe_rivals::active()) // BUG-1691
                C.notice(i18n::tr("the caption closed by itself: the tribe goes on"));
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

uintptr_t a_PropInitVec3 = 0; // BUG-1642: App::Property Vector3 stack init for Fishing Action 1
static uintptr_t a_SetupDomHerd = 0; // BUG-1642 / BUG-1660: cTribe_SetupDomesticatedHerd (0x00C90080)

// ---------------- BUG-1642 / BUG-1660: Domesticated pen creation & egg basket (+0x2C0) sync ----------------
static double g_last_pen_eggs_tx = 0.0;
static std::vector<game::LiveRef> g_pending_pen_setups;
static bool g_pen_setup_queued = false;
LIFECYCLE_STATE(
    "tribe.pen_eggs", lifecycle::kSession | lifecycle::kWorld, nullptr,
    [] {
        g_last_pen_eggs_tx = 0.0;
        g_pending_pen_setups.clear();
        g_pen_setup_queued = false;
    },
    []() -> size_t { return g_pending_pen_setups.size(); });

static void flush_pen_setups_task(void*)
{
    g_pen_setup_queued = false;
    if (game::mode_id() != modes::kTribe || !a_SetupDomHerd) {
        g_pending_pen_setups.clear();
        return;
    }
    auto refs = std::move(g_pending_pen_setups);
    g_pending_pen_setups.clear();
    for (const auto& ref : refs) {
        if (!game::alive(ref) || !skg::readable(ref.p, 0x19D0))
            continue;
        if (!F<void*>(ref.p, 0x19CC) && F<void*>(ref.p, 0x2D4)) {
            thiscall<void>(a_SetupDomHerd, ref.p);
            H->log(M, SK_INFO, "tribe: created domesticated pen/egg basket on guest tribe %p (BUG-1642/BUG-1660)", ref.p);
        }
    }
}

static void pen_eggs_host_tick(double now)
{
    if (!is_host() || !active() || now - g_last_pen_eggs_tx < 0.6)
        return;
    g_last_pen_eggs_tx = now;
    std::vector<void*> tribes;
    if (tribe_rivals::active()) {
        for (uint8_t p = 0; p < 8; p++) {
            if (void* t = tribe_rivals::tribe_of_player(p))
                if (std::find(tribes.begin(), tribes.end(), t) == tribes.end())
                    tribes.push_back(t);
        }
    } else if (void* pt = player_tribe()) {
        tribes.push_back(pt);
    }
    if (tribes.empty())
        return;
    net::Writer w;
    w.u8(tribe_logic::kAnimPenEggs);
    w.u8((uint8_t)std::min<size_t>(tribes.size(), 8));
    for (size_t i = 0; i < tribes.size() && i < 8; i++) {
        void* t = tribes[i];
        net::Vec3 p = tribe_pos(t);
        uint8_t has_pen = (skg::readable(t, 0x19D0) && F<void*>(t, 0x19CC) != nullptr) ? 1u : 0u;
        float egg_food = skg::readable(t, 0x2C4) ? tribe_logic::sanitize_pen_egg_food(F<float>(t, 0x2C0)) : 0.0f;
        w.f32(p.x);
        w.f32(p.y);
        w.f32(p.z);
        w.u8(has_pen);
        w.f32(egg_food);
    }
    for (const auto& pl : C.sess->players()) {
        if (pl.id != C.sess->my_id())
            C.sess->send_unreliable_to(pl.id, net::MSG_TRIBE_ANIM, w);
    }
}

static void on_pen_eggs_msg(net::Reader& r)
{
    if (!is_guest() || game::mode_id() != modes::kTribe || local_play())
        return;
    uint8_t n = r.u8();
    if (!r.ok() || n > 8)
        return;
    auto local_tribes = all_tribes();
    for (uint8_t i = 0; i < n; i++) {
        net::Vec3 hp{r.f32(), r.f32(), r.f32()};
        uint8_t has_pen = r.u8();
        float egg_food = tribe_logic::sanitize_pen_egg_food(r.f32());
        if (!r.ok() || !std::isfinite(hp.x) || !std::isfinite(hp.y) || !std::isfinite(hp.z))
            return;
        void* best = nullptr;
        float best_d = 25.0f;
        for (void* lt : local_tribes) {
            float d = net::dist(tribe_pos(lt), hp);
            if (d < best_d) {
                best_d = d;
                best = lt;
            }
        }
        if (!best || !skg::readable(best, 0x19D0))
            continue;
        if (has_pen && !F<void*>(best, 0x19CC) && F<void*>(best, 0x2D4) && a_SetupDomHerd && H) {
            uint32_t ser = game::object_serial(best);
            bool dup = false;
            for (const auto& ref : g_pending_pen_setups)
                if (ref.p == best && ref.serial == ser) {
                    dup = true;
                    break;
                }
            if (!dup)
                g_pending_pen_setups.push_back(game::LiveRef{best, ser, kTribeNoun});
            if (!g_pen_setup_queued) {
                g_pen_setup_queued = true;
                H->run_outside_frame(flush_pen_setups_task, nullptr);
            }
        }
        if (skg::readable(best, 0x2C4))
            F<float>(best, 0x2C0) = egg_food;
    }
}

// ---------------- BUG-1642 Together tool sell + BUG-1662 Planner move/rotate & stance emote ----------------
static bool tool_get_pose(void* tool, net::Vec3& out_pos, net::Quat& out_rot)
{
    void* sp = tool ? game::cast(tool, 0x1186577u) : nullptr;
    if (!sp || !vtable_ok(sp, 0x40))
        return false;
    const float* p = vcall<const float*>(sp, 0x2C / 4);
    const float* q = vcall<const float*>(sp, 0x30 / 4);
    if (!p || !q || !skg::readable(p, 12) || !skg::readable(q, 16))
        return false;
    if (!std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(p[2]) || !std::isfinite(q[0]) ||
        !std::isfinite(q[1]) || !std::isfinite(q[2]) || !std::isfinite(q[3]))
        return false;
    out_pos = {p[0], p[1], p[2]};
    out_rot = {q[0], q[1], q[2], q[3]};
    return true;
}

static bool tool_set_pose(void* tool, const net::Vec3& pos, const net::Quat& rot)
{
    void* sp = tool ? game::cast(tool, 0x1186577u) : nullptr;
    if (!sp || !vtable_ok(sp, 0x40))
        return false;
    if (!std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z) || !std::isfinite(rot.x) ||
        !std::isfinite(rot.y) || !std::isfinite(rot.z) || !std::isfinite(rot.w))
        return false;
    float p[3] = {pos.x, pos.y, pos.z};
    float q[4] = {rot.x, rot.y, rot.z, rot.w};
    vcall<void>(sp, 0x38 / 4, (const float*)p);
    vcall<void>(sp, 0x3C / 4, (const float*)q);
    return true;
}

static double g_last_rotate_tx = -10.0;
static net::Vec3 g_last_rotate_pos{};
static net::Quat g_last_rotate_rot{};
static double g_move_tool_rx_at[8] = {};
LIFECYCLE_STATE(
    "tribe.tool_move_pace", lifecycle::kSession | lifecycle::kWorld, nullptr,
    [] {
        g_last_rotate_tx = -10.0;
        g_last_rotate_pos = {};
        g_last_rotate_rot = {};
        for (double& t : g_move_tool_rx_at)
            t = 0.0;
    },
    []() -> size_t { return 0; });

static void host_broadcast_tool_pose(void* tribe, int kind, const net::Vec3& old_pos, const net::Vec3& new_pos,
                                     const net::Quat& rot, uint8_t skip_pid = 0xFF, bool reliable = true)
{
    if (!is_host() || !active() || !tribe)
        return;
    net::Vec3 tp = tribe_pos(tribe);
    net::Writer w;
    w.u8(tribe_logic::kAnimToolPose);
    w.f32(tp.x); w.f32(tp.y); w.f32(tp.z);
    w.u8((uint8_t)kind);
    w.f32(old_pos.x); w.f32(old_pos.y); w.f32(old_pos.z);
    w.f32(new_pos.x); w.f32(new_pos.y); w.f32(new_pos.z);
    w.f32(rot.x); w.f32(rot.y); w.f32(rot.z); w.f32(rot.w);
    for (const auto& pl : C.sess->players()) {
        if (pl.id != C.sess->my_id() && pl.id != skip_pid) {
            if (reliable)
                C.sess->send_reliable_to(pl.id, net::MSG_TRIBE_ANIM, w);
            else
                C.sess->send_unreliable_to(pl.id, net::MSG_TRIBE_ANIM, w);
        }
    }
}

static void on_tool_pose_msg(net::Reader& r)
{
    if (!is_guest() || game::mode_id() != modes::kTribe || local_play())
        return;
    net::Vec3 tp{r.f32(), r.f32(), r.f32()};
    int kind = (int)r.u8();
    net::Vec3 old_pos{r.f32(), r.f32(), r.f32()};
    net::Vec3 new_pos{r.f32(), r.f32(), r.f32()};
    net::Quat rot{r.f32(), r.f32(), r.f32(), r.f32()};
    auto v3_ok = [](const net::Vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); };
    if (!r.ok() || !tribe_logic::valid_tribe_tool_kind(kind) || !v3_ok(tp) || !v3_ok(old_pos) || !v3_ok(new_pos) ||
        !std::isfinite(rot.x) || !std::isfinite(rot.y) || !std::isfinite(rot.z) || !std::isfinite(rot.w))
        return;
    void* match_tribe = nullptr;
    float best_td = 25.0f;
    for (void* lt : all_tribes()) {
        float d = net::dist(tribe_pos(lt), tp);
        if (d < best_td) {
            best_td = d;
            match_tribe = lt;
        }
    }
    if (!match_tribe)
        return;
    void* best_tool = nullptr;
    float best_d = 1e9f;
    for (void* tool : tribe_tools(match_tribe)) {
        if (tool_type(tool) != kind)
            continue;
        net::Vec3 cur;
        if (!game::object_position(tool, cur))
            continue;
        float d = std::min(net::dist(cur, old_pos), net::dist(cur, new_pos));
        if (d < best_d) {
            best_d = d;
            best_tool = tool;
        }
    }
    if (best_tool)
        tool_set_pose(best_tool, new_pos, rot);
}

static void* planner_held_tool(void* editor)
{
    if (!editor || !skg::readable((const uint8_t*)editor + 0xC4, 4))
        return nullptr;
    void* spatial = F<void*>(editor, 0xC4);
    if (!vtable_ok(spatial, 0xBC))
        return nullptr;
    void* gd = vcall<void*>(spatial, 0xB8 / 4, (uint32_t)0x0116D858u); // kTribeToolTypeId
    return (gd && game::listed(gd, kToolNoun) && skg::readable(gd, 0x1FC)) ? gd : nullptr;
}

static void relay_or_broadcast_tool_move(void* tool, const net::Vec3& old_pos, bool reliable = true)
{
    if (!active() || game::mode_id() != modes::kTribe || !tool || !game::listed(tool, kToolNoun))
        return;
    void* tt = F<void*>(tool, 0x1F8);
    int kind = tool_type(tool);
    if (!tt || !tribe_logic::valid_tribe_tool_kind(kind))
        return;
    net::Vec3 new_pos;
    net::Quat rot;
    if (!tool_get_pose(tool, new_pos, rot))
        return;
    if (is_host()) {
        host_broadcast_tool_pose(tt, kind, old_pos, new_pos, rot, 0xFF, reliable);
    } else if (is_guest() && !local_play()) {
        void* my_t = tribe_rivals::active() ? tribe_rivals::tribe_of_player(C.sess->my_id()) : player_tribe();
        if (tt != my_t)
            return;
        net::Writer w;
        w.u8(tribe_logic::kCmdMoveTool);
        w.u8(0);
        w.u32((uint32_t)kind);
        Target tgt;
        tgt.kind = 2;
        tgt.noun = kToolNoun;
        tgt.pos = old_pos;
        write_target(w, tgt);
        w.f32(new_pos.x); w.f32(new_pos.y); w.f32(new_pos.z);
        w.f32(rot.x); w.f32(rot.y); w.f32(rot.z); w.f32(rot.w);
        w.u8(reliable ? 1u : 0u); // BUG-1778 (TRIBE-14): optional trailing is_final (1 = final Drop, 0 = Rotate)
        if (reliable)
            C.sess->send_reliable_to(0, net::MSG_TRIBE_CMD, w);
        else
            C.sess->send_unreliable_to(0, net::MSG_TRIBE_CMD, w);
        g_cmds_sent++;
    }
}

using CommunityEditorDrop_t = int(SK_THISCALL*)(void*, int, int);
static CommunityEditorDrop_t o_CommunityEditorDrop = nullptr;
static int SK_THISCALL h_CommunityEditorDrop(void* editor, int a1, int a2)
{
    void* tool = (active() && game::mode_id() == modes::kTribe) ? planner_held_tool(editor) : nullptr;
    uint32_t ser = tool ? game::object_serial(tool) : 0;
    net::Vec3 old_pos{};
    net::Quat old_rot{};
    bool had = tool && tool_get_pose(tool, old_pos, old_rot);
    int res = o_CommunityEditorDrop(editor, a1, a2);
    if (had && game::alive(game::LiveRef{tool, ser, kToolNoun}))
        relay_or_broadcast_tool_move(tool, old_pos, true);
    return res;
}

using CommunityEditorRotate_t = int(SK_THISCALL*)(void*, int, int);
static CommunityEditorRotate_t o_CommunityEditorRotate = nullptr;
static int SK_THISCALL h_CommunityEditorRotate(void* editor, int a1, int a2)
{
    void* tool = (active() && game::mode_id() == modes::kTribe) ? planner_held_tool(editor) : nullptr;
    uint32_t ser = tool ? game::object_serial(tool) : 0;
    net::Vec3 old_pos{};
    net::Quat old_rot{};
    bool had = tool && tool_get_pose(tool, old_pos, old_rot);
    int res = o_CommunityEditorRotate(editor, a1, a2);
    if (had && game::alive(game::LiveRef{tool, ser, kToolNoun})) {
        // BUG-1720: Throttle drag-rotation pose updates to ~10 Hz + epsilon and send unreliably (Drop sends reliable).
        net::Vec3 cur_pos{};
        net::Quat cur_rot{};
        double now = H ? H->time_seconds() : 0.0;
        if (tool_get_pose(tool, cur_pos, cur_rot)) {
            float pd = net::dist(cur_pos, g_last_rotate_pos);
            float dot = std::fabs(cur_rot.x * g_last_rotate_rot.x + cur_rot.y * g_last_rotate_rot.y +
                                  cur_rot.z * g_last_rotate_rot.z + cur_rot.w * g_last_rotate_rot.w);
            if (tribe_logic::should_send_rotate_pose(now, g_last_rotate_tx, pd, dot)) {
                g_last_rotate_tx = now;
                g_last_rotate_pos = cur_pos;
                g_last_rotate_rot = cur_rot;
                relay_or_broadcast_tool_move(tool, old_pos, false);
            }
        }
    }
    return res;
}

void guest_relay_together_sell(int kind)
{
    if (!is_guest() || !active() || tribe_rivals::active() || !tribe_logic::valid_tribe_tool_kind(kind))
        return;
    net::Writer w;
    w.u8(tribe_logic::kCmdSellTool);
    w.u8(0);
    w.u32((uint32_t)kind);
    write_target(w, {});
    w.f32(0.f); w.f32(0.f); w.f32(0.f);
    C.sess->send_reliable_to(0, net::MSG_TRIBE_CMD, w);
    g_cmds_sent++;
    H->log(M, SK_INFO, "tribe: guest relayed Together tool shack sell kind=%d (BUG-1642)", kind);
}

bool host_sell_together_tool(uint8_t from, int kind)
{
    if (!is_host() || !active() || tribe_rivals::active() || from == 0 || !tribe_logic::valid_tribe_tool_kind(kind))
        return false;
    void* pt = player_tribe();
    if (!pt)
        return false;
    for (void* tool : tribe_tools(pt)) {
        if (tool_type(tool) == kind) {
            if (!together_tool_can_modify(from, tool)) {
                notify_tool_shack_denied(from); // GD-56: refuse non-owner Guest selling another player's shack
                return false;
            }
            if (remove_tool(tool)) {
                H->log(M, SK_INFO, "tribe: removed Together tool shack kind=%d sold by guest %u (BUG-1642)", kind,
                       (unsigned)from);
                return true;
            }
        }
    }
    return false;
}

bool host_move_tool_ex(uint8_t from, int kind, const net::Vec3& old_pos, const net::Vec3& new_pos,
                       const net::Quat& rot, bool is_final)
{
    if (!is_host() || !active() || from == 0 || from >= 8 || !tribe_logic::valid_tribe_tool_kind(kind))
        return false;
    // BUG-1720 & BUG-1778 (TRIBE-14): Per-player rate limit on intermediate Rotate (20 Hz); bypass on final Drop.
    double now = H ? H->time_seconds() : 0.0;
    if (!tribe_logic::allow_move_tool_rx(now, g_move_tool_rx_at[from], is_final))
        return false;
    if (!is_final)
        g_move_tool_rx_at[from] = now;
    const bool rivals_on = tribe_rivals::active();
    void* owner_tribe = rivals_on ? tribe_rivals::tribe_of_player(from) : player_tribe();
    if (!owner_tribe)
        return false;
    net::Vec3 tp = tribe_pos(owner_tribe);
    if (!tribe_logic::valid_tool_move_pos(tp.x, tp.y, tp.z, new_pos.x, new_pos.y, new_pos.z))
        return false;
    void* best = nullptr;
    float best_d = 1e9f;
    for (void* tool : tribe_tools(owner_tribe)) {
        if (tool_type(tool) != kind)
            continue;
        net::Vec3 cur;
        if (!game::object_position(tool, cur))
            continue;
        float d = net::dist(cur, old_pos);
        if (d < best_d) {
            best_d = d;
            best = tool;
        }
    }
    if (!best)
        return false;
    if (!rivals_on && !together_tool_can_modify(from, best)) {
        // GD-56: refuse non-owner Guest moving another player's shack; snap visual pose back on final drop.
        if (is_final) {
            net::Vec3 cp{};
            net::Quat cq{};
            if (tool_get_pose(best, cp, cq))
                host_broadcast_tool_pose(owner_tribe, kind, new_pos, cp, cq, 0, true);
            notify_tool_shack_denied(from);
        }
        return false;
    }
    if (!tool_set_pose(best, new_pos, rot))
        return false;
    host_broadcast_tool_pose(owner_tribe, kind, old_pos, new_pos, rot, from, is_final);
    return true;
}

bool host_move_tool(uint8_t from, int kind, const net::Vec3& old_pos, const net::Vec3& new_pos, const net::Quat& rot)
{
    return host_move_tool_ex(from, kind, old_pos, new_pos, rot, false);
}

using TribeUISetStance_t = void(SK_THISCALL*)(void*, int, bool);
static TribeUISetStance_t o_TribeUISetStance = nullptr;
static void SK_THISCALL h_TribeUISetStance(void* ui, int stance, bool play_audio)
{
    o_TribeUISetStance(ui, stance, play_audio);
    if (!is_guest() || !active() || local_play() || game::mode_id() != modes::kTribe)
        return;
    // BUG-1662: Relay stance cheer/threaten emote to Host so Host runs BT_PostStimulus(0, 8) on Guest's selected members.
    uint8_t me = C.sess->my_id();
    std::vector<uint16_t> ids;
    g_guest.mirrors.for_each([&](GEntry& e_) {
        if (e_.ref.p && e_.data.owner == me && !game::is_dead(e_.ref.p) && F<uint8_t>(e_.ref.p, kSelectedOff))
            ids.push_back(e_.id);
    });
    if (!ids.empty())
        send_cmd(tribe_logic::kCmdStanceEmote, ids, stance, {}, {});
}

bool host_stance_emote(uint8_t from, int stance, const std::vector<uint16_t>& ids)
{
    if (!is_host() || !active() || from == 0 || !a_BTPostStimulus || (stance != 0 && stance != 1))
        return false;
    void* sender_tribe = tribe_rivals::active() ? tribe_rivals::tribe_of_player(from) : player_tribe();
    if (!sender_tribe)
        return false;
    int ran = 0;
    for (uint16_t id : ids) {
        HEntry* hm = g_host.members.find(id);
        void* c = hm ? hm->ref.p : nullptr;
        if (!c || hm->data.owner != from || !hm_alive(hm->ref) || game::is_dead(c) || F<void*>(c, kOwnerTribeOff) != sender_tribe)
            continue;
        if (!skg::readable((uint8_t*)c + 0xB4C, 4))
            continue;
        uint8_t* ai = F<uint8_t*>(c, 0xB4C);
        if (!ai || !skg::readable(ai + 8, 0x20))
            continue;
        thiscall<void*>(a_BTPostStimulus, ai + 8, 0u, 8u, 5.0f, (void*)nullptr);
        ran++;
    }
    return ran > 0;
}

// ---------------- BUG-1661: Off-camera Flying Fish deterministic Host spawn + BUG-1643 Trap sync ----------------
static uintptr_t a_BundleMgrGet = 0;
static uintptr_t a_BundleCreate = 0;
static double g_last_traps_tx = 0.0;
static std::vector<net::Vec3> g_pending_guest_traps;
static bool g_guest_traps_queued = false;
LIFECYCLE_STATE(
    "tribe.traps_sync", lifecycle::kSession | lifecycle::kWorld, nullptr,
    [] {
        g_last_traps_tx = 0.0;
        g_pending_guest_traps.clear();
        g_guest_traps_queued = false;
    },
    []() -> size_t { return g_pending_guest_traps.size(); });

static void flush_bm_unenchant_task(void*)
{
    g_bm_unenchant_queued = false;
    if (!is_host() || game::mode_id() != modes::kTribe) {
        g_pending_bm_unenchant.clear();
        g_pending_bm_chief_fx.clear();
        return;
    }
    auto animals = std::move(g_pending_bm_unenchant);
    auto chiefs = std::move(g_pending_bm_chief_fx);
    g_pending_bm_unenchant.clear();
    g_pending_bm_chief_fx.clear();
    for (const auto& cref : chiefs) {
        if (game::alive(cref))
            game::stop_effect(cref.p, 0x1D491515u);
    }
    // If cTribeUI+0x94 is currently empty and already has capacity, hand non-domesticated animals to Spore's
    // native cTribeUI::Update expiry pass (which also calls ReselectBT 0x00C04440); otherwise un-enchant directly.
    void* ui = a_TribeUIGet_early ? skg::cdecl_call<void*>(a_TribeUIGet_early) : nullptr;
    void** vec_b = (ui && skg::readable((const uint8_t*)ui + 0x94, 12) && skg::readable((const uint8_t*)ui + 0x1A0, 4))
                       ? F<void**>(ui, 0x94)
                       : nullptr;
    void** vec_e = vec_b ? F<void**>(ui, 0x98) : nullptr;
    void** vec_cap = vec_b ? F<void**>(ui, 0x9C) : nullptr;
    size_t ui_cap = (vec_b && vec_e == vec_b && vec_cap && vec_cap > vec_b) ? (size_t)(vec_cap - vec_b) : 0;
    size_t ui_pushed = 0;
    for (const auto& item : animals) {
        const auto& aref = item.animal;
        if (!game::alive(aref) || game::is_dead(aref.p))
            continue;
        bool is_dom = skg::readable((const uint8_t*)aref.p + 0xB65, 1) && F<uint8_t>(aref.p, 0xB65) != 0;
        if (!is_dom && ui_pushed < ui_cap && vtable_ok(aref.p, 0x08)) {
            vcall<void>(aref.p, 0); // AddRef for intrusive_ptr in cTribeUI+0x94
            vec_b[ui_pushed++] = aref.p;
        } else {
            void* live_tribe = game::alive(item.tribe) ? item.tribe.p : nullptr;
            unenchant_beastmaster_animal(aref.p, live_tribe);
        }
    }
    if (ui_pushed > 0 && ui && vec_b) {
        F<void**>(ui, 0x98) = vec_b + ui_pushed;
        F<float>(ui, 0x1A0) = 0.0f; // expires on the very next native cTribeUI::Update tick
    }
}

static void beastmaster_host_tick(double now)
{
    if (!is_host() || !active() || !tribe_rivals::active())
        return;
    bool queued_any = false;
    for (size_t owner = 1; owner < 8; owner++) {
        auto& bm = g_beastmaster[owner];
        if (bm.animals.empty() && bm.expires_at <= 0.0)
            continue;
        bm.animals.erase(
            std::remove_if(bm.animals.begin(), bm.animals.end(),
                           [](const game::LiveRef& r) { return !game::alive(r) || game::is_dead(r.p); }),
            bm.animals.end());
        bool chief_dead = !game::alive(bm.chief) || game::is_dead(bm.chief.p);
        if (now >= bm.expires_at || chief_dead || bm.animals.empty()) {
            for (const auto& r : bm.animals)
                g_pending_bm_unenchant.push_back({r, bm.tribe});
            if (game::alive(bm.chief))
                g_pending_bm_chief_fx.push_back(bm.chief);
            bm = BeastmasterState{};
            queued_any = true;
        }
    }
    if (queued_any && H && !g_bm_unenchant_queued &&
        (!g_pending_bm_unenchant.empty() || !g_pending_bm_chief_fx.empty())) {
        g_bm_unenchant_queued = true;
        H->run_outside_frame(flush_bm_unenchant_task, nullptr);
    }
}

static void flush_flying_fish_task(void*)
{
    g_fish_task_queued = false;
    if (!is_host() || game::mode_id() != modes::kTribe || !a_BundleMgrGet || !a_BundleCreate) {
        g_pending_fish_tasks.clear();
        return;
    }
    auto centers = std::move(g_pending_fish_tasks);
    g_pending_fish_tasks.clear();
    void* bmgr = skg::cdecl_call<void*>(a_BundleMgrGet);
    void* ground = (bmgr && skg::readable((const uint8_t*)bmgr + 0x1C, 4)) ? F<void*>(bmgr, 0x1C) : nullptr;
    void* cont = ground ? (uint8_t*)ground + 0x34 : nullptr;
    if (!cont)
        return;
    for (const auto& center : centers) {
        // BUG-1716: Project 4 bundle offsets onto planet surface tangent basis and snap to ground_radius.
        auto ring = tribe_logic::flying_fish_ring_positions(center.x, center.y, center.z, 2.5f);
        for (const auto& rp : ring) {
            void* b = thiscall<void*>(a_BundleCreate, bmgr, 5.0f, cont, 1); // type 1 = fish bundle
            if (!b)
                continue;
            net::Vec3 bp{rp.x, rp.y, rp.z};
            float gr = game::ground_radius(bp);
            float blen = std::sqrt(bp.x * bp.x + bp.y * bp.y + bp.z * bp.z);
            if (gr > 1.0f && blen > 1.0f) {
                float s = gr / blen;
                bp = {bp.x * s, bp.y * s, bp.z * s};
            }
            if (void* sp = game::cast(b, 0x1186577u); sp && vtable_ok(sp, 0x40)) {
                float p[3] = {bp.x, bp.y, bp.z};
                vcall<void>(sp, 0x38 / 4, (const float*)p);
            }
        }
        H->log(M, SK_INFO, "tribe: deterministic off-camera Flying Fish spawn at (%.1f,%.1f,%.1f) (BUG-1661/BUG-1716)",
               center.x, center.y, center.z);
    }
}

static void flying_fish_host_tick(double now)
{
    if (!is_host() || !active() || g_pending_fish_spawns.empty())
        return;
    bool queued_any = false;
    for (auto it = g_pending_fish_spawns.begin(); it != g_pending_fish_spawns.end();) {
        if (it->spawned) {
            it = g_pending_fish_spawns.erase(it);
            continue;
        }
        if (now < it->trigger_at) {
            ++it;
            continue;
        }
        // BUG-1720: Defer a_BundleCreate outside SK_EV_FRAME (Present thread).
        if (g_pending_fish_tasks.size() < 8) {
            g_pending_fish_tasks.push_back(it->pos);
            queued_any = true;
        }
        it = g_pending_fish_spawns.erase(it);
    }
    if (queued_any && H && !g_fish_task_queued) {
        g_fish_task_queued = true;
        H->run_outside_frame(flush_flying_fish_task, nullptr);
    }
}

static void traps_host_tick(double now)
{
    if (!is_host() || !active() || !C.sess || now - g_last_traps_tx < 0.8)
        return;
    g_last_traps_tx = now;
    std::vector<net::Vec3> positions;
    for (auto it = g_trap_owners.begin(); it != g_trap_owners.end();) {
        if (!game::listed(it->first, 0x061494BEu) || game::object_serial(it->first) != it->second.trap_serial) {
            it = g_trap_owners.erase(it);
            continue;
        }
        net::Vec3 p;
        if (game::object_position(it->first, p) && positions.size() < 24)
            positions.push_back(p);
        ++it;
    }
    // BUG-1716: Send n=0 reliably once when transitioning from non-empty to empty so Guests destroy final ghost traps.
    auto dec = tribe_logic::decide_trap_sync(positions.size(), g_traps_had_any);
    if (!dec.send)
        return;
    net::Writer w;
    w.u8(tribe_logic::kAnimTribeTraps);
    w.u8((uint8_t)positions.size());
    for (const auto& p : positions) {
        w.f32(p.x);
        w.f32(p.y);
        w.f32(p.z);
    }
    for (const auto& pl : C.sess->players())
        if (pl.id != C.sess->my_id()) {
            if (dec.reliable)
                C.sess->send_reliable_to(pl.id, net::MSG_TRIBE_ANIM, w);
            else
                C.sess->send_unreliable_to(pl.id, net::MSG_TRIBE_ANIM, w);
        }
}

static void flush_guest_traps_task(void*)
{
    g_guest_traps_queued = false;
    if (!is_guest() || game::mode_id() != modes::kTribe || !o_TribeTrapCreate) {
        g_pending_guest_traps.clear();
        return;
    }
    auto want = std::move(g_pending_guest_traps);
    g_pending_guest_traps.clear();
    // Prune dead proxies and destroy live proxies absent from Host's authoritative `want` list (BUG-1716).
    for (auto it = g_guest_trap_proxies.begin(); it != g_guest_trap_proxies.end();) {
        if (!game::alive(*it)) {
            it = g_guest_trap_proxies.erase(it);
            continue;
        }
        net::Vec3 lp;
        bool matched = false;
        if (game::object_position(it->p, lp)) {
            for (const auto& wp : want) {
                if (net::dist(lp, wp) < 3.0f) {
                    matched = true;
                    break;
                }
            }
        }
        if (!matched) {
            game::destroy_instance(it->p);
            it = g_guest_trap_proxies.erase(it);
            continue;
        }
        ++it;
    }
    for (const auto& wp : want) {
        bool found = false;
        for (const auto& ref : g_guest_trap_proxies) {
            net::Vec3 lp;
            if (game::object_position(ref.p, lp) && net::dist(lp, wp) < 3.0f) {
                found = true;
                break;
            }
        }
        if (found || g_guest_trap_proxies.size() >= 24)
            continue;
        void* nm = game::noun_manager();
        if (nm)
            if (void* trap = o_TribeTrapCreate(nm)) {
                if (void* sp = game::cast(trap, 0x1186577u); sp && vtable_ok(sp, 0x40)) {
                    float p[3] = {wp.x, wp.y, wp.z};
                    vcall<void>(sp, 0x38 / 4, (const float*)p);
                }
                g_guest_trap_proxies.push_back(game::LiveRef{trap, game::object_serial(trap), 0x061494BEu});
            }
    }
}

static void on_tribe_traps_msg(net::Reader& r)
{
    if (!is_guest() || game::mode_id() != modes::kTribe || local_play())
        return;
    uint8_t n = r.u8();
    if (!r.ok() || n > 24)
        return;
    std::vector<net::Vec3> pts;
    for (uint8_t i = 0; i < n && r.ok(); i++) {
        net::Vec3 p{r.f32(), r.f32(), r.f32()};
        if (std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z))
            pts.push_back(p);
    }
    if (!r.ok())
        return;
    g_pending_guest_traps = std::move(pts);
    if (H && !g_guest_traps_queued) {
        g_guest_traps_queued = true;
        H->run_outside_frame(flush_guest_traps_task, nullptr);
    }
}

// BUG-1854: Tribal stage crisis detection for Host autosave deferral.
double g_member_any_dmg_at = -1e9;
static double g_hut_last_dmg_at = -1e9;
static void* g_hut_last_ptr = nullptr;
static float g_hut_last_hp = -1.f;
LIFECYCLE_STATE(
    "tribe.autosave_crisis", lifecycle::kSession | lifecycle::kWorld, nullptr,
    [] {
        g_member_any_dmg_at = -1e9;
        g_hut_last_dmg_at = -1e9;
        g_hut_last_ptr = nullptr;
        g_hut_last_hp = -1.f;
    },
    []() -> size_t { return 0; });

static void update_hut_dmg_watch(void* pt, double now)
{
    void* h = pt && skg::readable(pt, 0x36C) ? F<void*>(pt, 0x368) : nullptr;
    if (!h || !skg::readable(h, 0x15C)) {
        g_hut_last_ptr = nullptr;
        g_hut_last_hp = -1.f;
        return;
    }
    float hp = F<float>(h, 0x120 + 0x38);
    if (h == g_hut_last_ptr && std::isfinite(hp) && std::isfinite(g_hut_last_hp) && g_hut_last_hp > 0.f &&
        hp < g_hut_last_hp - 0.5f)
        g_hut_last_dmg_at = now;
    g_hut_last_ptr = h;
    g_hut_last_hp = std::isfinite(hp) ? hp : -1.f;
}

const char* autosave_crisis_reason()
{
    if (!g_ok || !H || game::mode_id() != modes::kTribe)
        return nullptr;
    void* pt = player_tribe();
    if (!pt)
        return nullptr;
    double now = H->time_seconds();
    update_hut_dmg_watch(pt, now);
    bool go = gameover_why(pt) != 0;
    bool in_combat = false;
    size_t living = 0;
    for (void* c : members(pt)) {
        if (!c)
            continue;
        if (!citizen_knocked_out(c))
            living++;
        if (member_in_combat(c))
            in_combat = true;
    }
    bool recent_dmg = (now - g_member_any_dmg_at < 15.0) || (now - g_hut_last_dmg_at < 15.0);
    float hut_hp = -1.f, hut_max_hp = 0.f;
    void* h = skg::readable(pt, 0x36C) ? F<void*>(pt, 0x368) : nullptr;
    if (h && skg::readable(h, 0x15C)) {
        hut_hp = F<float>(h, 0x120 + 0x38);
        hut_max_hp = F<float>(h, 0x120 + 0x2C);
    }
    float food = 999.f;
    if (vtable_ok(pt, 0xA8))
        food = (float)vcall<int>(pt, 0xA4 / 4);
    size_t nplayers = (C.sess && C.sess->connected()) ? std::max<size_t>(1, C.sess->players().size()) : 1;
    return tribe_logic::autosave_crisis_reason(go, in_combat, recent_dmg, hut_hp, hut_max_hp, living, nplayers, food);
}

static void coop_tick(double now)
{
    chiefs_tick();
    if (!is_host()) {
        village_caption_tick(now); // BUG-0983
        tribe_social_guest_tick(now); // BUG-1561
    }
    if (is_host()) {
        update_hut_dmg_watch(player_tribe(), now); // BUG-1854
        village_caption_tick(now);
        grab_spot_tick(now);
        spread_chiefs(now);
        place_chiefs(now);
        duet_tick(now);
        tribe_social_host_tick(now); // BUG-1561
        tribe_combat_host_tick(now); // BUG-1683 / BUG-1643
        pen_eggs_host_tick(now);     // BUG-1642 / BUG-1660
        beastmaster_host_tick(now);  // BUG-1716
        flying_fish_host_tick(now);  // BUG-1661 / BUG-1716
        traps_host_tick(now);        // BUG-1643 / BUG-1716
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
    a_TribeAbilities = H->sym("SporeCoop::TribeAbilities");
    a_CreatureAbilityIndex = H->sym("SporeCoop::Creature_AbilityIndex");
    a_BTPostStimulus = H->sym("SporeCoop::BT_PostStimulus");
    a_BarPtr = H->sym("SporeCoop::AbilityBar_ptr");
    a_BarRebuild = H->sym("SporeCoop::AbilityBar_Rebuild");
    a_BarAbility = H->sym("SporeCoop::AbilityBar_Ability");
    a_BarStatus = H->sym("SporeCoop::AbilityBar_Status");
    a_AbilityUse = H->sym("SporeCoop::Ability_Use");
    a_SocialMeterVis = H->sym("SporeCoop::SocialMeter_SetVisible");
    a_PerfSucceeded = H->sym("SporeCoop::TribePerformance_Succeeded");
    a_TribeUIGet = H->sym("SporeCoop::cTribeUI_Get");
    a_RelMgrGet = H->sym("Simulator::cRelationshipManager::Get");
    a_RelCalc = H->sym("Simulator::cRelationshipManager::CalculateRelationship");
    a_RelLevel = H->sym("Simulator::cRelationshipManager::GetRelationshipLevel");
    a_CreateHerd = H->sym("Simulator::cGameNounManager::CreateHerd");
    a_HerdEnable = H->sym("Simulator::cHerd::SetEnabled");
    a_CreatureCreate = H->sym("Simulator::cCreatureAnimal::Create");
    a_SpecRelMgrGet = H->sym("Simulator::cSpeciesRelationshipManager::Get");
    a_SpecRelGet = H->sym("Simulator::cSpeciesRelationshipManager::GetRelationship");
    a_SpecRelRecord = H->sym("SporeCoop::SpeciesRelationMap_Record");
    a_RelIs2or5 = H->sym("SporeCoop::cCreature_RelationIs2or5");
    a_GetDomHerd = H->sym("Simulator::cTribe::GetDomesticatedAnimalsHerd");
    a_Domesticate = H->sym("SporeCoop::DomesticateAnimal");
    a_SetupDomHerd = H->sym("SporeCoop::cTribe_SetupDomesticatedHerd"); // BUG-1642 / BUG-1660
    a_BundleMgrGet = H->sym("Simulator::cBundleManager::Get");          // BUG-1661
    a_BundleCreate = H->sym("Simulator::cBundleManager::CreateBundles"); // BUG-1661
    if (uintptr_t a = H->sym("SporeCoop::CommunityEditor_Drop")) // BUG-1662
        H->hook_create(M, (void*)a, (void*)h_CommunityEditorDrop, (void**)&o_CommunityEditorDrop);
    if (uintptr_t a = H->sym("SporeCoop::CommunityEditor_Rotate")) // BUG-1662
        H->hook_create(M, (void*)a, (void*)h_CommunityEditorRotate, (void**)&o_CommunityEditorRotate);
    if (uintptr_t a = H->sym("SporeCoop::TribeUI_SetStance")) // BUG-1662
        H->hook_create(M, (void*)a, (void*)h_TribeUISetStance, (void**)&o_TribeUISetStance);
    // BUG-1988: Live co-op epic stripping now runs in-place inside savestrip's save_start/save_end/save_filter
    // instead of destroying g_epic via spaceext::on_save(before_save).
    if (a_CitizenTD)
        H->hook_create(M, (void*)a_CitizenTD, (void*)h_CitizenTD, (void**)&o_CitizenTD);
    if (a_HealTick && a_PatientOf)
        H->hook_create(M, (void*)a_HealTick, (void*)h_HealTick, (void**)&o_HealTick);
    if (a_SpecRelGet)
        H->hook_create(M, (void*)a_SpecRelGet, (void*)h_SpecRelGet, (void**)&o_SpecRelGet);
    if (a_BarStatus) // BUG-1561
        H->hook_create(M, (void*)a_BarStatus, (void*)h_BarStatus, (void**)&o_BarStatus);
    social::set_tribe_bar_use(on_tribe_bar_use); // BUG-1561
    H->log(M, SK_INFO, "tribe co-op: citizen damage %s, heal %s, duet %s, guest_social %s, epic %s", a_CitizenTD ? "on" : "off",
           a_HealTick && a_PatientOf ? "on" : "off", a_SessionGet ? "on" : "off",
           a_BarStatus && a_TribeAbilities && a_CreatureAbilityIndex ? "on" : "off",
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
        if (o < 0xFE && o != me && !can_share_chieftain(me, o) && F<uint8_t>(c, kSelectedOff)) {
            vcall<int>((uint8_t*)c + 0xC0, 0x54 / 4, 0); // SetSelected(false)
            g_unselected++;
        }
    }
}

FrameTool g_frame_tool;
static void frame_tool_run()
{
    FrameTool f = g_frame_tool;
    g_frame_tool.armed = false;
    void* t = f.ix >= 0 && f.ix < (int)g_guest.local_tribe_of.size() ? g_guest.local_tribe_of[f.ix] : nullptr;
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
// C3 (BUG-1142): the one held-command pump of busy_model.h (Tribe's row: held, run after kSettle s back in the stage)
static busy_model::HeldPump g_held;
static const busy_model::Row& held_row() { return *busy_model::row_of(stage_epoch::index_of(modes::kTribe)); }
PLAYER_STATE("tribe.held_cmds", [](uint8_t id) { g_held.forget(id); }, // BUG-0422 / BUG-0693: a leaver's held commands
             [](uint8_t id) -> size_t { return g_held.held_of(id); });
static uint32_t g_cmd_world; // BUG-0693: the save this game last played the stage in (modes::current_world)

TribeHunt g_th;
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
std::string tribe_hunt_status()
{
    char b[400];
    bool l = g_th.hit && game::listed(g_th.hit, kCitizenNoun) && game::object_serial(g_th.hit) == g_th.hit_serial;
    net::Vec3 q = l ? game::position(g_th.hit) : net::Vec3{};
    GEntry* it = g_guest.mirrors.find(g_th.id);
    net::Vec3 want = it ? it->data.pos : net::Vec3{};
    GEntry* gi = l ? gm_of(g_th.hit) : nullptr;
    snprintf(b, sizeof b, "tribe reuse target=%p mirror=%u left=%d tries=%d hit=%p alive=%d own_tribe=%d pos=(%.2f %.2f %.2f) "
             "host_member=(%.2f %.2f %.2f) bound_as=%d stale=%u refused=%u ring=%d ring_order=%d kept_stale=%u\n",
             (void*)g_th.target, g_th.id, g_th.left, g_th.tries, g_th.hit, (int)l,
             (int)(l && tribe_holding(g_th.hit) == player_tribe()), q.x, q.y, q.z, want.x, want.y, want.z,
             gi ? (int)gi->id : -1, g_guest.stale, g_guest.remove_refused,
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
        net::Vec3 p = tribe_pos(t);
        H->log(M, SK_INFO, "tribe: the village at (%.0f %.0f %.0f) made during play gets the ground stamp a load gives it: id %u (BUG-0947)",
               p.x, p.y, p.z, F<uint32_t>(t, kTribeStampOff));
    }
    seen.swap(next);
}

void tick(double now)
{
    // BUG-1700: Per-frame recovery clear outside native hooks in case a Win32 SEH unwind skipped restore.
    g_spoof_get_player_tribe = nullptr;
    g_spoof_player_tribe = nullptr;
    g_bt_current_tribe = nullptr;
    tribe_hunt_tick();
    if (is_guest() || g_go_paused)
        gameover_guest_tick(now); // BUG-0960 (also outside Tribe: the wait ends there)
    if (is_guest())
        pause_net_tick(now); // BUG-1101
    foreign_note_tick(now); // BUG-1087
    if (g_frame_tool.armed && is_guest())
        frame_tool_run();
    village_stamps_tick(now); // BUG-0947
    species_tick(now);        // BUG-1271 (also after the session: the members the mod changed go back)
    if (game::mode_id() == modes::kTribe) {
        hand_repair_tick(now); // BUG-1335
        if (g_ok)
            theme_tick(); // BUG-1496
    }
    tribe_rivals::tick_any_stage(now); // RTS-05 / BUG-1564: Creature-stage pack snapshot & mode-exit cleanup
    epic_stash_tick(now); // BUG-1858: track Host Outfitter visit & restore stashed epic upon return
    if (!active())
        return;
    g_cmd_world = modes::current_world();
    // BUG-0693: the commands that came while this game was away run once the stage settled again (a load, an editor)
    g_held.tick(held_row(), game::mode_id() == modes::kTribe, modes::current_world(), now, [](const net::HeldCommands::Cmd& c) {
        net::Reader r(c.bytes.data(), c.bytes.size());
        H->log(M, SK_INFO, "tribe: a command of player %u held while away runs now", c.from);
        host_command(c.from, r);
    });
    drop_foreign_selection();
    away_conquest_tick(now); // BUG-0879 (guest)
    if (is_host() && game::mode_id() == modes::kTribe)
        away_goal_tick(now); // BUG-1492
    if (is_host())
        host_tick(now);
    else if (is_guest()) {
        away_tree_end_tick(); // BUG-1084
        guest_tick(now);
        held_items_tick(now); // BUG-0906
    }
    coop_tick(now);
    tribe_rivals::tick(now); // WP-R4 (BUG-1548)
}

uint32_t g_rx, g_rx_skipped, g_resets;

void on_message(uint8_t type, uint8_t from, net::Reader& r)
{
    if (!g_ok)
        return;
    if (type == net::MSG_TRIBE_STATE) {
        g_rx++;
        if (!is_guest() || game::mode_id() != modes::kTribe)
            g_rx_skipped++;
    }
    if (type == net::MSG_TRIBE_STATE && is_guest() && game::mode_id() == modes::kTribe && !g_state_hold)
        guest_state(r);
    else if (type == net::MSG_TRIBE_CMD && is_host() && game::mode_id() == modes::kTribe)
        host_command(from, r);
    else if (type == net::MSG_TRIBE_CMD && is_host() && g_cmd_hold_fix && r.left()) { // BUG-0693: run when back
        g_held.hold(held_row(), from, r.cur(), r.left(), g_cmd_world, H->time_seconds());
        H->log(M, SK_INFO, "tribe: a command of player %u held: this game is not in Tribe (mode %08X)", from, game::mode_id());
    } else if (type == net::MSG_TRIBE_ANIM && is_guest()) { // C7 (BUG-1160): the host's members' animations and waits
        uint8_t kind = r.u8();
        if (r.ok() && kind == tribe_logic::kAnimTribeSocial) { // BUG-1561: Tribal social session state sync
            on_tribe_social_msg(r);
            return;
        }
        if (r.ok() && kind == tribe_logic::kAnimPenEggs) { // BUG-1642 / BUG-1660: domesticated pen + egg basket sync
            on_pen_eggs_msg(r);
            return;
        }
        if (r.ok() && kind == tribe_logic::kAnimToolPose) { // BUG-1662: tool shack move/rotate pose sync
            on_tool_pose_msg(r);
            return;
        }
        if (r.ok() && kind == tribe_logic::kAnimTribeCombat) { // BUG-1683 / BUG-1643: weapon combat + real cooldown sync
            on_tribe_combat_msg(r);
            return;
        }
        if (r.ok() && kind == tribe_logic::kAnimTribeTraps) { // BUG-1643: visual trap positions sync
            on_tribe_traps_msg(r);
            return;
        }
        if (r.ok() && kind == tribe_logic::kAnimTribeProjectile) { // BUG-1855: cosmetic spear/torch projectile replay
            on_tribe_projectile_msg(r);
            return;
        }
        if (r.ok() && kind == tribe_logic::kAnimTribeEvent) { // BUG-1855: whitelisted Tribal event log alert relay
            on_tribe_event_msg(r);
            return;
        }
        if (r.ok() && kind == tribe_logic::kAnimTribeMaxHp) { // BUG-1856: host member max HP ratio sync
            on_tribe_max_hp_msg(r);
            return;
        }
        if (r.ok() && kind == tribe_logic::kAnimTribeSocialAudio) { // BUG-1986: Tribal social 0x03CDD1A9 audio prop relay
            on_tribe_social_audio_msg(r);
            return;
        }
        if (!r.ok() || !wire::tribe_anim::is_tribe_kind(kind)) {
            g_anim_rx_bad++;
            return;
        }
        g_anim_rx_new++;
        on_member_anims(kind, r); // (it decides per kind whether it applies outside Tribe: wire::tribe_anim::any_mode)
    }
}

// BUG-0217: forget the co-op mechanics' pointers of a world that is gone (no game call: the
// objects are freed). The epic and its herd are no longer ours to destroy or quiet.
// tribe.chiefs gates only the chief and pincer part; the epic part has its own switch
// (tribe.epic_herd) and runs whatever tribe.chiefs says (BUG-0214: one bug per switch)
static void forget_world_tables()
{
    g_saved_chiefs.clear();
    g_saved_epic = {};
    g_together_audio_counts.clear();
    g_own_sel_n = 0;
    ff_clear_orders(); // BUG-0899
    g_epic_blows.clear(); // BUG-0515 diagnostics: keys are animals of the world left
    g_healer_limiter.clear(); // GD-11
    g_duet_prev_prog.clear(); // GD-30
    g_chief_invuln_until.clear(); // GD-31
    g_member_last_dmg.clear();    // GD-31
    g_cons_unequip_notice_at.clear(); // GD-13
    g_host_cons_bypass_type = 0;
    g_host_cons_bypass_until = -1e9;
    if (g_fix_chiefs) {
        g_chief_scale.clear();
        g_chief.clear();
        g_chief_saved.clear();
        g_pincer.clear();
        g_pincer_told.clear();
    }
    g_epic = nullptr;
    g_epic_herd = nullptr;
    g_epic_herd_serial = 0;
    g_epic_hitters.clear();
    g_epic_player_dmg.clear();
    g_epic_max_hp = 0.0f;
    g_epic_last_hp = 0.0f;
    g_epic_last_hitter = 0xFF;
    g_epic_stash = StashedEpic{}; // BUG-1858
    g_epic_restore_pending = StashedEpic{}; // BUG-1864
    g_epic_restore_queued = false;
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

// BUG-1988: In-place savestrip compaction of the live co-op epic (g_epic) inside savestrip::h_SaveGame.
// Removes g_epic from g_epic_herd's member vector and marks it in g_strip_now so SaveGame writes nullptr for it
// (absent from .spo saves and shared worlds), then restores it back into g_epic_herd synchronously in save_end().
// Keeps the live nearby epic completely uninterrupted across Ctrl+S Quicksave, Pause->Save, Autosave, Share, and Outfitter.
static bool epic_save_strip_start()
{
    g_saved_epic = {};
    if (!g_ok || !g_fix_epic_herd || !is_host() || !g_epic || !epic_listed() || game::mode_id() != modes::kTribe)
        return false;
    game::LiveRef epic_ref = game::live_ref(g_epic, 0x18EB45Eu);
    game::LiveRef herd_ref{g_epic_herd, g_epic_herd_serial, game::kHerdNoun};
    if (!game::alive(epic_ref))
        return false;
    uint8_t prev_enabled = 0;
    if (game::alive(herd_ref) && skg::readable((uint8_t*)g_epic_herd + 0x40, 12)) {
        void** b = F<void**>(g_epic_herd, 0x40);
        void**& e = F<void**>(g_epic_herd, 0x44);
        if (b && e > b && (size_t)(e - b) <= 64 && !IsBadWritePtr(b, (size_t)((uint8_t*)e - (uint8_t*)b))) {
            void** w = b;
            for (void** p = b; p != e; ++p) {
                if (*p != g_epic)
                    *w++ = *p;
            }
            for (void** p = w; p != e; ++p)
                *p = nullptr;
            e = w;
        }
        if (skg::readable((uint8_t*)g_epic_herd + 0x218, 1)) {
            prev_enabled = F<uint8_t>(g_epic_herd, 0x218);
            F<uint8_t>(g_epic_herd, 0x218) = 0;
        }
        if (skg::readable((uint8_t*)g_epic_herd + 0xF4, 4))
            F<int32_t>(g_epic_herd, 0xF4) = 0;
    }
    g_strip_now.insert(g_epic);
    g_saved_epic = {herd_ref, epic_ref, prev_enabled, true};
    g_epic_saved_out++;
    H->log(M, SK_INFO, "tribe: stripped live co-op epic %p in-place from save (kept live in world, BUG-1988)", g_epic);
    return true;
}

static void epic_save_strip_end()
{
    if (!g_saved_epic.valid)
        return;
    if (game::mode_id() == modes::kTribe && game::alive(g_saved_epic.herd) && game::alive(g_saved_epic.epic)) {
        void* herd = g_saved_epic.herd.p;
        void* epic = g_saved_epic.epic.p;
        if (skg::readable((uint8_t*)herd + 0x40, 12)) {
            void** b = F<void**>(herd, 0x40);
            void**& e = F<void**>(herd, 0x44);
            void** cap = F<void**>(herd, 0x48);
            bool present = false;
            if (b && e >= b && (size_t)(e - b) <= 64) {
                for (void** p = b; p != e; ++p)
                    if (*p == epic) {
                        present = true;
                        break;
                    }
            }
            if (!present && b && e >= b && cap > e && !IsBadWritePtr(e, sizeof(void*)))
                *e++ = epic;
        }
        if (skg::readable((uint8_t*)herd + 0x218, 1))
            F<uint8_t>(herd, 0x218) = g_saved_epic.prev_enabled;
    }
    g_saved_epic = {};
}

// Legacy debug hook (coop.tribe epic save): keep symbol for diagnostics; live saves strip g_epic in-place (BUG-1988).
void before_save()
{
    if (!g_ok || !g_fix_epic_herd || !g_epic || game::mode_id() != modes::kTribe)
        return;
    if (epic_listed())
        game::destroy_creature(g_epic);
    g_epic = nullptr;
    g_epic_hitters.clear();
    g_epic_player_dmg.clear();
    g_epic_max_hp = 0.0f;
    g_epic_last_hp = 0.0f;
    g_epic_last_hitter = 0xFF;
    epic_herd_release();
    g_epic_saved_out++;
}

void on_session_end()
{
    ff_clear_orders(); // BUG-0899
    tribe_social_clear(true); // BUG-1561
    g_cons_cd.clear();        // BUG-1564
    g_guest_cons_cd.clear();  // BUG-1564
    took_clear(); // BUG-1522
    g_test_gone.clear();
    g_away_pending.clear(); // BUG-1492
    g_held.clear(); // BUG-0693
    g_hold_seen.clear(); // BUG-0906
    for (auto& [c, d] : g_detached) // BUG-0667 / BUG-1995: restore only while both citizen and tribe live
        if (game::alive(d.citizen) && game::alive(d.tribe))
            restore_body_tribe(d.citizen.p, d.tribe.p);
    g_detached.clear();
    g_bt_frozen.clear();
    g_bt_freeze_at.clear();
    g_bt_local.clear(); // (g_left_tribe stays until the world goes: its citizens are torn down later)
    theme_session_end(); // BUG-0568, BUG-1496: the relay's slots stop here
    party_forget(); // BUG-0646
    baby_forget(); // BUG-0671
    clear_coop_tables(true);
    g_host.split_for.clear();
    g_host.members.clear();
    g_guest.mirrors.for_each([](GEntry& e) { // BUG-0946: no air hold left on a mirror (a pointer compare only)
        if (e.data.air)
            game::air_hold(e.ref.p, false);
    });
    g_guest.mirrors.clear();
    g_npc_tribe_made.clear(); // BUG-0381
    g_npc_tribe_tried.clear();
    g_host.dealt = 0;
    if (g_world_map_fix)
        g_guest.local_tribe_of.clear(); // BUG-0672: the old world's tribes are freed; the next tribe state maps the new ones
}
LIFECYCLE_HOOK("tribe.session", lifecycle::kSessionEnd, -50, [](const lifecycle::Ctx&) { on_session_end(); }, true); // C2 (BUG-1141): end_session

// a world of the Tribe stage is gone (a load, a received world, the stage left, the game-over
// bounce back): every pointer of it is forgotten, with no game call (BUG-0217: no longer through
// on_session_end, whose restoring clear would touch the old world if the order ever changed)
void on_world_change()
{
    g_cons_cd.clear();        // BUG-1564
    g_guest_cons_cd.clear();  // BUG-1564
    took_clear(); // BUG-1522: the taken members' tribes are freed with the world
    g_test_gone.clear();
    g_away_pending.clear(); // BUG-1492 (a conquest of the old world)
    theme_forget(); // BUG-0568
    party_forget(); // BUG-0646
    baby_forget(); // BUG-0671
    g_resets++;
    g_mclaims_serial = 0; // E1 (BUG-1154): the claims of the world loaded now come from the store again
    g_member_claim.clear();
    g_member_flags.clear();
    g_members_matched = false;
    forget_world_tables(); // every citizen of the old world is freed: nothing to restore
    g_detached.clear(); // (BUG-0667: freed with the world)
    g_left_tribe.clear();
    g_bt_local.clear();
    g_host.split_for.clear();
    g_host.members.clear();
    g_guest.mirrors.for_each([](GEntry& e) { // BUG-0946: no air hold left on a mirror (a pointer compare only)
        if (e.data.air)
            game::air_hold(e.ref.p, false);
    });
    g_guest.mirrors.clear();
    g_npc_tribe_made.clear(); // BUG-0381
    g_npc_tribe_tried.clear();
    g_host.dealt = 0;
}

// BUG-1721: Reset cumulative NPC mirror cap and clear raw-pointer/world tracking tables on session end & world change.
LIFECYCLE_STATE(
    "tribe.lifecycle_tables", lifecycle::kSession | lifecycle::kWorld, nullptr,
    [] {
        g_npc_tribes_made = 0;
        g_hold_seen.clear();
        g_bt_frozen.clear();
        g_bt_freeze_at.clear();
        g_ours_c.clear();
        g_ours_t.clear();
        g_hand_repair.clear();
        g_unmapped_since.clear();
        g_conq_seen.clear();
        g_stack_since.clear();
        g_grab_watch.clear();
    },
    []() -> size_t {
        return g_hold_seen.size() + g_bt_frozen.size() + g_bt_freeze_at.size() + g_ours_c.size() + g_ours_t.size() +
               g_hand_repair.size() + g_unmapped_since.size() + g_conq_seen.size() + g_stack_since.size() +
               g_grab_watch.size();
    });

// BUG-0217: which Tribe world is open. Before, any frame without the stage's local entity (every
// editor: no adapter) counted as a world change, so an editor visit dropped the live co-op epic
// untracked into the share save that follows. C2 (BUG-1141): world_id.h is the one answer (the stage
// counter: a load, a received world, another stage; leaving Tribe for a mode that is not an editor;
// another player tribe object or save file in the stage); coop.cpp fires the hook below.
uint32_t g_world_checks_fired;

// C2 (BUG-1141): the Tribe world that was open changed or closed (world_id.h fires it; an editor
// visit keeps it, decision 2)
LIFECYCLE_HOOK("tribe.world", lifecycle::kWorldChange, -50, [](const lifecycle::Ctx& c) {
    if (c.from_stage != stage_epoch::index_of(modes::kTribe))
        return;
    g_world_checks_fired++;
    if (g_ok)
        H->log(M, SK_INFO, "tribe: the world changed (%s, epoch %u)", world_id::why_name((world_id::Why)c.why),
               game::stage_epoch(modes::kTribe));
    on_world_change();
}, true);
// the Tribe world's root object for world_id.h (coop.cpp): the player tribe, null outside Tribe
const void* world_anchor()
{
    if (!g_ok || game::mode_id() != modes::kTribe)
        return nullptr;
    if (tribe_rivals::perspective_swapped())
        if (void* orig = tribe_rivals::orig_player_tribe())
            return orig;
    return player_tribe();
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
    if (!active())
        return;
    const bool rivals_on = tribe_rivals::active();
    for (void* t : owned_tribes()) {
        for (void* c : members(t)) {
            uint8_t o = owner_of(c);
            if (o == 0xFF && rivals_on) {
                uint8_t to = tribe_rivals::owner_of_tribe(t);
                if (to < 0xFE)
                    o = to;
            }
            if (o != 0xFF && o != 0xFE)
                fn(c, o, user);
        }
    }
}

void for_each_tracked(void (*fn)(const TrackMember& m, void* user), void* user)
{
    if (!active())
        return;
    if (is_host()) {
        g_host.members.for_each([&](HEntry& e_) {
            void* const c = e_.ref.p;
            HMember& hm = e_.data;
            if (hm.owner < 0xFE && hm_ok(e_))
                fn({e_.id, hm.owner, c, nullptr, drive::speed(game::velocity(c)), 0, nullptr}, user);
        });
        return;
    }
    double now = H->time_seconds();
    g_guest.mirrors.for_each([&](GEntry& e_) {
        const uint16_t id = e_.id;
        GMember& g = e_.data;
        if (g.owner >= 0xFE || !mirror_ok(e_) || now - g.seen > 3.0) // (BUG-0955)
            return;
        fn({id, g.owner, e_.ref.p, &g.aim, g.aim_speed, (uint16_t)g.ds.teleports, &g.ds.drawn}, user);
    });
}

std::string member_brief(void* c)
{
    if (!c || !game::listed(c, kMemberNoun) || !skg::readable(c, 0x1040))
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
    g_guest.mirrors.for_each([&](GEntry& e_) {
        const uint16_t id = e_.id;
        GMember& g = e_.data;
        if (!mirror_ok(e_) || now - g.seen > 3.0 || g.buf.empty()) // (BUG-0955)
            return;
        snprintf(k, sizeof k, "a%u", (unsigned)id);
        fn(k, g.aim, user);
        snprintf(k, sizeof k, "r%u", (unsigned)id);
        fn(k, g.buf.raw_lead(now), user);
        snprintf(k, sizeof k, "l%u", (unsigned)id);
        fn(k, net::Vec3{(float)g.buf.late_behind(now), g.buf.lead_off() ? 1.f : 0.f, g.ds.last_err}, user);
        // BUG-1451: the walk's bound and speeds: lead_speed, the walk speed, the raw lead's (-1: the raw lead drives)
        snprintf(k, sizeof k, "m%u", (unsigned)id);
        fn(k, net::Vec3{g.diag_lead_speed, g.aim_speed, g.lead_sp}, user);
        // and the late lead's rate, held (1: keep_lost's marked teleports), the smoothing's offset (m)
        snprintf(k, sizeof k, "h%u", (unsigned)id);
        fn(k, net::Vec3{g.buf.late_rate(), g.ds.held ? 1.f : 0.f, g.buf.smooth_off()}, user);
        // and the game's own walk: the mirror's velocity, how fast it moved it from the last placing (m/s), the walk speed
        // given (-1: the target's)
        snprintf(k, sizeof k, "v%u", (unsigned)id);
        fn(k, net::Vec3{g.diag_game_walk, g.diag_walked, g.diag_walk_speed}, user);
    });
}

static std::string audit_status()
{
    char b[400];
    snprintf(b, sizeof b,
             "tribe audit 0.7.17: away_goal fix=%d missions=%u pending=%u retries=%u (BUG-1492); elsewhere_anims fix=%d "
             "dropped=%u (BUG-1495); theme_end ended=%u later=%u lost=%u (BUG-1496); air_released=%u (BUG-1493)\n",
             (int)g_away_goal_fix, g_away_goals, (unsigned)g_away_pending.size(), g_away_retries, (int)g_elsewhere_anims_fix,
             g_elsewhere_anims_dropped, g_theme_ended, g_theme_later_n, g_theme_lost, g_air_released);
    return b + took_status();
}

std::string status()
{
    char b[1024];
    if (C.sess && C.sess->role() == net::Role::Host)
        snprintf(b, sizeof b, "tribe(host): members=%u cmds_done=%u rejected=%u gifts=%u unselected=%u bodies_sent=%u village_captions_closed=%u member_moves=%u/%u cmd_gone=%u guest_missions=%u\n",
                 (unsigned)g_host.members.size(), g_cmds_done, g_cmds_rejected, g_gifts, g_unselected, g_host.bodies_sent, g_village_captions_closed,
                 g_member_moves, g_member_moves_unowned, g_cmd_gone, g_guest_missions);
    if (C.sess && C.sess->role() == net::Role::Host) { // E1 (BUG-1154)
        char c[240];
        snprintf(c, sizeof c, "claims: fix=%d serial=%u members=%u matched=%d from_disk=%u held=%u moved=%u at_join=%d/%u\n",
                 (int)g_owners_fix, g_mclaims_serial, (unsigned)g_member_claim.size(), (int)g_members_matched, g_mclaims_read,
                 g_mclaims_held, g_mclaims_moved, (int)g_claims_at_join, g_claims_join_forced);
        strncat(b, c, sizeof b - strlen(b) - 1);
    } else
        snprintf(b, sizeof b,
                 "tribe(guest): mirrors=%u spawned=%u removed=%u cmds_sent=%u rx=%u skipped=%u resets=%u "
                 "local_tribes=%u player_tribe=%p unselected=%u incomplete=%u older_chunks=%u ai_skipped=%u/%u away_orders=%u local=%d mirror_walks=%u timed=%u "
                 "npc_tribes_made=%u failed=%u mirror_grounded=%u ours=%u/%u save_stripped=%u/%u forms_blocked=%u forms_run=%u unmapped_removed=%u bodies_detached=%u teardown_restored=%u slot_null_skipped=%u teardown_tribe_back=%u teardown_bt_emptied=%u map_stale_skipped=%u join_bodies=%u mirrors_grown=%u away_trees_ended=%u\n",
                 (unsigned)g_guest.mirrors.size(), g_guest.spawned, g_guest.removed, g_cmds_sent, g_rx, g_rx_skipped, g_resets,
                 (unsigned)all_tribes().size(), player_tribe(), g_unselected, g_guest.snap.incomplete, g_guest.snap.older, g_bt_skipped, g_bt_calls, g_away_orders, (int)local_play(),
                 g_mirror_walks, g_mirror_timed, g_npc_tribes_made, g_npc_tribes_failed, g_mirror_grounded, (unsigned)g_ours_c.size(),
                 (unsigned)g_ours_t.size(), g_save_stripped, g_save_saves, g_forms_blocked, g_forms_run, g_unmapped_removed, g_bodies_detached, g_teardown_restored, g_slot_null_skipped, g_teardown_tribe_back,
                 g_teardown_bt_emptied, g_map_stale_skipped, g_join_bodies, g_mirrors_grown, g_away_trees_ended);
    std::string out = b;
    out += ff_status();
    // C1 / C4 (BUG-1140, BUG-1143): the tables and the snapshot receiver
    // BUG-1460: dead mirrors kept still (tribe.body_still), make-way calls of tribe-less citizens left out (makeway_null)
    snprintf(b, sizeof b, "tribe bodies: still fix=%d stilled=%u | makeway_null fix=%d skipped=%u\n", (int)g_body_still_fix,
             g_bodies_stilled, (int)g_makeway_null_fix, g_makeway_null_skipped.load(std::memory_order_relaxed));
    out += b;
    out += "tribe registry: " + g_host.members.status() + "; " + g_guest.mirrors.status() + "\n";
    snprintf(b, sizeof b, "tribe snapshot rx: chunks=%u bad=%u older=%u cut=%u incomplete=%u abandoned=%u complete=%u generation=%u\n",
             g_guest.snap.chunks_in, g_guest.snap.bad, g_guest.snap.older, g_guest.snap.cut, g_guest.snap.incomplete, g_guest.snap.abandoned,
             g_guest.snap.complete, g_guest.snap.generation);
    out += b;
    if (!g_last_cmd.empty())
        out += "tribe last order: " + g_last_cmd + "\n";
    out += "tribe ui mode=" + std::to_string(ui_mode()) + " (0 social, 1 attack)\n";
    if (!g_last_local.empty())
        out += "tribe last local order: #" + std::to_string(g_local_orders) + " " + g_last_local + "\n";
    snprintf(b, sizeof b, "tribe game over wait: host_up=%d why=%u hut_ups=%u sent=%u paused=%d pauses=%u resumes=%u (BUG-0960, BUG-1081); host pauses told %u (BUG-1086); foreign clicks %u told %u (BUG-1087); body cards off %u (BUG-0961); unsent holds ended %u (BUG-0962)\n",
             (int)g_go_host_up, (unsigned)g_go_why, g_go_hut_ups, g_go_sent, (int)g_go_paused, g_go_pauses, g_go_resumes, g_hp_ups,
             g_foreign_clicks, g_foreign_told, g_body_cards, g_hold_only_ended);
    out += b;
    snprintf(b, sizeof b, "tribe anim msg: fix=%d sent_new=%u sent_old=%u rx_new=%u rx_bad=%u (BUG-1160)\n", (int)g_anim_msg_fix,
             g_anim_sent_new, g_anim_sent_old, g_anim_rx_new, g_anim_rx_bad);
    out += b;
    out += audit_status(); // 0.7.17 WP-B1
    snprintf(b, sizeof b, "tribe pause net: releases=%u rebalanced=%u standing=%.0f s (BUG-1101)\n", g_net_releases,
             g_net_rebalanced, g_net_since ? H->time_seconds() - g_net_since : 0.0);
    out += b;
    out += "tribe " + species_status(); // BUG-1271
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
            bool ok = it != g_chief_scale.end() && game::alive({c, it->second.serial, kMemberNoun});
            snprintf(sb, sizeof sb, ok ? " %u:%.2f" : " %u:gone", o,
                     ok && it->second.base > 0 ? game::scale(c) / it->second.base : 0.f);
            scales += sb;
        }
    }
    snprintf(b, sizeof b,
             "tribe lifetime: chief_restores=%u chief_gone=%u chief_bad_calls=%u spawns_blocked=%u mirror_out_passed=%u fix_chiefs=%d "
             "fix_gameover=%d knocked_out=%u ko_replaced=%u mirror_blows_kept=%u epic_herd_reused=%u epic_saved_out=%u chief_scale=%s\n",
             g_chief_restores, g_chief_gone, g_chief_bad_calls, g_spawns_blocked, g_mirror_out_passed, (int)g_fix_chiefs, (int)g_fix_gameover,
             g_ko_shown, g_ko_replaced, g_mirror_blows_kept, g_epic_herd_reused, g_epic_saved_out, scales.c_str());
    out += b;
    snprintf(b, sizeof b, "tribe hand bone: fix=%d waits=%u repairs=%u fx_skips=%u (BUG-1335)\n", (int)game::fx_bone_fix(),
             g_hand_waits, g_hand_repairs, game::fx_bone_skips());
    out += b;
    out += guest_social_status(); // BUG-1561
    out += guest_consequence_status(); // BUG-1564
    return out;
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

// the citizen's current behaviour-tree node (ai = c+0xB4C, node id at ai+0x1D8; docs/re/tribe.md B)
uint32_t bt_node(void* c)
{
    uint8_t* ai = F<uint8_t*>(c, 0xB4C);
    return ai && skg::readable(ai + 0x1D8, 4) ? *(uint32_t*)(ai + 0x1D8) : 0;
}

uint32_t cur_anim(void* c)
{
    uint32_t an = 0;
    return game::drawn_state(c, nullptr, &an) ? an : 0;
}

// BUG-0664 (docs/re/tribe.md#tribe-sync-bodies): the sync-check compares members, not bodies. The host
// (BUG-0620) keeps a dead member's body in g_hm while the host's game keeps it, but a guest spawns no mirror for a body
// (it only lets a mirror it already has lie there): a guest that joined or loaded the world while a body lay on the
// host had none, and the check said "t: 1 missing on the guest" (long_tribe on rel/0.7.9, after its restart and its
// rejoin). Both sides leave bodies out of the check (BUG-0664).

std::vector<syncdbg::Entry> sync_entries()
{
    std::vector<syncdbg::Entry> v;
    game::LiveScope live; // BUG-0919 (one walk of the object list)
    if (C.sess && C.sess->role() == net::Role::Host) {
        g_host.members.for_each([&](HEntry& e_) {
            void* const c = e_.ref.p;
            HMember& h = e_.data;
            if ((npc::entries_listed() ? game::listed(c) : game::object_alive(c)) && h.body_since == 0)
                v.push_back({"t" + std::to_string(e_.id), game::position(c), game::orientation(c)});
        });
    } else {
        g_guest.mirrors.for_each([&](GEntry& e_) {
            const uint16_t id = e_.id;
            GMember& g = e_.data;
            if (mirror_ok(e_) && !g.body) // (BUG-0955)
                v.push_back({"t" + std::to_string(id), game::position(e_.ref.p), game::orientation(e_.ref.p)});
        });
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
        g_host.members.for_each([&](HEntry& e_) {
            void* const c = e_.ref.p;
            HMember& hm = e_.data;
            if (hm.owner == me && F<uint8_t>(c, kSelectedOff))
                n++;
        });
    } else
        g_guest.mirrors.for_each([&](GEntry& e_) {
            GMember& m = e_.data;
            if (e_.ref.p && m.owner == me && F<uint8_t>(e_.ref.p, kSelectedOff))
                n++;
        });
    return n;
}

int give_selected(uint8_t to)
{
    if (!C.sess || !C.sess->connected() || game::mode_id() != modes::kTribe || to == C.sess->my_id() ||
        tribe_rivals::active()) // BUG-1680: no unit transfers in Tribe Rivals
        return 0;
    uint8_t me = C.sess->my_id();
    std::vector<uint16_t> ids;
    if (C.sess->role() == net::Role::Host) {
        g_host.members.for_each([&](HEntry& e_) {
            void* const c = e_.ref.p;
            HMember& hm = e_.data;
            if (hm.owner == me && F<uint8_t>(c, kSelectedOff))
                ids.push_back(e_.id);
        });
        give_on_host(me, to, ids);
    } else {
        g_guest.mirrors.for_each([&](GEntry& e_) {
            const uint16_t id = e_.id;
            GMember& m = e_.data;
            if (e_.ref.p && m.owner == me && F<uint8_t>(e_.ref.p, kSelectedOff))
                ids.push_back(id);
        });
        send_cmd(CMD_GIVE, ids, to, {}, {});
    }
    return (int)ids.size();
}

} // namespace tribe
