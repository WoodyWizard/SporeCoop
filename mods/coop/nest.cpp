#include "nest.h"
#include "lifecycle.h"
#include "net/interp.h"
#include "player_life.h"

#include <algorithm>
#include <vector>

namespace nest {

static constexpr float kMaxMigrateDna = 50.f; // Spore Creature stage migration goals award 25 or 50 DNA
static constexpr float kMigrateSenderMaxDist = 80.f;
static constexpr float kMigrateDeferredSenderMaxDist = 120.f;

// BUG-2142: per-slot participant incarnation binding so waiting and detached Together nest migrations
// cannot survive requester departure or attach to a replacement occupant in the same slot.
struct MigrateSlotToken {
    uint32_t gen = 0;         // monotonic local generation for this slot (nonzero while occupied/bound)
    uint32_t join_serial = 0; // lifecycle::Ctx::join_serial when known (0 if synthetic/unbound)
    bool operator==(const MigrateSlotToken&) const = default;
};

struct MigrateSlotState {
    uint32_t gen = 0;
    uint32_t join_serial = 0;
    uint32_t next_gen = 1;

    MigrateSlotToken bind_or_current()
    {
        if (gen == 0) {
            gen = next_gen++;
            if (gen == 0)
                gen = next_gen++;
        }
        return {gen, join_serial};
    }

    MigrateSlotToken on_join(uint32_t serial)
    {
        gen = next_gen++;
        if (gen == 0)
            gen = next_gen++;
        join_serial = serial;
        return {gen, join_serial};
    }

    void on_leave()
    {
        gen = 0;
        join_serial = 0;
    }

    bool matches(const MigrateSlotToken& tok) const
    {
        return tok.gen != 0 && gen == tok.gen && join_serial == tok.join_serial;
    }
};

struct MigrateSlots {
    static constexpr size_t kSlots = 8;
    MigrateSlotState slots[kSlots]{};

    MigrateSlotToken bind_or_current(uint8_t id)
    {
        if (id == 0)
            return {1u, 0u}; // host-originated migration on guest has no guest slot
        return id < kSlots ? slots[id].bind_or_current() : MigrateSlotToken{};
    }

    MigrateSlotToken on_join(uint8_t id, uint32_t serial)
    {
        return (id > 0 && id < kSlots) ? slots[id].on_join(serial) : MigrateSlotToken{};
    }

    void on_leave(uint8_t id)
    {
        if (id > 0 && id < kSlots)
            slots[id].on_leave();
    }

    bool matches(uint8_t id, const MigrateSlotToken& tok) const
    {
        if (id == 0)
            return true;
        return id < kSlots && slots[id].matches(tok);
    }

    void clear_active()
    {
        for (auto& s : slots)
            s.on_leave();
    }
};

// BUG-2023: stash kKindMigrate if received outside Creature Stage or before the target nest streams in, and retry in tick().
enum class SenderCheck { Accept, Retry, Reject };
struct PendingMigrate {
    bool active = false;
    uint8_t from = 0;
    net::Vec3 pos{};
    float dna = 0.f;
    double at = 0.0;
    double next_try = 0.0;
    double sender_until = 0.0;
    MigrateSlotToken owner{};
    double last_step = 0.0; // BUG-2247: tracks last step_pending timestamp so TTL pauses cleanly during Editor/cinematic/egg

    bool sender_expired(double now) const { return sender_until > 0 && now >= sender_until; }

    float max_dist(bool pending) const
    {
        return pending && !sender_until ? kMigrateDeferredSenderMaxDist : kMigrateSenderMaxDist;
    }

    SenderCheck check_sender(bool pending, uint8_t player, const net::Vec3& target, float award,
                             double now, bool have_sender, float distance,
                             MigrateSlotToken req_owner = {})
    {
        if (have_sender && distance <= max_dist(pending))
            return SenderCheck::Accept;
        // Start the sender wait once the nest is loaded, even if streaming already took a retry.
        if (!pending)
            *this = {true, player, target, std::clamp(award, 0.f, kMaxMigrateDna), now, 0.0, 0.0, req_owner};
        if (!sender_until) {
            next_try = now + 0.1;
            sender_until = now + 2.0;
        }
        return now < sender_until ? SenderCheck::Retry : SenderCheck::Reject;
    }
};
static PendingMigrate g_pending_migrate;
// Only a sender retry belongs to the current open world. A streaming wait can predate its first frame.
LIFECYCLE_STATE("nest.migration_sender", lifecycle::kSession | lifecycle::kWorld, nullptr, [] {
    if (g_pending_migrate.sender_until)
        g_pending_migrate = {};
}, []() -> size_t { return g_pending_migrate.active && g_pending_migrate.sender_until; });

struct DeferredMigrateTask {
    uint64_t id = 0;
    uint8_t from = 0;
    MigrateSlotToken owner{};
    net::Vec3 pos{};
    float wire_dna = 0.f;
    double now = 0.0;
    bool from_pending = false;
    uint32_t world_epoch = 0;
    uint32_t gen = 0;
};

enum class PendingTickAction { None, Dropped, SenderExpired, Retry };

struct MigrateDispatchState {
    MigrateSlots slots;
    std::vector<DeferredMigrateTask> queued;
    uint64_t next_task_id = 1;
    uint32_t defer_gen = 1;

    bool has_pending_retry() const
    {
        for (const auto& t : queued)
            if (t.from_pending)
                return true;
        return false;
    }

    DeferredMigrateTask enqueue(uint8_t from, MigrateSlotToken owner, const net::Vec3& pos, float wire_dna,
                                double now, bool from_pending, uint32_t world_epoch)
    {
        if (!slots.matches(from, owner))
            return {};
        std::erase_if(queued, [&](const DeferredMigrateTask& t) {
            return t.from == from && t.from_pending == from_pending;
        });
        if (queued.size() >= 8)
            return {};
        DeferredMigrateTask t{};
        t.id = next_task_id++;
        if (t.id == 0)
            t.id = next_task_id++;
        t.from = from;
        t.owner = owner;
        t.pos = pos;
        t.wire_dna = wire_dna;
        t.now = now;
        t.from_pending = from_pending;
        t.world_epoch = world_epoch;
        t.gen = defer_gen;
        queued.push_back(t);
        return t;
    }

    bool take_valid(const DeferredMigrateTask& t, bool connected, uint32_t cur_world_epoch,
                    const PendingMigrate& pending)
    {
        bool found = false;
        for (auto it = queued.begin(); it != queued.end(); ++it) {
            if (it->id == t.id) {
                queued.erase(it);
                found = true;
                break;
            }
        }
        if (!found || t.id == 0 || t.gen != defer_gen || !connected)
            return false;
        if (t.world_epoch && cur_world_epoch != t.world_epoch)
            return false;
        if (!slots.matches(t.from, t.owner))
            return false;
        if (t.from_pending && (!pending.active || pending.from != t.from || pending.owner != t.owner))
            return false;
        return true;
    }

    PendingTickAction step_pending(PendingMigrate& pending, double now, bool has_session, bool rivals_active,
                                   bool can_retry_in_game, uint8_t* expired_from = nullptr,
                                   bool pause_ttl = false) const
    {
        if (!pending.active)
            return PendingTickAction::None;
        if (!has_session || rivals_active || !slots.matches(pending.from, pending.owner)) {
            pending = {};
            return PendingTickAction::Dropped;
        }
        // BUG-2247: hold the 60 s streaming TTL while local player is in Editor, cinematic, or egg.
        if (pause_ttl && !pending.sender_until) {
            const double prev = pending.last_step > 0.0 ? pending.last_step : pending.at;
            if (now > prev)
                pending.at += (now - prev);
        }
        pending.last_step = now;
        if (!pause_ttl && !pending.sender_until && now - pending.at > 60.0) {
            pending = {};
            return PendingTickAction::Dropped;
        }
        if (pending.sender_expired(now)) {
            if (expired_from)
                *expired_from = pending.from;
            pending = {};
            return PendingTickAction::SenderExpired;
        }
        if (!has_pending_retry() && can_retry_in_game && now >= pending.next_try) {
            pending.next_try = now + (pending.sender_until ? 0.1 : 0.5);
            return PendingTickAction::Retry;
        }
        return PendingTickAction::None;
    }

    void cancel_player(uint8_t id, PendingMigrate& pending)
    {
        if (id == 0)
            return;
        if (pending.active && pending.from == id)
            pending = {};
        std::erase_if(queued, [id](const DeferredMigrateTask& t) { return t.from == id; });
    }

    size_t held_for(uint8_t id, const PendingMigrate& pending) const
    {
        if (id == 0)
            return 0;
        size_t n = (pending.active && pending.from == id) ? 1u : 0u;
        for (const auto& t : queued)
            if (t.from == id)
                n++;
        return n;
    }

    void on_leave(uint8_t id, PendingMigrate& pending)
    {
        if (id == 0)
            return;
        cancel_player(id, pending);
        slots.on_leave(id);
    }

    void on_join(uint8_t id, uint32_t join_serial, PendingMigrate& pending)
    {
        if (id == 0)
            return;
        cancel_player(id, pending);
        slots.on_join(id, join_serial);
    }

    void reset_world(PendingMigrate& pending)
    {
        ++defer_gen;
        queued.clear();
        pending = {};
    }

    void reset_session(PendingMigrate& pending)
    {
        reset_world(pending);
        slots.clear_active();
    }
};
static MigrateDispatchState g_migrate;

static void on_migrate_player_event(const lifecycle::Ctx& c)
{
    if (c.event == lifecycle::kPlayerLeave)
        g_migrate.on_leave(c.player, g_pending_migrate);
    else if (c.event == lifecycle::kPlayerJoin)
        g_migrate.on_join(c.player, c.join_serial, g_pending_migrate);
}
LIFECYCLE_HOOK("nest.player", lifecycle::kPlayerJoin | lifecycle::kPlayerLeave, -88, on_migrate_player_event, false);
PLAYER_STATE(
    "nest.migration", [](uint8_t id) { g_migrate.on_leave(id, g_pending_migrate); },
    [](uint8_t id) -> size_t { return g_migrate.held_for(id, g_pending_migrate); });

} // namespace nest

#ifndef NEST_PURE_HELPERS_ONLY
#include "actor_scope.h"
#include "call_guard.h"
#include "creations.h"
#include "creature_rivals.h"
#include "drama.h"
#include "npc.h"
#include "player_rules.h"
#include "revive.h"

#include <windows.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <vector>

#include "fixes.h"
#include "game.h"
#include "i18n.h"
#include "mirror_fx.h"
#include "modes.h"
#include "net/protocol.h"
#include "notify.h"
#include "own_progress.h"
#include "own_world.h"
#include "savestrip.h"
#include "sporekit_game.hpp"
#include "world.h"

namespace creature_rivals {
bool host_nest_occupied_by_rival(const net::Vec3& pos);
}

namespace nest {

using namespace skg;

static const SkHost* H;
static SkMod* M;
static Ctx C;

// nouns (RegisterNounType in 0xB24720, GOG 2024; docs/re/creature.md#creature-nest-eggs)
constexpr uint32_t kEggNoun = 0x02A034CD;   // cEgg (size 0x228, ctor 0xC6A410)
constexpr uint32_t kFruitNoun = 0x02C9CC91; // cFruit
constexpr uint32_t kNestNoun = 0x52AA6122;  // cNest
// cEgg fields (attribute table 0x134CF40)
constexpr uintptr_t kEggState = 0x1E8, kEggHatch = 0x1F0, kEggHerd = 0x1F4, kEggToHatch = 0x218;

static bool over_ground(const net::Vec3& q, float& og)
{
    float rad = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z), gr = game::ground_radius(q);
    og = gr > 1 ? rad - gr : -999.f;
    return gr > 1;
}


// ---------------------------------------------------------------- BUG-0384
// The eggs at another species' nest are cEgg objects (noun 0x2A034CD) of the nest's herd (cHerd mEggs
// +0x54): a herd that misses members picks one of them as the egg layer (cHerd::Update 0xC6D960,
// +0x194, its eggs to lay +0x1678), the layer lays them (behaviour node 0xD6CDB0 -> cHerd::LayEgg
// 0xC6D0B0, state 6), they hatch into new members after 2.5-3.5 min (0xC6B1E0, state 3) or are eaten
// (the eat node 0xDBD460 -> cEgg::SetState(4)). Every game runs this for its own herds; on a guest the
// mod removes its own NPCs, so the guest's nest herds have no members, no layer and no eggs: the
// host's eggs were missing on the guest (the guest's own eggs, while it simulated its NPCs itself, were
// never on the host). Now the host sends the eggs of the NPC nests near each guest (1 Hz, positions,
// states) and the guest shows them as eggs of its own (mirrors: no herd, never hatch, never saved),
// on the guest's own ground; a mirror the guest eats is eaten on the host.
// `coop.fix nest.eggs off`: each game keeps its own eggs (0.7.3.3).
static bool g_eggs_fix = true;
COOP_FIX("nest.eggs", "BUG-0384", g_eggs_fix, "creature: the host's eggs at the NPC nests are shown and eaten on the guests");

// BUG-0896: the host sent its eggs once a second (unreliable). An egg that hatched on the host stood whole on a guest for
// up to a second while its hatchling (a small creature, half health) already stood there as an NPC: a guest's click
// or bite at the egg took the hatchling, killed it at once, and the host credited the guest's hunt (+4 DNA, a body at
// the egg's place). With nest.hatch_now the host looks at the eggs of its last snapshot every frame and sends a
// snapshot at once when one of them hatched or was eaten; a guest's eat of an egg that is no longer whole is answered
// with a snapshot at once too. Off: once a second only (0.7.12).
static bool g_hatch_now_fix = true;
COOP_FIX("nest.hatch_now", "BUG-0896", g_hatch_now_fix, "creature: an NPC egg that hatches or is eaten on the host is shown so on the guests at once, not up to a second later");

// BUG-0474: the animal nests of the Tribe stage are the same cHerd / cEgg objects, and the guest's game removes its
// own animals there too (tribe proxies): the host's eggs were missing on every guest. The mirrors run in Tribe too.

// BUG-0660 (docs/re/creature.md#creature-family-eggs): the players' own nest is the avatar family's herd (+0x84 set),
// left out of nest.eggs: its members are NPCs too (the guest's are the host's, mirrored, with no AI), so only the host's
// family lays eggs (a family member missing: cHerd::Update's layer) and they were the host's alone (the detector's
// `Creature:noun_only_host:egg` / `host_only:egg` at the players' nest for minutes). With nest.eggs_family the host sends
// the family's eggs too (the state byte | kFamilyBit: older guests skip them); a guest binds its own family egg within
// kOwnBind of a host egg (both games load the save's) and follows its hatch / eat, and shows the others as mirrors of
// its own family herd. Off: the family's eggs are each game's own (0.7.10).
static bool g_family_fix = true;
COOP_FIX("nest.eggs_family", "BUG-0660", g_family_fix, "creature: the eggs in the players' own nest are the host's in every game");
static bool g_migrate_hatch_gate_fix = true;
COOP_FIX("nest.migrate_hatch_gate", "BUG-2247", g_migrate_hatch_gate_fix,
         "creature: defer Together nest migration during cinematics and avatar egg hatching and pause migration TTL while in editor");
