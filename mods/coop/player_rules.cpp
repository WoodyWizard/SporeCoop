#include "player_rules.h"
#include "actor_scope.h"
#include "call_guard.h"
#include "lifecycle.h"
#include "savestrip.h"

#include <windows.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "adventure.h"
#include "creature_hp.h"
#include "creature_rivals.h"
#include "creations.h"
#include "drama.h"
#include "fixes.h"
#include "game.h"
#include "i18n.h"
#include "modes.h"
#include "net/compat.h"
#include "net/validate.h"
#include "notify.h"
#include "npc.h"
#include "revive.h"
#include "rivals.h"
#include "settings.h"
#include "social.h"
#include "social_logic.h"
#include "sporekit_game.hpp"
#include "tribe.h"
#include "tribe_logic.h"

namespace coop_core {
bool is_host_away();
}
namespace drama {
bool flock_active();
}

namespace player_rules {

static const SkHost* H;
static SkMod* M;
static Ctx C;

enum Kind : uint8_t {
    K_STUN_PLAYER = 0, // host -> guest {u8 player, f32 seconds}
    K_STUN_NPC = 1,    // guest -> host {u16 npc id, f32 seconds}
    K_ROAR = 2,        // guest -> host {u32 ability type}: the guest's roar / siren song, played by its puppet (BUG-0501)
    K_UFO = 3,         // host -> guest {u8 n, n x {vec3 pos, quat rot}}: the host's drama UFOs now (BUG-0558), 10 Hz, unreliable
    K_HOLD = 4,        // any -> host -> others {u8 player, u32 noun, vec3 where it lay}: the player's creature picked it up (BUG-0458)
    K_DROP = 5,        // any -> host -> others {u8 player, u32 noun}: it let go of it (thrown or put down)
    K_PUT = 6,         // any -> host -> others {u8 player, u32 noun, vec3 pos}: where it came to rest in the thrower's game
    K_SPIT_PLAYER = 7, // host -> guest {u8 player, f32 seconds}: an NPC's spit hit the guest's puppet (BUG-0641)
    K_SPIT_NPC = 8,    // guest -> host {u16 npc id, f32 seconds}: the guest's spit hit a host NPC's mirror (BUG-0641)
    K_STUN_PROXY = 9,  // host -> guests {u16 npc id, f32 seconds}: the host's game stunned its NPC (BUG-0700)
    K_FLOCK = 10,      // guest -> host {}: the guest's Summon Flock, made by the host's game for its puppet (BUG-0736)
    K_DRAMA = 11,      // host -> guests {u8 kind}: the host's game started a Drama Manager event of that kind (BUG-1282), reliable
    K_PACK_STANCE = 12,// guest -> host {u8 sprint, u8 on}: guest Sneak/Sprint applied to guest's pack on Host (BUG-1657)
    K_FRUIT_STIM = 13, // guest -> host {u16 npc_id}: thrown fruit impact stimulus 0x800 on Host NPC (BUG-1658)
    K_PACK_CMD = 14,   // guest -> host {u32 lo, u32 hi, u16 target_npc, u8 target_player}: guest pack relay (BUG-1650/BUG-1659)
};
static unsigned g_flock_sent, g_flock_got, g_flock_busy;
static double g_flock_busy_note_at = -100.0;

static void notify_flock_busy()
{
    const double now = H ? H->time_seconds() : 0.0;
    if (now - g_flock_busy_note_at < 2.0)
        return;
    g_flock_busy_note_at = now;
    g_flock_busy++;
    notify::show(i18n::tr("Summon Flock unavailable: another flock is already active"),
                 "info");
}

static bool is_host() { return C.sess && C.sess->role() == net::Role::Host && C.sess->connected(); }
static bool is_guest() { return C.sess && C.sess->role() == net::Role::Client && C.sess->connected(); }
static bool host_away() { return coop_core::is_host_away(); }
static uint8_t own_id_early() { return is_host() ? 0 : C.sess ? C.sess->my_id() : 0xFF; }
// BUG-1685: stun relay runs in Creature, Galactic Adventures (kScenario), and Tribe (kTribe).
static bool stun_stage_ok() { return game::in_creature_or_scenario() || game::mode_id() == modes::kTribe; }
// BUG-1650 / BUG-1658: PvP stun/spit/throw gate matching combat rules (Rivals War/FF or Together FF).
static bool pvp_allowed(uint8_t a, uint8_t b)
{
    if (a == b || a >= 8 || b >= 8)
        return false;
    if (creature_rivals::active())
        return creature_rivals::allow_pvp_damage(a, b, false);
    return settings::on(settings::kFriendlyFire);
}
static bool g_in_throw_contact = false; // BUG-1658: inside CreatureStage_CreatureObjContact for a locally thrown object
CALL_GUARD("player_rules.throw_contact", g_in_throw_contact);
bool in_throw_contact() { return g_in_throw_contact; }

// ---------------------------------------------------------------- BUG-0554
// The stun of a charge is not a hit: the ability hit 0xC20390 applies the damage through TakeDamage (which the
// mod forwards as MSG_DAMAGE) and then the ability's effects, kind 1 = the victim's vt 0x94 (CreatureStun
// 0xC02C70, thiscall(creature, float seconds) ret 4: an avatar's seconds scaled and clamped, then the
// stimulus 0x1000 with the seconds as its value, which the creature's behaviour tree plays as the stars and the
// stagger). In the host's game an NPC's charge stuns the guest's puppet, which has no AI: the guest's own
// creature never got it. Now the host sends it to that guest and the guest's game stuns its own avatar; the
// other way round a guest's charge on a proxy (no AI either) is sent to the host, whose game stuns its NPC.

static bool g_air_hit_fwd(); // BUG-0555 (below)
static void* g_hit_attacker_fwd(); // the attacker of the ability hit running now (CreatureAttackTarget), or null
static bool ranged_type(uint32_t t);
static uint8_t puppet_player(void* c);
static bool g_sent_pack_sneak = false;  // BUG-1770 (EARLY-18): Guest authoritative sneak/sprint edge tracking
static bool g_sent_pack_sprint = false;

// BUG-1773 (EARLY-12): unified Host-side PvP / party-peace / Rivals gate for Host-originated stun and spit on Guest puppets.
static bool host_attacker_may_affect_player(void* attacker, uint8_t target_pid, bool throw_hit = false)
{
    if (attacker == game::avatar() || throw_hit)
        return pvp_allowed(0, target_pid);
    if (!attacker)
        return true; // wild/environmental source
    if (puppet_player(attacker) != 0xFF)
        return false; // another Guest puppet's attack is validated on that Guest's own game
    if (!game::creature_listed(attacker))
        return true;
    if (creature_rivals::active()) {
        uint8_t po = npc::pack_owner_of_creature(attacker);
        uint8_t att_owner = (po < rivals::kMaxPlayers) ? po : creature_rivals::creature_family_owner(attacker);
        if (att_owner == creature_rivals_logic::kPreservedNestOwner)
            return false;
        if (att_owner != 255)
            return att_owner != target_pid && creature_rivals::allow_pvp_damage(att_owner, target_pid, true);
        return true;
    }
    if (creature_hp::host_party(attacker) || npc::pack_owner_of_creature(attacker) < 8)
        return false; // Together party peace: Host pack/family never stuns or spits on partners
    return true;
}
typedef void(SK_THISCALL* Stun_t)(void*, float);
static Stun_t o_Stun;
static uint32_t g_stun_sent_player, g_stun_sent_npc, g_stun_got_player, g_stun_got_npc, g_stun_bad;
static float g_stun_last;
// BUG-0700 (class BUG-0419): a host NPC's stun (a charge's, anybody's) stayed in the host's game: the guests' proxies of
// it showed no stun (the stimulus 0x1000 and its stars). On: the host sends it, each guest's game stuns its proxy with
// the game's own CreatureStun. Off: not sent (0.7.10).
// NET-5 (BUG-1501, BUG-0426 class): the roar relay, the carry relay and the flock relay took the raw puppet of a player
// (puppet_of: no liveness) and called the game on it (is_dead, position, the stimulus, Hold / Release, the summon):
// a puppet the game freed between two frames was used as it was (BUG-0795: effects.cpp moved to puppet_live for this).
// On: those three take the live puppet (listed, its serial, this frame's world) or nothing. Off (`coop.fix
// creature.rules_live_puppet off`): the raw puppet (0.7.16.1). Status line `live_puppet:` (refused = a raw puppet
// set but not the live one)
static bool g_live_puppet_fix = true;
COOP_FIX_UNSAFE("creature.rules_live_puppet", "BUG-1501", g_live_puppet_fix,
         "creature: the roar, carry and flock relays use a partner's creature only while it is the live puppet");
static uint32_t g_live_refused; // relays that found no live puppet where the raw one was set
static void* relay_puppet(uint8_t id)
{
    void* raw = C.puppet_of ? C.puppet_of(id) : nullptr;
    if (!g_live_puppet_fix || !C.puppet_live)
        return raw;
    void* live = C.puppet_live(id);
    if (raw && !live)
        g_live_refused++;
    return live;
}

static bool g_stun_proxy_fix = true;
COOP_FIX("creature.stun_proxy", "BUG-0700", g_stun_proxy_fix, "creature: an NPC stunned in the host's game is stunned on the guests' screens too");
static uint32_t g_stun_sent_proxy, g_stun_got_proxy;

static uint8_t puppet_player(void* c)
{
    if (!C.puppet_of || !c || !game::is_puppet(c))
        return 0xFF;
    // BUG-1650: include id 0 so guests recognize Host's puppet for PvP Charge Stun & Spit-interrupt.
    for (uint8_t id = 0; id < 8; id++)
        if (C.puppet_of(id) == c)
            return id;
    return 0xFF;
}

static uintptr_t resolve_ep1_bytes(uint32_t va, const uint8_t* sig, size_t n)
{
    if (!H || !H->rebase)
        return 0;
    uintptr_t p = H->rebase(va);
    if (!p || !skg::readable((const void*)p, n))
        return 0;
    return std::memcmp((const void*)p, sig, n) == 0 ? p : 0;
}

static uint8_t rivals_owner_of(void* c)
{
    if (!c)
        return 255u;
    if (c == game::avatar())
        return own_id_early();
    uint8_t pp = puppet_player(c);
    if (pp != 0xFF)
        return pp;
    uint8_t po = npc::pack_owner_of_creature(c);
    if (po < rivals::kMaxPlayers)
        return po;
    uint8_t fo = creature_rivals::creature_family_owner(c);
    // CC-21: preserve kPreservedNestOwner (254) explicitly so departed-player nests never fall through to 255 (wild).
    if (fo < rivals::kMaxPlayers || fo == creature_rivals_logic::kPreservedNestOwner)
        return fo;
    if (game::avatar_herd() && game::herd_of(c) == game::avatar_herd())
        return own_id_early();
    return 255u;
}

static void SK_THISCALL h_Stun(void* c, float secs)
{
    if (stun_stage_ok() && std::isfinite(secs) && secs > 0) {
        if (is_host()) {
            uint8_t p = puppet_player(c);
            if (p != 0xFF && g_air_hit_fwd())
                return; // BUG-0555: no stun from a hit the partner's creature in the air does not take
            if (p != 0xFF) { // the partner's creature: its own game stuns it (its puppet mirrors it, no AI here)
                // BUG-1658 / BUG-1650 / BUG-1773 (EARLY-12): gate Host avatar, thrown object, and Host/rival pack & family stuns.
                void* att = g_hit_attacker_fwd();
                if (!host_attacker_may_affect_player(att, p, g_in_throw_contact))
                    return;
                uint32_t ab = g_in_throw_contact ? 0u : hit_ability_type();
                uint8_t melee = (ab != 0 && !ranged_type(ab)) ? 1u : 0u;
                uint8_t att_id = (att == game::avatar() || g_in_throw_contact) ? 0u : 0xFFu;
                net::Writer w;
                w.u8(K_STUN_PLAYER);
                w.u8(p);
                w.f32(secs);
                w.u8(melee);
                w.u8(att_id);
                C.sess->send_reliable_to(p, net::MSG_PLAYER_RULE, w);
                g_stun_sent_player++;
                g_stun_last = secs;
                return;
            }
            // VA-P1-30 / CC-21: block stuns on preserved nests (254) and Neutral/Allied rival family & packmates on Host.
            if (creature_rivals::active() && game::in_creature_stage() && c) {
                uint8_t vic_owner = rivals_owner_of(c);
                void* att = g_hit_attacker_fwd();
                uint8_t att_owner = g_in_throw_contact ? 0u : rivals_owner_of(att);
                bool allow_pvp = (att_owner < rivals::kMaxPlayers && vic_owner < rivals::kMaxPlayers) &&
                                 creature_rivals::allow_pvp_damage(att_owner, vic_owner, true);
                if (rivals_target_protected(att_owner, vic_owner, allow_pvp))
                    return;
            }
            int nid = g_stun_proxy_fix ? npc::host_id(c) : -1;
            if (nid >= 0) { // BUG-0700: the guests' proxies of this NPC show it too
                net::Writer w;
                w.u8(K_STUN_PROXY);
                w.u16((uint16_t)nid);
                w.f32(secs);
                C.sess->broadcast_reliable(net::MSG_PLAYER_RULE, w);
                g_stun_sent_proxy++;
            }
        } else if (is_guest()) {
            const bool local_cause = (g_hit_attacker_fwd() == game::avatar() || g_in_throw_contact);
            // BUG-1650 / BUG-1658: Guest Charge or thrown rock/stick stunning Host or another Guest puppet.
            uint8_t tp = puppet_player(c);
            if (tp != 0xFF) {
                if (local_cause && pvp_allowed(own_id_early(), tp)) {
                    uint32_t ab = g_in_throw_contact ? 0u : hit_ability_type();
                    uint8_t melee = (ab != 0 && !ranged_type(ab)) ? 1u : 0u;
                    net::Writer w;
                    w.u8(K_STUN_PLAYER);
                    w.u8(tp);
                    w.f32(secs);
                    w.u8(melee);
                    w.u8(own_id_early());
                    C.sess->send_reliable_to(0, net::MSG_PLAYER_RULE, w);
                    g_stun_sent_player++;
                    g_stun_last = secs;
                }
                return;
            }
            uint16_t id = npc::is_proxy(c) ? npc::id_of(c) : 0xFFFF;
            // only the own creature's hit (or thrown rock/stick contact) is the guest's to send
            if (id != 0xFFFF && !local_cause)
                return; // a proxy has no AI: nothing here to stun
            if (id != 0xFFFF) { // a host NPC's mirror: the host's game stuns the NPC
                // VA-P1-30 / CC-21: block Guest stuns on preserved nests (254) and own/Neutral/Allied rival family & packmates.
                if (creature_rivals::active() && game::in_creature_stage()) {
                    uint8_t me = own_id_early();
                    uint8_t vic_owner = rivals_owner_of(c);
                    bool allow_pvp = (vic_owner < rivals::kMaxPlayers) &&
                                     creature_rivals::allow_pvp_damage(me, vic_owner, true);
                    if (rivals_target_protected(me, vic_owner, allow_pvp))
                        return;
                }
                net::Writer w;
                w.u8(K_STUN_NPC);
                w.u16(id);
                w.f32(secs);
                C.sess->send_reliable_to(0, net::MSG_PLAYER_RULE, w);
                g_stun_sent_npc++;
                g_stun_last = secs;
                return;
            }
        }
    }
    o_Stun(c, secs);
}

// ---------------------------------------------------------------- BUG-0555
// The game keeps NPCs from biting or charging a creature in the air in one place: the attack node's ability choice
// 0xD666B0 (BT_AttackTick 0xD67CD0) allows only the ranged types 0x20 / 0x3D / 0x42 / 0x48 against a target that is
// not grounded (+0x137 == 0, +0x110 & 0x1000 clear) 1 m or more away. Neither the hit frame 0xC1E8B0 (3D reach) nor
// the hit 0xC20390 looks again. On the host the guest's puppet is held in the air only while the guest's state says
// it is airborne (PF_JUMPING) and the game sets +0x137 back to 1 at every animation start (BUG-0532): an attack
// chosen in such a frame, or before the take-off, landed on a guest that glides in its own game. Now the host
// answers the rule at the hit for a puppet: while its player is airborne, a hit of a melee ability (bite, charge,
// strike) from an NPC more than 1 m away carries no damage and no stun to the partner, as the attack node would not
// have chosen it.
typedef bool(SK_THISCALL* AttackTarget_t)(void*, void*, uint32_t, uint32_t);
static AttackTarget_t o_AttackTarget;
static uint32_t g_air_dropped, g_air_passed;
static bool g_air_hit = false; // inside a melee hit on an airborne partner's puppet (its damage and stun stay here)
CALL_GUARD("player_rules.air_hit", g_air_hit); // BUG-1047

static bool ranged_type(uint32_t t) { return t == 0x20 || t == 0x3D || t == 0x42 || t == 0x48; }

static void* g_hit_attacker = nullptr;
static uint32_t g_hit_idx = 0; // its ability index
static void* g_hit_attacker_fwd() { return g_hit_attacker; }
void* hit_attacker() { return g_hit_attacker; }

static bool hit_body(void* attacker, void* target, uint32_t idx, uint32_t a4);
static void spit_after_hit(void* attacker, void* victim, uint32_t idx); // BUG-0641 (below)

static bool SK_THISCALL h_AttackTarget(void* attacker, void* target, uint32_t idx, uint32_t a4)
{
    void* was = g_hit_attacker;
    uint32_t was_idx = g_hit_idx;
    g_hit_attacker = attacker;
    g_hit_idx = idx;
    bool r = hit_body(attacker, target, idx, a4);
    if (target) // (the game's spit rule in 0xC20390 runs before the damage, whatever the hit returns)
        spit_after_hit(attacker, (uint8_t*)target - game::kCombatOff, idx); // BUG-0641
    g_hit_attacker = was;
    g_hit_idx = was_idx;
    return r;
}

static bool g_in_war_cone_splash = false;
CALL_GUARD("player_rules.war_cone_splash", g_in_war_cone_splash);

static uint8_t* ability_of(void* c, int idx);

static bool hit_body(void* attacker, void* target, uint32_t idx, uint32_t a4)
{
    if (target && attacker && creature_rivals::active() && game::in_creature_stage()) {
        void* victim = (uint8_t*)target - game::kCombatOff;
        uint8_t att_owner = rivals_owner_of(attacker);
        uint8_t vic_owner = rivals_owner_of(victim);
        bool allow_pvp = (att_owner < rivals::kMaxPlayers && vic_owner < rivals::kMaxPlayers) &&
                         creature_rivals::allow_pvp_damage(att_owner, vic_owner, true);
        // VA-P1-30 / CC-21: protect preserved nests (254) and own / Neutral / Allied rival family & packmates.
        if (rivals_target_protected(att_owner, vic_owner, allow_pvp))
            return false;
    }
    // CC-12: scope actor::current() to Guest owner when a Guest puppet or Guest packmate attacks on Host so
    // npc::damage_filter preserves the original knockback push_dir vector instead of rerouting with zeroed push.
    uint8_t guest_actor_pid = actor::kNone;
    if (is_host() && attacker && game::in_creature_stage() && actor::current() == actor::kNone) {
        uint8_t pp = puppet_player(attacker);
        if (pp >= 1 && pp < rivals::kMaxPlayers) {
            guest_actor_pid = pp;
        } else {
            uint8_t po = npc::pack_owner_of_creature(attacker);
            if (po >= 1 && po < rivals::kMaxPlayers)
                guest_actor_pid = po;
        }
    }
    auto run_attack = [&]() -> bool {
        if (target && attacker && is_host() && C.airborne && game::in_creature_stage()) {
            void* victim = (uint8_t*)target - game::kCombatOff;
            uint8_t p = puppet_player(victim);
            if (p != 0xFF && C.airborne(p)) {
                uint8_t* ab = (int)idx < skg::vcall<int>(attacker, 0xB0 / 4)
                                  ? skg::vcall<uint8_t*>(attacker, 0xB4 / 4, (int)idx)
                                  : nullptr;
                uint32_t type = ab && skg::readable(ab, 0xC) ? *(uint32_t*)(ab + 8) : 0;
                float d = net::dist(game::position(attacker), game::position(victim));
                if (!ranged_type(type) && d >= 1.f) {
                    // the game's hit runs (it ends a charge: dropping the call left a charging NPC flying on towards the
                    // puppet in the air, 82 m up, lab 20261104-212957), only its damage and stun are not carried to the
                    // partner (npc.cpp damage_filter, h_Stun): the attack node would not have picked it
                    g_air_dropped++;
                    bool r{};
                    {
                        callguard::Hold air_hit(g_air_hit);
                        r = o_AttackTarget(attacker, target, idx, a4);
                    }
                    return r;
                }
                g_air_passed++;
            }
        }
        // CC-21: Direct War PvP Cone-Splash (EP1 ApplyAttackEffect cases 3/4, 0x00C20D55..0x00C20FFF).
        // Never mutate +0xB58 bit 0x100 or hold raw pointers across o_AttackTarget (which broke GetPoliticalID
        // matching and could resurrect 0x100 on killed/removed packmates). Instead, run native o_AttackTarget
        // untouched and fan out cone-splash via LiveRef only to War rivals native 0x00C20F29..0x00C20F71 skipped.
        bool check_war_cone = false;
        bool has_cone_dmg = false;
        bool has_cone_stun = false;
        float fwd_off = 0.f;
        float splash_r = 0.f;
        float stun_s = 0.f;
        float ab_base_dmg = 0.f;
        uint8_t att_owner = 255u;
        void* primary_victim = target ? ((uint8_t*)target - game::kCombatOff) : nullptr;
        uint32_t att_flags = 0;
        uint32_t pri_flags = 0;
        void* att_sp = nullptr;
        net::Vec3 att_pos{};
        net::Vec3 pri_pos{};
        if (!g_in_war_cone_splash && is_host() && attacker && primary_victim && creature_rivals::active() &&
            game::in_creature_stage() && skg::readable(attacker, game::kFlagsOff + 4) &&
            skg::readable(primary_victim, game::kFlagsOff + 4)) {
            att_owner = rivals_owner_of(attacker);
            if (att_owner < rivals::kMaxPlayers) {
                uint8_t* ab = ability_of(attacker, (int)idx);
                if (ab && skg::readable(ab, 0xD4)) {
                    uint32_t* ek0 = *(uint32_t**)(ab + 0xB8);
                    uint32_t* ek1 = *(uint32_t**)(ab + 0xBC);
                    float* ec0 = *(float**)(ab + 0xCC);
                    float* ec1 = *(float**)(ab + 0xD0);
                    ptrdiff_t n = (ek0 && ek1 > ek0) ? (ek1 - ek0) : 0;
                    if (n > 0 && n <= 16 && ec0 && ec1 >= ec0 + n && skg::readable(ek0, (size_t)n * 4) &&
                        skg::readable(ec0, (size_t)n * 4)) {
                        for (ptrdiff_t i = 0; i < n; i++) {
                            if (std::isfinite(ec0[i]) && ec0[i] > 0.f) {
                                if (ek0[i] == 3u)
                                    has_cone_dmg = true;
                                else if (ek0[i] == 4u)
                                    has_cone_stun = true;
                            }
                        }
                    }
                    if (has_cone_dmg || has_cone_stun) {
                        fwd_off = *(float*)(ab + 0x94);
                        splash_r = *(float*)(ab + 0x98);
                        stun_s = *(float*)(ab + 0x80);
                        ab_base_dmg = *(float*)(ab + 0x44);
                        if (std::isfinite(splash_r) && splash_r > 0.f && splash_r <= 40.f) {
                            check_war_cone = true;
                            att_flags = *(uint32_t*)((uint8_t*)attacker + game::kFlagsOff);
                            pri_flags = *(uint32_t*)((uint8_t*)primary_victim + game::kFlagsOff);
                            att_sp = game::species_profile(attacker);
                            att_pos = game::position(attacker);
                            pri_pos = game::position(primary_victim);
                        }
                    }
                }
            }
        }
        if (check_war_cone)
            npc::begin_hit_damage_capture(primary_victim);
        bool r = o_AttackTarget(attacker, target, idx, a4);
        float captured_dmg = check_war_cone ? npc::end_hit_damage_capture() : 0.f;
        if (r && check_war_cone && game::creature_listed(attacker) && !game::is_dead(attacker)) {
            float dx = pri_pos.x - att_pos.x;
            float dy = pri_pos.y - att_pos.y;
            float dz = pri_pos.z - att_pos.z;
            float dlen = std::sqrt(dx * dx + dy * dy + dz * dz);
            float step = std::isfinite(fwd_off) ? std::clamp(fwd_off, 0.f, 15.f) : 0.f;
            net::Vec3 center = att_pos;
            if (dlen > 0.01f) {
                center.x += (dx / dlen) * step;
                center.y += (dy / dlen) * step;
                center.z += (dz / dlen) * step;
            }
            struct ConeQ {
                void* attacker;
                void* primary_victim;
                uint8_t att_owner;
                uint32_t att_flags;
                uint32_t pri_flags;
                void* att_sp;
                net::Vec3 center;
                float max_r;
                std::vector<game::LiveRef> targets;
            } cq{attacker, primary_victim, att_owner, att_flags, pri_flags, att_sp, center, splash_r + 1.5f, {}};
            game::for_each_object(
                [](void* c, uint32_t noun, void* u) {
                    auto* q = (ConeQ*)u;
                    if (noun != 0x18EB45Eu || !c || c == q->attacker || c == q->primary_victim || game::is_dead(c) ||
                        !skg::readable(c, game::kFlagsOff + 4))
                        return true;
                    uint8_t vo = rivals_owner_of(c);
                    if (vo >= rivals::kMaxPlayers || vo == q->att_owner ||
                        !creature_rivals::allow_pvp_damage(q->att_owner, vo, true))
                        return true;
                    uint32_t vflags = *(uint32_t*)((uint8_t*)c + game::kFlagsOff);
                    bool same_sp = (q->att_sp != nullptr && game::species_profile(c) == q->att_sp);
                    if (!war_cone_splash_native_skipped(q->att_flags, q->pri_flags, vflags, same_sp))
                        return true;
                    if (net::dist(game::position(c), q->center) > q->max_r)
                        return true;
                    if (game::LiveRef ref = game::live_ref(c, 0x18EB45Eu))
                        q->targets.push_back(ref);
                    return true;
                },
                &cq);
            if (!cq.targets.empty()) {
                callguard::Hold cone_hold(g_in_war_cone_splash);
                float splash_dmg = (captured_dmg > 0.f && std::isfinite(captured_dmg))
                                       ? captured_dmg
                                       : ((std::isfinite(ab_base_dmg) && ab_base_dmg > 0.f) ? ab_base_dmg : 0.f);
                for (const auto& ref : cq.targets) {
                    void* vc = game::live(ref);
                    if (!vc || game::is_dead(vc))
                        continue;
                    if (has_cone_dmg && splash_dmg > 0.f && skg::readable((uint8_t*)vc + game::kCombatOff, 4)) {
                        // Invoke cCombatant::TakeDamage (vt+0x18, matching EP1 0x00C20FC0..0x00C20FE6) so cone-splash
                        // routes through h_TakeDamage -> npc::damage_filter (forwarding MSG_PVP_HIT on Guest puppets,
                        // enforcing revive::guard on Host avatar, and crediting War packmate kills).
                        void* vcomb = (uint8_t*)vc + game::kCombatOff;
                        void* vt = *(void**)vcomb;
                        if (vt && skg::readable(vt, 0x1C)) {
                            const net::Vec3 zero_push{0.f, 0.f, 0.f};
                            void* acomb = (uint8_t*)attacker + game::kCombatOff;
                            skg::vcall<int>(vcomb, 0x18 / 4, splash_dmg, game::political_id(attacker), 2, &zero_push,
                                            acomb);
                        }
                    }
                    if (has_cone_stun && std::isfinite(stun_s) && stun_s > 0.f && o_Stun && game::live(ref) &&
                        !game::is_dead(vc))
                        h_Stun(vc, stun_s);
                }
            }
        }
        return r;
    };
    if (guest_actor_pid != actor::kNone) {
        actor::Scope guest_act(guest_actor_pid);
        return run_attack();
    }
    return run_attack();
}

// ---------------------------------------------------------------- BUG-0641
// A spit stops a charge: the ability hit 0xC20390, for an ability of type 0x20 (spit), stuns the target (vt 0x94,
// CreatureStun, the spit's seconds at ability +0x80) when the target's current ability (creature +0xE8C, an index
// into vt 0xB4) is a charge (type 0x1F). The charge runs in its owner's game only: a guest's spit hit the mirror of a
// charging host NPC (no ability running there) and an NPC's spit hit the puppet of a charging guest on the host: the
// rule found no charge either way. Now the hit's game sends the spit to the charge's game, which applies the same
// rule to its own creature (the NPC on the host, the avatar on the guest).
// `coop.fix creature.spit_counter off`: a spit stops only a charge of the game's own creatures (0.7.9).
static bool g_spit_fix = true;
COOP_FIX("creature.spit_counter", "BUG-0641", g_spit_fix, "creature: a spit stops a charge of the partner's creature or of a host NPC");
static uint32_t g_spit_seen, g_spit_sent, g_spit_got, g_spit_stopped;
constexpr uint32_t kSpitType = 0x20, kChargeType = 0x1F;
constexpr uintptr_t kCurAbility = 0xE8C; // creature: the ability running now (index, -1 none)
static uint8_t* ability_of(void* c, int idx)
{
    if (!c || idx < 0 || idx >= skg::vcall<int>(c, 0xB0 / 4))
        return nullptr;
    uint8_t* ab = skg::vcall<uint8_t*>(c, 0xB4 / 4, idx);
    return ab && skg::readable(ab, 0x84) ? ab : nullptr;
}
static bool charging(void* c)
{
    if (!c || !skg::readable((uint8_t*)c + kCurAbility, 4))
        return false;
    uint8_t* ab = ability_of(c, *(int*)((uint8_t*)c + kCurAbility));
    return ab && *(uint32_t*)(ab + 8) == kChargeType;
}
// The charge's own hit ends it (the charger reaches its target): a spit the partner's game landed on the mirror while
// the charge ran there arrives here up to a round trip and the mirror's lag later. A charge that hit within
// kSpitGraceMs counts as running for a spit from the partner's game (the charges' last hits, by creature).
constexpr uint32_t kSpitGraceMs = 1000;
struct ChargeHit {
    void* c;
    uint32_t ms;
};
static ChargeHit g_charge_hits[16];
static uint32_t g_spit_late; // spits that stopped a charge that had just hit
static void note_charge_hit(void* c)
{
    ChargeHit* slot = &g_charge_hits[0];
    for (auto& h : g_charge_hits) {
        if (h.c == c) {
            slot = &h;
            break;
        }
        if (h.ms < slot->ms)
            slot = &h;
    }
    *slot = {c, GetTickCount()};
}
static bool charged_just_now(void* c)
{
    for (auto& h : g_charge_hits)
        if (h.c == c && GetTickCount() - h.ms <= kSpitGraceMs)
            return true;
    return false;
}
// after the game's hit: a spit on the partner's creature or an NPC's mirror goes to the game that runs its charge
static void spit_after_hit(void* attacker, void* victim, uint32_t idx)
{
    if (!g_spit_fix || !attacker || !victim || !game::in_creature_stage())
        return;
    uint8_t* ab = ability_of(attacker, (int)idx);
    if (ab && *(uint32_t*)(ab + 8) == kChargeType)
        note_charge_hit(attacker);
    if (!ab || *(uint32_t*)(ab + 8) != kSpitType)
        return;
    g_spit_seen++;
    float secs = *(float*)(ab + 0x80);
    if (!std::isfinite(secs) || secs <= 0 || secs > 30)
        return;
    net::Writer w;
    if (is_host()) {
        uint8_t p = puppet_player(victim);
        if (p == 0xFF || !host_attacker_may_affect_player(attacker, p, false))
            return; // BUG-1773 (EARLY-12): enforce pvp_allowed / party peace / Rivals host-side
        w.u8(K_SPIT_PLAYER);
        w.u8(p);
        w.f32(secs);
        C.sess->send_reliable_to(p, net::MSG_PLAYER_RULE, w);
    } else if (is_guest()) {
        if (attacker != game::avatar())
            return;
        if (npc::is_proxy(victim)) {
            w.u8(K_SPIT_NPC);
            w.u16(npc::id_of(victim));
            w.f32(secs);
            C.sess->send_reliable_to(0, net::MSG_PLAYER_RULE, w);
        } else if (uint8_t tp = puppet_player(victim); tp != 0xFF && pvp_allowed(own_id_early(), tp)) {
            // BUG-1650: Guest Spit interrupting a charging Host or Guest 2.
            w.u8(K_SPIT_PLAYER);
            w.u8(tp);
            w.f32(secs);
            C.sess->send_reliable_to(0, net::MSG_PLAYER_RULE, w);
        } else
            return;
    } else
        return;
    g_spit_sent++;
}
static void spit_rx(void* c, float secs, uint16_t broadcast_npc_id = 0xFFFF)
{
    g_spit_got++;
    if (!o_Stun || !c || game::is_dead(c))
        return;
    bool now = charging(c), late = !now && charged_just_now(c);
    if (g_spit_got <= 20)
        H->log(M, SK_INFO, "rules: a spit from the partner's game on %p (%.1f s): charging now %d, its charge hit just before %d",
               c, secs, (int)now, (int)late);
    if (!now && !late)
        return;
    o_Stun(c, secs); // the game's own rule: the charge's creature is stunned
    g_spit_stopped++;
    g_spit_late += late;
    // BUG-1650: broadcast K_STUN_PROXY when a guest's Spit stuns a charging Host NPC so guests see the stun visuals.
    if (is_host() && g_stun_proxy_fix && broadcast_npc_id != 0xFFFF) {
        net::Writer w;
        w.u8(K_STUN_PROXY);
        w.u16(broadcast_npc_id);
        w.f32(secs);
        C.sess->broadcast_reliable(net::MSG_PLAYER_RULE, w);
        g_stun_sent_proxy++;
    }
}

bool air_hit_now() { return g_air_hit; }

uint32_t hit_ability_type()
{
    if (!g_hit_attacker)
        return 0;
    int idx = (int)g_hit_idx;
    if (idx < 0 || idx >= skg::vcall<int>(g_hit_attacker, 0xB0 / 4))
        return 0;
    uint8_t* ab = skg::vcall<uint8_t*>(g_hit_attacker, 0xB4 / 4, idx);
    return ab && skg::readable(ab, 0xC) ? *(uint32_t*)(ab + 8) : 0;
}

// guest: the same rule in the guest's own game, for a hit the host decided while its last state of the guest was on
// the ground (the network's delay: a jump or a glide starts in the guest's game first; lab 20261104-221242 #1: one
// bite landed 1.5 m up)
static uint32_t g_air_dropped_guest;
bool guest_drops_air_hit(void* av, void* attacker, uint32_t ability)
{
    if (!av || !attacker || !ability || ranged_type(ability) || !game::in_creature_stage() ||
        game::grounded(av) || net::dist(game::position(av), game::position(attacker)) < 1.f)
        return false;
    g_air_dropped_guest++;
    return true;
}
static bool g_air_hit_fwd() { return g_air_hit; }

// ---------------------------------------------------------------- BUG-0556
// The host's Summon Flock (ability 0x33 -> the drama event cSummonCreatureEvent, start 0xD50EA0) makes a herd and
// puts each creature into the host's pack (cPosseSimulator_AddMember 0xD542E0: +0xB58 |= 0x100, the pack list).
// The game shows a creature as friendly (the rollover's ally mark through CreatureSelectionUI 0xB6C970, the social
// cursor 0xD2FFD0) by creature vt 0xD4 (SporeCoop::CreatureFriendly 0xC0C3B0: relation 6 to the avatar, impressed
// +0xB58 & 0x80, or the player species): the pack bit is not read there. On the host a pack member is friendly by
// its relation to its leader's species; the guest's proxy is a stranger of another herd: the flock was not
// allied with the guest. Now the host sends the pack bit (NF_PACK) and the guest's vt 0xD4 answers true for the
// proxies of the host's pack, only for them (the party's allies are the guest's allies).
typedef bool(SK_THISCALL* Friendly_t)(void*);
static Friendly_t o_Friendly;
static uint32_t g_allies_answers;

static bool SK_THISCALL h_Friendly(void* c)
{
    bool r = o_Friendly(c);
    if (c && is_guest() && creature_rivals::active() && game::in_creature_stage()) {
        // VA-P1-28: override BOTH true and false for player-owned puppets/packs/families on Rivals Guests so
        // War Host or same-species rivals are never mislabeled Friendly/Allied.
        uint8_t owner = rivals_owner_of(c);
        if (owner == creature_rivals_logic::kPreservedNestOwner)
            return false;
        if (owner < rivals::kMaxPlayers) {
            uint8_t my = own_id_early();
            bool ans = rivals_friendly_override(my, owner, rivals::allied(my, owner));
            if (ans && !r)
                g_allies_answers++;
            return ans;
        }
    }
    if (!r && c && is_guest() && npc::proxy_in_host_pack(c)) {
        // BUG-1652: in Creature Rivals, only treat a pack proxy as friendly if it belongs to us or an allied rival.
        if (creature_rivals::active()) {
            uint8_t owner = npc::pack_owner_of_creature(c);
            uint8_t my = own_id_early();
            if (owner != my && !(owner < 8 && rivals::allied(my, owner)))
                return false;
        }
        g_allies_answers++;
        return true;
    }
    return r;
}

// ---------------------------------------------------------------- BUG-0501
// The roar (ability type 0x31, Raging Roar) is not a hit: the behaviour tree's action node 0x06005DAF (node table row
// 0x158B1F8: enter 0xD7B5B0, tick SporeCoop::BT_SpecialAbilityTick 0xD8E840, exit 0xD7B600) plays the ability's
// animation on its first tick and walks every creature within the ability's range (+0xA8 + +0xF4) that is not the
// avatar (spatial vt 0x58), not dead (+0xB5E), not of the roarer's species and not epic: its stimuli (+0xB4C + 8) get
// (0, 0x4000000, FLT_MAX, roarer), its goal slots (+0xB48) the roar's slot (template 1 of group 1 for the ability's
// +0xA0 seconds: the creature runs away), stimulus 0x400 is cleared and the siren song's slot (2, 1) ends. On a guest
// that walk finds only proxies (mirrors without AI): the host's animals never heard the guest's roar. The roar is a
// consequence ability of the player (the guest's avatar has it, its puppet in the host's game, made from the species,
// does not: lab 20261105-105734), so the host cannot run the node on the puppet: the guest sends its roar (range and
// seconds of its ability) and the host's game gets the same four calls on its creatures around the guest's puppet,
// with the puppet as the roarer. Their flight reaches the guest as their states.
typedef int(__cdecl* AbilityTick_t)(void*, int, int, int, int, uint32_t*);
static AbilityTick_t o_AbilityTick;
static uintptr_t a_PostStim, a_GoalStart, a_StimClear, a_GoalFind, a_GoalEnd, a_IsEpic, a_SirenClearAggro;
static uint32_t g_roar_sent, g_roar_got, g_roar_played, g_roar_hit, g_roar_bad, g_roar_last_type;
static constexpr uint32_t kRoar = 0x31, kSirenSong = 0x32;
static constexpr uint32_t kCreatureNoun = 0x18EB45Eu;

// BUG-1860: Guest proxies have NPCTickAI suppressed, so BT goal slot (2, 1) started with FLT_MAX during
// Siren Song (both Guest-cast and Host-relayed) never expires natively. Track each pacified proxy's deadline
// and explicitly end goal slot (2, 1) via BT_GoalSlotEnd once `secs` elapses.
struct ProxySirenGoal {
    game::LiveRef ref;
    double expires_at = 0.0;
};
static std::vector<ProxySirenGoal> g_proxy_siren;
LIFECYCLE_STATE("player_rules.proxy_siren", lifecycle::kSession | lifecycle::kWorld, nullptr,
                [] { g_proxy_siren.clear(); }, []() -> size_t { return g_proxy_siren.size(); });

static void track_proxy_siren(void* px, double expires_at)
{
    game::LiveRef ref = game::live_ref(px, kCreatureNoun);
    if (!ref)
        return;
    for (auto& e : g_proxy_siren) {
        if (e.ref.p == ref.p && e.ref.serial == ref.serial) {
            e.expires_at = std::max(e.expires_at, expires_at);
            return;
        }
    }
    g_proxy_siren.push_back({ref, expires_at});
}

static void clear_siren_goal(void* px)
{
    if (!px || !a_GoalFind || !a_GoalEnd || !skg::readable((uint8_t*)px + 0xB48, 4))
        return;
    void* goals = *(void**)((uint8_t*)px + 0xB48);
    if (!goals || !skg::readable(goals, 4))
        return;
    for (int k = 0; k < 8; k++) {
        uint32_t h = skg::thiscall<uint32_t>(a_GoalFind, goals, 2, 1, 0, 0);
        if (h == 0xFFFFFFFFu)
            break;
        skg::thiscall<void>(a_GoalEnd, goals, h);
    }
}

static void proxy_siren_tick(double now)
{
    if (g_proxy_siren.empty())
        return;
    if (!is_guest() || !game::in_creature_stage()) {
        g_proxy_siren.clear();
        return;
    }
    for (auto it = g_proxy_siren.begin(); it != g_proxy_siren.end();) {
        void* px = game::live(it->ref);
        if (!px) {
            it = g_proxy_siren.erase(it);
            continue;
        }
        // P1-14: Pause Siren Song expiration on Guest while actively socializing with this proxy.
        if (!game::is_dead(px) && social::is_guest_engaged_proxy(px)) {
            if (it->expires_at < now + 1.0)
                it->expires_at = now + 1.0;
            ++it;
            continue;
        }
        if (now >= it->expires_at || game::is_dead(px)) {
            clear_siren_goal(px);
            it = g_proxy_siren.erase(it);
            continue;
        }
        ++it;
    }
}

static void track_local_guest_siren_proxies(const net::Vec3& at, float range, float secs)
{
    if (!is_guest() || !a_GoalFind || !H || !std::isfinite(range) || !std::isfinite(secs) || secs <= 0.f)
        return;
    struct Q {
        net::Vec3 at;
        float range;
        double expires_at;
    } q{at, std::clamp(range, 1.f, 100.f) + 4.f, H->time_seconds() + std::clamp(secs, 1.f, 120.f)};
    game::for_each_object(
        [](void* o, uint32_t noun, void* u) {
            auto* q = (Q*)u;
            if (noun != kCreatureNoun || !npc::is_proxy(o) || !game::creature_listed(o) || game::is_dead(o) ||
                !skg::readable((uint8_t*)o + 0xB48, 4))
                return true;
            if (net::dist(game::position(o), q->at) > q->range)
                return true;
            void* goals = *(void**)((uint8_t*)o + 0xB48);
            if (goals && skg::readable(goals, 4) &&
                skg::thiscall<uint32_t>(a_GoalFind, goals, 2, 1, 0, 0) != 0xFFFFFFFFu)
                track_proxy_siren(o, q->expires_at);
            return true;
        },
        &q);
}

static void siren_on_guest(uint8_t caster, float range, float secs, const net::Vec3* wire_pos)
{
    if (!is_guest() || !game::in_creature_stage() || !game::avatar() || !H || !a_GoalStart || !a_GoalFind ||
        !a_GoalEnd || !a_IsEpic)
        return;
    void* roarer = (caster == own_id_early()) ? game::avatar() : relay_puppet(caster);
    if (!roarer && !wire_pos)
        return;
    net::Vec3 at = (wire_pos && net::finite3(&wire_pos->x)) ? *wire_pos : game::position(roarer);
    uint32_t roarer_sp =
        (roarer && skg::readable((uint8_t*)roarer + 0xB20, 4)) ? *(uint32_t*)((uint8_t*)roarer + 0xB20) : 0u;
    struct Q {
        net::Vec3 at;
        float range, secs;
        uint32_t roarer_sp;
        uint8_t caster;
        uint8_t my_id;
        bool crivals;
        double expires_at;
        uint32_t hit;
    } q{at, range, secs, roarer_sp, caster, own_id_early(), creature_rivals::active(),
        H->time_seconds() + std::clamp(secs, 1.f, 120.f), 0};
    game::for_each_object(
        [](void* o, uint32_t noun, void* u) {
            auto* q = (Q*)u;
            uint8_t* t = (uint8_t*)o;
            if (noun != kCreatureNoun || !npc::is_proxy(o) || !game::creature_listed(o) || !skg::readable(t, 0xB60))
                return true;
            if (t[0xB5E] || skg::thiscall<bool>(a_IsEpic, t))
                return true;
            // P1-20: Apply Together-pack and Creature Rivals peace/own-family exclusions on Guest Siren Song.
            const bool is_av = roar_skip_by_avatar_flag(*(const uint32_t*)(t + game::kFlagsOff));
            const int pxid = npc::proxy_id(o);
            const bool together_pack_or_home =
                !q->crivals &&
                ((game::avatar_herd() && game::herd_of(o) == game::avatar_herd()) || game::pack_member(o) ||
                 (pxid >= 0 && npc::pack_owner_of((uint16_t)pxid) != social_logic::kNoOwner));
            uint8_t owner = 255u;
            bool allow_pvp = false;
            if (q->crivals) {
                const uint8_t po = npc::pack_owner_of_creature(o);
                owner = (po < rivals::kMaxPlayers) ? po : creature_rivals::creature_family_owner(o);
                if (owner == 255u && game::avatar_herd() && game::herd_of(o) == game::avatar_herd())
                    owner = q->my_id;
                if (owner < rivals::kMaxPlayers)
                    allow_pvp = creature_rivals::allow_pvp_damage(q->caster, owner, true);
            }
            if (roar_should_skip_target(q->crivals, q->caster, owner, is_av, together_pack_or_home, allow_pvp))
                return true;
            if (roar_skip_by_same_species(q->crivals, owner, allow_pvp, q->roarer_sp, *(uint32_t*)(t + 0xB20)))
                return true;
            if (net::dist(game::position(o), q->at) > q->range)
                return true;
            uint8_t* ai = *(uint8_t**)(t + 0xB4C);
            void* goals = *(void**)(t + 0xB48);
            if (!ai || !goals || !skg::readable(goals, 4))
                return true;
            if (a_SirenClearAggro && q->roarer_sp)
                skg::cdecl_call<void>(a_SirenClearAggro, (void*)t, q->roarer_sp);
            if (a_StimClear)
                skg::thiscall<void>(a_StimClear, ai + 8, 0x400u, 0u);
            if (skg::thiscall<uint32_t>(a_GoalFind, goals, 2, 1, 0, 0) == 0xFFFFFFFFu) {
                uint32_t data32[8]{};
                float dur = q->secs;
                memcpy(data32, &dur, sizeof(dur));
                skg::thiscall<uint32_t>(a_GoalStart, goals, 2, 1, (void*)nullptr, 3.4028235e38f, (void*)data32, (void*)t);
            }
            uint32_t fh = skg::thiscall<uint32_t>(a_GoalFind, goals, 1, 1, 0, 0);
            if (fh != 0xFFFFFFFFu)
                skg::thiscall<void>(a_GoalEnd, goals, fh);
            track_proxy_siren(o, q->expires_at);
            q->hit++;
            return true;
        },
        &q);
    g_roar_played++;
    g_roar_hit += q.hit;
    g_roar_last_type = kSirenSong;
    H->log(M, SK_INFO, "rules: host-relayed siren song of player %u (%.0f m, %.1f s): %u proxies pacified (BUG-1860)",
           (unsigned)caster, range, secs, q.hit);
}

static uint8_t* ability_ptr(void* c, int idx)
{
    if (!c || idx < 0 || idx >= skg::vcall<int>(c, 0xB0 / 4))
        return nullptr;
    uint8_t* ab = skg::vcall<uint8_t*>(c, 0xB4 / 4, idx);
    return ab && skg::readable(ab, 0x100) ? ab : nullptr;
}

static uint32_t ability_type(void* c, int idx)
{
    uint8_t* ab = ability_ptr(c, idx);
    return ab ? *(uint32_t*)(ab + 8) : 0;
}

static int ability_index(void* c, uint32_t type)
{
    int n = c ? skg::vcall<int>(c, 0xB0 / 4) : 0;
    for (int i = 0; i < n; i++)
        if (ability_type(c, i) == type)
            return i;
    return -1;
}

struct RoarQ {
    void* roarer;
    uint8_t from;
    uint32_t type;
    net::Vec3 at;
    float range, secs;
    uint32_t hit;
};
static bool roar_one(void* o, uint32_t noun, void* u);

static int __cdecl h_AbilityTick(void* c, int a2, int a3, int a4, int a5, uint32_t* st)
{
    if (c && c == game::avatar() && revive::down())
        return 0; // BUG-1685: block special abilities while knocked out
    bool track_guest_siren = false;
    bool host_rivals_filter = false;
    bool guest_rivals_filter = false;
    uint8_t* filter_ab = nullptr;
    uint32_t filter_abt = 0;
    float filter_range = 0.f, filter_secs = 0.f;
    net::Vec3 filter_at{};
    float guest_siren_range = 0.f, guest_siren_secs = 0.f;
    net::Vec3 guest_siren_at{};
    if (c && st && st[1] == 0 && c == game::avatar() && game::in_creature_stage()) {
        uint8_t* ab = ability_ptr(c, (int)st[0]);
        uint32_t abt = ab ? *(uint32_t*)(ab + 8) : 0;
        if (is_host() && abt == 0x33 && drama::flock_active()) {
            // GD-52 (BUG-1808): inform Host when the single shared Summon Flock event is already active ("none idle").
            notify_flock_busy();
        }
        // P1-20: In Creature Rivals, suppress o_AbilityTick's unfiltered target loop (0x00D8E906) on Host and Guest
        // while keeping native cooldown/animation/wave/state setup intact, then run roar_one / siren_on_guest instead.
        if (creature_rivals::active() && ab && (abt == kRoar || abt == kSirenSong) && !IsBadWritePtr(ab + 8, 4)) {
            float range = *(float*)(ab + 0xA8) + *(float*)(ab + 0xF4), secs = *(float*)(ab + 0xA0);
            if (std::isfinite(range) && range > 0.f && range <= 100.f &&
                std::isfinite(secs) && secs > 0.f && secs <= 120.f) {
                if (is_host() && a_PostStim && a_GoalStart && a_StimClear && a_GoalFind && a_GoalEnd && a_IsEpic) {
                    host_rivals_filter = true;
                    filter_ab = ab;
                    filter_abt = abt;
                    filter_range = range;
                    filter_secs = secs;
                    filter_at = game::position(c);
                } else if (is_guest() && a_GoalStart && a_GoalFind && a_GoalEnd && a_IsEpic) {
                    guest_rivals_filter = true;
                    filter_ab = ab;
                    filter_abt = abt;
                    filter_range = range;
                    filter_secs = secs;
                    filter_at = game::position(c);
                }
            }
        }
        // BUG-1860: relay Host Siren Song (0x32) to Guests so Guests apply timed BT goal (2, 1) on nearby proxies.
        if (is_host() && abt == kSirenSong && C.sess) {
            float range = *(float*)(ab + 0xA8) + *(float*)(ab + 0xF4), secs = *(float*)(ab + 0xA0);
            if (std::isfinite(range) && range > 0.f && range <= 100.f &&
                std::isfinite(secs) && secs > 0.f && secs <= 120.f) {
                net::Vec3 at = game::position(c);
                net::Writer w;
                w.u8(K_ROAR);
                w.u32(kSirenSong);
                w.f32(range);
                w.f32(secs);
                w.u8(0u);
                w.f32(at.x);
                w.f32(at.y);
                w.f32(at.z);
                C.sess->broadcast_reliable(net::MSG_PLAYER_RULE, w);
                g_roar_sent++;
                g_roar_last_type = abt;
            }
        }
        if (is_guest() && !host_away()) {
            if (abt == 0x33 && drama::g_flock_relay) { // BUG-0736: the own Summon Flock
                net::Writer w;
                w.u8(K_FLOCK);
                C.sess->send_reliable_to(0, net::MSG_PLAYER_RULE, w);
                g_flock_sent++;
            }
            // BUG-0501 / BUG-1650: relay both Raging Roar (0x31) and Siren Song (0x32) to Host.
            if (abt == kRoar || abt == kSirenSong) {
                float range = *(float*)(ab + 0xA8) + *(float*)(ab + 0xF4), secs = *(float*)(ab + 0xA0);
                net::Writer w;
                w.u8(K_ROAR);
                w.u32(abt);
                w.f32(range);
                w.f32(secs);
                C.sess->send_reliable_to(0, net::MSG_PLAYER_RULE, w);
                g_roar_sent++;
                g_roar_last_type = abt;
                if (abt == kSirenSong && !guest_rivals_filter) {
                    track_guest_siren = true;
                    guest_siren_range = range;
                    guest_siren_secs = secs;
                    guest_siren_at = game::position(c);
                }
            }
        }
    }
    int r = 0;
    if ((host_rivals_filter || guest_rivals_filter) && filter_ab) {
        // ERL-14: guard temporary mType zeroing against Win32 SEH unwind inside o_AbilityTick.
        const bool use_ledger = game::lend_ledger_on();
        size_t mark = 0;
        if (use_ledger)
            mark = game::swap_open(game::swap_undo_u32, filter_ab + 8, filter_abt, "player_rules.rivals_ability_type");
        *(uint32_t*)(filter_ab + 8) = 0u;
        r = o_AbilityTick(c, a2, a3, a4, a5, st);
        if (skg::readable(filter_ab + 8, 4))
            *(uint32_t*)(filter_ab + 8) = filter_abt;
        if (use_ledger)
            game::swap_close(mark, 1);
        if (host_rivals_filter) {
            RoarQ q{c, 0u, filter_abt, filter_at, filter_range, filter_secs, 0};
            game::for_each_object(roar_one, &q);
            g_roar_played++;
            g_roar_hit += q.hit;
            g_roar_last_type = filter_abt;
        } else if (guest_rivals_filter && filter_abt == kSirenSong) {
            siren_on_guest(own_id_early(), filter_range, filter_secs, &filter_at);
        }
    } else {
        r = o_AbilityTick(c, a2, a3, a4, a5, st);
    }
    // BUG-1860: record any AI-less proxies that just received BT goal (2, 1) from local Guest Siren Song
    // so proxy_siren_tick clears the FLT_MAX goal after `secs` expires.
    if (track_guest_siren)
        track_local_guest_siren_proxies(guest_siren_at, guest_siren_range, guest_siren_secs);
    return r;
}

static bool roar_one(void* o, uint32_t noun, void* u)
{
    auto* q = (RoarQ*)u;
    uint8_t* t = (uint8_t*)o;
    if (noun != kCreatureNoun || o == q->roarer || game::is_puppet(o) || !game::object_alive(o) ||
        !skg::readable(t, 0xB60))
        return true;
    // P1-20: Check avatar-only flag 0x200 (not mLoco::IsPlayerOwned vt[0x58] = 0x300, which also matches
    // packmates 0x100 and wrongly exempted War rival packmates), plus adult/non-epic checks.
    const bool is_av = roar_skip_by_avatar_flag(*(const uint32_t*)(t + game::kFlagsOff));
    if (is_av || t[0xB5E] || skg::thiscall<bool>(a_IsEpic, t))
        return true;
    const bool crivals = creature_rivals::active();
    const bool together_pack_or_home =
        !crivals && ((game::avatar_herd() && game::herd_of(o) == game::avatar_herd()) || game::pack_member(o));
    uint8_t owner = 255u;
    bool allow_pvp = false;
    if (crivals) {
        // BUG-1773 (EARLY-14 / DESIGN-10): in Creature Rivals, skip the caller's own AND any non-hostile
        // (Neutral / Allied) rival's home family herd and recruited pack members.
        const uint8_t po = npc::pack_owner_of_creature(o);
        owner = (po < rivals::kMaxPlayers) ? po : creature_rivals::creature_family_owner(o);
        if (owner == 255u && game::avatar_herd() && game::herd_of(o) == game::avatar_herd())
            owner = 0u;
        if (owner < rivals::kMaxPlayers)
            allow_pvp = creature_rivals::allow_pvp_damage(q->from, owner, true);
    }
    if (roar_should_skip_target(crivals, q->from, owner, is_av, together_pack_or_home, allow_pvp))
        return true;
    uint32_t roarer_sp = *(uint32_t*)((uint8_t*)q->roarer + 0xB20);
    if (roar_skip_by_same_species(crivals, owner, allow_pvp, roarer_sp, *(uint32_t*)(t + 0xB20)))
        return true;
    if (net::dist(game::position(o), q->at) > q->range)
        return true;
    uint8_t* ai = *(uint8_t**)(t + 0xB4C);
    void* goals = *(void**)(t + 0xB48);
    if (!ai || !goals)
        return true;
    if (q->type == kSirenSong) {
        // BUG-1650: exact Siren Song sequence from BT_SpecialAbilityTick 0x00D8E840 (case 0x32).
        skg::thiscall<void>(a_PostStim, ai + 8, 0u, 0x4000000u, 3.4028235e38f, q->roarer);
        skg::thiscall<void>(a_PostStim, ai + 8, 0x400000u, 0u, 3.4028235e38f, q->roarer);
        skg::thiscall<void>(a_PostStim, ai + 8, 0u, 0x10000u, 5.0f, q->roarer);
        if (a_SirenClearAggro)
            skg::cdecl_call<void>(a_SirenClearAggro, (void*)t, roarer_sp);
        // BUG-1698: BT_GoalSlotStart (0x00BCA980) copies 32 bytes (rep movsd x 8) from data32.
        uint32_t data32[8]{};
        float dur = q->secs;
        memcpy(data32, &dur, sizeof(dur));
        skg::thiscall<uint32_t>(a_GoalStart, goals, 2, 1, (void*)nullptr, 3.4028235e38f, (void*)data32, (void*)t);
        skg::thiscall<void>(a_StimClear, ai + 8, 0x400u, 0u);
        uint32_t h = skg::thiscall<uint32_t>(a_GoalFind, goals, 1, 1, 0, 0);
        if (h != 0xFFFFFFFFu)
            skg::thiscall<void>(a_GoalEnd, goals, h);
    } else {
        // the node's four calls for Raging Roar, in its order (0xD8EC0C..0xD8EC7E)
        skg::thiscall<void>(a_PostStim, ai + 8, 0u, 0x4000000u, 3.4028235e38f, q->roarer);
        skg::thiscall<uint32_t>(a_GoalStart, goals, 1, 1, (void*)nullptr, q->secs, (void*)nullptr, (void*)t);
        skg::thiscall<void>(a_StimClear, ai + 8, 0x400u, 0u);
        uint32_t h = skg::thiscall<uint32_t>(a_GoalFind, goals, 2, 1, 0, 0);
        if (h != 0xFFFFFFFFu)
            skg::thiscall<void>(a_GoalEnd, goals, h);
    }
    q->hit++;
    return true;
}

static void roar_on_host(uint8_t from, uint32_t type, float range, float secs)
{
    if (!game::in_creature_stage() || !game::avatar())
        return;
    void* p = relay_puppet(from); // BUG-1501
    if (!p || !a_PostStim || !a_GoalStart || !a_StimClear || !a_GoalFind || !a_GoalEnd || !a_IsEpic ||
        !game::in_creature_stage() || game::is_dead(p))
        return;
    RoarQ q{p, from, type, game::position(p), range, secs, 0};
    game::for_each_object(roar_one, &q);
    g_roar_played++;
    g_roar_hit += q.hit;
    g_roar_last_type = type;
    // BUG-1860: in 3p/4p, forward Guest Siren Song to other Guests too so their proxies get timed BT goal (2, 1)
    if (type == kSirenSong && C.sess) {
        net::Writer w;
        w.u8(K_ROAR);
        w.u32(kSirenSong);
        w.f32(range);
        w.f32(secs);
        w.u8(from);
        w.f32(q.at.x);
        w.f32(q.at.y);
        w.f32(q.at.z);
        for (const auto& pl : C.sess->players())
            if (pl.id != 0 && pl.id != from)
                C.sess->send_reliable_to(pl.id, net::MSG_PLAYER_RULE, w);
    }
    H->log(M, SK_INFO, "rules: %s of player %u (%.0f m, %.1f s): %u creatures of the host's game heard it",
           type == kSirenSong ? "siren song" : "roar", from, range, secs, q.hit);
}

// ---------------------------------------------------------------- BUG-0558
// The drama UFO (cUFOAbductionEvent) takes a creature by its ship's behaviour tree: the pick node 0x0519E372 (tick
// 0xDC26B0) walks the creatures within 50 m of the avatar and keeps the last one that is adult (+0xB5E == 0), not the
// avatar (spatial vt 0x58, the avatar's species profile, 5 m or more away), not epic (cCreatureAnimal_IsEpic called at
// 0xDC2B5A) and not in BT node 0x3704748; the follow node then hovers over it and fires the abduct beam. In the host's
// game the guest's puppet is a creature of another species near the host's avatar: the ship picked it and tried to
// lift a creature the mod places at the guest's position every frame ("the ship tries to pick up the guest but
// cannot"), while the guest's game had no ship at all. The player is never the ship's target in the game's rules:
// now the pick sees a partner's puppet as it sees an epic (the IsEpic answer at that one call site, by its return
// address), so the host's ship takes the host's animals only, as in a game of one.
// `coop.fix creature.ufo_puppet off`: the host's ship may pick the guest's puppet (0.7.7).
static bool g_ufo_fix = true;
COOP_FIX("creature.ufo_puppet", "BUG-0558", g_ufo_fix, "creature: the host's UFO never tries to take the guest's creature");
typedef bool(SK_THISCALL* IsEpic_t)(void*);
static uint32_t g_ufo_skipped, g_ufo_seen;
} // namespace player_rules

