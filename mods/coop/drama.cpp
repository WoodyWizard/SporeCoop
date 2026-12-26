// BUG-0486 / BUG-0465: the game's Drama Manager runs random world events in each game by itself:
// a UFO visits and abducts creatures, meteors fall, the sea monster takes a swimmer in deep water.
// In a session each game ran its own: a guest saw a UFO the host never had, and the UFO took the
// guest's mirrors of the host's creatures in the guest's game only (the detector's guest_only:ufo).
// The host owns the world: on a guest its own Drama Manager does not start the events of the kinds
// in the mask (default: the UFO). The sea monster stays: it is the guest's own avatar's deep-water
// death, which keeps a swimmer from leaving the island (docs/re/creature.md#creature-drama-events).
#include "drama.h"
#include "call_guard.h"
#include "lifecycle.h"

#include <cstdio>
#include <cstdlib>
#include <set>
#include <unordered_map>
#include <vector>

#include "creature_rivals.h"
#include "creature_rivals_logic.h"
#include "fixes.h"
#include "game.h"
#include "modes.h"
#include "npc.h"
#include "player_rules.h"
#include "sporekit_game.hpp"
#include "tribe_rivals.h"

namespace coop_core {
bool is_host_away();
}

namespace drama {

static const SkHost* H;
static SkMod* M;
static const net::Session* S;

// event kinds of cDramaManager (0xD4E020): 0 food raid (Tribe), 1 night predator, 2 UFO abduction, 3 meteor strike,
// 4 baby game, 5 rain storm, 6 sea monster, 7 creature attack, 8 summon creature
static const char* kKind[9] = {"food_raid", "night_predator", "ufo", "meteor", "baby_game", "rain",
                               "sea_monster", "creature_attack", "summon"};
static unsigned g_mask = 1u << 2;
// BUG-1282 (found by the Lineages fork (PR #196), its BUG-9131): the meteor strike (3), the rain storm (5) and the night
// predator (1) ran in each game by itself, at other times: a guest saw meteors and rain the host never had, and its
// own night predator, a creature the host's world never had. The host's world owns them: the host's start of a meteor
// strike or a rain storm goes to the guests (MSG_PLAYER_RULE kind K_DRAMA), whose game starts the same kind at once;
// a guest's own game starts none of the three in Creature. The UFO (2) already is the host's (BUG-0486, its ship is
// shown on the guest: BUG-0558). A host before 0.7.16 (npc below 1.2) sends nothing: its guests keep their own events (as 0.7.15).
// `coop.fix creature.shared_events off`: each game its own (0.7.15).
static bool g_shared_fix = true;
COOP_FIX("creature.shared_events", "BUG-1282", g_shared_fix,
         "creature: meteors and rain storms follow the host's (a guest's game starts none of its own, nor its own night predator)");
static constexpr unsigned kRelay = (1u << 3) | (1u << 5); // meteor strike, rain storm: started on the guests too
static constexpr unsigned kHostOnly = 1u << 1;            // night predator: not on a guest (the host's world has its own)
static bool g_from_host = false;                          // starting a kind the host sent
CALL_GUARD("drama.from_host", g_from_host);
static unsigned g_relayed_tx[9], g_relayed_rx[9];
static unsigned g_started[9], g_refused[9];
// tests (BUG-1188, `coop.drama hold <hex mask>`): this game's Drama Manager starts no event of these kinds (any role)
// until the world changes; tribe_duet holds the creature attack, whose attacked village is the test's NPC village
static unsigned g_test_hold, g_held[9];
WORLD_STATE("drama.test_hold", nullptr, [] { g_test_hold = 0; }, []() -> size_t { return g_test_hold != 0; });
static void* g_last_event[9];
// BUG-1059: the last events belong to the drama manager of their world (coop.drama read them after a load)
WORLD_STATE("drama.last_events", nullptr, [] {
    for (auto& e : g_last_event)
        e = nullptr;
}, []() -> size_t {
    size_t n = 0;
    for (void* e : g_last_event)
        n += e != nullptr;
    return n;
});

static bool is_guest() { return S && S->role() == net::Role::Client && S->connected(); }
static bool is_host() { return S && S->role() == net::Role::Host && S->connected(); }
static bool host_away() { return coop_core::is_host_away(); }

// WP-081-5 (BUG-1566): in Creature Rivals and Tribe Rivals, host-centric Drama Manager relays and
// Summon Flock ownership must not cross rival boundaries:
//   - Guest Summon Flock (K_FLOCK / drama::summon_for) must not join the host's pack in Creature Rivals.
//   - Host meteor (3) and rain (5) events must not broadcast onto rival guests at distant nests.
//   - Tribe Rivals creature_attack (7) must not raid converted player-owned rival villages.
// `coop.fix rivals.drama_isolate off`: Together-mode drama relay/summon behavior (0.8.0.2).
static bool g_rivals_drama_fix = true;
COOP_FIX("rivals.drama_isolate", "BUG-1566", g_rivals_drama_fix,
         "rivals: isolate host Drama Manager events and rival Summon Flock ownership in Creature and Tribe Rivals");
static unsigned g_rivals_blocked = 0;
static unsigned g_rivals_flock_isolated = 0;

// BUG-0736 (class BUG-0418): a guest's Summon Flock (ability 0x33 -> DramaManager_StartKind(8), cSummonCreatureEvent
// start 0xD50EA0: a herd of the event's species 70 m from the avatar, its members into the local pack, then made to
// follow the avatar) was made in the guest's own game only: creatures the host's world never had (the host never saw
// them; on the guest they were AI-less creatures of its own game). Now the guest's game does not start the event; it
// asks the host (player_rules K_FLOCK), whose game starts the same event with the guest's puppet as the avatar
// (cGameNounManager +0x54, as the AI swap): the flock comes to the guest's creature and joins the party's pack (the
// host's: what the guests show as NF_PACK allies). `coop.fix creature.flock_relay off`: the guest's own event (0.7.10).
bool g_flock_relay = true;
COOP_FIX("creature.flock_relay", "BUG-0736", g_flock_relay, "creature: a guest's Summon Flock is made by the host's game next to the guest's creature (both games show it)");
static unsigned g_flock_relayed, g_flock_refused;
// BUG-0800: the summon event started for a puppet was remembered for good (g_flock_event / g_flock_puppet below): the
// Drama Manager builds its events once and runs the same object again, so the host's own later Summon Flock ran its
// update with the guest's puppet as the avatar and its flock followed the guest. Now the event is forgotten when the
// game starts it again without our swap (the host's own summon) and when its update finds it inactive (+0xC 0).
// `coop.fix creature.flock_forget off`: kept for good (0.7.11).
static bool g_flock_forget = true;
COOP_FIX("creature.flock_forget", "BUG-0800", g_flock_forget, "creature: the host's own Summon Flock after a guest's follows the host (the guest's summon event is forgotten)");
static bool g_in_summon_for = false; // summon_for is starting the event for a puppet now
CALL_GUARD("drama.summon_for", g_in_summon_for); // BUG-1047
static unsigned g_flock_forgotten;

// W2 (BUG-0564): in Tribe a guest's own game started a creature attack on a village (kind 7) of its own world:
// once the whole-planet re-alignment had removed villages the host's world has not, the event's start faulted
// on a null (0xD521BA, data 0x120, lab 20261104-211318). The host's world has its own attacks (its members and
// the animals' mirrors are what the guest shows): on a guest in Tribe the kind does not start.
// `coop.fix tribe.guest_attacks off`: a guest starts it (0.7.6).
static bool g_guest_attacks_fix = true;
COOP_FIX("tribe.guest_attacks", "BUG-0564", g_guest_attacks_fix,
         "tribe: a guest's own game starts no creature attack on a village (Drama Manager event of the host's world)");

// BUG-1078: the creature attack event (kind 7) keeps its attacked tribe as a counted reference (object property
// 0x5F11333): SpawnNpcTribe hands it the Nth NPC tribe the game makes (DramaManager_NoteNpcTribe 0xD516B0). A guest's
// game makes NPC tribes for the host's (the member sync) and the re-alignment destroys the ones the host's world has
// not any more (realign.villages, tribe::remove_village after the host's game over and reload): the event's reference
// keeps the destroyed tribe object, without its hut. On a guest the event is held back (tribe.guest_attacks); once
// the game is alone (the guest left, or the host did) it starts, and its start (CreatureAttackEvent_Start 0xD51BE0)
// reads the hut's combatant without a check: 0xD521BA, data 0x120. Before a creature attack starts, an attacked
// tribe whose place the start reads (its second tool, else its hut) is gone is forgotten (the game's own setter with
// null): the start takes the tribe of its other branch (the tribe list at its picked index) or none.
// `coop.fix tribe.attack_target off`: the start reads the stale tribe (0.7.13).
static bool g_attack_target_fix = true;
COOP_FIX("tribe.attack_target", "BUG-1078", g_attack_target_fix,
         "tribe: a creature attack whose attacked village is gone (removed by the re-alignment) forgets it before it starts");
static uintptr_t a_EvGetObj, a_EvSetObj;
static unsigned g_targets_dropped;
constexpr uint32_t kAttackTribeKey = 0x5F11333, kTribeType = 0x4F396A66, kTribeNoun = 0x018C6D19u;

static void* attack_tribe(void* ev)
{
    return ev && a_EvGetObj ? skg::thiscall<void*>(a_EvGetObj, ev, kAttackTribeKey, kTribeType) : nullptr;
}

// what CreatureAttackEvent_Start reads of the attacked tribe: tools (vt 0xBC) [1] when it has more than one, else the
// hut (vt 0xAC); null: the start would fault
static void* attack_place(void* tribe)
{
    // BUG-1715 (CRE-36): validate tribe vtable and tools[0] array before dereferencing
    if (!tribe || !skg::readable(tribe, 0x370))
        return nullptr;
    void* vt = *(void**)tribe;
    if (!vt || !skg::readable(vt, 0xC0))
        return nullptr;
    void* hut = skg::vcall<void*>(tribe, 0xAC / 4);
    void** tools = skg::vcall<void**>(tribe, 0xBC / 4);
    if (tools && skg::readable(tools, 8) && tools[0] && (void**)tools[1] - (void**)tools[0] > 1 &&
        skg::readable(tools[0], 2 * sizeof(void*)))
        return ((void**)tools[0])[1];
    return hut;
}

static void drop_stale_attack_tribe(void* ev, const char* why)
{
    void* t = attack_tribe(ev);
    if (!t || attack_place(t) || !a_EvSetObj)
        return;
    bool alive = game::listed(t, kTribeNoun);
    skg::thiscall<void>(a_EvSetObj, ev, kAttackTribeKey, (void*)nullptr);
    g_targets_dropped++;
    H->log(M, SK_INFO, "drama: the creature attack's village %p is gone (no hut, %s): forgotten before %s (tribe.attack_target, BUG-1078)",
           t, alive ? "listed alive" : "destroyed", why);
}

static uintptr_t a_Get, a_StartKind;
static uintptr_t a_IsEventActive;
static uintptr_t a_ClearStimulus;           // Pass 3 (CC-36): SporeCoop::BT_ClearStimulus (0x00BC9A60)
static uintptr_t a_ShutdownAllTeardownRet;  // Pass 3 (CC-13): EP1 0x00D4E30B (cSPDramaManager::Dispose caller)
static uintptr_t a_ShutdownAllEnterEdRet;   // Pass 3 (CC-13): EP1 0x00D3C680 (Host EnterEditor caller)
static uintptr_t a_ShutdownAllAfterEdRet;   // Pass 3 (CC-13): EP1 0x00D412E5 (Host AfterEditor caller)
static std::vector<void*> g_summon_started_evs; // Pass 3 (CC-36): all kind-8 events started inside summon_for

// Pass 3 (CC-04): defer Present()-originated StartKind calls from from_host() and summon_for() onto run_outside_frame.
static uint32_t g_drama_defer_gen = 1;
static uint32_t g_from_host_pending_mask = 0;
static uint32_t g_from_host_epoch = 0;
static bool g_from_host_scheduled = false;
struct PendingSummonReq {
    game::LiveRef puppet;
    uint8_t owner = 0;
    uint32_t world_epoch = 0;
    uint32_t gen = 0;
    std::function<void(bool)> on_done;
};
static std::vector<PendingSummonReq> g_pending_summons;
static bool g_pending_summon_scheduled = false;

static uintptr_t resolve_ep1_bytes(uint32_t va, const uint8_t* sig, size_t n)
{
    if (!H || !H->rebase)
        return 0;
    uintptr_t p = H->rebase(va);
    if (!p || !skg::readable((const void*)p, n))
        return 0;
    return std::memcmp((const void*)p, sig, n) == 0 ? p : 0;
}

// BUG-1674 / pass2 #17: per-event LiveRef puppet map with lifecycle cleanup and clean shutdown on owner leave.
struct FlockOwner {
    game::LiveRef puppet;
    uint8_t player = 0;
};
static std::unordered_map<void*, FlockOwner> g_flock_owners;
static std::vector<void*> g_flock_shutdown_pending;
LIFECYCLE_STATE("drama.flock_owners", lifecycle::kSession | lifecycle::kWorld, nullptr,
                [] {
                    g_flock_owners.clear();
                    g_flock_shutdown_pending.clear();
                    g_summon_started_evs.clear();
                    ++g_drama_defer_gen;
                    g_from_host_pending_mask = 0;
                    g_from_host_scheduled = false;
                    g_pending_summons.clear();
                    g_pending_summon_scheduled = false;
                },
                []() -> size_t {
                    return g_flock_owners.size() + g_flock_shutdown_pending.size() +
                           (g_from_host_pending_mask ? 1u : 0u) + g_pending_summons.size();
                });
LIFECYCLE_HOOK("drama.flock_owners_player", lifecycle::kPlayerLeave, 0,
               [](const lifecycle::Ctx& c) {
                   for (auto it = g_flock_owners.begin(); it != g_flock_owners.end();) {
                       if (it->second.player == c.player) {
                           g_flock_shutdown_pending.push_back(it->first);
                           it = g_flock_owners.erase(it);
                       } else {
                           ++it;
                       }
                   }
               },
               false);

static void shutdown_flock_event(void* mgr, void* ev)
{
    if (!ev || !skg::readable(ev, 0x38))
        return;
    if (((const uint8_t*)ev)[0xC] == 0)
        return;
    const uint32_t kind = *(const uint32_t*)((const uint8_t*)ev + 0x14);
    ((uint8_t*)ev)[0xC] = 0;
    void* vt = *(void**)ev;
    if (vt && skg::readable((const uint8_t*)vt + 0x34, 4))
        skg::vcall<void>(ev, 0x34 / 4); // cDramaEvent::ShutdownEvent
    if (mgr && kind < 9u && skg::readable(mgr, 0x70)) {
        const bool still_active = a_IsEventActive && skg::thiscall<bool>(a_IsEventActive, mgr, kind);
        if (!still_active)
            *(uint32_t*)((uint8_t*)mgr + 0x6C) &= ~(1u << kind);
    }
}

// VA-P2-11: scope cDramaManager::Update so creature_rivals::override_relationship does not expose Neutral
// Guest family members as relationship 3 (causing cDramaManager::Update to pull them into mgr+0x4C).
using DramaUpdate_t = void(SK_THISCALL*)(void*, uint64_t);
static DramaUpdate_t o_DramaUpdate;
static bool g_in_drama_update = false;
CALL_GUARD("drama.in_update", g_in_drama_update);

bool in_update() { return g_in_drama_update; }

static void SK_THISCALL h_DramaUpdate(void* mgr, uint64_t ms)
{
    {
        callguard::Hold hold(g_in_drama_update);
        o_DramaUpdate(mgr, ms);
    }
    if (creature_rivals::active() && is_host() && mgr && skg::readable(mgr, 0x50)) {
        void*& pulled = *(void**)((uint8_t*)mgr + 0x4C);
        if (pulled && game::creature_listed(pulled)) {
            uint8_t owner = creature_rivals::creature_family_owner(pulled);
            if (owner != 255 && owner != 0) {
                void* rel = pulled;
                pulled = nullptr;
                // Pass 3 (CC-36): clear permanent FLT_MAX stimulus (0, 0x80000000) posted by cSPDramaManager::Update
                // BEFORE releasing the COM reference on `rel` (BT_ClearStimulus 0x00BC9A60 reads ai+8+0x1C4).
                if (a_ClearStimulus && skg::readable(rel, 0xB50)) {
                    uint8_t* ai = *(uint8_t**)((uint8_t*)rel + 0xB4C);
                    if (ai && skg::readable(ai + 8, 0x1C8))
                        skg::thiscall<void>(a_ClearStimulus, ai + 8, 0u, 0x80000000u);
                }
                if (skg::readable(rel, 4) && skg::readable(*(void**)rel, 8))
                    skg::vcall<int>(rel, 0x04 / 4); // EA Object::Release
            }
        }
    }
}

// Pass 3 (CC-13): preserve live Guest Summon Flock events across EP1 cSPDramaManager::ShutdownKind(8) (0x00D4D570,
// Host death) and cSPDramaManager::ShutdownAllActiveEvents (0x00D4D670, Host Editor entry / AfterEditor) by
// temporarily hiding ev+0xC=0 under swap_open, then restoring ev+0xC=1 and mgr+0x6C bit 8 (0x100). Dead Guest flocks,
// Host's own flocks, and stage exit / world unload teardown (0x00D4E30B) shut down normally.
using ShutdownKind_t = void(SK_THISCALL*)(void*, uint32_t);
static ShutdownKind_t o_ShutdownKind;
using ShutdownAllActiveEvents_t = void(SK_THISCALL*)(void*);
static ShutdownAllActiveEvents_t o_ShutdownAllActiveEvents;

static std::vector<void*> hide_live_guest_flocks_for_shutdown(size_t& out_mark, size_t& out_own)
{
    out_mark = 0;
    out_own = 0;
    std::vector<void*> kept;
    const bool use_ledger = game::lend_ledger_on();
    for (auto it = g_flock_owners.begin(); it != g_flock_owners.end();) {
        void* ev = it->first;
        if (!ev || !skg::readable(ev, 0x38) || ((const uint8_t*)ev)[0xC] == 0) {
            it = g_flock_owners.erase(it);
            continue;
        }
        void* pup = game::live(it->second.puppet);
        if (!pup || !game::is_puppet(pup) || game::is_dead(pup)) {
            ++it; // dead/unlisted Guest flock: let native ShutdownKind/ShutdownAll shut it down cleanly
            continue;
        }
        uint8_t* active_ptr = (uint8_t*)ev + 0xC;
        if (use_ledger) {
            size_t m = game::swap_open(game::swap_undo_u8, active_ptr, 1u, "flock shutdown hide");
            if (out_own == 0)
                out_mark = m;
            out_own++;
        }
        *active_ptr = 0;
        kept.push_back(ev);
        ++it;
    }
    return kept;
}

static void restore_live_guest_flocks_after_shutdown(void* mgr, const std::vector<void*>& kept, size_t mark, size_t own)
{
    for (void* ev : kept) {
        if (ev && skg::readable(ev, 0x10))
            ((uint8_t*)ev)[0xC] = 1;
    }
    if (!kept.empty() && mgr && skg::readable(mgr, 0x70))
        *(uint32_t*)((uint8_t*)mgr + 0x6C) |= (1u << 8);
    if (game::lend_ledger_on() && own > 0)
        game::swap_close(mark, own);
}

static void SK_THISCALL h_ShutdownKind(void* mgr, uint32_t kind)
{
    if (is_host() && kind == 8u && !g_flock_owners.empty() && !game::leaving_stage() && game::in_creature_stage()) {
        size_t mark = 0, own = 0;
        auto kept = hide_live_guest_flocks_for_shutdown(mark, own);
        o_ShutdownKind(mgr, kind);
        restore_live_guest_flocks_after_shutdown(mgr, kept, mark, own);
        return;
    }
    o_ShutdownKind(mgr, kind);
}

static void SK_THISCALL h_ShutdownAllActiveEvents(void* mgr)
{
    const uintptr_t ra = (uintptr_t)__builtin_return_address(0);
    const bool editor_caller = (a_ShutdownAllEnterEdRet && ra == a_ShutdownAllEnterEdRet) ||
                               (a_ShutdownAllAfterEdRet && ra == a_ShutdownAllAfterEdRet);
    const bool stage_teardown = (a_ShutdownAllTeardownRet && ra == a_ShutdownAllTeardownRet) ||
                                (!editor_caller && (game::leaving_stage() || !game::in_creature_stage()));
    if (stage_teardown) {
        g_flock_owners.clear();
        g_flock_shutdown_pending.clear();
        o_ShutdownAllActiveEvents(mgr);
        return;
    }
    if (is_host() && !g_flock_owners.empty()) {
        size_t mark = 0, own = 0;
        auto kept = hide_live_guest_flocks_for_shutdown(mark, own);
        o_ShutdownAllActiveEvents(mgr);
        restore_live_guest_flocks_after_shutdown(mgr, kept, mark, own);
        return;
    }
    o_ShutdownAllActiveEvents(mgr);
}

// pass2 #17: hook cSPDramaManager::TickDramaEvents (EP1 0x00D4E450) to shut down orphaned Guest flocks cleanly
// and prevent Host death or Editor entry (mbRequiresAvatar +0x30) from cancelling live Guest flocks.
using TickDramaEvents_t = void(SK_THISCALL*)(void*, float);
static TickDramaEvents_t o_TickDramaEvents;
static void SK_THISCALL h_TickDramaEvents(void* mgr, float dt)
{
    if (!g_flock_shutdown_pending.empty()) {
        auto pending = std::move(g_flock_shutdown_pending);
        g_flock_shutdown_pending.clear();
        for (void* ev : pending)
            shutdown_flock_event(mgr, ev);
    }
    struct ReqSave {
        void* ev;
        uint8_t prev;
    };
    std::vector<ReqSave> saved;
    size_t ledger_mark = 0;
    size_t ledger_own = 0;
    const bool use_ledger = game::lend_ledger_on();
    for (auto it = g_flock_owners.begin(); it != g_flock_owners.end();) {
        void* ev = it->first;
        if (!ev || !skg::readable(ev, 0x38) || ((const uint8_t*)ev)[0xC] == 0) {
            it = g_flock_owners.erase(it);
            continue;
        }
        void* pup = game::live(it->second.puppet);
        if (!pup || !game::is_puppet(pup) || game::is_dead(pup)) {
            shutdown_flock_event(mgr, ev);
            it = g_flock_owners.erase(it);
            continue;
        }
        uint8_t* req_ptr = (uint8_t*)ev + 0x30; // cDramaEvent::mbRequiresAvatar
        if (*req_ptr != 0) {
            if (use_ledger) {
                size_t m = game::swap_open(game::swap_undo_u8, req_ptr, (uintptr_t)*req_ptr, "flock req_av");
                if (ledger_own == 0)
                    ledger_mark = m;
                ledger_own++;
            }
            saved.push_back({ev, *req_ptr});
            *req_ptr = 0;
        }
        ++it;
    }
    o_TickDramaEvents(mgr, dt);
    for (const auto& s : saved) {
        if (skg::readable(s.ev, 0x34))
            ((uint8_t*)s.ev)[0x30] = s.prev;
    }
    if (use_ledger && ledger_own > 0)
        game::swap_close(ledger_mark, ledger_own);
}

// pass2 P2 #8: hook cSPDramaManager::AssignBabyTeacher (EP1 0x00D4B1D0) so partner puppets are never chosen.
using AssignBabyTeacher_t = void(SK_THISCALL*)(void*);
static AssignBabyTeacher_t o_AssignBabyTeacher;
static void SK_THISCALL h_AssignBabyTeacher(void* mgr)
{
    if (mgr && skg::readable(mgr, 0x18)) {
        void*& cur = *(void**)((uint8_t*)mgr + 0x14);
        if (cur && game::creature_listed(cur) && game::is_puppet(cur) && !npc::is_proxy(cur)) {
            void* rel = cur;
            cur = nullptr;
            if (skg::readable(rel, 4) && skg::readable(*(void**)rel, 8))
                skg::vcall<int>(rel, 0x04 / 4); // EA Object::Release
        }
    }
    struct FlagSave {
        uint32_t* ptr;
        uint32_t prev;
    };
    std::vector<FlagSave> saved;
    size_t ledger_mark = 0;
    size_t ledger_own = 0;
    const bool use_ledger = game::lend_ledger_on();
    void* herd = game::avatar_herd();
    if (herd && skg::readable(herd, 0x48)) {
        void** mb = skg::field<void**>(herd, 0x40);
        void** me = skg::field<void**>(herd, 0x44);
        for (void** it = mb; mb && me > mb && it < me && it - mb < 64; ++it) {
            void* c = *it;
            if (!c || !game::creature_listed(c) || !game::is_puppet(c) || npc::is_proxy(c))
                continue;
            if (!skg::readable(c, game::kFlagsOff + 4))
                continue;
            uint32_t* fl = (uint32_t*)((uint8_t*)c + game::kFlagsOff);
            if ((*fl & 0x200u) == 0) {
                if (use_ledger) {
                    size_t m = game::swap_open(game::swap_undo_u32, fl, (uintptr_t)*fl, "baby_teacher pup");
                    if (ledger_own == 0)
                        ledger_mark = m;
                    ledger_own++;
                }
                saved.push_back({fl, *fl});
                *fl |= 0x200u; // IsPlayerOwned (vt+0x58) makes AssignBabyTeacher skip this puppet
            }
        }
    }
    o_AssignBabyTeacher(mgr);
    for (const auto& s : saved)
        *s.ptr = s.prev;
    if (use_ledger && ledger_own > 0)
        game::swap_close(ledger_mark, ledger_own);
}
static void forget_flock(void* ev, const char* why)
{
    if (g_flock_owners.erase(ev)) {
        g_flock_forgotten++;
        H->log(M, SK_INFO, "drama: the summon event %p of a partner's creature is over: forgotten (%s, BUG-0800)", ev, why);
    }
}

// SporeCoop::DramaManager_StartEvent: thiscall(cDramaManager*, event*, int) ret 8: marks the event
// active (+0xC = 1), counts down its uses (+0x18) and calls its start (vt+0x30); the kind is +0x14
using Start_t = void(SK_THISCALL*)(void*, void*, int);
static Start_t o_Start;
static void SK_THISCALL h_Start(void* mgr, void* ev, int arg)
{
    unsigned kind = (ev && skg::readable(ev, 0x18)) ? *(const unsigned*)((const uint8_t*)ev + 0x14) : 99;
    if (kind < 9 && (g_test_hold >> kind & 1)) { // BUG-1188 (tests): stays inactive, as a guest's held event
        if (g_held[kind]++ < 3)
            H->log(M, SK_INFO, "drama: %s event held (coop.drama hold, tests)", kKind[kind]);
        return;
    }
    if (kind < 9)
        g_last_event[kind] = ev;
    creature_rivals_logic::DramaQuery dq{};
    dq.fix_enabled = g_rivals_drama_fix;
    dq.creature_rivals = creature_rivals::active();
    dq.tribe_rivals = tribe_rivals::active();
    dq.is_host = is_host();
    dq.is_guest = is_guest();
    dq.kind = kind;
    auto ract = creature_rivals_logic::evaluate_rivals_drama(dq);
    if (ract == creature_rivals_logic::DramaAction::BlockEvent) {
        if (kind == 8) {
            // BUG-1714 (CRE-34): when Host is in Creature Editor (host_away), Host drops K_FLOCK;
            // allow local Summon Flock fallback on Guest so energy and cooldown are not wasted.
            if (is_guest() && host_away()) {
                H->log(M, SK_INFO, "drama: host away in Editor -> allowing local rival guest Summon Flock fallback (BUG-1714)");
            } else {
                g_flock_refused++;
                g_rivals_flock_isolated++;
                g_rivals_blocked++;
                if (g_rivals_flock_isolated <= 5)
                    H->log(M, SK_INFO, "drama: rival guest Summon Flock blocked locally (rivals.drama_isolate, BUG-1566)");
                return;
            }
        }
        if (kind == 0 || kind == 7) {
            if (kind == 7 && is_host()) {
                void* t = attack_tribe(ev);
                if (t && tribe_rivals::is_player_owned_tribe(t) && a_EvSetObj)
                    skg::thiscall<void>(a_EvSetObj, ev, kAttackTribeKey, (void*)nullptr);
            }
            g_rivals_blocked++;
            if (g_refused[kind]++ < 5)
                H->log(M, SK_INFO, "drama: %s blocked in Tribe Rivals (rivals.drama_isolate, BUG-1566)", kKind[kind]);
            return;
        }
    }
    bool tribe_attack = g_guest_attacks_fix && (kind == 0 || kind == 7) && game::mode_id() == modes::kTribe;
    if (g_flock_relay && kind == 8 && is_guest() && !host_away() && game::in_creature_stage()) {
        g_flock_refused++; // BUG-0736: the host makes it (player_rules sent the ability)
        return;
    }
    // BUG-1680: in Creature Rivals, host rain/meteor events are not relayed (BlockRelay), so allow guests their own rain/meteors.
    bool block_shared =
        kind < 9 &&
        ((kHostOnly >> kind & 1) || ((kRelay >> kind & 1) && !(g_rivals_drama_fix && creature_rivals::active())));
    if (g_shared_fix && block_shared && is_guest() && !g_from_host &&
        game::mode_id() == modes::kCreature && player_rules::host_sends_drama()) { // BUG-1282, BUG-1680
        if (g_refused[kind]++ < 5)
            H->log(M, SK_INFO, "drama: %s is an event of the host's world: not started on its own here (creature.shared_events)",
                   kKind[kind]);
        return; // stays inactive: the manager tries again after the event's next wait
    }
    if (((kind < 9 && (g_mask >> kind & 1)) || tribe_attack) && is_guest()) { // BUG-0486
        if (g_refused[kind]++ < 5)
            H->log(M, SK_INFO, "drama: this game would start its own %s event: not on a guest, the host's world has "
                               "its own (creature.guest_events)", kKind[kind]);
        return; // stays inactive: the manager tries again after the event's next wait
    }
    if (kind == 8 && g_flock_forget && !g_in_summon_for && g_flock_owners.count(ev)) { // BUG-0800: the host's own summon
        forget_flock(ev, "the game starts it for its own avatar");
    }
    if (kind == 7 && g_attack_target_fix && game::mode_id() == modes::kTribe)
        drop_stale_attack_tribe(ev, "its start"); // BUG-1078
    if (kind < 9) {
        g_started[kind]++;
        H->log(M, SK_INFO, "drama: %s event starts (%s%s)", kKind[kind], is_guest() ? "guest" : "host or alone",
               g_from_host ? ", the host's" : "");
    }
    o_Start(mgr, ev, arg);
    if (kind == 8 && g_in_summon_for && ev) // Pass 3 (CC-36): record every kind-8 event started by StartKind(8)
        g_summon_started_evs.push_back(ev);
    if (g_shared_fix && kind < 9 && (kRelay >> kind & 1) && is_host() &&
        game::mode_id() == modes::kCreature) { // BUG-1282: the guests start it too
        if (ract == creature_rivals_logic::DramaAction::BlockRelay) {
            g_rivals_blocked++;
            H->log(M, SK_INFO, "drama: host %s not relayed to rival guests in Creature Rivals (rivals.drama_isolate, BUG-1566)",
                   kKind[kind]);
        } else {
            player_rules::drama_out((uint8_t)kind);
            g_relayed_tx[kind]++;
        }
    }
}

static void drain_from_host_task(void* arg)
{
    const uint32_t gen = (uint32_t)(uintptr_t)arg;
    g_from_host_scheduled = false;
    const uint32_t mask = g_from_host_pending_mask;
    const uint32_t ep = g_from_host_epoch;
    g_from_host_pending_mask = 0;
    if (!mask || gen != g_drama_defer_gen || !g_shared_fix || !is_guest() || game::mode_id() != modes::kCreature ||
        game::leaving_stage())
        return;
    if (ep && game::world_epoch() != ep)
        return;
    void* mgr = a_Get ? skg::cdecl_call<void*>(a_Get) : nullptr;
    if (!mgr || !a_StartKind)
        return;
    for (uint8_t kind = 0; kind <= 8; ++kind) {
        if ((mask & (1u << kind)) == 0)
            continue;
        g_relayed_rx[kind]++;
        unsigned before = g_started[kind];
        {
            callguard::Hold host(g_from_host);
            skg::thiscall<void>(a_StartKind, mgr, (int)kind, 0); // the game's own start of every idle event of the kind
        }
        H->log(M, SK_INFO, "drama: the host's %s: %s here too", kKind[kind],
               g_started[kind] != before ? "started" : "none idle (one runs already)");
    }
}

void from_host(uint8_t kind) // BUG-1282 + Pass 3 (CC-04): defer StartKind outside Present()
{
    if (!g_shared_fix || kind > 8 || !(kRelay >> kind & 1) || !is_guest() || game::mode_id() != modes::kCreature)
        return;
    creature_rivals_logic::DramaQuery dq{};
    dq.fix_enabled = g_rivals_drama_fix;
    dq.creature_rivals = creature_rivals::active();
    dq.tribe_rivals = tribe_rivals::active();
    dq.is_guest = true;
    dq.kind = kind;
    dq.is_relay_rx = true;
    if (creature_rivals_logic::evaluate_rivals_drama(dq) != creature_rivals_logic::DramaAction::Allow) {
        g_rivals_blocked++;
        H->log(M, SK_INFO, "drama: dropped host %s relay in Creature Rivals (rivals.drama_isolate, BUG-1566)", kKind[kind]);
        return;
    }
    g_from_host_pending_mask |= (1u << kind);
    g_from_host_epoch = game::world_epoch();
    if (H && H->run_outside_frame) {
        if (!g_from_host_scheduled) {
            g_from_host_scheduled = true;
            H->run_outside_frame(drain_from_host_task, (void*)(uintptr_t)g_drama_defer_gen);
        }
    } else {
        drain_from_host_task((void*)(uintptr_t)g_drama_defer_gen);
    }
}

bool meteor_active()
{
    if (a_Get && a_IsEventActive) {
        if (void* mgr = skg::cdecl_call<void*>(a_Get))
            return skg::thiscall<bool>(a_IsEventActive, mgr, 3u);
    }
    void* ev = g_last_event[3];
    return ev && skg::readable(ev, 0x10) && ((const uint8_t*)ev)[0xC] != 0;
}

// BUG-0736: the summon event's update (SporeCoop::SummonEvent_Update 0xD512A0, thiscall(event, u32) ret 4, slot of the
// event vtable at .rdata 0x147B3D8) posts "follow" (BT_PostStimulus(0, 4, FLT_MAX, avatar)) to each member every frame
// and releases members 50 / 100 m from the avatar (cGameNounManager +0x54). An event started for a partner's puppet
// runs its update with that puppet as the avatar, so its flock follows the partner.
using SummonUpdate_t = void(SK_THISCALL*)(void*, uint32_t);
static SummonUpdate_t o_SummonUpdate;
static unsigned g_flock_updates;
static void SK_THISCALL h_SummonUpdate(void* ev, uint32_t a)
{
    auto it = ev ? g_flock_owners.find(ev) : g_flock_owners.end();
    if (it != g_flock_owners.end() && g_flock_forget && skg::readable(ev, 0x10) && !((const uint8_t*)ev)[0xC]) {
        forget_flock(ev, "its update found it inactive"); // BUG-0800
        it = g_flock_owners.end();
    }
    void* nm = it != g_flock_owners.end() && g_flock_relay ? game::noun_manager() : nullptr;
    void* pup = it != g_flock_owners.end() ? game::live(it->second.puppet) : nullptr;
    if (!nm || !pup || !game::is_puppet(pup)) {
        if (it != g_flock_owners.end() && !pup)
            forget_flock(ev, "partner puppet is no longer live");
        o_SummonUpdate(ev, a);
        return;
    }
    void*& av = skg::field<void*>(nm, game::kNounAvatarOff);
    void* real = av;
    // (BUG-0800: in the swap ledger, so a fault inside the update gives the avatar back, BUG-0110 / BUG-0882)
    size_t mark = game::lend_ledger_on() ? game::swap_open(game::swap_undo_u32, &av, (uintptr_t)real, "flock avatar") : 0;
    av = pup;
    o_SummonUpdate(ev, a);
    av = real;
    if (game::lend_ledger_on())
        game::swap_close(mark);
    g_flock_updates++;
}

// BUG-1710 (CRE-15) / BUG-1860: DramaManager_IsMateCandidate (0x00D4B2A0) must never pick a partner's
// player puppet as mpMate, while still allowing NPC nestmate proxies on Guest (which also have is_puppet == true).
using IsMateCand_t = bool(SK_THISCALL*)(void*, void*);
static IsMateCand_t o_IsMateCand;
static bool SK_THISCALL h_IsMateCand(void* mgr, void* c)
{
    if (c && game::is_puppet(c) && !npc::is_proxy(c))
        return false;
    return o_IsMateCand(mgr, c);
}

void init(const SkHost* host, SkMod* mod, const net::Session* sess)
{
    H = host;
    M = mod;
    S = sess;
    uintptr_t a = H->sym("SporeCoop::DramaManager_StartEvent");
    a_Get = H->sym("SporeCoop::DramaManager_Get");
    a_StartKind = H->sym("SporeCoop::DramaManager_StartKind");
    a_EvGetObj = H->sym("SporeCoop::DramaEvent_GetObject"); // BUG-1078
    a_EvSetObj = H->sym("SporeCoop::DramaEvent_SetObject");
    a_ClearStimulus = H->sym("SporeCoop::BT_ClearStimulus"); // Pass 3 (CC-36)
    // Pass 3 (CC-13): verify exact EP1 call sites for ShutdownAllActiveEvents (0x00D4D670)
    static const uint8_t kCallDispose[] = {0xE8, 0x65, 0xF3, 0xFF, 0xFF};
    if (uintptr_t cd = resolve_ep1_bytes(0x00D4E306u, kCallDispose, sizeof kCallDispose))
        a_ShutdownAllTeardownRet = cd + 5;
    static const uint8_t kCallEnterEd[] = {0xE8, 0xF0, 0x0F, 0x01, 0x00};
    if (uintptr_t ce = resolve_ep1_bytes(0x00D3C67Bu, kCallEnterEd, sizeof kCallEnterEd))
        a_ShutdownAllEnterEdRet = ce + 5;
    static const uint8_t kCallAfterEd[] = {0xE8, 0x8B, 0xC3, 0x00, 0x00};
    if (uintptr_t ca = resolve_ep1_bytes(0x00D412E0u, kCallAfterEd, sizeof kCallAfterEd))
        a_ShutdownAllAfterEdRet = ca + 5;
    if (!a_EvGetObj || !a_EvSetObj)
        H->log(M, SK_WARN, "drama: SporeCoop::DramaEvent_GetObject / SetObject missing: a creature attack on a removed village is not held back");
    if (a)
        H->hook_create(M, (void*)a, (void*)h_Start, (void**)&o_Start);
    else // BUG-1059: the message named the wrong symbol
        H->log(M, SK_WARN, "drama: SporeCoop::DramaManager_StartEvent missing: a guest's own world events are not held back");
    if (uintptr_t u = H->sym("SporeCoop::SummonEvent_Update"))
        H->hook_create(M, (void*)u, (void*)h_SummonUpdate, (void**)&o_SummonUpdate);
    else
        H->log(M, SK_WARN, "drama: SporeCoop::SummonEvent_Update missing: a flock summoned for a partner follows the host's avatar, not the partner");
    if (uintptr_t mc = H->sym("SporeCoop::DramaManager_IsMateCandidate"))
        H->hook_create(M, (void*)mc, (void*)h_IsMateCand, (void**)&o_IsMateCand);
    if (uintptr_t du = H->sym("SporeCoop::DramaManager_Update"))
        H->hook_create(M, (void*)du, (void*)h_DramaUpdate, (void**)&o_DramaUpdate);
    static const uint8_t kSigIsEventActive[] = {0x8B, 0x44, 0x24, 0x04, 0x6A, 0x01, 0x50, 0xE8, 0x94, 0xFF, 0xFF, 0xFF};
    a_IsEventActive = resolve_ep1_bytes(0x00D4CAE0u, kSigIsEventActive, sizeof kSigIsEventActive);
    static const uint8_t kSigTickDramaEvents[] = {0x83, 0xEC, 0x28, 0x53, 0x8B, 0xD9, 0xE8, 0x25, 0xF0, 0xDE, 0xFF, 0xF6};
    if (uintptr_t td = resolve_ep1_bytes(0x00D4E450u, kSigTickDramaEvents, sizeof kSigTickDramaEvents))
        H->hook_create(M, (void*)td, (void*)h_TickDramaEvents, (void**)&o_TickDramaEvents);
    static const uint8_t kSigAssignBabyTeacher[] = {0x51, 0x55, 0x56, 0x8B, 0xF1, 0x8B, 0x46, 0x14, 0x8D, 0x6E, 0x14, 0x50};
    if (uintptr_t abt = resolve_ep1_bytes(0x00D4B1D0u, kSigAssignBabyTeacher, sizeof kSigAssignBabyTeacher))
        H->hook_create(M, (void*)abt, (void*)h_AssignBabyTeacher, (void**)&o_AssignBabyTeacher);
    // Pass 3 (CC-13): hook cSPDramaManager::ShutdownKind (0x00D4D570) and ShutdownAllActiveEvents (0x00D4D670)
    static const uint8_t kSigShutdownKind[] = {0x83, 0xEC, 0x0C, 0x8B, 0x44, 0x24, 0x10, 0x55};
    if (uintptr_t sk = resolve_ep1_bytes(0x00D4D570u, kSigShutdownKind, sizeof kSigShutdownKind))
        H->hook_create(M, (void*)sk, (void*)h_ShutdownKind, (void**)&o_ShutdownKind);
    static const uint8_t kSigShutdownAll[] = {0x51, 0x55, 0x8B, 0xE9, 0x8B, 0x4D, 0x58, 0x8D};
    if (uintptr_t sa = resolve_ep1_bytes(0x00D4D670u, kSigShutdownAll, sizeof kSigShutdownAll))
        H->hook_create(M, (void*)sa, (void*)h_ShutdownAllActiveEvents, (void**)&o_ShutdownAllActiveEvents);
}

static bool summon_for_now(void* puppet, uint8_t owner)
{
    creature_rivals_logic::DramaQuery dq{};
    dq.fix_enabled = g_rivals_drama_fix;
    dq.creature_rivals = creature_rivals::active();
    dq.tribe_rivals = tribe_rivals::active();
    dq.is_host = is_host();
    dq.is_guest = is_guest();
    dq.kind = 8;
    dq.is_summon_for_guest = true;
    auto ract = creature_rivals_logic::evaluate_rivals_drama(dq);
    if (ract == creature_rivals_logic::DramaAction::BlockEvent) {
        g_rivals_flock_isolated++;
        g_rivals_blocked++;
        H->log(M, SK_INFO, "drama: rival guest Summon Flock blocked on host (rivals.drama_isolate, BUG-1566)");
        return false;
    }
    bool isolate_flock = (ract == creature_rivals_logic::DramaAction::IsolateFlock);
    void* mgr = a_Get ? skg::cdecl_call<void*>(a_Get) : nullptr;
    void* nm = game::noun_manager();
    if (!mgr || !a_StartKind || !nm || !puppet || !game::is_puppet(puppet) || is_guest())
        return false;
    void*& av = skg::field<void*>(nm, game::kNounAvatarOff);
    void* real = av;
    if (!real)
        return false;
    std::set<void*> prev_pack;
    // BUG-1861: track newly spawned flock members in BOTH Together and Rivals so they get transient follower
    // ownership (separate from permanent g_pack_owners) and never leak onto Host's HUD or follow Host's avatar.
    if (owner >= 1 && owner < 8) {
        game::for_each_object(
            [](void* o, uint32_t noun, void* u) {
                if (noun == 0x18EB45Eu && game::pack_member(o))
                    ((std::set<void*>*)u)->insert(o);
                return true;
            },
            &prev_pack);
    }
    // (a puppet of the partner's own creature has no archetype tuning: it borrows the avatar's, as in the AI swap)
    // BUG-1714 (CRE-33): register &tun in swap_open alongside &av so an SEH fault restores tun=nullptr too.
    void*& tun = skg::field<void*>(puppet, 0xE84);
    void* lent = !tun ? skg::field<void*>(real, 0xE84) : nullptr;
    unsigned before = g_started[8];
    g_summon_started_evs.clear();
    size_t mark = 0;
    size_t own = 0;
    if (game::lend_ledger_on()) {
        if (lent) {
            mark = game::swap_open(game::swap_undo_ptr_if, &tun, (uintptr_t)lent, "flock tuning");
            own++;
        }
        size_t m2 = game::swap_open(game::swap_undo_u32, &av, (uintptr_t)real, "flock avatar");
        if (own == 0)
            mark = m2;
        own++;
    }
    if (lent)
        tun = lent;
    av = puppet;
    {
        callguard::Hold in_summon_for(g_in_summon_for);
        if (owner >= 1 && owner < 8)
            npc::set_summon_flock_owner(owner);
        skg::thiscall<void>(a_StartKind, mgr, 8, 0);
        if (owner >= 1 && owner < 8)
            npc::set_summon_flock_owner(0);
    }
    av = real;
    if (lent && tun == lent)
        tun = nullptr;
    if (game::lend_ledger_on() && own > 0)
        game::swap_close(mark, own);
    bool ok = g_started[8] != before;
    int detached = 0, assigned = 0;
    if (ok && owner >= 1 && owner < 8) {
        struct FlockAddedCtx {
            const std::set<void*>* prev;
            std::vector<void*> added;
        } dctx{&prev_pack, {}};
        game::for_each_object(
            [](void* o, uint32_t noun, void* u) {
                auto* ctx = (FlockAddedCtx*)u;
                if (noun == 0x18EB45Eu && game::pack_member(o) && !ctx->prev->count(o))
                    ctx->added.push_back(o);
                return true;
            },
            &dctx);
        for (void* c : dctx.added) {
            if (npc::register_guest_flock_member(c, owner))
                assigned++;
            // pass2 #17: keep Creature Rivals Summon Flock members in Posse BT (do NOT call a_PosseRemove);
            // npc.cpp's with_host_posse_only, PosseSim::OnTick, RingPlacer, and combat AI hooks isolate them from Host.
        }
    }
    // Pass 3 (CC-36): register ALL kind-8 events started by StartKind(8), not only the single last g_last_event[8].
    if (ok) {
        const game::LiveRef pup_ref = game::live_ref(puppet, 0x18EB45Eu);
        if (!g_summon_started_evs.empty()) {
            for (void* ev : g_summon_started_evs)
                g_flock_owners[ev] = {pup_ref, owner};
        } else if (g_last_event[8]) {
            g_flock_owners[g_last_event[8]] = {pup_ref, owner};
        }
    }
    g_summon_started_evs.clear();
    if (isolate_flock) {
        g_rivals_flock_isolated++;
        H->log(M, SK_INFO,
               "drama: rival guest %u Summon Flock for puppet %p: %s (assigned=%d detached=%d, rivals.drama_isolate)",
               (unsigned)owner, puppet, ok ? "started" : "none idle", assigned, detached);
        return ok;
    }
    g_flock_relayed += ok;
    H->log(M, SK_INFO, "drama: summon event for a partner's creature: %s (assigned=%d)", ok ? "started" : "none idle",
           assigned);
    return ok;
}

static void drain_pending_summons_task(void*)
{
    g_pending_summon_scheduled = false;
    std::vector<PendingSummonReq> batch;
    batch.swap(g_pending_summons);
    for (auto& req : batch) {
        if (req.gen != g_drama_defer_gen || is_guest() || !game::in_creature_stage() || game::leaving_stage())
            continue;
        if (req.world_epoch && game::world_epoch() != req.world_epoch)
            continue;
        void* pup = game::live(req.puppet);
        bool ok = false;
        if (pup && game::is_puppet(pup) && !game::is_dead(pup))
            ok = summon_for_now(pup, req.owner);
        if (req.on_done)
            req.on_done(ok);
    }
}

bool summon_for(void* puppet, uint8_t owner, std::function<void(bool)> on_done)
{
    creature_rivals_logic::DramaQuery dq{};
    dq.fix_enabled = g_rivals_drama_fix;
    dq.creature_rivals = creature_rivals::active();
    dq.tribe_rivals = tribe_rivals::active();
    dq.is_host = is_host();
    dq.is_guest = is_guest();
    dq.kind = 8;
    dq.is_summon_for_guest = true;
    if (creature_rivals_logic::evaluate_rivals_drama(dq) == creature_rivals_logic::DramaAction::BlockEvent) {
        g_rivals_flock_isolated++;
        g_rivals_blocked++;
        H->log(M, SK_INFO, "drama: rival guest Summon Flock blocked on host (rivals.drama_isolate, BUG-1566)");
        return false;
    }
    if (!puppet || !game::is_puppet(puppet) || is_guest() || !a_Get || !a_StartKind)
        return false;
    game::LiveRef ref = game::live_ref(puppet, 0x18EB45Eu);
    if (!ref)
        return false;
    // Pass 3 (CC-04): defer StartKind(8) outside Present(); deduplicate pending requests per owner.
    for (const auto& cur : g_pending_summons) {
        if (cur.owner == owner)
            return true;
    }
    if (H && H->run_outside_frame) {
        g_pending_summons.push_back({ref, owner, game::world_epoch(), g_drama_defer_gen, std::move(on_done)});
        if (!g_pending_summon_scheduled) {
            g_pending_summon_scheduled = true;
            H->run_outside_frame(drain_pending_summons_task, nullptr);
        }
        return true;
    }
    const bool ok = summon_for_now(puppet, owner);
    if (on_done)
        on_done(ok);
    return ok;
}

// GD-52 (BUG-1808) / pass2 P2 #7: query cSPDramaManager::IsDramaEventActive(8) so save-loaded flocks are detected.
bool flock_active()
{
    if (a_Get && a_IsEventActive) {
        if (void* mgr = skg::cdecl_call<void*>(a_Get))
            return skg::thiscall<bool>(a_IsEventActive, mgr, 8u);
    }
    void* ev = g_last_event[8];
    return ev && skg::readable(ev, 0x10) && ((const uint8_t*)ev)[0xC] != 0;
}

// WP-K (BUG-1305 tests): the mate the drama manager picked (mgr +0x38, a creature in the object list), else null
void* mate()
{
    void* mgr = a_Get ? skg::cdecl_call<void*>(a_Get) : nullptr;
    if (!mgr || !skg::readable(mgr, 0x40))
        return nullptr;
    void* m = *(void**)((uint8_t*)mgr + 0x38);
    return m && game::creature_listed(m) ? m : nullptr;
}

std::string debug(const std::vector<std::string>& a)
{
    char b[512];
    if (a.size() >= 2 && a[0] == "mask") {
        g_mask = (unsigned)strtoul(a[1].c_str(), nullptr, 16);
    } else if (a.size() >= 2 && a[0] == "hold") {
        g_test_hold = (unsigned)strtoul(a[1].c_str(), nullptr, 16);
    } else if (a.size() >= 2 && a[0] == "start") {
        // the game's own "start every idle event of this kind" (0xD4D740, as the stage's start does)
        unsigned kind = (unsigned)atoi(a[1].c_str());
        void* mgr = a_Get ? skg::cdecl_call<void*>(a_Get) : nullptr;
        if (!mgr || !a_StartKind || kind > 8)
            return "no drama manager / symbol / kind\n";
        skg::thiscall<void>(a_StartKind, mgr, (int)kind, 0);
    }
    std::string out;
    if (a.size() >= 1 && a[0] == "target") {
        // BUG-1078 tests: the creature attack event's attacked tribe (object property 0x5F11333); `target <obj hex>`
        // sets it with the game's own setter, as SpawnNpcTribe does for the NPC tribe of its pick (0xD516B0)
        void* ev = g_last_event[7];
        if (!ev)
            return "no creature_attack event seen yet (coop.drama start 7 first)\n";
        if (a.size() >= 2) {
            void* t = (void*)(uintptr_t)strtoull(a[1].c_str(), nullptr, 16);
            if (!t || !skg::readable(t, 0x370) || game::cast(t, kTribeType) != t)
                return "not a tribe\n";
            if (!a_EvSetObj)
                return "no setter symbol\n";
            skg::thiscall<void>(a_EvSetObj, ev, kAttackTribeKey, t);
        }
        void* t = attack_tribe(ev);
        snprintf(b, sizeof b, "attack_target event=%p tribe=%p place=%p alive=%d fix=%d dropped=%u\n", ev, t,
                 t ? attack_place(t) : nullptr, t ? (int)game::listed(t, kTribeNoun) : -1, (int)g_attack_target_fix,
                 g_targets_dropped);
        return b;
    }
    if (a.size() >= 1 && a[0] == "mate") {
        // BUG-0177 (docs/re/creature.md#creature-mating-call): the mate the drama manager picked near the nest (mgr
        // +0x38 mpMate, marked +0xB58 & 0x10), and the avatar's behaviour tree node (brain +0xB4C, +0x1D8: 02D852F0
        // while it goes to mate)
        void* mgr = a_Get ? skg::cdecl_call<void*>(a_Get) : nullptr;
        if (!mgr || !skg::readable(mgr, 0x40))
            return "no drama manager\n";
        uint8_t* mate = *(uint8_t**)((uint8_t*)mgr + 0x38);
        uint8_t* av = (uint8_t*)game::avatar();
        auto node = [](uint8_t* c) -> uint32_t {
            if (!c || !skg::readable(c + 0xB4C, 4))
                return 0;
            uint8_t* br = *(uint8_t**)(c + 0xB4C);
            return br && skg::readable(br + 0x1D8, 4) ? *(uint32_t*)(br + 0x1D8) : 0;
        };
        bool ok = mate && skg::readable(mate, 0xB60);
        net::Vec3 p = ok ? game::position(mate) : net::Vec3{};
        snprintf(b, sizeof b, "mate %p flags=%X node=%08X pos=(%.1f %.1f %.1f) | avatar node=%08X eggs=%d flags=%X\n",
                 (void*)mate, ok ? *(uint32_t*)(mate + 0xB58) : 0, ok ? node(mate) : 0, p.x, p.y, p.z, node(av),
                 av && skg::readable(av + 0x1678, 4) ? *(int*)(av + 0x1678) : -1,
                 av && skg::readable(av + 0xB58, 4) ? *(uint32_t*)(av + 0xB58) : 0);
        return b;
    }
    if (g_test_hold) {
        snprintf(b, sizeof b, "drama: test hold=%X held:", g_test_hold);
        out += b;
        for (int k = 0; k < 9; k++)
            if (g_test_hold >> k & 1) {
                snprintf(b, sizeof b, " %s=%u", kKind[k], g_held[k]);
                out += b;
            }
        out += "\n";
    }
    snprintf(b, sizeof b, "drama: mask=%X guest=%d mode=%08X flock_relay=%d relayed=%u refused=%u updates=%u "
             "flock_event=%p forgotten=%u shared=%d host_sends=%d rivals_isolate=%d rivals_blocked=%u rivals_flock_isolated=%u flock_owners=%zu\n",
             g_mask, (int)is_guest(), game::mode_id(), (int)g_flock_relay, g_flock_relayed, g_flock_refused,
             g_flock_updates, g_flock_owners.empty() ? nullptr : g_flock_owners.begin()->first,
             g_flock_forgotten, (int)g_shared_fix,
             (int)(is_guest() && player_rules::host_sends_drama()), (int)g_rivals_drama_fix,
             g_rivals_blocked, g_rivals_flock_isolated, g_flock_owners.size()); // BUG-1282, BUG-1566, BUG-1674, BUG-1698
    out += b;
    for (int k = 0; k < 9; k++) {
        const uint8_t* ev = (const uint8_t*)g_last_event[k];
        if (!ev && !g_started[k] && !g_refused[k])
            continue;
        snprintf(b, sizeof b, "  %-16s started=%u refused=%u event=%p active=%d relayed_tx=%u relayed_rx=%u\n", kKind[k],
                 g_started[k], g_refused[k], (const void*)ev, ev && skg::readable(ev + 0xC, 1) ? (int)ev[0xC] : -1,
                 g_relayed_tx[k], g_relayed_rx[k]); // BUG-1059, BUG-1282
        out += b;
    }
    return out;
}

} // namespace drama