bool migrate_hatch_gate_enabled() { return g_migrate_hatch_gate_fix; }
static bool g_eat_outside_frame_fix = true;
COOP_FIX("nest.eat_outside_frame", "BUG-2249", g_eat_outside_frame_fix,
         "creature: defer nest::on_eat egg state and diplomacy mutations out of D3D9::Present");
constexpr uint8_t kFamilyBit = 0x80;
constexpr float kOwnBind = 4.f, kOwnDrift = 0.5f;
static uint32_t g_family_tx, g_own_bound, g_family_made, g_own_placed;

static bool egg_stage() { return game::in_creature_stage() || game::mode_id() == modes::kTribe; }

constexpr uint8_t kKindSnap = 0, kKindEat = 1, kKindMigrate = 2, kKindMateCall = 3, kKindCrack = 4; // BUG-1659 + CC-34: egg crack states 1/2
constexpr int kMaxSnap = 20;           // eggs per snapshot (49 bytes each, one packet)
constexpr float kEggRelevance = 110.f; // m around a guest (the NPCs' relevance)
// Tribe (BUG-0474): a player is a pointer that roams the small map; the camera sees the nests far from it (lane 9:
// 3 of 4 eggs farther than 110 m from the guest's pointer were missing on it)
constexpr float kEggRelevanceTribe = 400.f;
constexpr double kSnapInterval = 1.0, kStale = 3.5;

static uintptr_t a_NounGet, a_CreateInstance, a_DestroyInstance, a_SetState, a_Snap, a_Surface, a_PlanetGet, a_PostStim,
    a_RelMgrGet, a_RelEvent, a_GoalMgrGet, a_GoalFind, a_GoalComplete, a_DramaMgrGet, a_DramaSetPropTheme, a_NestHerdFor;

static uintptr_t resolve_ep1_bytes(uint32_t va, const uint8_t* sig, size_t n)
{
    if (!H || !H->rebase)
        return 0;
    uintptr_t p = H->rebase(va);
    if (!p || !skg::readable((const void*)p, n))
        return 0;
    return std::memcmp((const void*)p, sig, n) == 0 ? p : 0;
}

// BUG-1652 / BUG-1685 / pass2 #13: cEgg::SetState + cEgg::TakeDamage hooks protect Neutral/Allied Guest home-nest eggs
// and Together family eggs from the local avatar across crack states 1/2/4 without blocking wild NPC egg raids.
typedef void(SK_THISCALL* EggSetState_t)(void*, int);
static EggSetState_t o_SetState;
static bool g_in_egg_set = false;
CALL_GUARD("nest.egg_set", g_in_egg_set);

typedef void(SK_THISCALL* EggTakeDamage_t)(void*, float, uint32_t, int, const void*, void*);
static EggTakeDamage_t o_EggTakeDamage;
static bool g_in_egg_dmg_other = false;
CALL_GUARD("nest.egg_dmg_other", g_in_egg_dmg_other);

static void call_set_state(void* egg, int state)
{
    if (!egg)
        return;
    callguard::Hold guard(g_in_egg_set);
    if (o_SetState)
        o_SetState(egg, state);
    else if (a_SetState)
        thiscall<void>(a_SetState, egg, state);
}

static bool is_host();
static bool is_guest();

static bool egg_protected_from_local_player(void* egg, uint8_t* out_owner = nullptr)
{
    if (out_owner)
        *out_owner = 255;
    if (!egg || !skg::readable(egg, kEggHerd + 4))
        return false;
    if (!(is_host() || is_guest()) || !game::in_creature_stage())
        return false;
    void* herd = field<void*>(egg, kEggHerd);
    if (creature_rivals::active()) {
        uint8_t me = C.sess ? C.sess->my_id() : 0;
        uint8_t owner = herd ? creature_rivals::herd_owner(herd) : 255;
        if (owner != 255 && (owner == me || !creature_rivals::allow_pvp_damage(me, owner, true))) {
            if (out_owner)
                *out_owner = owner;
            return true;
        }
        return false;
    }
    if (is_guest() && herd && skg::readable(herd, 0x88) && field<uint8_t>(herd, 0x84) != 0)
        return true;
    return false;
}

static bool local_avatar_acting_on_egg(void* egg)
{
    void* av = game::avatar();
    if (!av || !egg || !skg::readable(av, 0xE80))
        return false;
    void* target_comb = field<void*>(av, 0xE7C);
    if (target_comb && target_comb == (void*)((uint8_t*)egg + 0x120))
        return true;
    net::Vec3 ep{};
    if (!game::object_position(egg, ep))
        return false;
    float av_d = net::dist(game::position(av), ep);
    if (av_d > 7.5f)
        return false;
    // If another live creature is much closer to the egg than our avatar (e.g. wild nest raider), let it eat.
    struct Q {
        void* av;
        net::Vec3 ep;
        float av_d;
        bool closer_other;
    } q{av, ep, av_d, false};
    game::for_each_object(
        [](void* c, uint32_t noun, void* u) {
            auto* q = (Q*)u;
            if (noun != 0x18EB45Eu || !c || c == q->av || game::is_dead(c))
                return true;
            float cd = net::dist(game::position(c), q->ep);
            if (cd < 3.5f && cd + 0.5f < q->av_d) {
                q->closer_other = true;
                return false;
            }
            return true;
        },
        &q);
    return !q.closer_other;
}

static void* egg_attacker_creature(void* attackerComb)
{
    if (!attackerComb)
        return nullptr;
    if (skg::readable(attackerComb, 4) && skg::readable(*(void**)attackerComb, 0x10)) {
        if (void* obj = vcall<void*>(attackerComb, 0x0C / 4); obj && game::creature_listed(obj))
            return obj;
    }
    void* raw = (uint8_t*)attackerComb - game::kCombatOff;
    return game::creature_listed(raw) ? raw : nullptr;
}

static uint8_t egg_attacker_owner(void* att)
{
    if (!att)
        return 255u;
    void* av = game::avatar();
    const uint8_t me = C.sess ? C.sess->my_id() : 0u;
    if (av && att == av)
        return me;
    if (game::is_puppet(att) && C.sess && C.puppet_of) {
        for (const auto& p : C.sess->players()) {
            if (p.id < 8 && C.puppet_of(p.id) == att)
                return p.id;
        }
    }
    if (uint8_t po = npc::pack_owner_of_creature(att); po < 8)
        return po;
    if (creature_rivals::active()) {
        uint8_t fo = creature_rivals::creature_family_owner(att);
        if (fo < 8)
            return fo;
    } else if (game::pack_member(att)) {
        return me;
    }
    return 255u;
}

static void SK_THISCALL h_EggTakeDamage(void* comb, float dmg, uint32_t pol, int type, const void* push,
                                        void* attackerComb)
{
    void* egg = comb ? (uint8_t*)comb - 0x120 : nullptr;
    void* av = game::avatar();
    void* att = egg_attacker_creature(attackerComb);
    if (!att) {
        if (void* ha = player_rules::hit_attacker(); ha && game::creature_listed(ha))
            att = ha; // Pass 3 (CC-17): recover Cone-Splash attacker when attackerComb == nullptr
    }
    const bool by_local_av = (av && att == av);
    if (egg && (is_host() || is_guest()) && game::in_creature_stage() && skg::readable(egg, kEggHerd + 4)) {
        if (by_local_av && revive::down())
            return;
        void* herd = field<void*>(egg, kEggHerd);
        const bool rivals_on = creature_rivals::active();
        const uint8_t att_owner = egg_attacker_owner(att);
        uint8_t egg_owner = 255u;
        bool together_fam = false;
        if (rivals_on) {
            egg_owner = herd ? creature_rivals::herd_owner(herd) : 255u;
            if (egg_owner == 255u && herd && skg::readable(herd, 0x88) && field<uint8_t>(herd, 0x84) != 0)
                egg_owner = is_host() ? 0u : (C.sess ? C.sess->my_id() : 0u);
        } else {
            together_fam = (herd && skg::readable(herd, 0x88) && field<uint8_t>(herd, 0x84) != 0);
        }
        const bool null_aoe_protected =
            (!att) && (egg_protected_from_local_player(egg) ||
                       (together_fam && (is_guest() || local_avatar_acting_on_egg(egg))));
        const bool war_ok = rivals_on && att_owner < 8 && egg_owner < 8 &&
                            creature_rivals::allow_pvp_damage(att_owner, egg_owner, true);
        if (should_block_egg_damage(rivals_on, att_owner, null_aoe_protected, egg_owner, together_fam, war_ok)) {
            if (H && M) {
                H->log(M, SK_INFO,
                       "nest: blocked attacker owner %u damaging protected egg (owner=%u fam=%d rivals=%d, CC-17)",
                       (unsigned)att_owner, (unsigned)egg_owner, (int)together_fam, (int)rivals_on);
            }
            return;
        }
    }
    if (!by_local_av) {
        callguard::Hold guard(g_in_egg_dmg_other);
        o_EggTakeDamage(comb, dmg, pol, type, push, attackerComb);
        return;
    }
    o_EggTakeDamage(comb, dmg, pol, type, push, attackerComb);
}

static void SK_THISCALL h_SetState(void* egg, int state)
{
    if (!g_in_egg_set && !g_in_egg_dmg_other && is_egg_crack_or_eat_state(state) && egg &&
        skg::readable(egg, kEggHerd + 4)) {
        const bool by_local_av = local_avatar_acting_on_egg(egg);
        if (by_local_av && revive::down())
            return; // BUG-1685: knocked-out player cannot eat/break eggs
        // BUG-1652 / BUG-1710 (CRE-10): protect Neutral/Allied/preserved rival home-nest eggs and Together
        // family eggs from the local avatar across crack states 1/2/4 without blocking wild NPC raids.
        uint8_t owner = 255;
        if (should_protect_egg_from_attacker(by_local_av, egg_protected_from_local_player(egg, &owner))) {
            if (H && M) {
                uint8_t me = C.sess ? C.sess->my_id() : 0;
                if (owner != 255)
                    H->log(M, SK_INFO,
                           "nest: blocked player %u eating protected player %u home-nest egg (BUG-1652/BUG-1710)",
                           (unsigned)me, (unsigned)owner);
                else
                    H->log(M, SK_INFO, "nest: blocked Guest eating Together family egg locally (BUG-1710)");
            }
            return;
        }
    }
    o_SetState(egg, state);
}

// BUG-1659 / BUG-1847: Together-mode nest migration sync via CreatureGame_JoinNestHerd (0x00D40C70).
typedef bool(SK_CDECL* JoinNestHerd_t)(void*);
static JoinNestHerd_t o_JoinNestHerd;
static bool g_in_join_nest = false;
CALL_GUARD("nest.join_nest", g_in_join_nest);
static bool g_relayed_migrate_drops_dna = false;
CALL_GUARD("nest.relayed_migrate_drops_dna", g_relayed_migrate_drops_dna);
static bool g_in_local_migrate = false;
CALL_GUARD("nest.local_migrate", g_in_local_migrate);

// Pass 3 (CC-04 / PRB-08): defer Present()-originated apply_migrate and K_MATE_CALL engine mutations onto run_outside_frame.
static uint32_t g_nest_defer_gen = 1;
struct DeferredMateCall {
    game::LiveRef best_ref{};
    game::LiveRef sender_ref{};
    net::Vec3 pos{};
    bool best_is_drama_mate = false;
    double now = 0.0;
    uint32_t world_epoch = 0;
    uint32_t gen = 0;
};
static std::vector<DeferredMateCall> g_defer_mate_calls;
static bool g_defer_mate_scheduled = false;
static float g_pending_migrate_dna = 0.f;
static double g_pending_migrate_dna_until = 0.0;
// BUG-2014: rate-limit and deduplicate kKindMigrate per nest herd so ping-ponging between nests cannot farm DNA.
static double g_migrate_rx_at = -100.0;
static std::set<uint32_t> g_migrated_herd_serials;
static uint32_t g_migrate_dna_grants = 0;
// Delayed fallback for Guest migration DNA in own_progress: wait for Spore's async cGoal::GrantDna (~10-25 s after
// CRG_ClaimNest) before granting fallback, and route fallback through own_progress::pay_debt().
struct PendingGuestMigDna {
    bool active = false;
    float amount = 0.f;
    uint32_t goal_id = 0;      // active uncompleted migration goal before o_JoinNestHerd (0 if none registered)
    uint8_t done_mask_before = 0;
    double started_at = 0.0;
    double grant_at = 0.0;
    uint32_t world = 0;
};
static PendingGuestMigDna g_guest_mig_fallback;

static void clear_stale_mate_near(const net::Vec3& new_nest)
{
    void* mate = drama::mate();
    if (!mate || game::is_dead(mate))
        return;
    float d = net::dist(game::position(mate), new_nest);
    if (d <= 40.f)
        return;
    if (skg::readable(mate, game::kFlagsOff + 4) && !IsBadWritePtr((uint8_t*)mate + game::kFlagsOff, 4)) {
        // BUG-2023: clear bit 0x10 so cDramaManager::Update releases stale mpMate next frame and selects one at the new nest.
        *(uint32_t*)((uint8_t*)mate + game::kFlagsOff) &= ~0x10u;
        if (H && M)
            H->log(M, SK_INFO, "nest: cleared stale drama mate %.1f m from new nest (BUG-2023)", d);
    }
}

bool in_relayed_migrate() { return g_in_join_nest; }
bool relayed_migrate_drops_dna() { return g_in_join_nest && g_relayed_migrate_drops_dna; }
bool in_local_migrate() { return g_in_local_migrate; }
bool consume_migrate_dna(float delta)
{
    if (!(g_pending_migrate_dna > 0.f) || !std::isfinite(delta))
        return false;
    double now = H ? H->time_seconds() : 0.0;
    if (now > g_pending_migrate_dna_until) {
        g_pending_migrate_dna = 0.f;
        return false;
    }
    if (std::fabs(delta - g_pending_migrate_dna) < 0.5f) {
        g_pending_migrate_dna = 0.f;
        return true;
    }
    return false;
}

static constexpr struct {
    uint32_t id;
    float fallback;
} kMigGoals[] = {{0x3A5E2B34u, 25.f}, {0x051BC3D0u, 50.f}};