// cCreatureAnimal_IsEpic touches EAX only, and its ~90 callers (one optimised build) keep ECX / EDX across the call
// (the first hook here, a C function, cleared ECX under CreatureStun's caller: 0xBC9A6D faulted on [0 + ...], lab
// 20261105-113638). So the detour is a stub that jumps straight to the game's code unless it is called from the UFO
// pick, and saves ECX / EDX around the decision there.
extern "C" {
uintptr_t p2_ufo_pick_ret = 0;
void* p2_o_IsEpic = nullptr;
bool __cdecl p2_ufo_pick_epic(void* c);
void p2_h_IsEpic();
}
__asm__(".text\n"
        ".globl _p2_h_IsEpic\n"
        "_p2_h_IsEpic:\n"
        "  movl (%esp), %eax\n"
        "  cmpl _p2_ufo_pick_ret, %eax\n"
        "  jne 1f\n"
        "  pushl %ecx\n"
        "  pushl %edx\n"
        "  pushl %ecx\n"
        "  call _p2_ufo_pick_epic\n"
        "  addl $4, %esp\n"
        "  popl %edx\n"
        "  popl %ecx\n"
        "  movzbl %al, %eax\n"
        "  ret\n"
        "1:\n"
        "  jmp *_p2_o_IsEpic\n");

namespace player_rules {
static bool pick_epic(void* c)
{
    bool r = skg::thiscall<bool>((uintptr_t)p2_o_IsEpic, c);
    if (r)
        return r;
    g_ufo_seen++;
    if (g_ufo_fix && is_host() && c) {
        if (puppet_player(c) != 0xFF) {
            g_ufo_skipped++;
            return true;
        }
        // pass2 #21: exempt player home families (Rivals) and connected Guests' species (Together) from UFO abduction.
        if (creature_rivals::active()) {
            if (creature_rivals::creature_family_owner(c) != 255u ||
                creature_rivals::is_player_home_species(game::species_instance(c))) {
                g_ufo_skipped++;
                return true;
            }
        } else {
            if (game::avatar_herd() && game::herd_of(c) == game::avatar_herd()) {
                g_ufo_skipped++;
                return true;
            }
            void* csp = skg::readable(c, game::kSpeciesOff + 4) ? *(void**)((uint8_t*)c + game::kSpeciesOff) : nullptr;
            if (csp && C.sess) {
                for (const auto& pl : C.sess->players()) {
                    if (pl.id == 0)
                        continue;
                    if (creations::player_species(pl.id) == csp) {
                        g_ufo_skipped++;
                        return true;
                    }
                    void* pup = relay_puppet(pl.id);
                    if (pup && skg::readable(pup, game::kSpeciesOff + 4) &&
                        *(void**)((uint8_t*)pup + game::kSpeciesOff) == csp) {
                        g_ufo_skipped++;
                        return true;
                    }
                }
            }
        }
    }
    return false;
}
} // namespace player_rules