static bool mig_goal_completed_or_gone(uint32_t goal_id)
{
    if (!goal_id || !a_GoalMgrGet || !a_GoalFind)
        return false;
    void* gm = cdecl_call<void*>(a_GoalMgrGet);
    if (!gm)
        return false;
    void* goal = thiscall<void*>(a_GoalFind, gm, goal_id);
    if (!goal)
        return true; // removed after completion
    if (!skg::readable(goal, 4))
        return false;
    void* vt = *(void**)goal;
    if (!vt || !skg::readable((const uint8_t*)vt + 0x60, 4))
        return false;
    return vcall<int>(goal, 0x60 / 4) == 5;
}

static uint8_t completed_migration_goals_mask()
{
    if (!a_GoalMgrGet || !a_GoalFind)
        return 0;
    void* gm = cdecl_call<void*>(a_GoalMgrGet);
    if (!gm)
        return 0;
    uint8_t mask = 0;
    for (uint8_t i = 0; i < 2; ++i) {
        void* goal = thiscall<void*>(a_GoalFind, gm, kMigGoals[i].id);
        if (!goal || !skg::readable(goal, 4))
            continue;
        void* vt = *(void**)goal;
        if (!vt || !skg::readable((const uint8_t*)vt + 0x60, 4))
            continue;
        if (vcall<int>(goal, 0x60 / 4) == 5)
            mask = (uint8_t)(mask | (1u << i));
    }
    return mask;
}

static float active_migration_goal_dna(uint32_t* out_goal_id = nullptr)
{
    if (out_goal_id)
        *out_goal_id = 0;
    if (!a_GoalMgrGet || !a_GoalFind)
        return 0.f;
    void* gm = cdecl_call<void*>(a_GoalMgrGet);
    if (!gm)
        return 0.f;
    for (const auto& mg : kMigGoals) {
        void* goal = thiscall<void*>(a_GoalFind, gm, mg.id);
        if (!goal || !skg::readable(goal, 4))
            continue;
        void* vt = *(void**)goal;
        if (!vt || !skg::readable((const uint8_t*)vt + 0x60, 4))
            continue;
        int state = vcall<int>(goal, 0x60 / 4);
        if (state == 5) // already completed
            continue;
        if (out_goal_id)
            *out_goal_id = mg.id;
        if (skg::readable((const uint8_t*)goal + 0x84, 4)) {
            int32_t amt = field<int32_t>(goal, 0x84);
            if (amt > 0)
                return std::min((float)amt, kMaxMigrateDna);
        }
        return mg.fallback;
    }
    return 0.f;
}

static void guest_mig_fallback_tick(double now)
{
    if (!g_guest_mig_fallback.active)
        return;
    if (!C.sess || !is_guest() || !own_progress::active() || creature_rivals::active() || own_world::elsewhere() ||
        (g_guest_mig_fallback.world != 0 && modes::current_world() != g_guest_mig_fallback.world)) {
        g_guest_mig_fallback = {};
        return;
    }
    if (!game::in_creature_stage() || !game::avatar()) {
        if (now - g_guest_mig_fallback.started_at > 60.0)
            g_guest_mig_fallback = {};
        return;
    }
    // If Spore's native migration goal completed (or disappeared after completion), native cGoal::GrantDna owns
    // the reward through dna.cpp:on_dna (which already applies own_progress::pay_debt); cancel fallback to avoid doubling.
    const uint8_t done_now = completed_migration_goals_mask();
    const bool native_completed =
        ((done_now & (uint8_t)~g_guest_mig_fallback.done_mask_before) != 0) ||
        (g_guest_mig_fallback.goal_id != 0 && mig_goal_completed_or_gone(g_guest_mig_fallback.goal_id));
    if (native_completed) {
        if (H && M)
            H->log(M, SK_INFO, "nest: native migration goal completed on Guest; skipped fallback DNA (no double-credit)");
        g_guest_mig_fallback = {};
        return;
    }
    // Wait until CRG_ClaimNest finishes before deciding whether native cGoal::GrantDna fired.
    if (game::cinematic_playing()) {
        const double cap = g_guest_mig_fallback.started_at + 45.0;
        const double wait_after = now + (g_guest_mig_fallback.goal_id != 0 ? 5.0 : 3.0);
        g_guest_mig_fallback.grant_at = std::min(cap, std::max(g_guest_mig_fallback.grant_at, wait_after));
        return;
    }
    if (now < g_guest_mig_fallback.grant_at || !own_progress::guest_synced())
        return;
    const float amt = std::min(g_guest_mig_fallback.amount, kMaxMigrateDna);
    g_guest_mig_fallback = {};
    if (!(amt > 0.f))
        return;
    const float left = own_progress::pay_debt(amt);
    if (left < amt)
        game::dna_set_and_bar(std::max(0.f, game::dna() + left), amt);
    else
        game::dna_add_raw(amt);
    if (H && M)
        H->log(M, SK_INFO, "nest: credited fallback +%.0f migration DNA (%.0f after debt) in own_progress mode",
               amt, left);
}

static void send_migrate(const net::Vec3& pos, int except = -1, float dna_awarded = 0.f)
{
    if (!C.sess)
        return;
    net::Writer w;
    w.u8(kKindMigrate);
    w.f32(pos.x);
    w.f32(pos.y);
    w.f32(pos.z);
    if (dna_awarded > 0.f && std::isfinite(dna_awarded))
        w.f32(dna_awarded); // BUG-1847: optional trailing awarded migration DNA (backward-compatible)
    if (is_host()) {
        for (const auto& p : C.sess->players())
            if (p.id != 0 && (int)p.id != except)
                C.sess->send_reliable_to(p.id, net::MSG_NEST, w);
    } else if (is_guest()) {
        C.sess->send_reliable_to(0, net::MSG_NEST, w);
    }
}

static bool SK_CDECL h_JoinNestHerd(void* nestObj)
{
    // GD-54 (BUG-1809): symmetrically block Host from migrating onto an assigned or preserved Guest home nest in Rivals.
    if (is_host() && !g_in_join_nest && creature_rivals::active() && nestObj && game::in_creature_stage()) {
        net::Vec3 npos{};
        if (game::object_position(nestObj, npos) && creature_rivals::host_nest_occupied_by_rival(npos)) {
            if (H && M)
                H->log(M, SK_INFO,
                       "nest: blocked Host migrating onto rival Guest's home nest at (%.1f %.1f %.1f) (GD-54)",
                       npos.x, npos.y, npos.z);
            notify::show(i18n::tr("That nest belongs to another player"),
                         "info");
            return false;
        }
    }
    // BUG-1713 (CRE-14) / BUG-1847: scope Host's own nest migration (+25/+50 DNA) with actor::Scope(0)
    // and nest::in_local_migrate() so dna.cpp skips 1/N dna_pace_gain and reports actual awarded DNA.
    const float dna_before = game::in_creature_stage() ? game::dna() : 0.f;
    const float goal_dna = (!g_in_join_nest && game::in_creature_stage()) ? active_migration_goal_dna() : 0.f;
    bool ok = false;
    if (!g_in_join_nest) {
        callguard::Hold local_mig(g_in_local_migrate);
        if (is_host()) {
            actor::Scope act(0);
            ok = o_JoinNestHerd(nestObj);
        } else {
            ok = o_JoinNestHerd(nestObj);
        }
    } else {
        ok = o_JoinNestHerd(nestObj);
    }
    const float dna_after = game::in_creature_stage() ? game::dna() : dna_before;
    const float dna_delta =
        (ok && !g_in_join_nest && std::isfinite(dna_after) && std::isfinite(dna_before) &&
         dna_after > dna_before + 0.5f && dna_after - dna_before <= kMaxMigrateDna)
            ? (dna_after - dna_before)
            : 0.f;
    const float dna_awarded = (ok && !g_in_join_nest) ? std::min(std::max(dna_delta, goal_dna), kMaxMigrateDna) : 0.f;
    if (dna_awarded > 0.f && dna_delta <= 0.5f && H) {
        // cGoal::GrantDna fires asynchronously after CRG_ClaimNest ends (~10-25 s later).
        g_pending_migrate_dna = dna_awarded;
        g_pending_migrate_dna_until = H->time_seconds() + 45.0;
    }
    if (ok && !g_in_join_nest && nestObj && game::in_creature_stage()) {
        net::Vec3 pos{};
        if (game::object_position(nestObj, pos)) {
            clear_stale_mate_near(pos);
            if (!creature_rivals::active() && (is_host() || is_guest())) {
                send_migrate(pos, -1, dna_awarded);
                if (H && M)
                    H->log(M, SK_INFO,
                           "nest: Together nest migration at (%.1f %.1f %.1f) synced (dna=%.0f, BUG-1659/BUG-1847)",
                           pos.x, pos.y, pos.z, dna_awarded);
            }
        }
    }
    return ok;
}

// BUG-1659 / BUG-1685 / BUG-1710 (CRE-03): BT_MatingCallTick (0x00D8ECB0) hook blocks Mating Call while
// knocked out and relays Guest mating call to Host on state[0] == 0 (start phase, not state[1] mouth capability).
typedef int(SK_CDECL* MatingCallTick_t)(void*, uint32_t, uint32_t, uint8_t, uint32_t, int*);
static MatingCallTick_t o_MatingCallTick;
static double g_last_mate_call_tx = -100.0;
static double g_mate_call_rx[8] = {};
constexpr double kMateCallCooldownS = 1.0;
static int SK_CDECL h_MatingCallTick(void* c, uint32_t a2, uint32_t a3, uint8_t a4, uint32_t a5, int* state)
{
    if (c && c == game::avatar() && revive::down())
        return 0; // BUG-1685: knocked-out player cannot trigger Mating Call
    if (is_guest() && c && c == game::avatar() && state && state[0] == 0 && game::in_creature_stage() && C.sess && H) {
        double now = H->time_seconds();
        if (now - g_last_mate_call_tx >= kMateCallCooldownS) {
            g_last_mate_call_tx = now;
            net::Vec3 p = game::position(c);
            net::Writer w;
            w.u8(kKindMateCall);
            w.f32(p.x);
            w.f32(p.y);
            w.f32(p.z);
            C.sess->send_reliable_to(0, net::MSG_NEST, w);
        }
    }
    return o_MatingCallTick(c, a2, a3, a4, a5, state);
}

// the surface under / over q on its radial line, as cEgg_SnapToGround finds it (the terrain or a collision
// object over it: the nest mound, a rock; only where the collision is loaded, near the camera)
static bool surface_at(const net::Vec3& q, net::Vec3& s)
{
    void* pm = a_PlanetGet ? cdecl_call<void*>(a_PlanetGet) : nullptr;
    if (!pm || !a_Surface || !(q.x * q.x + q.y * q.y + q.z * q.z > 1.f))
        return false;
    float in[3] = {q.x, q.y, q.z}, o[3] = {0, 0, 0};
    thiscall<float*>(a_Surface, pm, o, (const float*)in, 0);
    s = {o[0], o[1], o[2]};
    return s.x * s.x + s.y * s.y + s.z * s.z > 1.f;
}

// how far q is over the surface (negative: under it, e.g. inside the nest mound)
static bool over_surface(const net::Vec3& q, float& os)
{
    net::Vec3 s;
    if (!surface_at(q, s))
        return false;
    os = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z) - std::sqrt(s.x * s.x + s.y * s.y + s.z * s.z);
    return true;
}

struct HostEgg {
    uint32_t id;
    net::Vec3 pos;
    uint8_t state;
    float scale;
    net::Vec3 home; // its herd's home (+0x34 mInitialPosition, the same on every game: the save's)
    bool family = false; // BUG-0660: an egg of the avatar family's herd
    void* herd = nullptr; // BUG-1710 (CRE-25): host-side herd pointer for per-recipient Rivals kFamilyBit
};

// host: the eggs of the NPC herds (not the avatar's family eggs, not ours)
static std::vector<std::pair<void*, HostEgg>> host_eggs()
{
    std::vector<std::pair<void*, HostEgg>> v;
    game::for_each_live_object(
        [](void* o, uint32_t noun, void* p) {
            auto* v = (std::vector<std::pair<void*, HostEgg>>*)p;
            if (noun != kEggNoun || IsBadReadPtr(o, 0x228))
                return true;
            // Never mirror or treat a pending avatar-hatching egg (kEggToHatch != null or state == 5) as an ordinary egg.
            if (is_avatar_hatching_egg(field<void*>(o, kEggToHatch) != nullptr, field<int>(o, kEggState)))
                return true;
            void* herd = field<void*>(o, kEggHerd);
            if (!herd || IsBadReadPtr(herd, 0x220))
                return true;
            bool family = field<uint8_t>(herd, 0x84) != 0; // avatar-owned: the family's eggs (BUG-0660)
            // BUG-1858: in Tribe stage never mirror Creature family eggs or eggs without a live nest herd
            if (game::mode_id() == modes::kTribe && (family || !game::herd_nest(herd)))
                return true;
            if (family && !g_family_fix)
                return true;
            HostEgg e{};
            if (!game::object_position(o, e.pos))
                return true;
            e.id = game::object_serial(o);
            e.state = (uint8_t)field<int>(o, kEggState);
            e.scale = field<float>(o, 0x220);
            const float* hp = &field<float>(herd, 0x34);
            e.home = {hp[0], hp[1], hp[2]};
            e.family = family;
            e.herd = herd;
            v->push_back({o, e});
            return true;
        },
        &v);
    return v;
}

struct Mirror {
    void* egg = nullptr;
    void* herd = nullptr; // our reference in the egg's mpHerd +0x1F4 (the egg view draws an egg of an enabled herd only)
    uint32_t serial = 0;
    uint8_t state = 0; // the state we set (a change of the game's = eaten here)
    net::Vec3 pos{};
    double seen = 0;
    game::LiveRef egg_ref() const { return {egg, serial, kEggNoun}; }
};
static std::map<uint32_t, Mirror> g_mirrors; // host egg id -> our egg
// BUG-0660: guest, host family egg id -> this game's own family egg bound to it
struct OwnEgg {
    game::LiveRef ref;
    bool placed = false;
    net::Vec3 host{}, after{}; // the host's place it was put at, where it lay after the snap
};
static std::map<uint32_t, OwnEgg> g_own; // host egg id -> this game's own family egg
// BUG-1055: the bindings to the host's egg ids end with the session (a reconnect into the same world epoch kept the
// old host's ids; object_alive + serial guarded the use)
SESSION_STATE("nest.own", nullptr, [] { g_own.clear(); }, []() -> size_t { return g_own.size(); });
static uint32_t g_epoch = 0;
static uint32_t g_last_mode = 0;
static double g_last_snap_tx = 0, g_last_snap_rx = -100;
static uint32_t g_made = 0, g_removed = 0, g_eats_sent = 0, g_eats_applied = 0, g_snaps_rx = 0, g_snaps_tx = 0;
// BUG-1846: 10 s fallback stop timer for answering-mate 0x4EC6CD85 attached VFX started by kKindMateCall
struct MateReplyFx {
    game::LiveRef ref;
    double stop_at = 0.0;
};
static std::vector<MateReplyFx> g_mate_reply_fx;
static void mate_reply_fx_note(void* c, double stop_at)
{
    game::LiveRef r = game::live_ref(c, 0x18EB45Eu);
    if (!r)
        return;
    for (auto& e : g_mate_reply_fx) {
        if (e.ref.p == r.p && e.ref.serial == r.serial) {
            e.stop_at = stop_at;
            return;
        }
    }
    if (g_mate_reply_fx.size() < 32)
        g_mate_reply_fx.push_back({r, stop_at});
}
static void mate_reply_fx_tick(double now)
{
    if (g_mate_reply_fx.empty())
        return;
    for (auto it = g_mate_reply_fx.begin(); it != g_mate_reply_fx.end();) {
        void* c = game::live(it->ref);
        if (!c || game::is_dead(c)) {
            it = g_mate_reply_fx.erase(it);
            continue;
        }
        if (now >= it->stop_at) {
            if (game::stop_creature_effect(c, 0x4EC6CD85u, false))
                mirror_fx::on_creature_effect(c, {0u, 0x4EC6CD85u, 3, true});
            it = g_mate_reply_fx.erase(it);
            continue;
        }
        ++it;
    }
}

static bool is_host() { return C.sess && C.sess->role() == net::Role::Host; }
static bool is_guest() { return C.sess && C.sess->role() == net::Role::Client && C.sess->connected(); }

static void* noun_mgr() { return a_NounGet ? cdecl_call<void*>(a_NounGet) : nullptr; }

// our egg is still the object we made (same world, listed in mNouns, not destroyed, same serial - BUG-1995)
static bool mirror_ok(const Mirror& m)
{
    return m.egg && g_epoch == game::world_epoch() && game::alive(m.egg_ref());
}

static void place_mirror(Mirror& m, const net::Vec3& p)
{
    float v[3] = {p.x, p.y, p.z};
    vcall<void>((uint8_t*)m.egg + 0x34, 0x38 / 4, (const float*)v); // cSpatialObject::SetPosition
    cdecl_call<void>(a_Snap, m.egg);                                // onto this game's ground, upright
    m.pos = p;
}

// guest: its own herd of the host's nest (the same home: both games have the save's herds)
static void* local_herd(const net::Vec3& home, bool family = false)
{
    struct F {
        net::Vec3 home;
        void* found;
        bool family;
        bool bypass_family;
    } f{home, nullptr, family, creature_rivals::bypass_nest_family_match()};
    game::for_each_live_object(
        [](void* o, uint32_t noun, void* p) {
            auto* f = (F*)p;
            if (noun != game::kHerdNoun || IsBadReadPtr(o, 0x220) ||
                (!f->bypass_family && (field<uint8_t>(o, 0x84) != 0) != f->family))
                return true;
            const float* hp = &field<float>(o, 0x34);
            if (net::dist(net::Vec3{hp[0], hp[1], hp[2]}, f->home) > 1.f)
                return true;
            f->found = o;
            return false;
        },
        &f);
    return f.found;
}

static void* make_mirror(const HostEgg& e, Mirror& m)
{
    void* herd = local_herd(e.home, e.family);
    if (!herd)
        return nullptr; // no such nest here: an egg would not be drawn
    void* nm = noun_mgr();
    void* o = nm && a_CreateInstance ? thiscall<void*>(a_CreateInstance, nm, kEggNoun) : nullptr;
    if (!o || game::noun_id(o) != kEggNoun)
        return nullptr;
    vcall<void>(o, 0); // AddRef: ours until remove_mirror
    m.egg = o;
    m.serial = game::object_serial(o);
    vcall<void>(herd, 0); // AddRef, as cHerd::LayEgg does; not in its mEggs: its update never hatches or clears ours
    field<void*>(o, kEggHerd) = herd;
    m.herd = herd;
    field<int>(o, kEggHatch) = 0; // no hatch timer (only a herd's update hatches, and it is in no herd)
    field<int>(o, kEggState) = e.state == 3 || e.state == 4 ? 6 : e.state;
    field<uint8_t>(o, 0x1EC) = 1;
    if (e.scale > 0.01f && e.scale < 100.f) {
        field<float>(o, 0x220) = e.scale;
        vcall<void>((uint8_t*)o + 0x34, 0x40 / 4, e.scale); // SetScale
    }
    place_mirror(m, e.pos);
    if (e.state == 3 || e.state == 4)
        call_set_state(o, (int)e.state);
    m.state = e.state;
    g_made++;
    g_family_made += e.family;
    return o;
}

static void remove_mirror(Mirror& m)
{
    if (mirror_ok(m)) {
        if (m.herd && field<void*>(m.egg, kEggHerd) == m.herd) { // as cHerd::ResizeEggs 0xC6E8B0 before DestroyInstance
            field<void*>(m.egg, kEggHerd) = nullptr;
            vcall<void>(m.herd, 1);
        }
        if (void* nm = noun_mgr())
            thiscall<void>(a_DestroyInstance, nm, m.egg);
        vcall<void>(m.egg, 1); // Release our reference
    }
    // another world: the game freed it with the world, the pointer is not ours to touch
    m.egg = nullptr;
    g_removed++;
}

// BUG-0833: the world counter (game::world_epoch) also goes up when the avatar is replaced inside the stage (the own
// creature chosen, an editor's new body): the egg mirrors were only forgotten then, while they were still eggs of the
// guest's world, and the next snapshot made them again (two eggs per host egg, more after every change; the old ones
// never hatch, are never removed, hold our references and their herds'). A world load frees the world's objects but
// not the blocks we hold a reference to. Now a mirror of an older epoch is removed the normal way while the game's list
// still has it (same serial), and only released (our two references) when the game destroyed it with its world.
// BUG-0833: release/destroy a guest's egg mirrors when its avatar or world changes.
static uint32_t g_epoch_removed = 0, g_epoch_released = 0;
static void drop_old_mirror(Mirror& m)
{
    if (!m.egg) {
        m.egg = nullptr;
        return;
    }
    bool listed = game::listed(m.egg, kEggNoun) && game::object_serial(m.egg) == m.serial;
    if (listed) { // still an egg of this world: as remove_mirror
        if (m.herd && field<void*>(m.egg, kEggHerd) == m.herd) {
            field<void*>(m.egg, kEggHerd) = nullptr;
            vcall<void>(m.herd, 1);
        }
        if (void* nm = noun_mgr())
            thiscall<void>(a_DestroyInstance, nm, m.egg);
        vcall<void>(m.egg, 1);
        g_epoch_removed++;
    } else if (!IsBadReadPtr(m.egg, 0x228) && field<uint32_t>(m.egg, 0x24) == m.serial &&
               field<uint8_t>(m.egg, 0x21)) {
        // destroyed with its world; the block is still ours (our reference): give back the herd's and ours
        if (m.herd && field<void*>(m.egg, kEggHerd) == m.herd) {
            field<void*>(m.egg, kEggHerd) = nullptr;
            vcall<void>(m.herd, 1);
        }
        vcall<void>(m.egg, 1);
        g_epoch_released++;
    }
    m.egg = nullptr;
}

static void clear_mirrors()
{
    // BUG-1715 (CRE-26): if world_epoch advanced right before disconnect, use drop_old_mirror so COM refs are released
    const bool same_epoch = (g_epoch == game::world_epoch());
    for (auto& [id, m] : g_mirrors) {
        if (same_epoch)
            remove_mirror(m);
        else
            drop_old_mirror(m);
    }
    g_mirrors.clear();
}

static bool savestrip_filter(void* obj, uint32_t noun)
{
    if (noun != kEggNoun)
        return false;
    for (auto& [id, m] : g_mirrors)
        if (m.egg == obj)
            return true;
    return false;
}

// BUG-0896: the eggs of the last snapshot (object, serial, state) and the snapshots sent early for them
struct SentEgg {
    game::LiveRef egg; // (the game frees an eaten egg: never read through a raw pointer, BUG-0426 class)
    int state;
};
static std::vector<SentEgg> g_sent_eggs;
static uint32_t g_early_snaps = 0;

static bool sent_egg_changed()
{
    for (auto& e : g_sent_eggs) {
        void* o = game::live(e.egg);
        if (!o)
            return true; // gone (eaten up, the herd removed it)
        int st = field<int>(o, kEggState);
        if (is_syncable_egg_state_change(e.state, st))
            return true; // cracked, hatched, or eaten here
    }
    return false;
}

static void host_tick(double now)
{
    bool early = false;
    if (now - g_last_snap_tx < kSnapInterval) {
        if (!g_hatch_now_fix || g_sent_eggs.empty() || now - g_last_snap_tx < 0.05 || !sent_egg_changed())
            return;
        early = true;
        g_early_snaps++;
    }
    g_last_snap_tx = now;
    auto eggs = host_eggs();
    g_sent_eggs.clear();
    for (auto& [o, e] : eggs)
        if (g_sent_eggs.size() < 64)
            g_sent_eggs.push_back({game::live_ref(o, kEggNoun), (int)e.state});
    if (early)
        H->log(M, SK_INFO, "nest: an egg hatched or was eaten: snapshot now (BUG-0896, %u so far)", g_early_snaps);
    for (auto& p : C.sess->players()) {
        if (p.id == 0)
            continue;
        net::Vec3 gp;
        if (C.in_place && !C.in_place(p.id))
            continue;
        if (!C.player_pos || !C.player_pos(p.id, gp) || (gp.x == 0 && gp.y == 0 && gp.z == 0)) {
            // Tribe (BUG-0474): a player is a pointer, often (0 0 0) in a background game: the tribe's place
            if (!(game::mode_id() == modes::kTribe && C.stage_center && C.stage_center(gp)))
                continue;
        }
        std::vector<const HostEgg*> close;
        for (auto& [o, e] : eggs)
            if (net::dist(e.pos, gp) < (game::mode_id() == modes::kTribe ? kEggRelevanceTribe : kEggRelevance))
                close.push_back(&e);
        std::sort(close.begin(), close.end(), [&](const HostEgg* a, const HostEgg* b) { return net::dist(a->pos, gp) < net::dist(b->pos, gp); });
        if (close.size() > (size_t)kMaxSnap)
            close.resize(kMaxSnap);
        net::Writer w;
        w.u8(kKindSnap);
        w.u8((uint8_t)close.size());
        for (const HostEgg* e : close) {
            w.u32(e->id);
            w.f32(e->pos.x);
            w.f32(e->pos.y);
            w.f32(e->pos.z);
            // BUG-1710 (CRE-25): in Creature Rivals, mark kFamilyBit per recipient when the egg belongs to
            // recipient p.id's own home nest so Guest binds its local family eggs instead of spawning duplicate mirrors.
            bool fam_for_peer = creature_rivals::active()
                                    ? (e->herd && creature_rivals::herd_owner(e->herd) == p.id)
                                    : e->family;
            w.u8(e->state | (fam_for_peer ? kFamilyBit : 0)); // BUG-0660 (older guests skip a state over 16)
            g_family_tx += fam_for_peer;
            w.f32(e->scale);
            w.f32(e->home.x);
            w.f32(e->home.y);
            w.f32(e->home.z);
        }
        C.sess->send_unreliable_to(p.id, net::MSG_NEST, w);
        g_snaps_tx++;
    }
}

// BUG-1858: sweep orphaned Creature cEgg mirrors / family eggs left over when entering Tribe stage on Guest.
static void cleanup_tribe_orphan_eggs()
{
    std::vector<void*> orphans;
    game::for_each_live_object(
        [](void* o, uint32_t noun, void* u) {
            if (noun != kEggNoun || IsBadReadPtr(o, 0x228))
                return true;
            // Never mirror or treat a pending avatar-hatching egg (kEggToHatch != null or state == 5) as an ordinary egg.
            if (is_avatar_hatching_egg(field<void*>(o, kEggToHatch) != nullptr, field<int>(o, kEggState)))
                return true;
            void* herd = field<void*>(o, kEggHerd);
            bool bad_herd = !herd || IsBadReadPtr(herd, 0x220) || !game::listed(herd, game::kHerdNoun) ||
                            !game::herd_nest(herd) || field<uint8_t>(herd, 0x84) != 0;
            bool mirror_egg = field<int>(o, kEggHatch) == 0;
            if (bad_herd || mirror_egg)
                ((std::vector<void*>*)u)->push_back(o);
            return true;
        },
        &orphans);
    if (orphans.empty())
        return;
    void* nm = noun_mgr();
    for (void* o : orphans) {
        if (!game::listed(o, kEggNoun))
            continue;
        void* herd = !IsBadReadPtr(o, kEggHerd + 4) ? field<void*>(o, kEggHerd) : nullptr;
        if (herd && !IsBadReadPtr(o, kEggHerd + 4)) {
            field<void*>(o, kEggHerd) = nullptr;
            if (game::listed(herd, game::kHerdNoun))
                vcall<void>(herd, 1);
        }
        if (nm && a_DestroyInstance)
            thiscall<void>(a_DestroyInstance, nm, o);
    }
    if (H && M)
        H->log(M, SK_INFO, "nest: cleaned up %zu orphan Creature cEgg object(s) on Tribe entry (BUG-1858)",
               orphans.size());
}

static void guest_tick(double now)
{
    const uint32_t cur_mode = game::mode_id();
    if (cur_mode != g_last_mode) {
        if (!g_mirrors.empty())
            clear_mirrors();
        g_own.clear();
        if (cur_mode == modes::kTribe)
            cleanup_tribe_orphan_eggs(); // BUG-1858
        g_last_mode = cur_mode;
    }
    if (g_epoch != game::world_epoch()) { // another world (or another avatar in this one, BUG-0833)
        for (auto& [id, m] : g_mirrors)
            drop_old_mirror(m);
        g_mirrors.clear();
        g_own.clear();
        g_epoch = game::world_epoch();
    }
    if (!g_mirrors.empty() && (now - g_last_snap_rx > kStale || !egg_stage() || (C.host_away && C.host_away()))) {
        clear_mirrors(); // the host stopped sending (left the stage, in editor, its own world, gone)
        return;
    }
    for (auto it = g_mirrors.begin(); it != g_mirrors.end();) {
        Mirror& m = it->second;
        if (!mirror_ok(m)) { // the game took it (a cleanup of its own): forget it (BUG-0833: and give back our references)
            drop_old_mirror(m);
            it = g_mirrors.erase(it);
            continue;
        }
        int st = field<int>(m.egg, kEggState);
        if (st == 4 && m.state != 4 && m.state != 3) { // eaten (or broken) here: the host's egg too
            net::Writer w;
            w.u8(kKindEat);
            w.u32(it->first);
            C.sess->send_reliable_to(0, net::MSG_NEST, w);
            m.state = 4;
            g_eats_sent++;
        } else if ((st == 1 || st == 2) && st != m.state && m.state != 4 && m.state != 3) {
            // Pass 3 (CC-34): sync crack states 1/2 via backward-compatible kKindCrack (older Hosts ignore safely).
            net::Writer w;
            w.u8(kKindCrack);
            w.u32(it->first);
            w.u8((uint8_t)st);
            C.sess->send_reliable_to(0, net::MSG_NEST, w);
            m.state = (uint8_t)st;
        }
        ++it;
    }
}