extern "C" bool __cdecl p2_ufo_pick_epic(void* c) { return player_rules::pick_epic(c); }

namespace player_rules {
static constexpr uint32_t kUfoNoun = 0x018EBADCu;
typedef bool(SK_THISCALL* UfoTick_t)(void*, float, double);
static UfoTick_t o_UfoTick;
static uint32_t g_ufo_ticks;
static bool SK_THISCALL h_UfoTick(void* u, float dt, double now) // diagnostics: the ship's behaviour tree runs
{
    g_ufo_ticks++;
    return o_UfoTick(u, dt, now);
}

// ---------------------------------------------------------------- BUG-0458, carried and thrown objects
// A creature carries a rock or a stick in a hold slot (creature +0xE40, Creature_HoldObject 0xC15B20 /
// Creature_ReleaseObject 0xC15EB0, docs/re/creature.md#creature-hold-slots). The player's own pickup and throw run in
// its own game only: the partner saw its creature walk with empty hands and the stick lying where it was, and after a
// throw the object lay in another place in each game. Now the own creature's hold / release is sent; the partner's game
// puts its copy of the object (the object of that noun nearest to where it lay, within 6 m: rocks and ornaments of the
// save are at the same places in both games) into the hold slot of the player's puppet, lets go of it on the release,
// and puts it where it came to rest in the thrower's game (sent when it stopped moving, or after 6 s).
static constexpr uint32_t kRockNoun = 0x02A8FB3Fu, kOrnamentNoun = 0x03A2511Eu, kFruitNoun = 0x02C9CC91u;
// obj is the object's cSpatialObject (0x1186577; vt 0xB8 casts it to its cGameData, 0x17F243B); both return a bool
typedef bool(SK_THISCALL* Hold_t)(void*, void*, uint32_t, bool);
typedef bool(SK_THISCALL* Release_t)(void*, void*, int, int);
typedef void*(SK_THISCALL* ReleaseSlot_t)(void*, uint32_t, uint32_t, uint32_t);
static Hold_t o_Hold;
static Release_t o_Release;
static ReleaseSlot_t o_ReleaseSlot;
static bool g_in_release_obj = false;
CALL_GUARD("player_rules.release_obj", g_in_release_obj);
static uint32_t g_hold_tx, g_hold_rx, g_hold_done, g_hold_nocopy, g_drop_tx, g_drop_rx, g_put_tx, g_put_rx, g_hold_other;
static uint32_t g_hold_last_noun, g_put_fast, g_put_near;
struct Carried {        // the partner's copy of an object a player carries (or threw), in this game
    game::LiveRef ref{};
    bool held = false;
    bool dropped = false; // the player let go of it: released here at its first rest point
    double dropped_at = 0.0; // CC-23: auto-release fallback timer if K_PUT never arrives
};
static std::map<uint8_t, Carried> g_carried; // player id -> its object here
// BUG-0814 (not reproduced, docs/re/creature.md#creature-freed-block-reuse): the game's destroy of a holding puppet
// releases its hold slot and the copy falls; `coop.rules carry` shows the last copy held for each player (tests)
static std::map<uint8_t, game::LiveRef> g_last_copy; // tests: player -> object LiveRef last held here
struct Thrown {          // this game's own object after the own creature let go of it: watched until it rests
    game::LiveRef ref{};
    double t0 = 0, still_since = 0;
    net::Vec3 last{};       // where it was at still_since
    net::Vec3 sent{1e9f, 0, 0}; // the position sent last
    double t_moved = 0;         // when it last moved 5 cm or more
    bool put_sent = false;      // CC-23: ensure at least one K_PUT is sent if object disappears < 0.1 s
};
static std::vector<Thrown> g_thrown;
struct Put {             // the partner's copy put where the thrower's object rests: held there for 3 s (its own fall
    game::LiveRef ref{}; // and roll after the release moved it 14-17 m in the other game: lab 20261105-234535)
    net::Vec3 pos;
    double until;
};
static std::vector<Put> g_puts;
// the last position of an object both games agreed on (a rest point sent, or a put of the partner's): the identity of a
// carried object is its noun and this position (a creature walking into the copy pushed it 6-7 m away in one game:
// matched by its position then the other game had no object there, lab 20261106-001636)
struct SyncedPos {
    game::LiveRef ref{};
    net::Vec3 pos{};
};
static std::map<uint32_t, SyncedPos> g_synced; // BUG-2006: keyed by object serial with LiveRef validation
static bool g_in_relay = false;
CALL_GUARD("player_rules.carry_relay", g_in_relay); // BUG-1047

// BUG-1674: clear cached carry/thrown/charge-hit object pointers on session end, world change, and player leave.
LIFECYCLE_STATE("player_rules.carry", lifecycle::kSession | lifecycle::kWorld, nullptr,
                [] {
                    g_carried.clear();
                    g_last_copy.clear();
                    g_thrown.clear();
                    g_puts.clear();
                    g_synced.clear();
                    for (auto& h : g_charge_hits)
                        h = ChargeHit{};
                },
                []() -> size_t {
                    return g_carried.size() + g_last_copy.size() + g_thrown.size() + g_puts.size() + g_synced.size();
                });
LIFECYCLE_HOOK("player_rules.carry_player", lifecycle::kPlayerLeave, 0,
               [](const lifecycle::Ctx& c) {
                   g_carried.erase(c.player);
                   g_last_copy.erase(c.player);
               },
               false);

static bool is_carry_noun(uint32_t n) { return n == kRockNoun || n == kOrnamentNoun || n == kFruitNoun; }

// BUG-1657 / BUG-1685: Ability_Use (0x00D1E930) hook isolates Host Sneak/Sprint from Guest packs,
// relays Guest Sneak/Sprint to Guest's pack on Host, and blocks all abilities while knocked out.
typedef void(SK_CDECL* AbilityUse_t)(void*, int);
static AbilityUse_t o_AbilityUse;
static void SK_CDECL h_AbilityUse(void* c, int idx)
{
    if (c && c == game::avatar() && (revive::down() || adventure::local_downed()))
        return; // BUG-1685 / SGA-36: knocked-out player cannot trigger abilities, mating call, or attacks
    uint32_t abt = (c && c == game::avatar() && game::in_creature_stage()) ? ability_type(c, idx) : 0;
    bool is_sneak = (abt == 0x0Du || abt == 0x52u);
    bool is_sprint = (abt == 0x27u || abt == 0x50u);
    if (is_host() && (is_sneak || is_sprint)) {
        npc::with_host_posse_only([&] { o_AbilityUse(c, idx); });
        return;
    }
    if (is_guest() && (is_sneak || is_sprint)) {
        o_AbilityUse(c, idx);
        bool on = is_sneak ? game::sneaking(c)
                           : (skg::readable(c, 0xFA8) && ((skg::field<uint32_t>(c, 0xFA4) & 0x20u) != 0));
        if (is_sneak)
            g_sent_pack_sneak = on;
        else
            g_sent_pack_sprint = on;
        net::Writer w;
        w.u8(K_PACK_STANCE);
        w.u8(is_sprint ? 1 : 0);
        w.u8(on ? 1 : 0);
        C.sess->send_reliable_to(0, net::MSG_PLAYER_RULE, w);
        return;
    }
    tribe::on_ability_use(c, idx);
    o_AbilityUse(c, idx);
}

// BUG-1658: CreatureStage_CreatureObjContact (0x00D3A0D0) calls TakeDamage(type=6, attacker=NULL) for thrown rocks,
// CreatureStun (vt[0x94]) for rocks/sticks, and BT_PostStimulus(0, 0x800, 5.0f, 0) for fruits/sticks.
// Track active local throw contact so npc.cpp and h_Stun attribute it to the local thrower, and relay fruit stimulus.
typedef void(SK_CDECL* ObjContact_t)(void*, void*, uint32_t, float*, float*, uint32_t, float*, float);
static ObjContact_t o_ObjContact;
static bool is_local_thrown_obj(void* obj, double now)
{
    if (!obj || !skg::readable(obj, 0x28))
        return false;
    uint32_t ser = game::object_serial(obj);
    if (!ser)
        return false;
    for (const auto& t : g_thrown)
        if (t.ref.p == obj && t.ref.serial == ser && now - t.t0 <= 12.0)
            return true;
    return false;
}
static void SK_CDECL h_ObjContact(void* objA, void* creatureB, uint32_t a3, float* dir, float* hitPos, uint32_t a6,
                                  float* vel, float mass)
{
    uint32_t noun = (objA && skg::readable(objA, 0x28)) ? game::noun_id(objA) : 0;
    double now = H ? H->time_seconds() : 0.0;
    bool local_throw = game::in_creature_stage() && is_carry_noun(noun) && is_local_thrown_obj(objA, now);
    if (local_throw) {
        callguard::Hold tc(g_in_throw_contact);
        o_ObjContact(objA, creatureB, a3, dir, hitPos, a6, vel, mass);
        // BUG-1658 / VA-P2-08: Guest thrown fruit / non-stick ornament impact stimulus (0x800) relayed to Host NPC,
        // matching vanilla CreatureStage_CreatureObjContact thresholds (vel^2 > 25.0, dot(dir, vel) > 0, live victim).
        if (is_guest() && creatureB && npc::is_proxy(creatureB) && vel && skg::readable(vel, 12) && dir &&
            skg::readable(dir, 12)) {
            uint32_t orn_sub = (noun == kOrnamentNoun && skg::readable((const uint8_t*)objA + 0x110, 4))
                                   ? *(const uint32_t*)((const uint8_t*)objA + 0x110)
                                   : 0u;
            if (is_valid_throw_contact(noun, orn_sub, game::is_dead(creatureB), vel[0], vel[1], vel[2], dir[0],
                                       dir[1], dir[2])) {
                uint16_t nid = npc::id_of(creatureB);
                if (nid != 0xFFFF) {
                    net::Writer w;
                    w.u8(K_FRUIT_STIM);
                    w.u16(nid);
                    C.sess->send_reliable_to(0, net::MSG_PLAYER_RULE, w);
                }
            }
        }
        return;
    }
    o_ObjContact(objA, creatureB, a3, dir, hitPos, a6, vel, mass);
}

void send_pack_cmd(uint32_t lo, uint32_t hi, uint16_t target_npc, uint8_t target_player)
{
    if (!is_guest() || !C.sess || !game::in_creature_stage())
        return;
    net::Writer w;
    w.u8(K_PACK_CMD);
    w.u32(lo);
    w.u32(hi);
    w.u16(target_npc);
    w.u8(target_player);
    C.sess->send_reliable_to(0, net::MSG_PLAYER_RULE, w);
}

static void* spatial_data(void* sp) // the cGameData of a cSpatialObject (0xAE6650 does the same)
{
    return sp && skg::readable(sp, 0x80) ? skg::vcall<void*>(sp, 0xB8 / 4, 0x17F243Bu) : nullptr;
}

static bool carry_noun(void* sp, void** gd, uint32_t* noun)
{
    void* o = spatial_data(sp);
    *gd = o;
    if (!o)
        return false;
    uint32_t n = game::noun_id(o);
    g_hold_last_noun = n;
    *noun = n;
    return is_carry_noun(n);
}

static bool obj_listed(void* o, uint32_t noun) // a pointer kept across frames: still an object of that noun in the list
{
    struct Q {
        void* o;
        uint32_t n;
        bool found;
    } q{o, noun, false};
    game::for_each_object(
        [](void* x, uint32_t n, void* u) {
            auto* q = (Q*)u;
            if (x == q->o && n == q->n)
                q->found = true;
            return !q->found;
        },
        &q);
    return q.found && game::object_alive(o);
}

static void carry_send(uint8_t kind, uint8_t player, uint32_t noun, const net::Vec3* p, int except = -1)
{
    net::Writer w;
    w.u8(kind);
    w.u8(player);
    w.u32(noun);
    if (p)
        w.f32(p->x), w.f32(p->y), w.f32(p->z);
    if (is_host()) {
        for (auto& pl : C.sess->players())
            if (pl.id != 0 && (int)pl.id != except)
                C.sess->send_reliable_to(pl.id, net::MSG_PLAYER_RULE, w);
    } else if (is_guest())
        C.sess->send_reliable_to(0, net::MSG_PLAYER_RULE, w);
}

static uint8_t own_id() { return is_host() ? 0 : C.sess ? C.sess->my_id() : 0xFF; }

static bool SK_THISCALL h_Hold(void* c, void* obj, uint32_t slot, bool replace)
{
    if (c && c == game::avatar() && revive::down())
        return false; // BUG-1685: block picking up objects while knocked out
    uint32_t noun = 0;
    net::Vec3 at{};
    void* gd = nullptr;
    bool mine = !g_in_relay && game::in_creature_stage() && c && c == game::avatar() &&
                (is_host() || is_guest()) && carry_noun(obj, &gd, &noun) && game::object_position(gd, at);
    if (!mine && c == game::avatar())
        g_hold_other++;
    uint32_t ser = (mine && gd && skg::readable(gd, 0x28)) ? game::object_serial(gd) : 0;
    if (mine && ser) {
        auto sy = g_synced.find(ser);
        if (sy != g_synced.end() && sy->second.ref.p == gd && net::dist(sy->second.pos, at) < 15.f)
            at = sy->second.pos;
    }
    bool r = o_Hold(c, obj, slot, replace);
    if (mine && r) {
        for (auto it = g_thrown.begin(); it != g_thrown.end();)
            it = (it->ref.p == gd || (ser && it->ref.serial == ser)) ? g_thrown.erase(it) : std::next(it);
        carry_send(K_HOLD, own_id(), noun, &at);
        g_hold_tx++;
        H->log(M, SK_INFO, "rules: the own creature picked up a %s at (%.1f %.1f %.1f): sent (creature.carry_relay)",
               noun == kRockNoun ? "rock" : noun == kFruitNoun ? "fruit" : "stick / ornament", at.x, at.y, at.z);
    }
    return r;
}

static void note_local_drop(void* gd, uint32_t noun)
{
    carry_send(K_DROP, own_id(), noun, nullptr);
    g_drop_tx++;
    game::LiveRef ref = game::live_ref(gd, noun);
    if (!ref && gd && skg::readable(gd, 0x28) && game::object_alive(gd))
        ref = game::LiveRef{gd, game::object_serial(gd), noun};
    if (ref && ref.serial) {
        Thrown t;
        t.ref = ref;
        t.t0 = t.still_since = t.t_moved = H->time_seconds();
        game::object_position(gd, t.last);
        g_thrown.push_back(t);
    }
}

static bool SK_THISCALL h_Release(void* c, void* obj, int a, int b)
{
    if (c && c == game::avatar() && revive::down())
        return false; // BUG-1685: block throwing objects while knocked out
    uint32_t noun = 0;
    void* gd = nullptr;
    bool mine = !g_in_relay && game::in_creature_stage() && c && c == game::avatar() &&
                (is_host() || is_guest()) && carry_noun(obj, &gd, &noun);
    bool r = false;
    {
        callguard::Hold guard(g_in_release_obj);
        r = o_Release(c, obj, a, b);
    }
    if (mine && r)
        note_local_drop(gd, noun);
    return r;
}

// VA-P1-21: Hook cCreatureBase::ReleaseSlot (EP1 0x00C15D30) so DropAllHeldObjects and all direct ReleaseSlot
// forced drops broadcast K_DROP cleanly without leaving stuck held items on partner puppets.
static void* SK_THISCALL h_ReleaseSlot(void* c, uint32_t slot, uint32_t shift, uint32_t a4)
{
    void* released = o_ReleaseSlot(c, slot, shift, a4);
    if (!g_in_release_obj && !g_in_relay && released && game::in_creature_stage() && c && c == game::avatar() &&
        (is_host() || is_guest())) {
        uint32_t noun = 0;
        void* gd = nullptr;
        if (carry_noun(released, &gd, &noun))
            note_local_drop(gd, noun);
    }
    return released;
}

static void carry_tick(double now)
{
    for (auto it = g_thrown.begin(); it != g_thrown.end();) { // own thrown objects: where they come to rest
        net::Vec3 p;
        if (!game::alive(it->ref) || !game::object_position(it->ref.p, p)) {
            // CC-23: if the dropped/thrown object disappeared before 0.1 s (fruit eaten, destroyed, Editor exit),
            // send a final K_PUT at its last known position so the partner puppet never keeps it glued in hand.
            if (!it->put_sent && C.sess && C.sess->connected() && (is_host() || is_guest())) {
                carry_send(K_PUT, own_id(), it->ref.noun, &it->last);
                g_put_tx++;
            }
            it = g_thrown.erase(it);
            continue;
        }
        // where it is, 10 times a second when it is 0.3 m from the position sent last, also while it rolls fast (the
        // integration run's rock rolled on at over 1 m/s for 40 s after its release on the nest mound: with only its
        // slow points sent the copy lay 8.5 m from it, rel/0.7.9 out/lab/20261106-013035). The partner's copy follows
        // with a held object's physics and never within 4 m of the partner's own creature (a copy with its own physics
        // teleported along a flight hit that creature: 91 damage, lab 20261105-235733)
        if (now - it->still_since >= 0.1) {
            float v = net::dist(p, it->last) / (float)(now - it->still_since);
            it->still_since = now;
            it->last = p;
            if (v > 0.05f)
                it->t_moved = now;
            if (v >= 1.0f)
                g_put_fast++;
            if (net::dist(p, it->sent) > 0.3f || (v <= 0.05f && net::dist(p, it->sent) > 0.05f)) {
                carry_send(K_PUT, own_id(), it->ref.noun, &p);
                g_put_tx++;
                it->sent = p;
                it->put_sent = true;
                if (it->ref.serial)
                    g_synced[it->ref.serial] = {it->ref, p};
            }
        }
        if (now - it->t0 >= 60.0) // (60 s: a rock that lay still for a while may be pushed on again, by its thrower too)
            it = g_thrown.erase(it);
        else
            ++it;
    }
    // CC-23: receiver-side 0.5 s auto-release fallback after K_DROP when K_PUT never arrives.
    if (game::in_creature_stage() && o_Release) {
        for (auto& [pid, cr] : g_carried) {
            if (!carry_auto_release_due(cr.held, cr.dropped, now, cr.dropped_at, 0.5))
                continue;
            if (game::alive(cr.ref)) {
                void* pup = relay_puppet(pid);
                if (pup && game::is_puppet(pup)) {
                    if (void* sp = game::cast(cr.ref.p, 0x1186577)) {
                        callguard::Hold in_relay(g_in_relay);
                        o_Release(pup, sp, 0, 0);
                    }
                }
            }
            cr.held = false;
            cr.dropped = false;
        }
    }
    for (auto it = g_puts.begin(); it != g_puts.end();) {
        void* sp = game::alive(it->ref) ? game::cast(it->ref.p, 0x1186577) : nullptr;
        if (!sp || now > it->until) {
            it = g_puts.erase(it);
            continue;
        }
        // never into or next to the own creature: an object teleported again and again by it crushed it (hit by none,
        // 142-348 damage: lab 20261106-001427, -002414); a copy left rolling there lies elsewhere (accepted)
        void* av = game::avatar();
        if (av && net::dist(game::position(av), it->pos) < 4.0f) {
            g_put_near++;
            ++it;
            continue;
        }
        const float* q = (const float*)((const uint8_t*)sp + 0x10); // its orientation stays
        float pp[3] = {it->pos.x, it->pos.y, it->pos.z}, qq[4] = {q[0], q[1], q[2], q[3]};
        skg::vcall<void>(sp, 0x44 / 4, pp, qq); // Teleport (as worldobj.cpp's vehicles)
        // and its physics as a held object's (0xD7D1A0: component 0x116DD1B +0x268 = 0, +0x1F0 = 3): the copy lies where
        // the thrower's rests instead of rolling off with the speed of its release here (5-115 m: lab 20261106-002616,
        // -002757); a creature picking it up and letting go of it gives it its physics back (0xC15D30)
        if (uint8_t* ph = skg::vcall<uint8_t*>(sp, 0xB8 / 4, 0x116DD1Bu))
            if (skg::readable(ph, 0x270)) {
                ph[0x268] = 0;
                *(uint32_t*)(ph + 0x1F0) = 3;
            }
        ++it;
    }
    static double s_prune_at = 0; // (object list walks: once a second)
    if (now - s_prune_at < 1.0)
        return;
    s_prune_at = now;
    for (auto it = g_synced.begin(); it != g_synced.end();) // (a few entries: the objects carried in this session)
        it = game::alive(it->second.ref) ? std::next(it) : g_synced.erase(it);
    for (auto& [id, cr] : g_carried) { // a copy the game freed (a load, the stage's end)
        if (cr.ref && !game::alive(cr.ref))
            cr = Carried{};
    }
}

static void carry_rx(uint8_t kind, uint8_t from, net::Reader& r)
{
    uint8_t player = r.u8();
    uint32_t noun = r.u32();
    net::Vec3 p{};
    if (kind != K_DROP)
        p = {r.f32(), r.f32(), r.f32()};
    if (!r.ok() || !is_carry_noun(noun))
        return;
    // BUG-1750: reject non-finite or out-of-planet coordinates before relaying or queuing Teleport
    if (kind != K_DROP && (!net::finite3(&p.x) || p.x * p.x + p.y * p.y + p.z * p.z > 1e8f))
        return;
    // BUG-1651: Host relays Guest carry/throw messages to other Guests even while Host is in Creature Editor.
    if (is_host()) {
        if (player != from) // a guest speaks for its own creature only
            return;
        carry_send(kind, player, noun, kind == K_DROP ? nullptr : &p, from); // the other guests
    } else if (from != 0)
        return;
    if (!game::in_creature_stage())
        return;
    void* pup = relay_puppet(player); // BUG-1501
    Carried& cr = g_carried[player];
    callguard::Hold in_relay(g_in_relay);
    if (kind == K_HOLD) {
        g_hold_rx++;
        if (cr.held && game::alive(cr.ref) && pup) {
            if (void* sp = game::cast(cr.ref.p, 0x1186577))
                o_Release(pup, sp, 0, 0);
        }
        cr = Carried{};
        void* o = game::find_object(noun, p, 6.0f); // (the copy may have rolled a few m after its last rest point)
        void* sp = o ? game::cast(o, 0x1186577) : nullptr;
        if (sp && pup && game::is_puppet(pup) && o_Hold(pup, sp, 0, true)) {
            game::LiveRef ref = game::live_ref(o, noun);
            if (!ref && skg::readable(o, 0x28) && game::object_alive(o))
                ref = game::LiveRef{o, game::object_serial(o), noun};
            cr.ref = ref;
            cr.held = (bool)ref;
            if (ref)
                g_last_copy[player] = ref;
            g_hold_done++;
        } else {
            g_hold_nocopy++;
            // BUG-1805: fruits and far-away pickups legitimately have no local physics copy; keep as SK_INFO.
            bool quiet = noun == kFruitNoun || !pup || !game::avatar() ||
                         net::dist(game::position(game::avatar()), p) > 40.0f;
            H->log(M, quiet ? SK_INFO : SK_WARN,
                   "rules: player %u picked up a %08X at (%.1f %.1f %.1f): no copy held here (object %p, puppet %p)",
                   player, noun, p.x, p.y, p.z, o, pup);
        }
    } else if (kind == K_DROP) {
        g_drop_rx++; // the copy stays in the puppet's hand until the thrower's object rests (K_PUT): no flight here
        cr.dropped = true;
        cr.dropped_at = H ? H->time_seconds() : 0.0;
    } else if (kind == K_PUT) {
        g_put_rx++;
        if (cr.held && cr.dropped && game::alive(cr.ref)) {
            if (pup) {
                if (void* sp = game::cast(cr.ref.p, 0x1186577))
                    o_Release(pup, sp, 0, 0);
            }
            cr.held = false;
            cr.dropped = false;
        }
        if (cr.ref && !cr.held && game::alive(cr.ref)) { // (the copy stays the player's for the next rest point)
            for (auto it = g_puts.begin(); it != g_puts.end();)
                it = (it->ref.p == cr.ref.p && it->ref.serial == cr.ref.serial) ? g_puts.erase(it) : std::next(it);
            g_puts.push_back({cr.ref, p, H->time_seconds() + 3.0});
            if (cr.ref.serial)
                g_synced[cr.ref.serial] = {cr.ref, p};
        }
    }
}

static std::string carry_dump()
{
    std::string out;
    char b[200];
    auto slots = [&](const char* who, void* c) {
        if (!c || !skg::readable(c, 0xE48))
            return;
        uint8_t* v0 = *(uint8_t**)((uint8_t*)c + 0xE40), *v1 = *(uint8_t**)((uint8_t*)c + 0xE44);
        for (uint8_t* s = v0; s && s < v1 && skg::readable(s, 0x24); s += 0x24) {
            void* o = spatial_data(*(void**)(s + 0x20));
            net::Vec3 p{};
            if (o)
                game::object_position(o, p);
            snprintf(b, sizeof b, "hold %s socket=%d obj=%p noun=%08X pos=(%.1f %.1f %.1f)\n", who, *(int*)s, o,
                     o ? game::noun_id(o) : 0, p.x, p.y, p.z);
            out += b;
        }
    };
    slots("own", game::avatar());
    for (uint8_t id = 0; id < 8 && C.puppet_of; id++)
        if (void* pp = C.puppet_of(id)) {
            char w[16];
            snprintf(w, sizeof w, "puppet%u", id);
            slots(w, pp);
        }
    for (auto& [id, cr] : g_carried) {
        net::Vec3 p{};
        if (game::alive(cr.ref))
            game::object_position(cr.ref.p, p);
        snprintf(b, sizeof b, "copy of player %u obj=%p held=%d pos=(%.1f %.1f %.1f)\n", id, cr.ref.p, (int)cr.held, p.x, p.y, p.z);
        out += b;
    }
    // BUG-0814 (tests): the last copy held for each player, also after its carry state ended: the game's own fields
    // (the held object +0x71: 1 = held by a creature; its physics component 0x116DD1B +0x1F0: 3 = attached)
    for (auto& [id, lc] : g_last_copy) {
        bool l = game::alive(lc);
        void* sp = l ? game::cast(lc.p, 0x1186577) : nullptr;
        void* ph = l ? game::cast(lc.p, 0x116DD1B) : nullptr;
        net::Vec3 q{};
        if (l)
            game::object_position(lc.p, q);
        snprintf(b, sizeof b, "last copy of player %u obj=%p listed=%d game_held=%d phys=%d pos=(%.1f %.1f %.1f)\n",
                 id, lc.p, (int)l, sp && skg::readable((uint8_t*)sp + 0x71, 1) ? (int)*((uint8_t*)sp + 0x71) : -1,
                 ph && skg::readable((uint8_t*)ph + 0x1F0, 4) ? *(int*)((uint8_t*)ph + 0x1F0) : -1, q.x, q.y, q.z);
        out += b;
    }
    snprintf(b, sizeof b, "carry hold_tx=%u hold_rx=%u done=%u nocopy=%u drop_tx=%u drop_rx=%u put_tx=%u put_rx=%u "
             "other=%u last_noun=%08X fast=%u near=%u\n", g_hold_tx, g_hold_rx, g_hold_done, g_hold_nocopy,
             g_drop_tx, g_drop_rx, g_put_tx, g_put_rx, g_hold_other, g_hold_last_noun, g_put_fast, g_put_near);
    return out + b;
}

// ---------------------------------------------------------------- BUG-0558 / BUG-1543, the host's UFO on the guest
// The drama UFO is an event of the host's world (a guest's own game starts none: BUG-0486), so the
// guest never saw the ship that came over the players (the report: the host saw the ship and its beam, the guest's game
// at the same second nothing). Now the host sends its ships' poses 10 times a second while it has any, and the guest's
// game shows a ship of its own at each: a type 7 ship made the way the event makes it (UFOAbductionEvent_SpawnUFO), not
// ticked (no behaviour tree runs on it: it takes nothing in the guest's world) and placed at the host's ship every frame;
// it goes (deferred destroy) when the host's ship is gone, when no pose came for 1.5 s and when the guest leaves Creature
// or Tribe.
// BUG-1543: drama.cpp blocks a guest's own UFO in Tribe stage too, so mirror the host's drama UFO in Tribe as well.
static bool g_ufo_tribe_fix = true;
COOP_FIX("tribe.ufo_mirror", "BUG-1543", g_ufo_tribe_fix,
         "tribe: the guest sees the host's visiting drama UFO spaceship");
static bool ufo_stage() { return tribe_logic::ufo_mirror_stage(g_ufo_tribe_fix, game::mode_id()); }
static constexpr uint32_t kUfoNounM = 0x018EBADCu;
struct UfoMirror {
    game::LiveRef ref{};
    net::Vec3 pos{};
    net::Quat rot{0, 0, 0, 1};
};
static std::vector<UfoMirror> g_ufo_mirrors;
static double g_ufo_rx_at = -1e9, g_ufo_tx_at = 0, g_ufo_had_at = -1e9;
static uint32_t g_ufo_tx, g_ufo_rx, g_ufo_made, g_ufo_gone, g_ufo_freed;
static unsigned g_ufo_stripped; // BUG-0817: saves' references to a mirror written as null
static uintptr_t a_SpawnEventUFO;
static bool g_ufo_spawn_queued = false;
static uint32_t g_ufo_defer_gen = 1;
static uint32_t g_ufo_spawn_mode = 0;
static uint32_t g_ufo_spawn_epoch = 0;

static std::vector<game::LiveRef> g_ufo_mirrors_dispose;

static void detach_ufo_mirrors_for_retire()
{
    for (const auto& m : g_ufo_mirrors)
        if (m.ref)
            g_ufo_mirrors_dispose.push_back(m.ref);
    g_ufo_mirrors.clear();
}

// NET-16 + BUG-2220 pattern: detach live mirror refs synchronously in LIFECYCLE_STATE so game_ok=false
// Disconnect never clears g_ufo_mirrors before pump_game() retires the proxy UFOs.
LIFECYCLE_HOOK(
    "player_rules.ufo_mirrors_destroy", lifecycle::kSessionEnd | lifecycle::kWorldChange, -10,
    [](const lifecycle::Ctx&) {
        detach_ufo_mirrors_for_retire();
        auto refs = std::move(g_ufo_mirrors_dispose);
        g_ufo_mirrors_dispose.clear();
        for (const auto& ref : refs) {
            if (!game::leaving_stage() && ufo_stage() && game::retire_proxy(ref))
                g_ufo_gone++;
        }
    },
    true);

LIFECYCLE_STATE(
    "player_rules.ufo_mirrors", lifecycle::kSession | lifecycle::kWorld, nullptr,
    [] {
        detach_ufo_mirrors_for_retire();
        g_ufo_rx_at = -1e9;
        g_ufo_had_at = -1e9;
        g_ufo_spawn_queued = false;
        g_ufo_defer_gen++;
    },
    []() -> size_t { return g_ufo_mirrors.size(); });

static std::string ufo_dump()
{
    struct U {
        std::string out;
    } u;
    game::for_each_object(
        [](void* o, uint32_t noun, void* p) {
            net::Vec3 v;
            if (noun == kUfoNoun && game::object_alive(o) && game::object_position(o, v)) {
                char b[96];
                snprintf(b, sizeof b, "ufo %p pos=(%.1f %.1f %.1f)\n", o, v.x, v.y, v.z);
                ((U*)p)->out += b;
            }
            return true;
        },
        &u);
    if (game::in_creature_stage()) {
        for (uint8_t id = 1; id < 8 && C.puppet_of; id++)
            if (void* pp = C.puppet_of(id)) {
                net::Vec3 v = game::position(pp);
                char b[128];
                snprintf(b, sizeof b, "puppet %u %p pos=(%.1f %.1f %.1f) b2b0=%d\n", id, pp, v.x, v.y, v.z,
                         skg::readable((uint8_t*)pp + 0x2B0, 4) ? *(int*)((uint8_t*)pp + 0x2B0) : -1);
                u.out += b;
            }
    }
    char b[96];
    snprintf(b, sizeof b, "pick fix=%d seen=%u skipped=%u ticks=%u hook=%d\n", (int)g_ufo_fix, g_ufo_seen, g_ufo_skipped,
             g_ufo_ticks, (int)(p2_o_IsEpic != nullptr && p2_ufo_pick_ret != 0));
    char b2[200];
    snprintf(b2, sizeof b2, "mirror mirrors=%u tx=%u rx=%u made=%u gone=%u freed=%u stripped=%u\n",
             (unsigned)g_ufo_mirrors.size(), g_ufo_tx, g_ufo_rx, g_ufo_made, g_ufo_gone, g_ufo_freed, g_ufo_stripped);
    return u.out + b + b2;
}


static void ufo_mirror_drop(size_t i)
{
    if (game::retire_proxy(g_ufo_mirrors[i].ref))
        g_ufo_gone++;
    g_ufo_mirrors.erase(g_ufo_mirrors.begin() + (long)i);
}

static void ufo_place(void* u, const net::Vec3& p, const net::Quat& r);

// CC-04: spawn mirrored drama UFOs outside Present() via H->run_outside_frame (never calling
// UFOAbductionEvent_SpawnUFO 0x00D4C150 synchronously inside IDirect3DDevice9::Present()).
static void spawn_ufo_mirrors_task(void* u)
{
    g_ufo_spawn_queued = false;
    const uint32_t gen = (uint32_t)(uintptr_t)u;
    const uint32_t cur_mode = game::mode_id();
    const uint32_t cur_epoch = game::in_creature_stage() ? game::world_epoch() : game::stage_epoch(cur_mode);
    if (gen != g_ufo_defer_gen || !is_guest() || !ufo_stage() || !a_SpawnEventUFO || game::leaving_stage() ||
        cur_mode != g_ufo_spawn_mode || cur_epoch != g_ufo_spawn_epoch)
        return;
    using Spawn_t = void*(SK_STDCALL*)(const void*, float, bool);
    for (auto& m : g_ufo_mirrors) {
        if (m.ref && game::alive(m.ref))
            continue;
        m.ref = {};
        struct { float x, y, z; } vp{m.pos.x, m.pos.y, m.pos.z};
        void* ufo = ((Spawn_t)a_SpawnEventUFO)(&vp, 0.f, false);
        if (ufo) {
            game::note_created();
            m.ref = game::live_ref(ufo, kUfoNounM);
            if (!m.ref && skg::readable(ufo, 0x28) && game::object_alive(ufo))
                m.ref = game::LiveRef{ufo, game::object_serial(ufo), kUfoNounM};
            g_ufo_made++;
            if (m.ref)
                ufo_place(m.ref.p, m.pos, m.rot);
            H->log(M, SK_INFO, "rules: the host's UFO is shown here at (%.1f %.1f %.1f) (%s)", m.pos.x, m.pos.y,
                   m.pos.z, game::in_creature_stage() ? "creature.ufo_mirror" : "tribe.ufo_mirror");
        }
    }
}

static void ufo_mirror_rx(const std::vector<std::pair<net::Vec3, net::Quat>>& v)
{
    g_ufo_rx++;
    g_ufo_rx_at = H->time_seconds();
    if (!ufo_stage())
        return;
    while (g_ufo_mirrors.size() > v.size())
        ufo_mirror_drop(g_ufo_mirrors.size() - 1);
    for (size_t i = 0; i < v.size(); i++) {
        if (i >= g_ufo_mirrors.size())
            g_ufo_mirrors.push_back({});
        g_ufo_mirrors[i].pos = v[i].first;
        g_ufo_mirrors[i].rot = v[i].second;
    }
}

static void ufo_place(void* u, const net::Vec3& p, const net::Quat& q)
{
    void* sp = game::cast(u, 0x1186577); // cSpatialObject
    if (!sp)
        return;
    struct { float x, y, z; } vp{p.x, p.y, p.z};
    struct { float x, y, z, w; } vq{q.x, q.y, q.z, q.w};
    skg::vcall<void>(sp, 0x44 / 4, &vp, &vq); // SetPositionAndOrientation (as game::teleport)
    // the ship's own flight (cGameDataUFO next position +0x718, destination +0x750, docs/re/space.md) put it back to
    // where it was made in every other frame (lab 20261105-232301): both are the host's pose too
    memcpy((uint8_t*)u + 0x718, &vp, 12);
    memcpy((uint8_t*)u + 0x750, &vp, 12);
}

// BUG-0817: the mirror ship is a real type 7 UFO of the guest's game: a save the guest made while it was over the
// players wrote it like the game's own (only Space had a ship filter, squadron.cpp BUG-0522), and the guest's world
// had the host's ship back after a solo load (coop_ufo_mirror_save.py). A savestrip filter writes a null reference
// for it (the noun list skips nulls on load; the mirror is in no other list of the game: it is made by the event's
// spawn function without an event). `coop.fix creature.ufo_save_strip off`: saved (0.7.12).
static bool g_ufo_strip_fix = true;
COOP_FIX("creature.ufo_save_strip", "BUG-0817", g_ufo_strip_fix, "saves: the guest's mirror of the host's UFO is kept out of the guest's saves");
static bool ufo_save_filter(void* o, uint32_t noun)
{
    if (!g_ufo_strip_fix || noun != kUfoNounM)
        return false;
    if (!tribe_logic::strip_ufo_mirror(o, g_ufo_mirrors, [](void* p) {
            return p && skg::readable(p, 0x28) ? game::object_serial(p) : 0;
        }))
        return false;
    if (!g_ufo_stripped++)
        H->log(M, SK_INFO, "rules: the mirror of the host's UFO is kept out of this save (creature.ufo_save_strip)");
    return true;
}

void tick(double now)
{
    proxy_siren_tick(now); // BUG-1860: expire timed Siren Song BT goals (2, 1) on AI-less Guest proxies
    if (!g_thrown.empty() || !g_puts.empty() || !g_carried.empty() || !g_synced.empty())
        carry_tick(now);
    // BUG-1770 (EARLY-18): sync Guest Sneak/Sprint transitions (including natural exit on energy/combat/death/editor)
    if (is_guest()) {
        void* av = game::in_creature_stage() ? game::avatar() : nullptr;
        const bool live = av && !game::is_dead(av) && !revive::down();
        const bool sneak = live && game::sneaking(av);
        const bool sprint = live && skg::readable(av, 0xFA8) && ((skg::field<uint32_t>(av, 0xFA4) & 0x20u) != 0);
        if (sneak != g_sent_pack_sneak) {
            g_sent_pack_sneak = sneak;
            net::Writer w;
            w.u8(K_PACK_STANCE);
            w.u8(0);
            w.u8(sneak ? 1 : 0);
            C.sess->send_reliable_to(0, net::MSG_PLAYER_RULE, w);
        }
        if (sprint != g_sent_pack_sprint) {
            g_sent_pack_sprint = sprint;
            net::Writer w;
            w.u8(K_PACK_STANCE);
            w.u8(1);
            w.u8(sprint ? 1 : 0);
            C.sess->send_reliable_to(0, net::MSG_PLAYER_RULE, w);
        }
    } else if (g_sent_pack_sneak || g_sent_pack_sprint) {
        g_sent_pack_sneak = false;
        g_sent_pack_sprint = false;
    }
    if (is_host() && ufo_stage() && now - g_ufo_tx_at >= 0.1) {
        g_ufo_tx_at = now;
        struct Q {
            std::vector<std::pair<net::Vec3, net::Quat>> v;
        } q;
        game::for_each_object(
            [](void* o, uint32_t noun, void* p) {
                net::Vec3 v;
                auto* q = (Q*)p;
                void* sp = noun == kUfoNounM && game::object_alive(o) ? game::cast(o, 0x1186577) : nullptr;
                if (sp && game::object_position(o, v) && q->v.size() < 8) {
                    const float* r = (const float*)((const uint8_t*)sp + 0x10); // cSpatialObject::mOrientation
                    q->v.push_back({v, net::Quat{r[0], r[1], r[2], r[3]}});
                }
                return true;
            },
            &q);
        if (!q.v.empty())
            g_ufo_had_at = now;
        if (!q.v.empty() || now - g_ufo_had_at < 1.0) { // (a few empty ones after the last ship)
            net::Writer w;
            w.u8(K_UFO);
            w.u8((uint8_t)q.v.size());
            for (auto& [p, r] : q.v) {
                w.f32(p.x), w.f32(p.y), w.f32(p.z);
                w.f32(r.x), w.f32(r.y), w.f32(r.z), w.f32(r.w);
            }
            for (auto& pl : C.sess->players())
                if (pl.id != 0)
                    C.sess->send_unreliable_to(pl.id, net::MSG_PLAYER_RULE, w);
            g_ufo_tx++;
        }
    }
    if (g_ufo_mirrors.empty())
        return;
    if (!is_guest() || !ufo_stage() || now - g_ufo_rx_at > 1.5) {
        while (!g_ufo_mirrors.empty())
            ufo_mirror_drop(g_ufo_mirrors.size() - 1);
        return;
    }
    bool need_spawn = false;
    for (auto& m : g_ufo_mirrors) {
        if (m.ref && !game::alive(m.ref)) { // freed by the game (a load, a cleanup)
            m.ref = {};
            g_ufo_freed++;
        }
        if (!m.ref && a_SpawnEventUFO)
            need_spawn = true;
        if (m.ref)
            ufo_place(m.ref.p, m.pos, m.rot);
    }
    if (need_spawn && H && !g_ufo_spawn_queued) {
        g_ufo_spawn_queued = true;
        g_ufo_spawn_mode = game::mode_id();
        g_ufo_spawn_epoch = game::in_creature_stage() ? game::world_epoch() : game::stage_epoch(g_ufo_spawn_mode);
        H->run_outside_frame(spawn_ufo_mirrors_task, (void*)(uintptr_t)g_ufo_defer_gen);
    }
}

void on_message(uint8_t type, uint8_t from, net::Reader& r)
{
    if (type != net::MSG_PLAYER_RULE || !C.sess)
        return;
    uint8_t kind = r.u8();
    if (!r.ok())
        return;
    if (kind == K_STUN_PLAYER) {
        uint8_t p = r.u8();
        float secs = r.f32();
        if (!r.ok())
            return;
        // BUG-1773 (EARLY-13): optional backwards-compat melee flag + attacker player id
        const uint8_t melee = r.left() >= 1 ? r.u8() : 0u;
        const uint8_t att_id = r.left() >= 1 ? r.u8() : (from == 0 ? 0xFFu : from);
        if (!std::isfinite(secs) || secs <= 0 || secs > 30) {
            g_stun_bad++;
            return;
        }
        // BUG-1650 / BUG-1685 / BUG-1773 (EARLY-13) / BUG-2006: Guest -> Host PvP stun validated (stage, live sender, range <= 80m) before applying/relaying.
        if (is_host() && from != 0) {
            if (p == from || p >= 8 || !stun_stage_ok() || !pvp_allowed(from, p))
                return;
            void* att_pup = relay_puppet(from);
            if (!att_pup || game::is_dead(att_pup))
                return;
            if (p == 0) {
                void* av = game::avatar();
                if (!o_Stun || !av || game::is_dead(av))
                    return;
                if (net::dist(game::position(att_pup), game::position(av)) > 80.f)
                    return;
                if (melee && guest_drops_air_hit(av, att_pup, kChargeType))
                    return;
                o_Stun(av, secs);
                g_stun_got_player++;
                g_stun_last = secs;
            } else {
                void* vic_pup = relay_puppet(p);
                if (!vic_pup || game::is_dead(vic_pup) ||
                    net::dist(game::position(att_pup), game::position(vic_pup)) > 80.f)
                    return;
                net::Writer w;
                w.u8(K_STUN_PLAYER);
                w.u8(p);
                w.f32(secs);
                w.u8(melee);
                w.u8(from);
                C.sess->send_reliable_to(p, net::MSG_PLAYER_RULE, w);
                g_stun_sent_player++;
                g_stun_last = secs;
            }
            return;
        }
        if (from != 0 || !is_guest() || p != C.sess->my_id())
            return;
        void* av = game::avatar();
        if (!o_Stun || !av || !stun_stage_ok() || game::is_dead(av))
            return;
        if (melee && att_id < 8) {
            void* att_pup = relay_puppet(att_id);
            if (att_pup && guest_drops_air_hit(av, att_pup, kChargeType))
                return;
        }
        o_Stun(av, secs); // the game's own stun of the avatar (its avatar scaling, the stimulus, the stars)
        g_stun_got_player++;
        g_stun_last = secs;
    } else if (kind == K_STUN_NPC) {
        uint16_t id = r.u16();
        float secs = r.f32();
        if (!r.ok() || from == 0 || !is_host())
            return;
        if (!std::isfinite(secs) || secs <= 0 || secs > 30) {
            g_stun_bad++;
            return;
        }
        void* c = npc::host_npc(id);
        if (!o_Stun || !c || !stun_stage_ok() || game::is_dead(c))
            return;
        // BUG-1773 (EARLY-12 / DESIGN-09): require live non-dead sender puppet in range + enforce party/Rivals peace
        void* sender = relay_puppet(from);
        if (!sender || game::is_dead(sender) || net::dist(game::position(sender), game::position(c)) > 80.f)
            return;
        if (creature_rivals::active()) {
            uint8_t po = npc::pack_owner_of_creature(c);
            uint8_t owner = (po < rivals::kMaxPlayers) ? po : creature_rivals::creature_family_owner(c);
            bool allow_pvp = (owner < rivals::kMaxPlayers) && creature_rivals::allow_pvp_damage(from, owner, true);
            if (rivals_target_protected(from, owner, allow_pvp))
                return;
        } else if (creature_hp::drop_partner_hit(c) || npc::pack_owner_of_creature(c) < 8) {
            return;
        }
        o_Stun(c, secs);
        g_stun_got_npc++;
        g_stun_last = secs;
        if (g_stun_proxy_fix) { // BUG-0700: every guest's proxy of it, the stunning guest's too
            net::Writer w;
            w.u8(K_STUN_PROXY);
            w.u16(id);
            w.f32(secs);
            C.sess->broadcast_reliable(net::MSG_PLAYER_RULE, w);
            g_stun_sent_proxy++;
        }
    } else if (kind == K_STUN_PROXY) { // BUG-0700
        uint16_t id = r.u16();
        float secs = r.f32();
        if (!r.ok() || from != 0 || !is_guest())
            return;
        if (!std::isfinite(secs) || secs <= 0 || secs > 30) {
            g_stun_bad++;
            return;
        }
        void* c = npc::proxy(id);
        if (!o_Stun || !c || !stun_stage_ok() || game::is_dead(c))
            return;
        o_Stun(c, secs); // the game's own stun (not the hook: nothing goes back to the host)
        g_stun_got_proxy++;
    } else if (kind == K_SPIT_PLAYER || kind == K_SPIT_NPC) { // BUG-0641, BUG-1650
        bool to_player = kind == K_SPIT_PLAYER;
        uint8_t p = to_player ? r.u8() : 0;
        uint16_t id = to_player ? 0 : r.u16();
        float secs = r.f32();
        if (!r.ok() || !std::isfinite(secs) || secs <= 0 || secs > 30)
            return;
        if (to_player && from != 0 && is_host()) {
            if (p == from || p >= 8 || !stun_stage_ok() || !pvp_allowed(from, p))
                return;
            void* att_pup = relay_puppet(from);
            if (!att_pup || game::is_dead(att_pup))
                return;
            if (p == 0) {
                void* av = game::avatar();
                if (!game::in_creature_stage() || !av || game::is_dead(av) ||
                    net::dist(game::position(att_pup), game::position(av)) > 80.f)
                    return;
                spit_rx(av, secs);
            } else {
                void* vic_pup = relay_puppet(p);
                if (!vic_pup || game::is_dead(vic_pup) ||
                    net::dist(game::position(att_pup), game::position(vic_pup)) > 80.f)
                    return;
                net::Writer w;
                w.u8(K_SPIT_PLAYER);
                w.u8(p);
                w.f32(secs);
                C.sess->send_reliable_to(p, net::MSG_PLAYER_RULE, w);
            }
            return;
        }
        if (!game::in_creature_stage())
            return;
        if (to_player && from == 0 && is_guest() && p == C.sess->my_id())
            spit_rx(game::avatar(), secs);
        else if (!to_player && from != 0 && is_host()) {
            void* c = npc::host_npc(id);
            void* sender = relay_puppet(from);
            if (!c || game::is_dead(c) || !sender || game::is_dead(sender) ||
                net::dist(game::position(sender), game::position(c)) > 80.f)
                return;
            if (creature_rivals::active()) {
                uint8_t po = npc::pack_owner_of_creature(c);
                uint8_t owner = (po < rivals::kMaxPlayers) ? po : creature_rivals::creature_family_owner(c);
                bool allow_pvp = (owner < rivals::kMaxPlayers) && creature_rivals::allow_pvp_damage(from, owner, true);
                if (rivals_target_protected(from, owner, allow_pvp))
                    return;
            } else if (creature_hp::drop_partner_hit(c) || npc::pack_owner_of_creature(c) < 8) {
                return;
            }
            spit_rx(c, secs, id);
        }
    } else if (kind == K_HOLD || kind == K_DROP || kind == K_PUT) {
        carry_rx(kind, from, r);
    } else if (kind == K_UFO) {
        uint8_t n = r.u8();
        std::vector<std::pair<net::Vec3, net::Quat>> v;
        for (uint8_t i = 0; i < n && i < 8 && r.ok(); i++) {
            net::Vec3 p{r.f32(), r.f32(), r.f32()};
            net::Quat q{r.f32(), r.f32(), r.f32(), r.f32()};
            if (!r.ok())
                return;
            if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z) ||
                !std::isfinite(q.x) || !std::isfinite(q.y) || !std::isfinite(q.z) || !std::isfinite(q.w))
                return;
            v.push_back({p, q});
        }
        if (r.ok() && from == 0 && is_guest())
            ufo_mirror_rx(v);
    } else if (kind == K_DRAMA) { // BUG-1282
        uint8_t k = r.u8();
        if (r.ok() && from == 0 && is_guest() && game::in_creature_stage())
            drama::from_host(k);
    } else if (kind == K_FLOCK) { // BUG-0736, BUG-1652, GD-52 (BUG-1808)
        if (from == 0 && is_guest() && game::in_creature_stage()) {
            uint8_t ok = r.left() ? r.u8() : 0;
            if (!ok)
                notify_flock_busy();
            return;
        }
        if (from == 0 || !is_host() || !drama::g_flock_relay || !game::in_creature_stage() || !game::avatar())
            return;
        g_flock_got++;
        void* p = relay_puppet(from); // BUG-1501
        if (p && !game::is_dead(p)) {
            // CC-04 + GD-52 (BUG-1808): drama::summon_for runs StartKind(8) outside Present() and reports result asynchronously.
            auto on_flock_done = [from](bool ok) {
                if (!ok && is_host() && C.sess && C.sess->connected()) {
                    net::Writer w;
                    w.u8(K_FLOCK);
                    w.u8(0);
                    C.sess->send_reliable_to(from, net::MSG_PLAYER_RULE, w);
                }
            };
            if (!drama::summon_for(p, from, on_flock_done))
                on_flock_done(false);
        }
    } else if (kind == K_ROAR) {
        uint32_t t = r.u32();
        float range = r.f32(), secs = r.f32();
        if (!r.ok())
            return;
        if ((t != kRoar && t != kSirenSong) || !std::isfinite(range) || range <= 0 || range > 100 ||
            !std::isfinite(secs) || secs <= 0 || secs > 120) {
            g_roar_bad++;
            return;
        }
        if (from == 0 && is_guest()) {
            // BUG-1860: Host -> Guest Siren Song relay with timed BT goal (2, 1) expiry on Guest proxies
            if (t != kSirenSong)
                return;
            g_roar_got++;
            uint8_t caster = r.left() >= 1 ? r.u8() : 0u;
            net::Vec3 wp{};
            bool has_pos = false;
            if (r.left() >= 12) {
                wp = {r.f32(), r.f32(), r.f32()};
                has_pos = r.ok() && net::finite3(&wp.x);
            }
            siren_on_guest(caster, range, secs, has_pos ? &wp : nullptr);
            return;
        }
        if (from == 0 || !is_host())
            return;
        g_roar_got++;
        roar_on_host(from, t, range, secs);
    } else if (kind == K_PACK_STANCE) { // BUG-1657: Guest Sneak/Sprint applied to Guest's own pack on Host
        uint8_t sprint = r.u8();
        uint8_t on = r.u8();
        if (!r.ok() || from == 0 || from >= 8 || !is_host() || !game::in_creature_stage())
            return;
        npc::set_guest_pack_stance(from, sprint != 0, on != 0);
    } else if (kind == K_FRUIT_STIM) { // BUG-1658 / CC-33: Guest thrown fruit impact stimulus (0x800) on Host NPC
        uint16_t id = r.u16();
        if (!r.ok() || from == 0 || from >= rivals::kMaxPlayers || !is_host() || !game::in_creature_stage() || !a_PostStim)
            return;
        void* c = npc::host_npc(id);
        void* sender = relay_puppet(from);
        if (!c || game::is_dead(c) || !sender || game::is_dead(sender) ||
            net::dist(game::position(sender), game::position(c)) > 80.f)
            return;
        if (creature_rivals::active()) {
            uint8_t po = npc::pack_owner_of_creature(c);
            uint8_t owner = (po < rivals::kMaxPlayers) ? po : creature_rivals::creature_family_owner(c);
            bool allow_pvp = (owner < rivals::kMaxPlayers) && creature_rivals::allow_pvp_damage(from, owner, true);
            if (rivals_target_protected(from, owner, allow_pvp))
                return;
        } else if (creature_hp::drop_partner_hit(c) || npc::pack_owner_of_creature(c) < 8) {
            return;
        }
        if (skg::readable(c, 0xB50)) {
            uint8_t* ai = *(uint8_t**)((uint8_t*)c + 0xB4C);
            if (ai && skg::readable(ai, 0x20))
                skg::thiscall<void>(a_PostStim, ai + 8, 0u, 0x800u, 5.0f, (void*)nullptr);
        }
    } else if (kind == K_PACK_CMD) { // BUG-1650 / BUG-1659: Guest pack commands relayed to Guest's pack on Host
        uint32_t lo = r.u32(), hi = r.u32();
        uint16_t target_npc = r.u16();
        uint8_t target_player = r.u8();
        if (!r.ok() || from == 0 || from >= 8 || !is_host() || !game::in_creature_stage())
            return;
        npc::relay_guest_pack_cmd(from, lo, hi, target_npc, target_player);
    }
}