// BUG-0660: guest, a host family egg: this game's own egg of its family herd bound to it (the save's egg both games
// have), its hatch / eat followed. true: handled (bound now or before), false: none here (a mirror is made)
static bool own_family_egg(const HostEgg& e)
{
    auto it = g_own.find(e.id);
    if (it != g_own.end()) {
        if (void* o = game::live(it->second.ref); o && !IsBadReadPtr(o, 0x228)) {
            int st = field<int>(o, kEggState);
            if (is_avatar_hatching_egg(field<void*>(o, kEggToHatch) != nullptr, st)) {
                g_own.erase(it);
                return false;
            }
            if ((e.state == 1 || e.state == 2 || e.state == 3 || e.state == 4) && st != (int)e.state &&
                st != 3 && st != 4)
                call_set_state(o, (int)e.state); // cracked, hatched, or eaten on the host
            net::Vec3 q;
            OwnEgg& b = it->second;
            if (st != 3 && st != 4 && game::object_position(o, q) &&
                (!b.placed || net::dist(e.pos, b.host) > 0.3f || net::dist(q, b.after) > kOwnDrift)) {
                // where the host's lies (its game's own place differed: lab 6.4 m off, 6.5 m over the ground), and again
                // when the host's moves or this game pushes it away
                float v[3] = {e.pos.x, e.pos.y, e.pos.z};
                vcall<void>((uint8_t*)o + 0x34, 0x38 / 4, (const float*)v); // cSpatialObject::SetPosition
                cdecl_call<void>(a_Snap, o);                                // onto this game's ground, upright
                b.placed = true;
                b.host = e.pos;
                game::object_position(o, b.after);
                g_own_placed++;
            }
            return true;
        }
        g_own.erase(it); // the game cleared it
        return false;
    }
    struct F {
        net::Vec3 at;
        float best;
        void* egg;
    } f{e.pos, kOwnBind, nullptr};
    game::for_each_live_object(
        [](void* o, uint32_t noun, void* p) {
            auto* f = (F*)p;
            net::Vec3 q;
            if (noun != kEggNoun || IsBadReadPtr(o, 0x228) || !game::object_position(o, q))
                return true;
            if (is_avatar_hatching_egg(field<void*>(o, kEggToHatch) != nullptr, field<int>(o, kEggState)))
                return true;
            void* herd = field<void*>(o, kEggHerd);
            if (!herd || IsBadReadPtr(herd, 0x220) || !field<uint8_t>(herd, 0x84) || net::dist(q, f->at) >= f->best)
                return true;
            for (auto& [id, m] : g_mirrors)
                if (m.egg == o)
                    return true;
            for (auto& [id, b] : g_own)
                if (b.ref.p == o)
                    return true;
            f->best = net::dist(q, f->at);
            f->egg = o;
            return true;
        },
        &f);
    if (!f.egg)
        return false;
    g_own[e.id] = {game::live_ref(f.egg, kEggNoun)};
    g_own_bound++;
    return own_family_egg(e); // placed at once
}

static void on_snapshot(net::Reader& r, double now)
{
    uint8_t n = r.u8();
    if (!r.ok() || n > kMaxSnap)
        return;
    std::vector<HostEgg> v;
    for (int i = 0; i < n; i++) {
        HostEgg e{};
        e.id = r.u32();
        e.pos.x = r.f32();
        e.pos.y = r.f32();
        e.pos.z = r.f32();
        e.state = r.u8();
        e.family = (e.state & kFamilyBit) != 0; // BUG-0660
        e.state &= (uint8_t)~kFamilyBit;
        e.scale = r.f32();
        e.home.x = r.f32();
        e.home.y = r.f32();
        e.home.z = r.f32();
        if (!r.ok())
            return;
        if (!std::isfinite(e.pos.x) || !std::isfinite(e.pos.y) || !std::isfinite(e.pos.z) || !std::isfinite(e.scale) ||
            !std::isfinite(e.home.x) || !std::isfinite(e.home.y) || !std::isfinite(e.home.z) ||
            e.pos.x * e.pos.x + e.pos.y * e.pos.y + e.pos.z * e.pos.z > 1e8f || e.state > 16)
            continue;
        v.push_back(e);
    }
    if (!g_eggs_fix || !egg_stage() || (C.host_away && C.host_away()))
        return;
    g_snaps_rx++;
    g_last_snap_rx = now;
    if (g_epoch != game::world_epoch())
        return; // guest_tick takes the new world first
    std::set<uint32_t> ids;
    const bool in_tribe = (game::mode_id() == modes::kTribe);
    for (const HostEgg& e : v) {
        ids.insert(e.id);
        if (e.family && (in_tribe || !g_family_fix)) // BUG-1858: never mirror Creature family eggs in Tribe
            continue;
        if (e.family && g_mirrors.find(e.id) == g_mirrors.end() && own_family_egg(e)) // BUG-0660: this game's own copy
            continue;
        auto it = g_mirrors.find(e.id);
        if (it == g_mirrors.end()) {
            Mirror m;
            if (make_mirror(e, m)) {
                m.seen = now;
                g_mirrors[e.id] = m;
            }
            continue;
        }
        Mirror& m = it->second;
        if (!mirror_ok(m))
            continue;
        m.seen = now;
        if (net::dist(m.pos, e.pos) > 0.3f)
            place_mirror(m, e.pos);
        const int local_st = field<int>(m.egg, kEggState);
        if (e.state != m.state && (e.state == 1 || e.state == 2 || e.state == 3 || e.state == 4)) {
            // cracked, hatched, or eaten on the host
            if (local_st != e.state)
                call_set_state(m.egg, (int)e.state);
            m.state = e.state;
        } else if ((m.state == 4 || local_st == 4) && is_live_eatable_egg_state(e.state)) {
            // BUG-1710 (CRE-10): Host refused Guest's kKindEat and reports the egg is still whole -> restore mirror egg
            remove_mirror(m);
            Mirror fresh;
            if (make_mirror(e, fresh)) {
                fresh.seen = now;
                m = fresh;
            } else {
                g_mirrors.erase(it);
            }
        } else if (is_live_eatable_egg_state(e.state) && local_st != (int)e.state) {
            // Pass 3 (CC-34): reconcile local partial crack states (1/2) when Host still reports whole (6/0) or vice versa.
            call_set_state(m.egg, (int)e.state);
            m.state = e.state;
        }
    }
    for (auto it = g_own.begin(); it != g_own.end();)
        it = ids.count(it->first) ? std::next(it) : g_own.erase(it);
    for (auto it = g_mirrors.begin(); it != g_mirrors.end();)
        if (!ids.count(it->first)) { // gone on the host (its herd cleared it) or out of the guest's range
            remove_mirror(it->second);
            it = g_mirrors.erase(it);
        } else
            ++it;
}

struct DeferredEggEat {
    game::LiveRef egg_ref{};
    uint32_t egg_id = 0;
    uint8_t from = 0;
    MigrateSlotToken owner{};
    int target_state = 4;
    bool family = false;
    uint32_t world_epoch = 0;
    uint32_t gen = 0;
};

static void apply_eat_deferred(const DeferredEggEat& task)
{
    const bool connected = is_host() && C.sess && C.sess->connected();
    const bool stage_ok = g_eggs_fix && egg_stage() && !game::leaving_stage() &&
                          (!game::in_creature_stage() || game::avatar() != nullptr);
    const bool epoch_ok = (task.world_epoch == 0 || game::world_epoch() == task.world_epoch);
    const bool slot_ok = g_migrate.slots.matches(task.from, task.owner);
    void* o = game::live(task.egg_ref);
    const bool egg_live = (o != nullptr && skg::readable(o, kEggHerd + 4));
    const int cur_state = egg_live ? field<int>(o, kEggState) : -1;
    if (!deferred_egg_eat_valid(task.gen == g_nest_defer_gen, connected, stage_ok, epoch_ok, slot_ok, egg_live,
                                cur_state, task.target_state)) {
        if (connected && g_hatch_now_fix)
            g_last_snap_tx = 0;
        return;
    }
    void* herd = field<void*>(o, kEggHerd);
    if (creature_rivals::active()) {
        uint8_t owner = herd ? creature_rivals::herd_owner(herd) : 255;
        if (owner == 255 && task.family)
            owner = 0;
        if (owner != 255 && (owner == task.from || !creature_rivals::allow_pvp_damage(task.from, owner, true))) {
            if (g_hatch_now_fix)
                g_last_snap_tx = 0;
            return;
        }
    } else if (task.family) {
        if (g_hatch_now_fix)
            g_last_snap_tx = 0;
        return;
    }
    if (task.target_state != 4) {
        call_set_state(o, task.target_state);
        if (g_hatch_now_fix)
            g_last_snap_tx = 0;
        return;
    }
    call_set_state(o, 4); // what the game's eat node does to the egg
    g_eats_applied++;
    // BUG-1772 (EARLY-16): eating a wild species' egg applies diplomatic penalty (event 7) for the eating Guest.
    if (herd && skg::readable(herd, 0xA8)) {
        void* sp = game::herd_species(herd);
        if (sp && skg::readable((const uint8_t*)sp + 0x504, 12)) {
            uint32_t sp_key[3] = {field<uint32_t>(sp, 0x504), field<uint32_t>(sp, 0x508), field<uint32_t>(sp, 0x50C)};
            if (sp_key[0] != 0) {
                if (creature_rivals::active()) {
                    if (creature_rivals::herd_owner(herd) == 255)
                        creature_rivals::handle_host_rel_event(7, sp_key, nullptr, task.from);
                } else if (!task.family && a_RelMgrGet && a_RelEvent) {
                    void* av = game::avatar();
                    uint32_t own_inst = av ? game::species_key(av).instance : 0;
                    if (sp_key[0] != own_inst) {
                        if (void* mgr = cdecl_call<void*>(a_RelMgrGet)) {
                            actor::Scope act(task.from);
                            thiscall<void>(a_RelEvent, mgr, 7, sp_key, (void*)nullptr);
                        }
                    }
                }
            }
        }
    }
    if (H && M)
        H->log(M, SK_INFO, "nest: player %u ate egg %u", task.from, task.egg_id);
}

static void on_eat(uint8_t from, net::Reader& r, int target_state = 4)
{
    uint32_t id = r.u32();
    if (target_state == 0) {
        uint8_t st = r.u8();
        if (!r.ok() || (st != 1 && st != 2))
            return;
        target_state = (int)st;
    }
    if (!r.ok() || !g_eggs_fix || !egg_stage() || (game::in_creature_stage() && !game::avatar()))
        return;
    net::Vec3 ppos{};
    bool have_pos = C.player_pos && C.player_pos(from, ppos) && !(ppos.x == 0 && ppos.y == 0 && ppos.z == 0);
    for (auto& [o, e] : host_eggs())
        if (e.id == id && is_live_eatable_egg_state(e.state)) {
            // EARLY-11: verify proximity to eating player (generous tolerance for network latency)
            if (have_pos && net::dist(ppos, e.pos) > 25.f) {
                H->log(M, SK_INFO, "nest: player %u ate/cracked egg %u too far away (%.1f m): refused (EARLY-11)",
                       from, id, net::dist(ppos, e.pos));
                if (g_hatch_now_fix)
                    g_last_snap_tx = 0;
                return;
            }
            void* herd = skg::readable(o, kEggHerd + 4) ? field<void*>(o, kEggHerd) : nullptr;
            if (creature_rivals::active()) {
                uint8_t owner = herd ? creature_rivals::herd_owner(herd) : 255;
                if (owner == 255 && e.family)
                    owner = 0; // Host avatar's home nest egg
                if (owner != 255 && (owner == from || !creature_rivals::allow_pvp_damage(from, owner, true))) {
                    H->log(M, SK_INFO,
                           "nest: player %u cannot crack/eat player %u's home nest egg %u (not at War in Rivals, EARLY-11/GD-02)",
                           from, (unsigned)owner, id);
                    if (g_hatch_now_fix)
                        g_last_snap_tx = 0;
                    return;
                }
            } else if (e.family) {
                H->log(M, SK_INFO, "nest: player %u cannot crack/eat family egg %u: refused (EARLY-11)", from, id);
                if (g_hatch_now_fix)
                    g_last_snap_tx = 0;
                return;
            }
            if (target_state != 4) {
                // Pass 3 (CC-34): monotonic crack progression (whole -> 1 -> 2) without firing eat diplomacy yet.
                if (e.state == 2 || (target_state == 1 && e.state == 1))
                    return;
            }
            game::LiveRef egg_ref = game::live_ref(o, kEggNoun);
            if (!egg_ref)
                return;
            const DeferredEggEat task{egg_ref,
                                      id,
                                      from,
                                      g_migrate.slots.bind_or_current(from),
                                      target_state,
                                      e.family,
                                      game::world_epoch(),
                                      g_nest_defer_gen};
            // BUG-2249: defer cEgg::SetState and ApplyEvent(7) outside D3D9::Present() with LiveRef + epoch check.
            if (!g_eat_outside_frame_fix || !sk_post_outside_frame(H, [task]() { apply_eat_deferred(task); }))
                apply_eat_deferred(task);
            return;
        }
    // not whole here (hatched, eaten, gone): the guest gets the egg's real state now, not in up to a second (BUG-0896)
    H->log(M, SK_INFO, "nest: player %u ate egg %u, which is not whole here: refused%s", from, id,
           g_hatch_now_fix ? ", a snapshot now" : "");
    if (g_hatch_now_fix)
        g_last_snap_tx = 0;
}


// ---------------------------------------------------------------- BUG-0443
// An NPC egg has no gravity while it is asleep: the lay node puts it at the layer's position (cHerd_LayEgg
// 0xC6D0B0, snapped onto the surface only for the avatar's eggs), it settles with the physics for a moment
// and then stays where it is; an egg moved 2 m up stayed there until a creature came close and woke it
// (docs/re/creature.md#creature-egg-gravity). An egg that ends up over the surface (laid by a layer in the
// air, pushed up by a creature) hangs there on the host for minutes, and the guests' copies (nest.eggs,
// snapped onto their own surface) lie on the ground: the player report "eggs flying mid air".
// The host puts an NPC egg that hangs more than kHang over the surface (the terrain or the nest mound, as
// cEgg_SnapToGround finds it) and has not moved for a second onto that surface with cEgg_SnapToGround, what
// the game does to the avatar's eggs when they are laid and to every egg when it hatches. Only near the
// host's avatar (kGroundNear): farther away the nest's collision is not loaded and the surface would be the
// bare terrain under the mound.