void drama_out(uint8_t kind)
{
    if (!is_host())
        return;
    net::Writer w;
    w.u8(K_DRAMA);
    w.u8(kind);
    C.sess->broadcast_reliable(net::MSG_PLAYER_RULE, w);
}

bool host_sends_drama()
{
    static double at = -1e9;
    static bool yes = false;
    double now = H->time_seconds();
    if (now - at < 1.0)
        return yes;
    at = now;
    bool has = false;
    std::vector<net::FamilyRev> fam;
    yes = C.sess && C.sess->host_families(has, fam) && net::compat::host_relays_world_events(fam, has); // guest: the host's WELCOME
    return yes;
}

std::string status()
{
    char b[256];
    snprintf(b, sizeof b,
             "player_rules: stun sent_player=%u sent_npc=%u got_player=%u got_npc=%u bad=%u last=%.2f hook=%d "
             "sent_proxy=%u got_proxy=%u\n",
             g_stun_sent_player, g_stun_sent_npc, g_stun_got_player, g_stun_got_npc, g_stun_bad,
             g_stun_last, (int)(o_Stun != nullptr), g_stun_sent_proxy, g_stun_got_proxy);
    std::string out = b;
    snprintf(b, sizeof b, "player_rules: air dropped=%u passed=%u guest_dropped=%u hook=%d\n",
             g_air_dropped, g_air_passed, g_air_dropped_guest, (int)(o_AttackTarget != nullptr));
    out += b;
    snprintf(b, sizeof b, "player_rules: spit fix=%d seen=%u sent=%u got=%u stopped=%u late=%u\n", (int)g_spit_fix, g_spit_seen, g_spit_sent,
             g_spit_got, g_spit_stopped, g_spit_late);
    out += b;
    snprintf(b, sizeof b, "player_rules: allies answers=%u hook=%d\n", g_allies_answers,
             (int)(o_Friendly != nullptr));
    out += b;
    snprintf(b, sizeof b, "player_rules: roar sent=%u got=%u played=%u heard=%u bad=%u last=0x%X hook=%d\n",
             g_roar_sent, g_roar_got, g_roar_played, g_roar_hit, g_roar_bad, g_roar_last_type, (int)(o_AbilityTick != nullptr));
    out += b;
    snprintf(b, sizeof b, "player_rules: ufo fix=%d seen=%u skipped=%u\n", (int)g_ufo_fix, g_ufo_seen, g_ufo_skipped);
    out += b;
    snprintf(b, sizeof b, "player_rules: flock fix=%d sent=%u got=%u busy=%u\n", (int)drama::g_flock_relay, g_flock_sent, g_flock_got, g_flock_busy);
    out += b;
    snprintf(b, sizeof b, "player_rules: live_puppet fix=%d refused=%u\n", (int)g_live_puppet_fix, g_live_refused);
    return out + b;
}

static int c_rules(void*, int argc, const char* const* argv, SkOut* out)
{
    // tests: stun <seconds> [npc id]: the game's stun on our own avatar (or on host NPC / proxy <id>) through the hook
    if (argc > 2 && !strcmp(argv[1], "stun")) {
        void* c = argc > 3 ? (is_host() ? npc::host_npc((uint16_t)atoi(argv[3])) : npc::proxy((uint16_t)atoi(argv[3])))
                           : game::avatar();
        uintptr_t a = H->sym("SporeCoop::CreatureStun");
        if (!c || !a) {
            H->out_printf(out, "no creature\n");
            return 1;
        }
        // as the own creature's ability hit calls it (the hit's attacker is the avatar)
        void* was = g_hit_attacker;
        g_hit_attacker = game::avatar();
        skg::thiscall<void>(a, c, (float)atof(argv[2]));
        g_hit_attacker = was;
        H->out_printf(out, "stun called on %p\n", c);
        return 0;
    }
    // tests (host): charge <npc id> <player>: NPC <id> aims at player <player>'s puppet (SetTarget vt 0x84 with its
    // combatant, as the attack node's enter does) and plays its charge (ability type 0x1F, PlayAbility); the
    // charge's hit and its stun are the game's own (CreatureAbilityHit 0xC20390)
    if (argc > 3 && !strcmp(argv[1], "charge")) {
        void* n = is_host() ? npc::host_npc((uint16_t)atoi(argv[2])) : nullptr;
        void* p = C.puppet_of ? C.puppet_of((uint8_t)atoi(argv[3])) : nullptr;
        uintptr_t pa = H->sym("Simulator::cCreatureBase::PlayAbility");
        if (!n || !p || !pa) {
            H->out_printf(out, "no npc, puppet or PlayAbility\n");
            return 1;
        }
        int idx = -1, cnt = skg::vcall<int>(n, 0xB0 / 4);
        for (int i = 0; i < cnt && idx < 0; i++) {
            uint8_t* ab = skg::vcall<uint8_t*>(n, 0xB4 / 4, i);
            if (ab && skg::readable(ab, 0x10) && *(uint32_t*)(ab + 8) == 0x1F)
                idx = i;
        }
        if (idx < 0) {
            H->out_printf(out, "npc has no charge\n");
            return 1;
        }
        skg::vcall<void>(n, 0x84 / 4, (uint8_t*)p + game::kCombatOff, 1, 0);
        int r = skg::thiscall<int>(pa, n, idx, (void*)nullptr);
        H->out_printf(out, "charge ability %d played: %d\n", idx, r);
        return 0;
    }
    if (argc > 4 && !strcmp(argv[1], "use")) { // tests (BUG-0641): use <type hex> <from> <to>: me | p<player> | <npc id>
        auto who = [](const char* a) -> void* {
            if (!strcmp(a, "me"))
                return game::avatar();
            if (a[0] == 'p')
                return C.puppet_of ? C.puppet_of((uint8_t)atoi(a + 1)) : nullptr;
            uint16_t id = (uint16_t)atoi(a);
            return is_host() ? npc::host_npc(id) : npc::proxy(id);
        };
        uint32_t type = (uint32_t)strtoul(argv[2], nullptr, 16);
        void* a = who(argv[3]);
        void* t = who(argv[4]);
        uintptr_t pa = H->sym("Simulator::cCreatureBase::PlayAbility");
        if (!a || !t || !pa) {
            H->out_printf(out, "no attacker, target or PlayAbility\n");
            return 1;
        }
        int idx = -1, cnt = skg::vcall<int>(a, 0xB0 / 4);
        for (int i = 0; i < cnt && idx < 0; i++) {
            uint8_t* ab = skg::vcall<uint8_t*>(a, 0xB4 / 4, i);
            if (ab && skg::readable(ab, 0x10) && *(uint32_t*)(ab + 8) == type)
                idx = i;
        }
        if (idx < 0) {
            H->out_printf(out, "no ability of type %X\n", type);
            return 1;
        }
        skg::vcall<void>(a, 0x84 / 4, (uint8_t*)t + game::kCombatOff, 1, 0);
        int r = skg::thiscall<int>(pa, a, idx, (void*)nullptr);
        H->out_printf(out, "ability %d (type %X) played: %d\n", idx, type, r);
        return 0;
    }
    if (argc > 2 && !strcmp(argv[1], "charging")) { // tests (BUG-0641): charging me|p<player>|<npc id>: runs a charge now
        void* c = !strcmp(argv[2], "me") ? game::avatar()
                  : argv[2][0] == 'p'     ? (C.puppet_of ? C.puppet_of((uint8_t)atoi(argv[2] + 1)) : nullptr)
                  : is_host()             ? npc::host_npc((uint16_t)atoi(argv[2]))
                                          : npc::proxy((uint16_t)atoi(argv[2]));
        int cur = c && skg::readable((uint8_t*)c + kCurAbility, 4) ? *(int*)((uint8_t*)c + kCurAbility) : -2;
        uint8_t* ab = ability_of(c, cur);
        H->out_printf(out, "charging=%d current=%d type=%X\n", (int)charging(c), cur, ab ? *(uint32_t*)(ab + 8) : 0u);
        return 0;
    }
    if (argc > 4 && !strcmp(argv[1], "nests")) { // tests (BUG-0561): herds of species <inst> <type> <group>: mbBestFriends
        void* sp = game::species_by_key({(uint32_t)strtoul(argv[2], nullptr, 16), (uint32_t)strtoul(argv[3], nullptr, 16),
                                         (uint32_t)strtoul(argv[4], nullptr, 16)});
        struct Q {
            void* sp;
            std::string out;
        } q{sp, ""};
        if (sp)
            game::for_each_object(
                [](void* o, uint32_t noun, void* u) {
                    auto* q = (Q*)u;
                    if (noun == game::kHerdNoun && skg::readable(o, 0x194) && game::herd_species(o) == q->sp) {
                        char b[96];
                        snprintf(b, sizeof b, "herd %p nest=%p best_friends=%d\n", o, game::herd_nest(o),
                                 (int)skg::field<uint8_t>(o, 0x191));
                        q->out += b;
                    }
                    return true;
                },
                &q);
        H->out_printf(out, "%s", q.out.empty() ? "no herds\n" : q.out.c_str());
        return 0;
    }
    // tests (BUG-0496): what the avatar's nest heal (0xC084B0 avatar branch -> +0xFB8, applied by vt 0x88 0xC02E10) reads
    if (argc > 1 && !strcmp(argv[1], "heal")) {
        uint8_t* av = (uint8_t*)game::avatar();
        if (!av || !skg::readable(av, 0x1000)) {
            H->out_printf(out, "no avatar\n");
            return 1;
        }
        uint8_t* ai = *(uint8_t**)(av + 0xB4C);
        uint32_t node = ai && skg::readable(ai, 0x1DC) ? *(uint32_t*)(ai + 0x1D8) : 0;
        // the behaviour tree's events (a list: node +0 next, +0x10 type, +0x24 ended, +0x8.. data): "Fight" 0x60995FC
        int fights = 0, mine = 0;
        uint32_t target = *(uint32_t*)(av + 0xE7C), comb = *(uint32_t*)(av + 0x5A8);
        uintptr_t lp = H->sym("SporeCoop::BT_EventList_ptr");
        uint8_t* list = lp && skg::readable((void*)lp, 4) ? *(uint8_t**)lp : nullptr;
        std::string fx;
        if (list && skg::readable(list, 4))
            for (uint8_t* n = *(uint8_t**)list; n && n != list && skg::readable(n, 0x28) && fights < 64; n = *(uint8_t**)n)
                if (*(uint32_t*)(n + 0x10) == 0x60995FC && !n[0x24]) {
                    fights++;
                    uint32_t d0 = *(uint32_t*)(n + 8);
                    mine += d0 == target || d0 == comb;
                    char b[48];
                    snprintf(b, sizeof b, " %08X", d0);
                    fx += b;
                }
        H->out_printf(out, "heal flag=%d hp=%.1f food=%.2f cine=%d node=%08X target=%08X comb=%08X fights=%d mine=%d data=%s\n",
                      (int)av[0xFB8], *(float*)(av + 0x5E0), *(float*)(av + 0xBBC), (int)game::cinematic_playing(), node,
                      target, comb, fights, mine, fx.c_str());
        return 0;
    }
    if (argc > 2 && !strcmp(argv[1], "meat")) { // tests (BUG-0557): NPC / proxy <id>: the body's meat (+0xB84) and dead flag
        uint8_t* c = (uint8_t*)(is_host() ? npc::host_npc((uint16_t)atoi(argv[2])) : npc::proxy((uint16_t)atoi(argv[2])));
        if (!c || !skg::readable(c, 0xBC0)) {
            H->out_printf(out, "no creature\n");
            return 1;
        }
        H->out_printf(out, "creature %p meat=%.2f dead=%d hp=%.2f\n", c, *(float*)(c + 0xB84), (int)c[0xB5E],
                      *(float*)(c + 0x5E0));
        return 0;
    }
    // tests (BUG-0557): cursor <id>: the Creature stage's cursor kind over NPC / proxy <id> (0xD30830: 8 eat, 7 attack,
    // 0xD socialize, 0x1C walk ...); click <id>: the player's click on it (0xD32FD0, the game's own action for the kind)
    if (argc > 2 && (!strcmp(argv[1], "cursor") || !strcmp(argv[1], "click"))) {
        void* c = is_host() ? npc::host_npc((uint16_t)atoi(argv[2])) : npc::proxy((uint16_t)atoi(argv[2]));
        uintptr_t a_cur = H->sym("SporeCoop::CreatureCursorKind"), a_click = H->sym("SporeCoop::CreatureClickObject"),
                  a_strat = H->sym("App::cCreatureModeStrategy::Get");
        if (!c || !a_cur || !a_click || !a_strat) {
            H->out_printf(out, "no creature / symbol\n");
            return 1;
        }
        int kind = skg::cdecl_call<int>(a_cur, c);
        if (!strcmp(argv[1], "click") && kind > 4 && kind != 0x1C) { // (0x1C reads ECX: see clickobj)
            void* st = skg::cdecl_call<void*>(a_strat);
            if (st)
                skg::thiscall<void>(a_click, st, c);
        }
        uint8_t* b = (uint8_t*)c;
        uint8_t* av = (uint8_t*)game::avatar();
        uint8_t* ai = av ? *(uint8_t**)(av + 0xB4C) : nullptr;
        net::Vec3 ap = av ? game::position(av) : net::Vec3{};
        // the eat node (start 0xD70E40, tick 0xD70FD0) needs the avatar's target (+0xE7C) to be the body, the body
        // dead (+0xB5E), +0x135 set and meat (+0xB84) above 0; +0xB50 is the creature eating it
        H->out_printf(out, "cursor kind=%d meat=%.2f dead=%d b135=%d eater=%p av=%p av_food=%.2f av_node=%08X av_target=%08X "
                           "av_pos=(%.1f %.1f %.1f) body_pos=(%.1f %.1f %.1f)\n",
                      kind, *(float*)(b + 0xB84), (int)b[0xB5E], (int)b[0x135], *(void**)(b + 0xB50), av,
                      av ? *(float*)(av + 0xBBC) : -1.f, ai && skg::readable(ai, 0x1DC) ? *(uint32_t*)(ai + 0x1D8) : 0,
                      av ? *(uint32_t*)(av + 0xE7C) : 0, ap.x, ap.y, ap.z, game::position(c).x, game::position(c).y,
                      game::position(c).z);
        uint8_t* sp = av ? *(uint8_t**)(av + 0xB20) : nullptr; // the avatar's species: +0x608 "eats meat" (0xC0B8E0)
        if (sp && skg::readable(sp, 0x618))
            H->out_printf(out, "avatar species %p +600: %d %d %d %d %d %d\n", sp, *(int*)(sp + 0x600), *(int*)(sp + 0x604),
                          *(int*)(sp + 0x608), *(int*)(sp + 0x60C), *(int*)(sp + 0x610), *(int*)(sp + 0x614));
        return 0;
    }
    // tests (BUG-0557): diet <n>: the own avatar's species +0x608, read by 0xC0B8E0 (named IsHervibore in the March 2017
    // symbols; the eat node 0xD70FD0 bites meat only when it is not 0): the creature fixture's species have 0
    if (argc > 2 && !strcmp(argv[1], "diet")) {
        uint8_t* av = (uint8_t*)game::avatar();
        uint8_t* sp = av ? *(uint8_t**)(av + 0xB20) : nullptr;
        if (!sp || !skg::readable(sp, 0x60C)) {
            H->out_printf(out, "no avatar species\n");
            return 1;
        }
        int old = *(int*)(sp + 0x608);
        *(int*)(sp + 0x608) = atoi(argv[2]);
        H->out_printf(out, "species %p +0x608 %d -> %d\n", sp, old, *(int*)(sp + 0x608));
        return 0;
    }
    if (argc > 1 && !strcmp(argv[1], "carry")) { // tests (BUG-0458): hold slots of the own creature and the puppets
        H->out_printf(out, "%s", carry_dump().c_str());
        return 0;
    }
    // tests (BUG-0458): clickobj <hex noun> [m]: the player's click (0xD32FD0) on the object of that noun nearest to the
    // own creature (within m, default 30); the cursor kind first (0x19 pick up a rock, 0x16 / 0xD throw ...)
    // tests (BUG-0458): hold <hex noun> [m] / drop: the own creature holds the nearest such object in hold slot 0 (the
    // game's Creature_HoldObject, as the carry node 0xD84120 calls it, through the relay's hook) / lets go of it
    if (argc > 2 && !strcmp(argv[1], "hold")) {
        void* av = game::avatar();
        void* o = av ? game::find_object((uint32_t)strtoul(argv[2], nullptr, 16), game::position(av),
                                         argc > 3 ? (float)atof(argv[3]) : 10.f)
                     : nullptr;
        void* sp = o ? game::cast(o, 0x1186577) : nullptr;
        uint8_t* a = (uint8_t*)av;
        int slots = a ? (int)((*(uint8_t**)(a + 0xE44) - *(uint8_t**)(a + 0xE40)) / 0x24) : -1;
        if (!sp || !o_Hold) {
            H->out_printf(out, "no object / hook (slots=%d)\n", slots);
            return 1;
        }
        bool r = h_Hold(av, sp, 0, true);
        H->out_printf(out, "hold=%d slots=%d socket0=%d\n", (int)r, slots,
                      slots > 0 ? **(int**)(a + 0xE40) : -2);
        return 0;
    }
    if (argc > 1 && !strcmp(argv[1], "drop")) {
        uint8_t* a = (uint8_t*)game::avatar();
        void* sp = a && *(uint8_t**)(a + 0xE44) > *(uint8_t**)(a + 0xE40) ? *(void**)(*(uint8_t**)(a + 0xE40) + 0x20) : nullptr;
        if (!sp || !o_Release) {
            H->out_printf(out, "nothing held\n");
            return 1;
        }
        H->out_printf(out, "release=%d\n", (int)h_Release(a, sp, 0, 0));
        return 0;
    }
    if (argc > 2 && !strcmp(argv[1], "findobj")) { // tests (BUG-0458): findobj <hex noun> [m]: the nearest such object
        void* av = game::avatar();
        void* o = av ? game::find_object((uint32_t)strtoul(argv[2], nullptr, 16), game::position(av),
                                         argc > 3 ? (float)atof(argv[3]) : 30.f)
                     : nullptr;
        net::Vec3 p{};
        if (!o || !game::object_position(o, p)) {
            H->out_printf(out, "no object\n");
            return 1;
        }
        H->out_printf(out, "obj=%p pos=(%.2f %.2f %.2f)\n", o, p.x, p.y, p.z);
        return 0;
    }
    if (argc > 2 && !strcmp(argv[1], "clickobj")) {
        void* av = game::avatar();
        uintptr_t a_cur = H->sym("SporeCoop::CreatureCursorKind"), a_click = H->sym("SporeCoop::CreatureClickObject"),
                  a_strat = H->sym("App::cCreatureModeStrategy::Get");
        void* o = av ? game::find_object((uint32_t)strtoul(argv[2], nullptr, 16), game::position(av),
                                         argc > 3 ? (float)atof(argv[3]) : 30.f)
                     : nullptr;
        if (!o || !a_cur || !a_click || !a_strat) {
            H->out_printf(out, "no object / symbol\n");
            return 1;
        }
        net::Vec3 p{};
        game::object_position(o, p);
        int kind = skg::cdecl_call<int>(a_cur, o);
        // only the kinds whose action does not read ECX (0x1C, the walk, reads the input handler's object: called with
        // the strategy it faulted, lab 20261105-234209)
        if (kind > 4 && kind != 0x1C)
            if (void* st = skg::cdecl_call<void*>(a_strat))
                skg::thiscall<void>(a_click, st, o);
        H->out_printf(out, "clicked obj=%p kind=%d pos=(%.1f %.1f %.1f)\n", o, kind, p.x, p.y, p.z);
        return 0;
    }
    if (argc > 1 && !strcmp(argv[1], "ufo")) { // tests (BUG-0558): the UFOs of this game, the puppets, the pick's answers
        H->out_printf(out, "%s", ufo_dump().c_str());
        return 0;
    }
    // tests (BUG-0501): roar <hex ability type>: our avatar uses that ability as the behaviour tree's action node does
    // (its first tick 0xD8E840 through the hook: the game's animation and the walk over the creatures in range)
    if (argc > 2 && !strcmp(argv[1], "roar")) {
        void* av = game::avatar();
        uintptr_t a = H->sym("SporeCoop::BT_SpecialAbilityTick");
        int idx = ability_index(av, strtoul(argv[2], nullptr, 16));
        if (!av || !a || idx < 0) {
            H->out_printf(out, "no avatar, tick or ability\n");
            return 1;
        }
        uint32_t st[16] = {(uint32_t)idx, 0, 0};
        int r = ((AbilityTick_t)a)(av, 0, 0, 0, 0, st);
        H->out_printf(out, "ability %d ticked: %d phase=%u\n", idx, r, st[1]);
        return 0;
    }
    if (argc > 2 && !strcmp(argv[1], "friendly")) { // tests: the game's vt 0xD4 of NPC / proxy <id> here
        void* c = is_host() ? npc::host_npc((uint16_t)atoi(argv[2])) : npc::proxy((uint16_t)atoi(argv[2]));
        if (!c) {
            H->out_printf(out, "no creature\n");
            return 1;
        }
        uintptr_t gfx = H->sym("Simulator::cCreatureBase::GetEffectFromPools");
        void* hearts = gfx ? skg::thiscall<void*>(gfx, c, 0x6A17B05Au) : nullptr; // the summoned flock's hearts
        H->out_printf(out, "friendly=%d pack=%d hearts=%d\n", (int)skg::vcall<bool>(c, 0xD4 / 4), (int)game::pack_member(c),
                      (int)(hearts != nullptr));
        return 0;
    }
    H->out_printf(out, "%s", status().c_str());
    return 0;
}