constexpr float kHang = 0.3f;        // m over the surface (settled eggs: 0.00-0.1, measured)
constexpr float kGroundNear = 60.f;  // m from the host's avatar
constexpr float kStill = 0.02f;      // m between two checks: asleep
constexpr double kGroundInterval = 0.5;
struct Still {
    net::Vec3 pos{};
    int n = 0;
    double seen = 0;
};
static std::map<uint32_t, Still> g_still; // egg serial -> its last check
static double g_last_ground = 0;
static uint32_t g_grounded = 0;
static float g_grounded_max = 0;

static void ground_tick(double now)
{
    if (now - g_last_ground < kGroundInterval)
        return;
    g_last_ground = now;
    void* av = game::avatar();
    if (!av)
        return;
    net::Vec3 me = game::position(av);
    for (auto& [o, e] : host_eggs()) {
        if (!is_live_eatable_egg_state(e.state) || net::dist(e.pos, me) > kGroundNear)
            continue;
        Still& st = g_still[e.id];
        st.n = st.seen > 0 && net::dist(st.pos, e.pos) < kStill ? st.n + 1 : 0;
        st.pos = e.pos;
        st.seen = now;
        float os = 0;
        if (st.n < 2 || !over_surface(e.pos, os) || os <= kHang)
            continue;
        cdecl_call<void>(a_Snap, o);
        net::Vec3 p{};
        game::object_position(o, p);
        st.pos = p;
        st.n = 0;
        g_grounded++;
        g_grounded_max = std::max(g_grounded_max, os);
        H->log(M, SK_INFO, "nest: egg %u hung %.2f m over the surface: put onto it (BUG-0443)", e.id, os);
    }
    for (auto it = g_still.begin(); it != g_still.end();) // eggs gone (hatched, eaten, out of range)
        it = now - it->second.seen > 10.0 ? g_still.erase(it) : std::next(it);
}

static bool apply_migrate(uint8_t from, const net::Vec3& pos, float dna_awarded, double now, bool from_pending,
                          MigrateSlotToken owner)
{
    if (creature_rivals::active() || !o_JoinNestHerd)
        return true;
    if (!g_migrate.slots.matches(from, owner))
        return true;
    if (is_host() && from != 0 && own_world::peer_elsewhere(from))
        return true;
    if (!is_host() && own_world::elsewhere())
        return true;
    void* av = game::avatar();
    const bool hatch_blocked =
        should_defer_nest_migrate(g_migrate_hatch_gate_fix, world::cinematic_playing(), game::avatar_in_egg(av));
    if (!game::in_creature_stage() || !av || game::leaving_stage() || hatch_blocked) {
        if (!from_pending) {
            g_pending_migrate = {true, from, pos, std::clamp(dna_awarded, 0.f, kMaxMigrateDna), now, now + 0.5, 0.0, owner};
            if (H && M)
                H->log(M, SK_INFO,
                       "nest: stashed Together nest migration at (%.1f %.1f %.1f) until %s (BUG-2023/BUG-2247)",
                       pos.x, pos.y, pos.z, hatch_blocked ? "cinematic/egg hatch finishes" : "Creature Stage resumes");
        }
        return false;
    }
    if (!from_pending && now - g_migrate_rx_at < 5.0)
        return true;
    // BUG-1713 (CRE-11) / BUG-2023: verify a real nest exists at `pos`; if not streamed in yet, stash and retry.
    void* nestObj = game::find_object(kNestNoun, pos, 30.f);
    if (!nestObj || !skg::readable(nestObj, 0x12C)) {
        if (!from_pending) {
            g_pending_migrate = {true, from, pos, std::clamp(dna_awarded, 0.f, kMaxMigrateDna), now, now + 0.5, 0.0, owner};
            if (H && M)
                H->log(M, SK_INFO,
                       "nest: nest at (%.1f %.1f %.1f) not streamed yet: stashed migration for retry (BUG-2023)",
                       pos.x, pos.y, pos.z);
        }
        return false;
    }
    void* nh = field<void*>(nestObj, 0x128);
    if (!nh || !skg::readable(nh, 0x28))
        return true;
    net::Vec3 nest_pos = pos;
    game::object_position(nestObj, nest_pos);
    // Validate on Host that the requesting Guest is plausibly near the target nest (prevents remote migration spoof).
    if (is_host() && from != 0) {
        net::Vec3 sender_pos{};
        bool have_sender = false;
        if (C.puppet_of) {
            if (void* p = C.puppet_of(from); p && game::creature_listed(p) && !game::is_dead(p)) {
                sender_pos = game::position(p);
                have_sender = std::isfinite(sender_pos.x) && std::isfinite(sender_pos.y) && std::isfinite(sender_pos.z);
            }
        }
        // On retry the interpolated puppet may still trail the latest PlayerState.
        if ((!have_sender || (from_pending && g_pending_migrate.sender_until)) && C.player_pos) {
            net::Vec3 ppos{};
            if (C.player_pos(from, ppos) && std::isfinite(ppos.x) && std::isfinite(ppos.y) && std::isfinite(ppos.z) &&
                !(ppos.x == 0.f && ppos.y == 0.f && ppos.z == 0.f)) {
                sender_pos = ppos;
                have_sender = true;
            }
        }
        const float sdist = have_sender ? net::dist(sender_pos, nest_pos) : 1e9f;
        const auto check =
            g_pending_migrate.check_sender(from_pending, from, pos, dna_awarded, now, have_sender, sdist, owner);
        if (check == SenderCheck::Retry)
            return false;
        if (check == SenderCheck::Reject) {
            if (H && M)
                H->log(M, SK_WARN,
                       "nest: rejected remote Together nest migration from player %u (have=%d dist=%.1f m > %.0f m)",
                       (unsigned)from, (int)have_sender, sdist, g_pending_migrate.max_dist(from_pending));
            return true;
        }
    }
    void* cur_herd = game::avatar_herd();
    if (cur_herd && skg::readable(cur_herd, 0x28)) {
        if (uint32_t cur_ser = game::object_serial(cur_herd))
            g_migrated_herd_serials.insert(cur_ser);
    }
    if (nh == cur_herd)
        return true;
    const float wire_dna = std::clamp(std::isfinite(dna_awarded) ? dna_awarded : 0.f, 0.f, kMaxMigrateDna);
    uint32_t target_ser = game::object_serial(nh);
    bool already_visited = (target_ser != 0 && g_migrated_herd_serials.count(target_ser) != 0);
    // Pass 3 (CC-14): EP1 JoinNestHerd (0x00D40D84) only treats a nest as a true migration when nh == NestHerdFor(1).
    void* mig_target_herd = a_NestHerdFor ? cdecl_call<void*>(a_NestHerdFor, true) : nullptr;
    const bool is_true_migration = !already_visited && (mig_target_herd != nullptr && nh == mig_target_herd);
    // Authoritatively derive/cap migration DNA on Host (never trust arbitrary wire values from Guest,
    // and never grant/relay migration DNA or burn g_migrate_dna_grants on non-migration nest claims).
    const float host_goal_dna = (is_host() && is_true_migration) ? active_migration_goal_dna() : 0.f;
    dna_awarded = wire_dna;
    if (is_host() && from != 0) {
        if (!is_true_migration)
            dna_awarded = 0.f;
        else if (host_goal_dna > 0.f)
            dna_awarded = host_goal_dna;
        else if (!own_progress::active())
            dna_awarded = 0.f;
    }
    if (already_visited || g_migrate_dna_grants >= 4u)
        dna_awarded = 0.f;
    g_migrate_rx_at = now;
    if (target_ser != 0)
        g_migrated_herd_serials.insert(target_ser);
    if (dna_awarded > 0.f && (!is_host() || is_true_migration))
        g_migrate_dna_grants++;
    if (is_host() && from != 0)
        send_migrate(nest_pos, from, dna_awarded); // relay canonical nest_pos and validated DNA only after checks pass
    {
        callguard::Hold guard(g_in_join_nest);
        // Pass 3 (CC-14): on Guest always suppress duplicate local DNA; on Host suppress only when Guest forwarded
        // wire_dna > 0 via MSG_DNA_ADD so Host's own a_GoalComplete reward is never lost when Guest had no goal.
        const bool drop_dna = relayed_migrate_should_drop_dna(is_guest(), wire_dna);
        struct DropDnaScope {
            bool prev;
            explicit DropDnaScope(bool v) : prev(g_relayed_migrate_drops_dna) { g_relayed_migrate_drops_dna = v; }
            ~DropDnaScope() { g_relayed_migrate_drops_dna = prev; }
        } drop_scope(drop_dna);
        // BUG-1772 (EARLY-06) / BUG-1847: wrap Host relayed migration in actor::Scope(0) so side effects stay Host-owned.
        // On Guest in own_progress::active(), never double-credit synchronously before Spore's async cGoal::GrantDna
        // (~10-25 s after CRG_ClaimNest); arm a deferred fallback that grants once (debt-aware) only if native goal never fires.
        const float dna_before = game::dna();
        uint32_t active_goal_id = 0;
        const uint8_t mig_done_before = is_guest() ? completed_migration_goals_mask() : 0;
        (void)active_migration_goal_dna(&active_goal_id);
        uint32_t guest_goal_id = is_guest() ? active_goal_id : 0;
        void* old_nest_raw = cur_herd ? game::herd_nest(cur_herd) : nullptr;
        game::LiveRef old_nest_ref = old_nest_raw ? game::live_ref(old_nest_raw, kNestNoun) : game::LiveRef{};
        bool joined = false;
        if (is_host()) {
            actor::Scope act(0);
            joined = o_JoinNestHerd(nestObj);
        } else {
            joined = o_JoinNestHerd(nestObj);
        }
        if (joined) {
            if (void* old_nest = game::live(old_nest_ref);
                old_nest && skg::readable(old_nest, 0x124) && !IsBadWritePtr((uint8_t*)old_nest + 0x120, 1))
                field<uint8_t>(old_nest, 0x120) = 1;
            if (skg::readable(nestObj, 0x124) && !IsBadWritePtr((uint8_t*)nestObj + 0x120, 1))
                field<uint8_t>(nestObj, 0x120) = 1;
            // Pass 3 (CC-14): only advance Drama prop theme & complete migration goal on true migrations.
            if (is_true_migration) {
                if (a_DramaMgrGet && a_DramaSetPropTheme) {
                    if (void* dm = cdecl_call<void*>(a_DramaMgrGet); dm && skg::readable(dm, 0x48)) {
                        uint32_t cur_theme = field<uint32_t>(dm, 0x44);
                        if (cur_theme < 3u)
                            thiscall<void>(a_DramaSetPropTheme, dm, cur_theme + 1u);
                    }
                }
                if (active_goal_id != 0 && a_GoalMgrGet && a_GoalComplete) {
                    if (void* gm = cdecl_call<void*>(a_GoalMgrGet))
                        thiscall<bool>(a_GoalComplete, gm, active_goal_id);
                }
            }
        }
        clear_stale_mate_near(nest_pos);
        const float dna_after = game::dna();
        if (is_host() && is_true_migration && H) {
            const float mig_dna = std::min(std::max(dna_awarded, host_goal_dna), kMaxMigrateDna);
            if (mig_dna > 0.f && dna_after <= dna_before + 0.5f) {
                g_pending_migrate_dna = mig_dna;
                g_pending_migrate_dna_until = H->time_seconds() + 45.0;
            }
        }
        if (is_guest() && own_progress::active() && dna_awarded > 0.f &&
            std::isfinite(dna_before) && std::isfinite(dna_after) && dna_after <= dna_before + 0.5f) {
            const uint8_t mig_done_after = completed_migration_goals_mask();
            const bool native_done_now =
                ((mig_done_after & (uint8_t)~mig_done_before) != 0) ||
                (guest_goal_id != 0 && mig_goal_completed_or_gone(guest_goal_id));
            if (!native_done_now) {
                g_guest_mig_fallback = {};
                g_guest_mig_fallback.active = true;
                g_guest_mig_fallback.amount = dna_awarded;
                g_guest_mig_fallback.goal_id = guest_goal_id;
                g_guest_mig_fallback.done_mask_before = mig_done_before;
                g_guest_mig_fallback.started_at = now;
                g_guest_mig_fallback.grant_at = now + (guest_goal_id != 0 ? 30.0 : 3.0);
                g_guest_mig_fallback.world = modes::current_world();
            }
        }
        if (H && M)
            H->log(M, SK_INFO,
                   "nest: applied Together nest migration from player %u at (%.1f %.1f %.1f) (dna=%.0f, BUG-1659/BUG-1847)",
                   (unsigned)from, nest_pos.x, nest_pos.y, nest_pos.z, dna_awarded);
    }
    return true;
}

static void run_deferred_migrate(const DeferredMigrateTask& t)
{
    const bool connected = C.sess && C.sess->connected();
    if (!g_migrate.take_valid(t, connected, game::world_epoch(), g_pending_migrate))
        return;
    if (apply_migrate(t.from, t.pos, t.wire_dna, t.now, t.from_pending, t.owner)) {
        if (t.from_pending ||
            (g_pending_migrate.active && g_pending_migrate.from == t.from && g_pending_migrate.owner == t.owner))
            g_pending_migrate = {};
    }
}

static void queue_apply_migrate(uint8_t from, const net::Vec3& pos, float wire_dna, double now, bool from_pending,
                                MigrateSlotToken owner)
{
    DeferredMigrateTask t = g_migrate.enqueue(from, owner, pos, wire_dna, now, from_pending, game::world_epoch());
    if (t.id == 0)
        return;
    if (!sk_post_outside_frame(H, [t]() { run_deferred_migrate(t); }))
        run_deferred_migrate(t);
}

static void drain_mate_calls_task(void*)
{
    g_defer_mate_scheduled = false;
    std::vector<DeferredMateCall> batch;
    batch.swap(g_defer_mate_calls);
    for (const auto& mc : batch) {
        if (mc.gen != g_nest_defer_gen || !is_host() || !game::in_creature_stage() || game::leaving_stage())
            continue;
        if (mc.world_epoch && game::world_epoch() != mc.world_epoch)
            continue;
        void* best = game::live(mc.best_ref);
        void* sender = game::live(mc.sender_ref);
        if (!best || !sender || game::is_dead(best) || game::is_dead(sender) || !skg::readable(best, 0xB50))
            continue;
        if (!mc.best_is_drama_mate) {
            uint8_t* ai = field<uint8_t*>(best, 0xB4C);
            if (ai && skg::readable(ai, 0x20) && a_PostStim)
                skg::thiscall<void>(a_PostStim, ai + 8, 0x800u, 0u, 10.0f, sender);
            game::move_to(best, mc.pos, 3.5f);
        }
        int bone = game::creature_bone_ok(best, 1) ? 1 : (game::creature_bone_ok(best, 0) ? 0 : -1);
        if (bone >= 0 && game::create_creature_effect(best, bone, 0x4EC6CD85u, 0x4EC6CD85u)) {
            mirror_fx::on_creature_effect(best, {0x4EC6CD85u, (uint32_t)bone, 3, false, 0x4EC6CD85u});
            mate_reply_fx_note(best, mc.now + 10.0);
        }
    }
}

void tick(double now)
{
    if (!a_SetState || !a_Snap || !a_CreateInstance || !a_DestroyInstance || !a_NounGet)
        return;
    {
        uint8_t expired_from = 0;
        const uint32_t cur_mode = game::mode_id();
        void* cur_av = game::avatar();
        const bool in_editor = (cur_mode == modes::kEditor || cur_mode == modes::kEdit);
        const bool cine_now = world::cinematic_playing();
        const bool in_egg = game::avatar_in_egg(cur_av);
        const bool pause_ttl = should_pause_migrate_ttl(g_migrate_hatch_gate_fix, in_editor, cine_now, in_egg);
        const bool can_retry =
            game::in_creature_stage() && cur_av != nullptr && !game::leaving_stage() &&
            !should_defer_nest_migrate(g_migrate_hatch_gate_fix, cine_now, in_egg);
        const auto act = g_migrate.step_pending(
            g_pending_migrate, now, C.sess != nullptr, creature_rivals::active(), can_retry, &expired_from, pause_ttl);
        if (act == PendingTickAction::SenderExpired) {
            if (H && M)
                H->log(M, SK_WARN, "nest: rejected remote Together nest migration from player %u: sender not near within 2 s",
                       (unsigned)expired_from);
        } else if (act == PendingTickAction::Retry) {
            // Pass 3 (CC-04): defer apply_migrate outside Present().
            queue_apply_migrate(g_pending_migrate.from, g_pending_migrate.pos, g_pending_migrate.dna, now, true,
                                g_pending_migrate.owner);
        }
    }
    if (is_host()) {
        mate_reply_fx_tick(now);
        if (g_eggs_fix && egg_stage())
            host_tick(now);
        if (a_Surface && a_PlanetGet && game::in_creature_stage())
            ground_tick(now);
    } else if (is_guest()) {
        guest_mig_fallback_tick(now);
        guest_tick(now);
    } else if (!g_mirrors.empty())
        clear_mirrors();
}

void on_message(uint8_t type, uint8_t from, net::Reader& r)
{
    if (type != net::MSG_NEST)
        return;
    uint8_t kind = r.u8();
    if (!r.ok())
        return;
    if (kind == kKindSnap && !is_host() && from == 0)
        on_snapshot(r, H->time_seconds());
    else if (kind == kKindEat && is_host())
        on_eat(from, r, 4);
    else if (kind == kKindCrack && is_host())
        on_eat(from, r, 0);
    else if (kind == kKindMigrate && !creature_rivals::active() && o_JoinNestHerd) {
        net::Vec3 pos{r.f32(), r.f32(), r.f32()};
        if (!r.ok() || !std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z))
            return;
        float dna_awarded = 0.f;
        if (r.left() >= 4) { // BUG-1847: optional trailing awarded migration DNA (backward-compatible)
            float d = r.f32();
            if (r.ok() && std::isfinite(d) && d > 0.f)
                dna_awarded = std::min(d, kMaxMigrateDna);
        }
        if (!is_host() && from != 0)
            return;
        if (is_host() && from != 0 && own_world::peer_elsewhere(from))
            return;
        if (!is_host() && own_world::elsewhere())
            return;
        double now = H ? H->time_seconds() : 0.0;
        MigrateSlotToken owner = g_migrate.slots.bind_or_current(from);
        // Pass 3 (CC-04): defer apply_migrate (o_JoinNestHerd + GoalManager_CompleteGoal) outside Present().
        queue_apply_migrate(from, pos, dna_awarded, now, false, owner);
    } else if (kind == kKindMateCall && is_host() && from != 0 && from < 8 && game::in_creature_stage()) {
        net::Vec3 pos{r.f32(), r.f32(), r.f32()};
        if (!r.ok() || !std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z))
            return;
        // BUG-1713 (CRE-11): rate-limit kKindMateCall per sender
        double now = H ? H->time_seconds() : 0.0;
        if (now - g_mate_call_rx[from] < kMateCallCooldownS)
            return;
        // BUG-1710 (CRE-24) & BUG-1713 (CRE-11): resolve `from`'s own puppet directly and validate proximity to `pos`
        void* sender = nullptr;
        if (C.puppet_of) {
            void* p = C.puppet_of(from);
            if (p && game::creature_listed(p) && !game::is_dead(p))
                sender = p;
        } else {
            net::Vec3 ppos{};
            bool have_ppos = C.player_pos && C.player_pos(from, ppos) && !(ppos.x == 0 && ppos.y == 0 && ppos.z == 0);
            float best_pd = 20.f;
            for (void* p : game::puppets()) {
                if (!p || !game::creature_listed(p) || game::is_dead(p))
                    continue;
                net::Vec3 pp = game::position(p);
                float d = have_ppos ? net::dist(pp, ppos) : net::dist(pp, pos);
                if (d < best_pd) {
                    best_pd = d;
                    sender = p;
                }
            }
        }
        if (!sender || net::dist(game::position(sender), pos) > 25.f)
            return;
        g_mate_call_rx[from] = now;
        pos = game::position(sender);
        // BUG-1659 / VA-P2-07: Guest mating call picks a non-mate adult family member first because drama::mate()
        // carries mFlagsB58 bit 0x10 and SPCreatureMate walks it toward Host's avatar instead of the calling Guest.
        void* mate = drama::mate();
        void* target_herd = creature_rivals::active() ? creature_rivals::player_herd(from) : game::avatar_herd();
        // BUG-2248: in Creature Together, skip spawning heart FX on Host's family members if the calling Guest
        // plays a different species than Host's nest herd.
        if (!creature_rivals::active()) {
            static const fix::Info* s_mate_fix = nullptr;
            if (!s_mate_fix)
                s_mate_fix = fix::find("creature.together_own_mate_nest");
            const bool fix_on = !s_mate_fix || !s_mate_fix->on || *s_mate_fix->on;
            const uint32_t sender_sp = game::species_key(sender).instance;
            const uint32_t guest_sp = creations::player_key(from, creations::kCreature).instance;
            uint32_t target_sp = 0;
            if (target_herd && skg::readable(target_herd, 0xA8)) {
                void* hsp = game::herd_species(target_herd);
                if (hsp && skg::readable((const uint8_t*)hsp + 0x504, 4))
                    target_sp = field<uint32_t>(hsp, 0x504);
            }
            if (!target_sp) {
                if (void* av = game::avatar())
                    target_sp = game::species_key(av).instance;
            }
            if (!mate_call_species_compatible(fix_on, false, sender_sp, guest_sp, target_sp))
                return;
        }
        void* best = nullptr;
        bool best_is_drama_mate = false;
        float best_d = 45.f;
        if (target_herd && skg::readable(target_herd, 0x48)) {
            void** mb = field<void**>(target_herd, 0x40);
            void** me = field<void**>(target_herd, 0x44);
            for (void** it = mb; mb && me > mb && it < me && it - mb < 32; ++it) {
                void* c = *it;
                if (!c || c == mate || c == game::avatar() || game::is_puppet(c) || !game::creature_listed(c) ||
                    game::is_dead(c))
                    continue;
                if (skg::readable(c, 0xB38) && field<int32_t>(c, 0xB34) == 0)
                    continue; // skip babies
                float d = net::dist(game::position(c), pos);
                if (d < best_d) {
                    best = c;
                    best_d = d;
                }
            }
        }
        if (!best && mate && game::creature_listed(mate) && !game::is_dead(mate)) {
            float d = net::dist(game::position(mate), pos);
            if (d < best_d && (!target_herd || game::herd_of(mate) == target_herd)) {
                best = mate;
                best_d = d;
                best_is_drama_mate = true;
            }
        }
        if (best && skg::readable(best, 0xB50)) {
            // Pass 3 (PRB-08): defer a_PostStim, move_to, and create_creature_effect outside Present() with LiveRefs.
            game::LiveRef best_ref = game::live_ref(best, 0x18EB45Eu);
            game::LiveRef sender_ref = game::live_ref(sender, 0x18EB45Eu);
            if (best_ref && sender_ref && g_defer_mate_calls.size() < 16) {
                g_defer_mate_calls.push_back(
                    {best_ref, sender_ref, pos, best_is_drama_mate, now, game::world_epoch(), g_nest_defer_gen});
                if (H && H->run_outside_frame) {
                    if (!g_defer_mate_scheduled) {
                        g_defer_mate_scheduled = true;
                        H->run_outside_frame(drain_mate_calls_task, nullptr);
                    }
                } else {
                    drain_mate_calls_task(nullptr);
                }
            }
        }
    }
}

static void reset_nest_caches(bool session_end)
{
    ++g_nest_defer_gen;
    if (session_end)
        g_migrate.reset_session(g_pending_migrate);
    else
        g_migrate.reset_world(g_pending_migrate);
    g_defer_mate_calls.clear();
    g_defer_mate_scheduled = false;
    g_still.clear();
    g_sent_eggs.clear();
    g_mate_reply_fx.clear();
    g_pending_migrate_dna = 0.f;
    g_pending_migrate_dna_until = 0.0;
    g_migrate_rx_at = -100.0;
    g_migrated_herd_serials.clear();
    g_migrate_dna_grants = 0;
    g_last_mate_call_tx = -100.0;
    for (double& t : g_mate_call_rx)
        t = 0.0;
    g_guest_mig_fallback = PendingGuestMigDna{};
}

void on_session_end()
{
    reset_nest_caches(true);
    clear_mirrors();
    g_own.clear();
    g_last_snap_rx = -100;
    g_last_mode = 0;
}
LIFECYCLE_HOOK("nest.session", lifecycle::kSessionEnd, -88, [](const lifecycle::Ctx&) { on_session_end(); }, true); // C2 (BUG-1141): end_session

void on_world_change()
{
    reset_nest_caches(false);
    clear_mirrors(); // BUG-0833 / BUG-1858: destroy/release all live egg mirrors before clearing
    g_own.clear();
    g_last_snap_rx = -100;
    g_last_mode = 0;
}
// C2 (BUG-1141): a world that was open changed or closed (world_id.h; not an editor visit, decision 2)
LIFECYCLE_HOOK("nest.world", lifecycle::kWorldChange, -88, [](const lifecycle::Ctx& c) { if (c.from_stage >= 0) on_world_change(); }, true);

// coop.nest objs [r]: eggs, fruit and nests within r m of the avatar (tests, BUG-0384)
static void list_objs(SkOut* out, float r)
{
    void* av = game::avatar();
    if (!av) {
        H->out_printf(out, "no avatar\n");
        return;
    }
    struct U {
        net::Vec3 c;
        float r;
        SkOut* out;
        int n;
    } u{game::position(av), r, out, 0};
    game::for_each_object(
        [](void* o, uint32_t noun, void* p) {
            auto* u = (U*)p;
            if (noun != kEggNoun && noun != kFruitNoun && noun != kNestNoun)
                return true;
            net::Vec3 q;
            if (!game::object_position(o, q) || net::dist(q, u->c) > u->r || u->n >= 400)
                return true;
            float og = 0, os = -999.f;
            over_ground(q, og);
            if (noun == kEggNoun)
                over_surface(q, os);
            const char* kind = noun == kEggNoun ? "egg" : noun == kFruitNoun ? "fruit" : "nest";
            H->out_printf(u->out, "%s %p pos=(%.2f %.2f %.2f) over_ground=%.2f alive=%d dist=%.1f", kind, o, q.x, q.y, q.z, og,
                          (int)game::object_alive(o), net::dist(q, u->c));
            if (noun == kEggNoun && !IsBadReadPtr(o, 0x228)) {
                uint32_t host_id = 0;
                for (auto& [id, m] : g_mirrors)
                    if (m.egg == o)
                        host_id = id;
                void* herd = field<void*>(o, kEggHerd);
                H->out_printf(u->out, " state=%d hatch=%d herd=%p family=%d serial=%u mirror_of=%u tohatch=%p over_surface=%.2f", field<int>(o, kEggState),
                              field<int>(o, kEggHatch), herd, herd && !IsBadReadPtr(herd, 0x88) ? (int)field<uint8_t>(herd, 0x84) : 0,
                              game::object_serial(o), host_id, field<void*>(o, kEggToHatch), os);
            }
            H->out_printf(u->out, "\n");
            u->n++;
            return true;
        },
        &u);
}

// coop.nest herds: herds with eggs (mEggs +0x54), their nest, mbEggsInNest +0x198, mpEggLayer +0x194
static void list_herds(SkOut* out)
{
    void* av = game::avatar();
    net::Vec3 c = av ? game::position(av) : net::Vec3{};
    struct U {
        net::Vec3 c;
        SkOut* out;
    } u{c, out};
    game::for_each_object(
        [](void* o, uint32_t noun, void* p) {
            auto* u = (U*)p;
            if (noun != game::kHerdNoun || IsBadReadPtr(o, 0x220))
                return true;
            void** b = field<void**>(o, 0x54);
            void** e = field<void**>(o, 0x58);
            int n = b && e >= b ? (int)(e - b) : -1;
            void* ns = game::herd_nest(o);
            net::Vec3 q{};
            bool have = ns && game::object_position(ns, q);
            H->out_printf(u->out, "herd %p nest=%p eggs=%d in_nest=%d layer=%p avatar=%d changed=%d index=%d enabled=%d dist=%.0f\n", o, ns, n,
                          (int)field<uint8_t>(o, 0x198), field<void*>(o, 0x194), (int)field<uint8_t>(o, 0x84),
                          (int)field<uint8_t>(o, 0xFC), field<int>(o, 0x12C), (int)field<uint8_t>(o, 0x218),
                          have ? net::dist(q, u->c) : -1.f);
            return true;
        },
        &u);
}