void init(const SkHost* host, SkMod* mod, Ctx ctx)
{
    H = host;
    M = mod;
    C = std::move(ctx);
    if (uintptr_t a = H->sym("SporeCoop::CreatureFriendly"))
        H->hook_create(M, (void*)a, (void*)h_Friendly, (void**)&o_Friendly);
    if (uintptr_t a = H->sym("SporeCoop::CreatureAttackTarget"))
        H->hook_create(M, (void*)a, (void*)h_AttackTarget, (void**)&o_AttackTarget);
    if (uintptr_t a = H->sym("SporeCoop::CreatureStun"))
        H->hook_create(M, (void*)a, (void*)h_Stun, (void**)&o_Stun);
    a_PostStim = H->sym("SporeCoop::BT_PostStimulus");
    a_GoalStart = H->sym("SporeCoop::BT_GoalSlotStart");
    a_StimClear = H->sym("SporeCoop::BT_ClearStimulus");
    a_GoalFind = H->sym("SporeCoop::BT_GoalSlotFind");
    a_GoalEnd = H->sym("SporeCoop::BT_GoalSlotEnd");
    a_IsEpic = H->sym("SporeCoop::cCreatureAnimal_IsEpic");
    a_SirenClearAggro = H->sym("SporeCoop::SirenSong_ClearAggro"); // BUG-1650
    a_SpawnEventUFO = H->sym("SporeCoop::UFOAbductionEvent_SpawnUFO");
    savestrip::add_filter(ufo_save_filter); // BUG-0817
    if (uintptr_t a = H->sym("SporeCoop::Ability_Use")) // BUG-1657, BUG-1685
        H->hook_create(M, (void*)a, (void*)h_AbilityUse, (void**)&o_AbilityUse);
    if (uintptr_t a = H->sym("SporeCoop::CreatureStage_CreatureObjContact")) // BUG-1658
        H->hook_create(M, (void*)a, (void*)h_ObjContact, (void**)&o_ObjContact);
    if (uintptr_t a = H->sym("SporeCoop::Creature_HoldObject"))
        H->hook_create(M, (void*)a, (void*)h_Hold, (void**)&o_Hold);
    if (uintptr_t a = H->sym("SporeCoop::Creature_ReleaseObject"))
        H->hook_create(M, (void*)a, (void*)h_Release, (void**)&o_Release);
    static const uint8_t kSigReleaseSlot[] = {0x53, 0x55, 0x56, 0x8B, 0xF1, 0x8B, 0x8E, 0x44, 0x0E, 0x00, 0x00, 0x2B};
    if (uintptr_t rs = resolve_ep1_bytes(0x00C15D30u, kSigReleaseSlot, sizeof kSigReleaseSlot))
        H->hook_create(M, (void*)rs, (void*)h_ReleaseSlot, (void**)&o_ReleaseSlot);
    p2_ufo_pick_ret = H->sym("SporeCoop::UFOPick_IsEpicReturn");
    if (p2_ufo_pick_ret && a_IsEpic)
        H->hook_create(M, (void*)a_IsEpic, (void*)p2_h_IsEpic, (void**)&p2_o_IsEpic);
    if (uintptr_t a = H->sym("SporeCoop::UFO_TickBehavior"))
        H->hook_create(M, (void*)a, (void*)h_UfoTick, (void**)&o_UfoTick);
    if (uintptr_t a = H->sym("SporeCoop::BT_SpecialAbilityTick"))
        H->hook_create(M, (void*)a, (void*)h_AbilityTick, (void**)&o_AbilityTick);
    H->command_add(M, "coop.rules", "coop.rules [stun <s> [npc id]] - the game's player rules carried between the games (P1, BUG-0554)",
                   c_rules, nullptr, SK_CMD_MAIN_THREAD);
}

} // namespace player_rules