// coop.nest herd <hex>: members (+0x40), the egg layer +0x194 and its eggs to lay (+0x1678), the eggs
static void show_herd(SkOut* out, void* h)
{
    void** b = field<void**>(h, 0x40);
    void** e = field<void**>(h, 0x44);
    H->out_printf(out, "herd %p target=%d members=%d layer=%p eggs_to_lay=%d respawn=%u shortfall=%d\n", h, field<int>(h, 0xF4),
                  b && e >= b ? (int)(e - b) : -1, field<void*>(h, 0x194),
                  field<void*>(h, 0x194) ? field<int>(field<void*>(h, 0x194), 0x1678) : -1, field<uint32_t>(h, 0x11C), field<int>(h, 0xF8));
    for (void** it = b; it && it < e && it - b < 32; ++it)
        if (*it) {
            net::Vec3 p = game::position(*it);
            float og = 0;
            over_ground(p, og);
            H->out_printf(out, "  member %p hp=%.1f dead=%d to_lay=%d pos=(%.1f %.1f %.1f) og=%.2f\n", *it, game::health(*it),
                          (int)game::is_dead(*it), field<int>(*it, 0x1678), p.x, p.y, p.z, og);
        }
    void** eb = field<void**>(h, 0x54);
    void** ee = field<void**>(h, 0x58);
    for (void** it = eb; it && it < ee && it - eb < 32; ++it)
        if (*it) {
            net::Vec3 p{};
            game::object_position(*it, p);
            float og = 0;
            over_ground(p, og);
            H->out_printf(out, "  egg %p state=%d hatch=%d tohatch=%p pos=(%.2f %.2f %.2f) og=%.2f\n", *it, field<int>(*it, kEggState),
                          field<int>(*it, kEggHatch), field<void*>(*it, kEggToHatch), p.x, p.y, p.z, og);
        }
}

static int c_nest(void*, int argc, const char* const* argv, SkOut* out)
{
    const char* a = argc > 1 ? argv[1] : "";
    if (!strcmp(a, "eat") && argc > 2) { // tests: egg <hex> is eaten here (what the game's eat node 0xDBD460 does to it)
        void* o = (void*)strtoul(argv[2], nullptr, 16);
        bool ok = game::listed(o, kEggNoun);
        if (ok)
            call_set_state(o, 4);
        H->out_printf(out, ok ? "eaten\n" : "no such egg\n");
        return ok ? 0 : 1;
    }
    if (!strcmp(a, "evolve")) { // tests (BUG-0639): every herd's evolution fields: +0x85 mbShouldEvolve, +0xF0 generation,
        // +0xA8 evolved species keys (count), +0x94 DNA threshold, +0x190 extinct, members, home, distance
        void* av = game::avatar();
        struct U {
            net::Vec3 c;
            SkOut* out;
        } u{av ? game::position(av) : net::Vec3{}, out};
        game::for_each_object(
            [](void* o, uint32_t noun, void* p) {
                auto* u = (U*)p;
                if (noun != game::kHerdNoun || IsBadReadPtr(o, 0x220))
                    return true;
                void** b = field<void**>(o, 0x40);
                void** e = field<void**>(o, 0x44);
                void** kb = field<void**>(o, 0xA8);
                void** ke = field<void**>(o, 0xAC);
                auto& h = field<net::Vec3>(o, 0x34);
                void* sp = game::herd_species(o);
                // BUG-0668: the species' key instance (profile +0x504) and the key of the next generation (+0xA8[gen + 1])
                int gen = field<int>(o, 0xF0), nk = kb && ke >= kb ? (int)((uint8_t*)ke - (uint8_t*)kb) / 12 : -1;
                uint32_t skey = sp && !IsBadReadPtr(sp, 0x510) ? field<uint32_t>(sp, 0x504) : 0;
                uint32_t next = gen >= 0 && gen + 1 < nk && !IsBadReadPtr(kb, (gen + 2) * 12) ? *(uint32_t*)((uint8_t*)kb + (gen + 1) * 12) : 0;
                // BUG-1181: what the game shows of this herd: its nest +0x160 (null: a herd of ours, a puppet's or a
                // proxy's), its archetype +0x88, and the species key of its live members (the creatures a player sees;
                // 0: none, FFFFFFFF: members of more than one species)
                uint32_t mkey = 0;
                for (void** m = b; b && e >= b && m < e && m < b + 64; m++)
                    if (*m && game::listed(*m) && !IsBadReadPtr(*m, game::kSpeciesKeyOff + 4)) {
                        uint32_t k = game::species_instance(*m);
                        mkey = !mkey || mkey == k ? k : 0xFFFFFFFFu;
                    }
                H->out_printf(u->out,
                              "herd %p should_evolve=%d gen=%d evolved_keys=%d threshold=%.0f extinct=%d members=%d species=%p "
                              "skey=%08X next=%08X home=(%.0f %.0f %.0f) dist=%.0f nest=%p arch=%08X mkey=%08X\n",
                              o, (int)field<uint8_t>(o, 0x85), gen, nk, field<float>(o, 0x94),
                              (int)field<uint8_t>(o, 0x190), b && e >= b ? (int)(e - b) : -1, sp, skey, next, h.x, h.y, h.z,
                              net::dist(h, u->c), game::herd_nest(o), field<uint32_t>(o, 0x88), mkey);
                return true;
            },
            &u);
        return 0;
    }
    if (!strcmp(a, "respawn") && argc > 3) { // tests: herd <hex>'s respawn time (+0x11C mRespawnRate, ms)
        void* h = (void*)strtoul(argv[2], nullptr, 16);
        if (IsBadReadPtr(h, 0x220) || game::noun_id(h) != game::kHerdNoun) {
            H->out_printf(out, "no such herd\n");
            return 1;
        }
        field<uint32_t>(h, 0x11C) = (uint32_t)strtoul(argv[3], nullptr, 10);
        H->out_printf(out, "respawn %u ms\n", field<uint32_t>(h, 0x11C));
        return 0;
    }
    if (!strcmp(a, "look") && argc > 4) { // tests (screenshots): the avatar d m from x y z, facing it
        static uintptr_t pm_get = H->sym("Simulator::cPlanetModel::Get"), orient = H->sym("Simulator::cPlanetModel::GetOrientation");
        void* av = game::avatar();
        void* pm = pm_get ? cdecl_call<void*>(pm_get) : nullptr;
        if (!av || !pm || !orient) {
            H->out_printf(out, "no avatar or planet\n");
            return 1;
        }
        net::Vec3 t{(float)atof(argv[2]), (float)atof(argv[3]), (float)atof(argv[4])};
        float d = argc > 5 ? (float)atof(argv[5]) : 6.f;
        float r = std::sqrt(t.x * t.x + t.y * t.y + t.z * t.z);
        net::Vec3 up{t.x / r, t.y / r, t.z / r};
        net::Vec3 side = std::fabs(up.x) < 0.9f ? net::Vec3{0, -up.z, up.y} : net::Vec3{-up.z, 0, up.x};
        float sl = std::sqrt(side.x * side.x + side.y * side.y + side.z * side.z);
        net::Vec3 p{t.x + side.x / sl * d + up.x * 1.5f, t.y + side.y / sl * d + up.y * 1.5f, t.z + side.z / sl * d + up.z * 1.5f};
        if (argc > 8) // look <target x y z> <d> <from x y z>: from that point instead (tests, BUG-0465)
            p = {(float)atof(argv[6]), (float)atof(argv[7]), (float)atof(argv[8])};
        float pv[3] = {p.x, p.y, p.z}, dv[3] = {t.x - p.x, t.y - p.y, t.z - p.z}, q[4] = {0, 0, 0, 1};
        thiscall<void*>(orient, pm, q, pv, dv);
        game::teleport(av, p, net::Quat{q[0], q[1], q[2], q[3]});
        H->out_printf(out, "avatar at (%.1f %.1f %.1f) facing (%.1f %.1f %.1f)\n", p.x, p.y, p.z, t.x, t.y, t.z);
        return 0;
    }
    if (!strcmp(a, "target") && argc > 3) { // tests: herd <hex> wants <n> members (+0xF4 mTargetHerdSize): it misses some
        void* h = (void*)strtoul(argv[2], nullptr, 16);
        if (IsBadReadPtr(h, 0x220) || game::noun_id(h) != game::kHerdNoun) {
            H->out_printf(out, "no such herd\n");
            return 1;
        }
        field<int>(h, 0xF4) = atoi(argv[3]);
        H->out_printf(out, "target %d\n", field<int>(h, 0xF4));
        return 0;
    }
    if (!strcmp(a, "hatch") && argc > 3) { // tests: egg <hex> hatches in <ms> (+0x1F0 mTimeToHatch)
        void* o = (void*)strtoul(argv[2], nullptr, 16);
        if (IsBadReadPtr(o, 0x228) || game::noun_id(o) != kEggNoun) {
            H->out_printf(out, "no such egg\n");
            return 1;
        }
        field<int>(o, kEggHatch) = atoi(argv[3]);
        H->out_printf(out, "hatch in %d ms\n", field<int>(o, kEggHatch));
        return 0;
    }
    if (!strcmp(a, "lift") && argc > 3) { // tests: egg <hex> <m> higher (cSpatialObject::SetPosition, as a layer in the air puts it)
        void* o = (void*)strtoul(argv[2], nullptr, 16);
        if (IsBadReadPtr(o, 0x228) || game::noun_id(o) != kEggNoun) {
            H->out_printf(out, "no such egg\n");
            return 1;
        }
        net::Vec3 p{};
        game::object_position(o, p);
        float r = std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z), k = (r + (float)atof(argv[3])) / r;
        float v[3] = {p.x * k, p.y * k, p.z * k};
        vcall<void>((uint8_t*)o + 0x34, 0x38 / 4, (const float*)v);
        float og = 0;
        over_ground({v[0], v[1], v[2]}, og);
        H->out_printf(out, "egg at %.2f m over the terrain\n", og);
        return 0;
    }
    if (!strcmp(a, "herd") && argc > 2) {
        show_herd(out, (void*)strtoul(argv[2], nullptr, 16));
        return 0;
    }
    if (!strcmp(a, "kill") && argc > 3) { // tests: kill n living members of herd <hex> (the avatar as the attacker)
        void* h = (void*)strtoul(argv[2], nullptr, 16);
        int n = atoi(argv[3]), k = 0;
        void** b = field<void**>(h, 0x40);
        void** e = field<void**>(h, 0x44);
        std::vector<void*> v(b, e);
        for (void* c : v)
            if (c && !game::is_dead(c) && k < n) {
                game::hit(c, 10000.f, 0, game::avatar());
                k++;
            }
        H->out_printf(out, "killed %d\n", k);
        return 0;
    }
    if (!strcmp(a, "objs")) {
        list_objs(out, argc > 2 ? (float)atof(argv[2]) : 30.f);
        return 0;
    }
    if (!strcmp(a, "herds")) {
        list_herds(out);
        return 0;
    }
    H->out_printf(out, "%s", status().c_str());
    return 0;
}

std::string status()
{
    char b[600];
    int live = 0;
    for (auto& [id, m] : g_mirrors)
        live += mirror_ok(m);
    snprintf(b, sizeof b, "nest eggs fix=%d grounded=%u grounded_max=%.2f role=%s mirrors=%u live=%d made=%u removed=%u snaps_tx=%u early=%u snaps_rx=%u eats_sent=%u eats_applied=%u family_fix=%d family_tx=%u family_made=%u own_bound=%u/%u own_placed=%u epoch_removed=%u epoch_released=%u\n",
             (int)g_eggs_fix, g_grounded, g_grounded_max, is_host() ? "host" : is_guest() ? "guest" : "none", (unsigned)g_mirrors.size(), live, g_made, g_removed,
             g_snaps_tx, g_early_snaps, g_snaps_rx, g_eats_sent, g_eats_applied, (int)g_family_fix, g_family_tx, g_family_made, (unsigned)g_own.size(), g_own_bound, g_own_placed, g_epoch_removed, g_epoch_released);
    return b;
}

void init(const SkHost* host, SkMod* mod, const Ctx& ctx)
{
    H = host;
    M = mod;
    C = ctx;
    a_NounGet = H->sym("Simulator::cGameNounManager::Get");
    a_CreateInstance = H->sym("Simulator::cGameNounManager::CreateInstance");
    a_DestroyInstance = H->sym("Simulator::cGameNounManager::DestroyInstance");
    a_SetState = H->sym("SporeCoop::cEgg_SetState");
    a_Snap = H->sym("SporeCoop::cEgg_SnapToGround");
    a_Surface = H->sym("SporeCoop::cPlanetModel_SurfacePoint");
    a_PlanetGet = H->sym("Simulator::cPlanetModel::Get");
    a_PostStim = H->sym("SporeCoop::BT_PostStimulus");
    a_RelMgrGet = H->sym("Simulator::cSpeciesRelationshipManager::Get");
    a_RelEvent = H->sym("Simulator::cSpeciesRelationshipManager::ApplyEvent");
    a_GoalMgrGet = H->sym("SporeCoop::CreatureGoalManager_Get");
    a_GoalFind = H->sym("SporeCoop::GoalManager_FindGoal");
    a_DramaMgrGet = H->sym("SporeCoop::DramaManager_Get");
    a_NestHerdFor = H->sym("SporeCoop::CreatureGame_NestHerdFor");
    static const uint8_t kSigGoalComplete[] = {0x83, 0xEC, 0x08, 0x8B, 0x44, 0x24, 0x0C, 0x56, 0x57, 0x8B, 0xF9};
    a_GoalComplete = resolve_ep1_bytes(0x00B708A0u, kSigGoalComplete, sizeof kSigGoalComplete);
    static const uint8_t kSigDramaPropTheme[] = {0x8B, 0x44, 0x24, 0x04, 0x83, 0xF8, 0x03, 0x77, 0x03, 0x89, 0x41, 0x44};
    a_DramaSetPropTheme = resolve_ep1_bytes(0x00D4AF20u, kSigDramaPropTheme, sizeof kSigDramaPropTheme);
    static const uint8_t kSigEggTakeDamage[] = {0x56, 0x8B, 0xF1, 0x8D, 0x8E, 0xE0, 0xFE, 0xFF, 0xFF, 0xE8, 0x82, 0xF3};
    if (uintptr_t a = resolve_ep1_bytes(0x00C6B4F0u, kSigEggTakeDamage, sizeof kSigEggTakeDamage))
        H->hook_create(M, (void*)a, (void*)h_EggTakeDamage, (void**)&o_EggTakeDamage);
    if (a_SetState)
        H->hook_create(M, (void*)a_SetState, (void*)h_SetState, (void**)&o_SetState);
    if (uintptr_t a = H->sym("SporeCoop::CreatureGame_JoinNestHerd"))
        H->hook_create(M, (void*)a, (void*)h_JoinNestHerd, (void**)&o_JoinNestHerd);
    if (uintptr_t a = H->sym("SporeCoop::BT_MatingCallTick"))
        H->hook_create(M, (void*)a, (void*)h_MatingCallTick, (void**)&o_MatingCallTick);
    savestrip::add_filter(savestrip_filter); // BUG-0384: the guest's egg mirrors are not its world
    H->command_add(M, "coop.nest", "coop.nest [objs [r]|herds|herd <h>|kill <h> <n>|respawn <h> <ms>|target <h> <n>|hatch <egg> <ms>|eat <egg>|look x y z [d]] - eggs at the nests (BUG-0384)", c_nest,
                   nullptr, SK_CMD_MAIN_THREAD);
}


} // namespace nest

#endif // NEST_PURE_HELPERS_ONLY
