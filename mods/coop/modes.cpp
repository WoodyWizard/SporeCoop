#include "modes.h"
#include "driver.h"
#include "mouse.h"

#include <windows.h>

#include <cmath>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

#include "adventure_logic.h"
#include "call_guard.h"
#include "cell_logic.h"
#include "cellsync.h"
#include "creations.h"
#include "creature_hp.h"
#include "game.h"
#include "gamefixes.h"
#include "lifecycle.h"
#include "sporekit.h"
#include "sporekit_game.hpp"
#include "fixes.h"
#include "world_name.h"
#include "net/interp.h"
#include "modsdk_hooks.h"

extern const SkHost* g_host_for_modes;
extern SkMod* g_mod_for_modes;

namespace modes {

static int g_cell_destroy_depth = 0;
CALL_GUARD_DEPTH("modes.cell_destroy_depth", g_cell_destroy_depth);
bool cell_in_our_destroy() { return g_cell_destroy_depth > 0; }

void* (*g_species_for_player)(uint8_t player);
bool (*g_model_for_player)(uint8_t player, int kind, uint32_t key[3]);

// ---------------------------------------------------------------- creature / captain
static void* creature_local() { return game::avatar(); }

// BUG-0376: the partner's jumps (its creature off the ground) were mostly not shown: its game sent no airborne
// state (PF_JUMPING was never set), creature.puppet_ground put a target up to kOverGround over this game's ground
// into it and the game put a grounded puppet (+0x137 = 1) placed higher back onto its terrain in the same frame
// (21-22 of 24 hops stayed on the ground). Now the partner's game sends PF_JUMPING while its
// creature is off the terrain (+0x137 = 0, more than kAirOver over GetHeightAt; on a rock too, where nothing
// changes: a creature on a rock is not grounded either) and the puppet of such a state is placed at the target
// (not onto the ground) and marked not grounded, so the game lets it fall as the partner's own creature does.
constexpr float kAirOver = drive::kAirOver; // m over GetHeightAt: a grounded creature walks 0-3 cm over it
constexpr float kAirGap = 0.3f;   // m: variant 3, farther from the target in the air it is placed there
// BUG-0532: in the middle of a fall the game put the puppet onto its terrain for 1-3 frames whenever it started
// another animation on it (fall -> idle 02481DE5, the walk start 04866D8E; lab 20261104-042712): the puppet is held
// where the partner is through the game's animation starts and updates (game::air_hold). Off: 0.7.5.
static bool g_puppet_air_anim_fix = true;
COOP_FIX("creature.puppet_air_anim", "BUG-0532", g_puppet_air_anim_fix, "creature: the partner's creature in the air does not drop to the ground for a frame when it starts another animation");
int g_puppet_air_variant = 0;     // tests (coop.track air <v>): 1 placed without the not-grounded mark, 2 teleported,
                                  // 3 walked on in the air, 4 its own fall speed kept

static bool own_airborne(void* av)
{
    return game::in_creature_or_scenario() && !game::grounded(av) && !game::is_dead(av) &&
           drive::over_ground(game::position(av)) > kAirOver;
}

static void creature_fill(void* av, net::PlayerState& st)
{
    st.flags |= net::PF_IN_WORLD;
    st.pos = game::position(av);
    st.rot = game::orientation(av);
    st.vel = game::velocity(av);
    float sp = drive::speed(st.vel);
    if (sp > 0.3f)
        st.flags |= net::PF_MOVING;
    // BUG-1657: report actual Sprint state (+0xFA4 bit 0x20, set by Creature_SetSprint 0xC1AE70) in PF_RUNNING
    // so partner puppets drive the exact sprint dust/trail VFX (0xE55DC391) without false triggers on fast walkers.
    if (skg::readable(av, 0xFA8) && (skg::field<uint32_t>(av, 0xFA4) & 0x20u))
        st.flags |= net::PF_RUNNING;
    if (game::is_dead(av))
        st.flags |= net::PF_DEAD;
    if (game::sneaking(av))
        st.flags |= net::PF_SNEAKING;
    if (own_airborne(av)) {
        st.flags |= net::PF_JUMPING; // BUG-0376
        st.agl = drive::over_ground(st.pos); // BUG-0425: its height over this game's terrain
    }
    st.health = game::health(av);
    st.max_health = game::max_health(av);
    st.species = game::species_instance(av);
    if (game::in_creature_stage() || game::mode_id() == kScenario)
        st.body = game::scale(av); // BUG-0733; BUG-1254: the captain's size in an adventure
}

// BUG-0507 / BUG-1831: the adapter checks the creature list. The Remote keeps the
// serial captured at spawn, so a later occupant of the same address never inherits it.
uint32_t g_puppets_gone_alive = 0; // tests: creature puppets found freed by the game (coop.status)

static void* creature_spawn(const net::PlayerState& s, void* av)
{
    void* own = g_species_for_player ? g_species_for_player(s.id) : nullptr;
    void* prof = own ? own : (av ? game::species_profile(av) : nullptr);
    if (!prof)
        return nullptr;
    // one herd per species, reused (also one a save brought back): a new herd per spawn stayed in
    // the world after the puppet was gone. Always place even fallback puppets in a dedicated puppet
    // herd (never game::avatar_herd()) so savestrip always strips them cleanly.
    void* herd = game::own_herd_for(prof);
    if (herd == game::avatar_herd())
        herd = nullptr;
    if (herd) {
        game::herd_home(herd, s.pos); // (a reused herd's home may be anywhere)
        game::herd_quiet(herd);
    } else
        herd = game::create_herd(s.pos, prof);
    if (!herd)
        return nullptr; // Never fall back to avatar_herd(); spawn will retry next tick.
    void* p = game::spawn_creature(s.pos, prof, herd);
    if (!p)
        return nullptr;
    game::puppet_register(p);
    game::teleport(p, s.pos, s.rot);
    game::set_scale(p, game::scale(p) * 1.15f);
    return p;
}

// BUG-0360: while the partner walked, its puppet was given a MoveTo again every 0.1 s (which restarts the
// game's walk: the puppet stood or crept) and pulled towards the path with SetPosition (which the
// locomotion ignores), so it moved in steps, trailed 1-4 m and the 4 m snap teleported it ("the
// partner teleports, sometimes it walks"). Now, while the partner moves:
// * the game walks the puppet: the partner's speed (SetDesiredSpeed) and a MoveTo 12 m ahead on its
//   path, given again only when that direction turns (or every 1.5 s): its walk gait and walk
//   animation run as on the partner's screen;
// * game::place puts it on the interpolated path every frame with the partner's facing: a teleport
//   (the locomotion keeps its own position, SetPosition alone is undone) without the teleport mark
//   +0xB5D, which restarts the animation's gait (teleported every frame with it, as BUG-0281
//   does, the creature slides without a walk gait). An error left from standing is closed at
//   kCatchUp faster than the partner, not in one frame.
// Standing, the driving (drive::step) works as before.
// BUG-0366 / BUG-0367: the puppet was placed at the partner's own position, taken from the partner's
// game, every frame (0.7.3.3, BUG-0360). Walking downhill a creature placed exactly on the
// ground is a few cm over it after the game's next step (its walk goes along, not down): the game
// takes it as falling (+0x137 = 0) and plays the fall animation 0x0692E6A9 for 1-5 frames, again and
// again ("constantly jumping"; 4-7 times in 40 s on a slope, the partner's own creature never). A
// target under this game's ground (an extrapolated state, a ground that differs) was put there.
// creature.puppet_ground: a target from kUnderGround under to kOverGround over this game's ground
// (cPlanetModel::GetHeightAt) is put kSink into it (drive::on_own_ground, driver.h: shared with the
// other drivings as WalkPlace::ground); the game sets a grounded creature on its ground (0-3 cm up) and
// it stays grounded. A partner higher up (a jump, a rock) is placed where it is.
static bool g_puppet_ground_fix = true;
COOP_FIX("creature.puppet_ground", "BUG-0366", g_puppet_ground_fix, "creature: the partner's creature is put on this game's ground (no fall animation walking downhill, never under the ground)");
// BUG-0513: a guest whose game stalled (minimized, alt-tabbed, paused while it received a world) reported its own
// creature 3-7 m under its ground (its own trace: agl=-6.53, busy=paused), and the host drew the puppet there:
// on_own_ground leaves a target more than kUnderGround under the ground where it is ("the guest is bugged into the
// ground"). Now a target 3-15 m under this game's ground (the terrain only: a creature is never
// there legitimately) is put onto it as the proxies are (drive::out_of_ground).

// BUG-0394: the partner's creature can move without a speed of its own: an animation that carries it
// (B4212A07 after a click, 3-4.6 m/s for a second with the game's velocity 0 and speed state 0 on the
// partner's screen). Its states then say "standing", the puppet stood (drive::step) while its path went
// on, fell 2.9 m behind and was put in place (puppet_walk at 30 fps: 18 % standing windows). Now
// the puppet walks with the speed of its path (drive::path_velocity) when the state reports none.

// BUG-0463: a player's sneak (the sneak ability: the creature +0xBB1, the noise radius +0xB80 = 0, the model
// eased to alpha 0.2 by the creature's update) ran only on the sneaking player's game. The partner's puppet
// walked upright and opaque, and on the host the NPCs whose AI looks at the puppet (npc.cpp ai_target: the
// puppet as the avatar of NPCTickAI) heard it at the full noise radius. Now the puppet is
// put into the same state with the game's own setter (CreatureSetSneaking 0xC1B030, force: no ability
// check) whenever the partner's PF_SNEAKING differs from it; the puppet's energy is kept so the game's
// update does not end the sneak (it does at 0 energy).

static void puppet_sneak(void* p, const net::PlayerState& s)
{
    if (!game::in_creature_or_scenario())
        return;
    bool want = (s.flags & net::PF_SNEAKING) && !(s.flags & net::PF_DEAD);
    if (want && skg::readable(p, 0xE5C) && skg::field<float>(p, 0xE58) < 1.f)
        skg::field<float>(p, 0xE58) = 1.f; // (the update ends a sneak at 0 energy, +0xE58)
    if (game::sneaking(p) != want)
        game::set_sneaking(p, want);
}

// BUG-1657: cCreatureBase::Update (0xC21530) only starts/stops sprint VFX (0xE55DC391, key 0x35052B7, pool 1)
// when IsAvatar() is true, so partner puppets never showed sprint dust/sound. Drive it directly from PF_RUNNING.
static void puppet_sprint(void* p, const net::PlayerState& s)
{
    if (!game::in_creature_or_scenario())
        return;
    constexpr uint32_t kSprintEffect = 0xE55DC391u;
    constexpr uint32_t kSprintKey = 0x035052B7u;
    bool want = (s.flags & net::PF_RUNNING) && !(s.flags & net::PF_DEAD);
    void* fx = game::effect_from_pools(p, kSprintKey);
    bool have = fx && game::effect_active(fx);
    if (want && !have)
        game::start_effect(p, {kSprintEffect, kSprintKey, 1, false});
    else if (!want && fx)
        game::stop_effect(p, kSprintKey);
}

// BUG-0499: the partner's own game puts its creature somewhere else at once: the hatchling steps out of
// its egg (5-11 m in one frame, ~10 s after the respawn), the respawn at the nest (100+ m). The states
// were blended across that step (the target slid the whole way in 0.1 s), the puppet walked or was
// nudged after it and stood 6-23 m off for up to a second (play_creature `never more than 6 m apart`,
// one sample, puppet speed 0). Now the buffer does not blend across such a step
// (net::SnapshotBuffer::jump_speed, the death flag) and a target that jumps more than kJumpM in one
// frame puts the puppet there (a teleport), as the partner's own game did.
constexpr float kJumpM = 3.f;          // m in one frame: no creature walks that fast (180 m/s at 60 fps)
constexpr float kJumpSpeed = 40.f;     // m/s between two states: a jump (sprints and charges stay under ~15)
float puppet_jump_speed() { return kJumpSpeed; }

// BUG-0435: creature.puppet_ground put a target 0-kOverGround over GetHeightAt kSink into it, but GetHeightAt is the plain
// terrain: on the lower part of a nest mound (a grounded partner 0.4 m over it) the puppet was put under the mound's
// surface and stayed there (drawn 0.44 m in the ground; the game does not lift a creature put that far under), and a
// partner crossing 0.5 m made it step 0.4-0.5 m. Now a grounded partner (no PF_JUMPING) more
// than kMoundMin over GetHeightAt is put kSink under its own height instead (on the mound, as on the terrain: the game
// sets a creature 5 cm in its ground onto it). Lower down (the plain terrain, 0-3 cm) as before.
constexpr float kMoundMin = 0.1f; // m over GetHeightAt

// BUG-0408: when the partner stopped, walk_end gave the puppet a MoveTo to where the partner stands and drive::step
// took over without placing it: the game's walk slowed down over ~0.4 s and slid 0.4-0.9 m past the stop (both games'
// own positions, coop.bodyrec: 2 of 14 stops of puppet_stops, lab 20261106-053105; on a slope it rose 0.1 m over the
// ground and played the fall animation). Now the puppet is placed where the partner stands for
// kStopHold s after a walk (while it is within kStopNear of it and the partner stands), as it was placed on the path
// while it walked. (Tried on 2026-11-04 and dropped then: no test failed without it.)
constexpr double kStopHold = 0.5; // s
constexpr float kStopNear = 1.5f; // m
constexpr float kStopSpeed = 4.f;  // m/s: the hold's own approach

// BUG-0683 / BUG-0504 for the partners' creatures: after the evolution editor all players come back on one point of the
// nest; while the brain upgrade caption plays (busy=cinematic,input_lock) the game separates the creatures stacked there
// sideways and pressed a standing puppet 0.55-0.74 m under its terrain (the monitor's ground rule in campaign_tribe,
// rel/0.7.5 and rel/0.7.10). The partner stands, so the drive placed nothing and the puppet stayed in the ground until
// the caption ended. BUG-0592 covers the own creature only. With creature.puppet_unground a puppet whose
// partner stands (under 0.3 m/s, on its ground), that has been more than kPupUnder under this game's terrain
// (GetHeightAt) for kPupUnderFor s, is put onto it where it stands (or at its target's height on a mound next to it).
// `coop.fix creature.puppet_unground off`: 0.7.10.
static bool g_puppet_unground_fix = true;
COOP_FIX("creature.puppet_unground", "BUG-0683", g_puppet_unground_fix,
         "creature: a partner's standing creature pushed into the ground (the nest after the evolution) is put back onto it");
constexpr float kPupUnder = 0.25f;     // m under GetHeightAt
constexpr double kPupUnderFor = 0.5;   // s
uint32_t g_puppets_ungrounded = 0;     // tests (coop.puppet agl)

static void puppet_unground(void* p, const net::PlayerState& s_in, const net::Vec3& target, bool air, drive::State& ds,
                            double now)
{
    if (!game::in_creature_or_scenario() || air || (s_in.flags & net::PF_DEAD) || drive::speed(s_in.vel) >= 0.3f) {
        ds.under_since = -1;
        return;
    }
    const net::Vec3 q = game::position(p);
    const float r = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z), g = r > 1.f ? game::ground_radius(q) : 0.f;
    if (!(g > 0 && r - g < -kPupUnder && r - g > -drive::kOutMax)) {
        ds.under_since = -1;
        return;
    }
    if (ds.under_since < 0)
        ds.under_since = now;
    if (now - ds.under_since < kPupUnderFor)
        return;
    static uint32_t said = 0;
    if (said++ < 5 && g_host_for_modes)
        g_host_for_modes->log(g_mod_for_modes, SK_INFO, "creature: a partner's standing puppet stood %.2f m under this game's ground "
                              "for %.1f s (%.1f m from its target)%s", g - r, now - ds.under_since, net::dist(q, target),
                              g_puppet_unground_fix ? ": put onto it (creature.puppet_unground)" : "");
    ds.under_since = -1;
    if (!g_puppet_unground_fix)
        return;
    float want = g;
    const float tr = std::sqrt(target.x * target.x + target.y * target.y + target.z * target.z);
    if (net::dist(q, target) < 2.f && tr > want && tr - g < drive::kOverGround) // (a mound: as high as its partner stands)
        want = tr;
    const float k = want / r;
    game::place(p, {q.x * k, q.y * k, q.z * k}, game::orientation(p));
    ds.ungrounded++;
    g_puppets_ungrounded++;
}

// BUG-0733 (class BUG-0418): the partner's puppet got its size once, at its spawn (its own game's pick x 1.15), and
// kept it: the partner's creature grows with each brain upgrade in its own game (creature vt 0x80: x 1.0 .. 1.5 by
// level, docs/re/creature.md#creature-player-species-callers), on the other screen it stayed the size it had. Now the
// puppet follows the size the partner's own game gives its creature (PlayerState body), with the spawn's 1.15 kept.
// BUG-0733: keep a partner's creature puppet sized to its body scale as it grows.
constexpr float kPuppetBodyK = 1.15f; // (the spawn's factor since 0.6, 7834f08d)
static void puppet_body(void* p, const net::PlayerState& s)
{
    if (!(s.body > 0.05f && s.body < 50.f) || !game::in_creature_stage())
        return;
    float want = s.body * kPuppetBodyK, have = game::scale(p);
    if (have > 0 && std::fabs(have - want) <= 0.01f * want)
        return;
    game::set_scale(p, want);
}

static void creature_drive(void* p, const net::PlayerState& s_in, drive::State& ds, double now)
{
    puppet_sneak(p, s_in);
    puppet_sprint(p, s_in);
    puppet_body(p, s_in);
    ds.drawn = game::position(p);
    net::PlayerState s = s_in;
    // BUG-0376: the partner is off the ground: never onto this game's ground
    const bool air = game::in_creature_or_scenario() && (s.flags & net::PF_JUMPING) && !(s.flags & net::PF_DEAD);
    if (g_puppet_ground_fix && game::in_creature_or_scenario() && !air) {
        const float over = drive::over_ground(s.pos);
        if (over > kMoundMin && over <= drive::kOverGround) {
            // BUG-0435: a grounded partner this high stands on raised ground (a nest mound): kSink under its own height
            float r = std::sqrt(s.pos.x * s.pos.x + s.pos.y * s.pos.y + s.pos.z * s.pos.z), k = (r - drive::kSink) / r;
            s.pos = {s.pos.x * k, s.pos.y * k, s.pos.z * k};
        } else
            s.pos = drive::on_own_ground(s.pos);
        game::mound_hold(p, s.pos); // BUG-0434
    }
    if (game::in_creature_or_scenario())
        s.pos = drive::out_of_ground(s.pos, true); // BUG-0513: 3-15 m under this game's ground
    puppet_unground(p, s_in, s.pos, air, ds, now); // BUG-0683
    const bool jumped = ds.jump_have && net::dist(s.pos, ds.jump_from) > kJumpM;
    ds.jump_from = s.pos;
    ds.jump_have = true;
    if (jumped && net::dist(game::position(p), s.pos) > kJumpM) {
        game::air_hold(p, false);
        drive::walk_end(p, s.pos, ds, now);
        game::teleport(p, s.pos, s.rot);
        ds.teleports++;
        ds.jumps++;
        ds.path = drive::PathTrack{}; // (no path velocity across the jump)
        ds.track = drive::Track{};
        ds.last_step = now;
        ds.last_cmd = now;
        return;
    }
    drive::path_update(ds, s.pos, now);
    // BUG-0408: the partner stopped (its own speed fell to 0.3 m/s or less after a walk): held where it stops for
    // kStopHold s, not walked on with the path's velocity (that walk's goal ahead slid it 0.3-0.9 m past the stop)
    const float own_sp = drive::speed(s.vel);
    if (ds.kinematic && own_sp <= 0.3f && ds.tgt_sp > 0.3f)
        ds.stop_until = now + kStopHold;
    ds.tgt_sp = own_sp;
    const bool holding = now < ds.stop_until && own_sp <= 0.3f;
    if (drive::speed(s.vel) <= 0.3f && !holding)
        s.vel = drive::path_velocity(ds);
    float sp = drive::speed(s.vel);
    bool walk = game::in_creature_or_scenario() && sp > 0.3f && net::dist(game::position(p), s.pos) < 8.f;
    if (air) {
        // BUG-0376: in the air the puppet is where the partner is (walked on: its walk goes on after the landing),
        // not grounded, so the game's update lets it fall instead of putting it onto its terrain
        // Not walked in the air: walked (walk_place) it was put onto its terrain in 15-20 frames of a 0.4 s fall
        // (lab, coop.track air 3 = this, 0 the walk)
        // BUG-0425 (drive.sender_agl): at the partner's height over its terrain, over this game's terrain
        if (drive::g_sender_agl_fix)
            s.pos = drive::at_sender_agl(s.pos, s.agl);
        if (walk && g_puppet_air_variant == 3) {
            drive::walk_place(p, s.pos, s.rot, s.vel, ds, now);
            if (net::dist(game::position(p), s.pos) > kAirGap) // (a jump's start: the walk's catch-up is too slow)
                game::place(p, s.pos, s.rot);
        } else {
            drive::walk_end(p, s.pos, ds, now); // (it walks again after the landing)
            if (g_puppet_air_variant == 2)
                game::teleport(p, s.pos, s.rot);
            else
                game::place(p, s.pos, s.rot);
            ds.last_step = now;
            ds.track = drive::Track{};
        }
        if (g_puppet_air_variant != 1)
            game::set_grounded(p, false);
        // its fall speed is the partner's: left to the game it grew frame by frame while the placing held it up, and
        // after 0.3-0.5 s one update took it 1-1.6 m down onto its terrain (landed) while the partner was still up
        if (g_puppet_air_variant != 4)
            *(net::Vec3*)((uint8_t*)p + game::kVelOff) = s.vel;
        game::air_hold(p, g_puppet_air_anim_fix && g_puppet_air_variant != 1, s.pos, s.rot, s.vel);
        ds.airs++;
    } else if (walk) {
        game::air_hold(p, false);
        drive::walk_place(p, s.pos, s.rot, s.vel, ds, now); // (the shared driver, driver.h)
    } else {
        // it stands again: no walk to the goal ahead (a MoveTo to where it stands, not StopMovement: with
        // the placing by SetPosition, tried first, the stop put it back up to 3 m), the driving takes over
        game::air_hold(p, false);
        if (ds.kinematic && ds.stop_until < now)
            ds.stop_until = now + kStopHold; // BUG-0408: the walk ends here
        drive::walk_end(p, s.pos, ds, now);
        if (now < ds.stop_until && net::dist(game::position(p), s.pos) < kStopNear) {
            // BUG-0408: onto where the partner stopped, not where the game's walk slides; at most kStopSpeed m/s (put
            // there at once, the puppet 0.5-1 m behind at the stop made a step)
            net::Vec3 cur = game::position(p), to = s.pos;
            float e = net::dist(cur, to), mx = kStopSpeed * (float)std::min(0.1, std::max(1.0 / 120, now - ds.last_step));
            if (e > mx)
                to = {cur.x + (to.x - cur.x) * mx / e, cur.y + (to.y - cur.y) * mx / e, cur.z + (to.z - cur.z) * mx / e};
            game::place(p, to, s.rot);
            *(net::Vec3*)((uint8_t*)p + game::kVelOff) = net::Vec3{};
            ds.stop_holds++;
            ds.last_step = now;
            ds.track = drive::Track{};
        } else {
            // a partner's creature: lunges and charges move it faster than a puppet can walk, and attack
            // animations undo the nudges (~10-20 % of them in fights): it trailed by 5-8 m after a fight
            // move (play_creature.py 2026-10-23); snap at 4 m instead of 8
            drive::step(p, s.pos, s.rot, s.vel, ds, now, 0, true, 4.f);
        }
    }
    if ((walk && own_sp > 0.3f) || air)
        ds.stop_until = 0;
    if (game::herd_of(p) != game::avatar_herd()) {
        game::herd_quiet(game::herd_of(p)); // (the game may enable a herd again)
        game::herd_home(game::herd_of(p), game::position(p));
    }
    // BUG-0373: the partner's health and max health (creature.partner_hp); off: pinned to full
    if (!creature_hp::drive_puppet(p, s.health, s.max_health)) {
        float mh = game::max_health(p); // puppets mirror the remote health, never die locally
        if (mh > 0)
            game::set_health(p, mh);
    }
}

static void creature_despawn(void* p)
{
    game::air_hold(p, false);
    creature_hp::forget_puppet(p);
    game::destroy_proxy(p);
}

// BUG-1254: in an adventure the partner's puppet was made as in the Creature stage: from the partner's Creature-stage
// creation (its old creature, at that creature's size) in a herd of its own (create_herd). The adventure's start
// (cScenarioPlayMode::Initialize -> SetCurrentAct 0xF1EE70 -> the pass 0xF1E5F0 over every creature) gives each
// creature that is not in the avatar's herd (noun manager +0x58) its act data through 0xC070D0: the creature's
// scenario object (cGameData +0x1C, -1 for a creature the adventure did not place: none) -> its class's act row;
// with none the row pointer is 0 and 0xC070D0 reads [0 + 1]: an access violation at 0xC0714E (both games in
// lab 20261118 lane 9, the puppet in esi; the game's handler caught it under Wine, the adventure's play state stayed 0;
// the players' guest crashed). A puppet in the avatar's herd is skipped there (the clone of the own captain the
// adapter made without a partner's creation: adventure_duo, BUG-0845). Now an adventure's puppet is a captain (this
// game's own captain stands in for the partner's: BUG-1262), in the avatar's herd, at the captain's size (PlayerState
// body x 1.15, as the Creature puppets).
// `coop.fix adventure.puppet_captain off`: the Creature stage's puppet (0.7.15).
static bool g_adventure_puppet_fix = true;
COOP_FIX("adventure.puppet_captain", "BUG-1254", g_adventure_puppet_fix,
         "adventure: a partner in the same adventure is shown as its captain at the captain's size (its old creature in a herd of its own crashed the adventure's start)");
// BUG-0793: render partner captain puppets in Galactic Adventures at their true per-captain scale (1.0x PlayerState.body)
// instead of the legacy 1.15x Creature puppet factor. Off: 1.15x (BUG-1254).
static bool g_captain_scale_fix = true;
COOP_FIX("adventure.captain_scale", "BUG-0793", g_captain_scale_fix,
         "adventure: partner captain puppets render at their true per-captain scale (1.0x) instead of the 1.15x Creature puppet factor");
bool scenario_play_ready()
{
    // Wait until the local beam-down / intro cinematic finishes (play state == 3) before spawning partner puppets.
    // Spawning a puppet into avatar_herd during state 1/2 stalls the beam-down cinematic indefinitely, while
    // scenario_local() still exposes the captain during state 1 so coop.avatar and intro tests see it.
    if (void* pm = adventure_play_mode()) {
        if (skg::readable((uint8_t*)pm + 0x90, 4)) {
            int32_t st = *(int32_t*)((uint8_t*)pm + 0x90);
            if (st != 3)
                return false;
        }
    }
    return true;
}
static void* scenario_local()
{
    if (adventure_sub_mode() == 1)
        return nullptr; // BUG-0863: Adventure Editor has no playable avatar or partner puppets
    return creature_local();
}
static void* scenario_spawn(const net::PlayerState& s, void* av)
{
    if (adventure_sub_mode() == 1 || !scenario_play_ready())
        return nullptr; // BUG-0863 / GA beam-down deferral
    if (!g_adventure_puppet_fix)
        return creature_spawn(s, av);
    void* herd = game::avatar_herd();
    void* own = av ? game::species_profile(av) : nullptr;
    if (!herd || !own)
        return nullptr;
    // (not the partner's captain species by its key: the captains' species keys are made per game, the same key is a
    // different captain in each game: 2927BD73 a green and a robot captain in lab 20261118-131729). BUG-1262: the
    // partner's own captain once its creation is registered and baked here (creations_captain.cpp, the puppet is made
    // again then), this game's own captain until then and with adventure.partner_captain off; always in the avatar's herd
    void* cap = creations::player_captain_species(s.id);
    void* p = game::spawn_creature(s.pos, cap ? cap : own, herd);
    if (!p)
        return nullptr;
    game::puppet_register(p);
    game::teleport(p, s.pos, s.rot);
    float want = adventure::captain_puppet_scale(s.body, game::scale(av), g_captain_scale_fix);
    game::set_scale(p, want);
    if (g_host_for_modes)
        g_host_for_modes->log(g_mod_for_modes, SK_INFO, "adventure: the partner (its captain %08X there) shown as %s, in the avatar's herd, "
                              "size %.2f (%s)", s.species, cap ? "its own captain" : "this game's captain",
                              want, cap ? "BUG-1262" : "BUG-1254");
    return p;
}
static void scenario_drive(void* p, const net::PlayerState& s, drive::State& ds, double now)
{
    creature_drive(p, s, ds, now);
    if (!g_adventure_puppet_fix || !(s.body > 0.05f && s.body < 50.f))
        return;
    float want = adventure::captain_puppet_scale(s.body, game::scale(p), g_captain_scale_fix);
    float have = game::scale(p);
    if (!(have > 0 && std::fabs(have - want) <= 0.01f * want))
        game::set_scale(p, want);
}

// BUG-0592 / BUG-0504: right after a guest's world load (the share after its "menu" or editor return) both players'
// own standing creatures stood 0.5-0.7 m under the ground for ~20 s (the monitor's ground rule). Observed in the
// host's trace (lab 20261105-015350 long_creature): the guest's avatar comes back where the host's save had the
// host's (the partner's puppet appears 0.2 m from the host's creature, d=0), and the host's standing creature is
// then 0.7 m to the side at the same distance from the planet's centre (agl -0.69 on a slope) until it walks.
// The game separates two overlapping creatures sideways and does not put a standing one back onto its terrain
// (it does once the creature walks). Now the own creature that stands (under 0.3 m/s), is
// alive and has been more than kOwnUnder under this game's terrain (GetHeightAt, the terrain only) for
// kOwnUnderFor s is placed onto it (game::place: no teleport mark).
constexpr float kOwnUnder = 0.25f;     // m under GetHeightAt
constexpr double kOwnUnderFor = 0.5;   // s
static double g_own_under_since = -1;
uint32_t g_own_grounded = 0;           // tests (coop.status): times the own creature was put onto its ground

void own_ground_tick(double now)
{
    void* av = game::in_creature_stage() ? game::avatar() : nullptr;
    if (!av || game::is_dead(av)) {
        g_own_under_since = -1;
        return;
    }
    const net::Vec3 p = game::position(av);
    const float r = std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z), g = r > 1.f ? game::ground_radius(p) : 0.f;
    const bool under = g > 0 && r - g < -kOwnUnder && r - g > -drive::kOutMax && drive::speed(game::velocity(av)) < 0.3f;
    if (!under) {
        g_own_under_since = -1;
        return;
    }
    if (g_own_under_since < 0)
        g_own_under_since = now;
    if (now - g_own_under_since < kOwnUnderFor)
        return;
    float nearest = 1e9f;
    for (void* q : game::puppets())
        if (q != av && game::creature_listed(q))
            nearest = std::min(nearest, net::dist(game::position(q), p));
    static uint32_t said = 0;
    if (said++ < 5 && g_host_for_modes)
        g_host_for_modes->log(g_mod_for_modes, SK_INFO,
                              "creature: the own creature stood %.2f m under this game's ground for %.1f s (grounded byte %d, "
                              "nearest puppet %.1f m): put onto it (creature.own_ground)", g - r, now - g_own_under_since,
                              (int)game::grounded(av), nearest);
    g_own_under_since = -1;
    const float k = g / r;
    game::place(av, {p.x * k, p.y * k, p.z * k}, game::orientation(av));
    g_own_grounded++;
}

// BUG-0929: a partner's name tag stood 1 m and more over its creature (the creature fixture's red species: the tag at
// 2.08 m, the body's top in the picture at 1.07 m): its height came from the bounding radius (1.37 m), and the model's
// box (spatial vt 0x68) is the rest pose (1.50 m x the scale 1.15, the creature stands crouched lower). On: the
// highest bone of the creature's current pose (game::posed_top: 0.96-1.00 for that creature) times its scale plus a
// margin for the head over its bone; the old height when the creature has no posed model. Off: radius * 1.3 + 0.3
// (0.7.12).
bool g_tag_height_fix = true;
COOP_FIX("creature.tag_height", "BUG-0929", g_tag_height_fix, "creature: a partner's name tag stands just over its creature's head (its pose's top), not a metre and more above it");
static char g_tag_info[256];
static float creature_tag(void* p)
{
    float r = game::bounding_radius(p), old = r * 1.3f + 0.3f, b[6] = {0, 0, 0, 0, 0, 0};
    float sc = game::scale(p);
    if (!std::isfinite(sc) || sc < 0.01f)
        sc = 1.f;
    bool box = game::bounding_box(p, b);
    float bone = game::posed_top(p);
    float top = bone > 0.05f ? bone * sc : -1.f;
    float h = old;
    if (g_tag_height_fix && top > 0.f && top < old * 2.f)
        h = top + 0.4f;
    snprintf(g_tag_info, sizeof g_tag_info,
             "tagh fix=%d h=%.2f old=%.2f radius=%.2f scale=%.3f bone_top=%.2f top=%.2f box=%d box_max_z=%.2f",
             (int)g_tag_height_fix, h, old, r, sc, bone, top, (int)box, b[5]);
    return h;
}
std::string tag_info() { return g_tag_info; }

// adventure identity: cScenarioMode (*ptr) -> mpData (+0x74) -> mpResource (+0x10) -> resource key (+8)
static uint32_t S2(const char* n);
static uint32_t g_adventure_forced = 0;
static bool g_content_identity_fix = true;
COOP_FIX("adventure.content_identity", "BUG-0963", g_content_identity_fix,
         "adventure: match Play-mode adventures by immutable blueprint content signature so Quick Play copies with different local instance IDs share place & sync");
// BUG-1793 (GAW-06): track adventure_content_key() cache validity across Edit -> Test Play cycles.
static bool g_adv_key_valid = false;
static int g_adv_last_sub = 0;
LIFECYCLE_HOOK("modes.adv_content_key", lifecycle::kWorldChange | lifecycle::kSessionEnd, 0,
               [](const lifecycle::Ctx&) {
                   g_adv_key_valid = false;
                   g_adv_last_sub = 0;
               },
               true);

void adventure_force_place(uint32_t id) { g_adventure_forced = id; }

static uint8_t* adventure_resource_ptr()
{
    uintptr_t p = S2("App::cScenarioMode::ptr");
    uint8_t* sm = p ? *(uint8_t**)p : nullptr;
    if (!sm || !skg::readable(sm, 0xD0))
        return nullptr;
    uint8_t* data = *(uint8_t**)(sm + 0x74);
    uint8_t* res = data && skg::readable(data, 0x14) ? *(uint8_t**)(data + 0x10) : nullptr;
    if (!res || !skg::readable(res, 0x14))
        return nullptr;
    return res;
}

bool adventure_raw_key(uint32_t out[3])
{
    uint8_t* res = adventure_resource_ptr();
    if (!res)
        return false;
    out[0] = *(uint32_t*)(res + 8);
    out[1] = *(uint32_t*)(res + 12);
    out[2] = *(uint32_t*)(res + 16);
    return true;
}

bool adventure_key(uint32_t& inst, uint32_t& group)
{
    uint32_t rk[3] = {};
    if (!adventure_raw_key(rk))
        return false;
    inst = rk[0];
    group = rk[2];
    return true;
}

bool adventure_content_key(uint32_t out[3])
{
    if (adventure_sub_mode() == 1) {
        g_adv_key_valid = false;
        return false; // Edit Mode modifies markers/acts live and uses the raw draft key (adv_editor.cpp)
    }
    uint8_t* res = adventure_resource_ptr();
    if (!res || !skg::readable(res, 0x2C2C)) {
        g_adv_key_valid = false;
        return false;
    }
    uint32_t raw_inst = *(uint32_t*)(res + 8);
    uint32_t raw_grp = *(uint32_t*)(res + 16);

    // cScenarioResource layout (docs/re/adventure.md):
    //   +0x150..+0x15B avatar spawn pos[3]
    //   +0x23C..+0x243 acts vector (begin, end, stride 0x534)
    //   +0x2BF4..+0x2BFB classes vector (begin, end, stride 0x27E8)
    //   +0x2C10..+0x2C17 marker slot pool (begin, end, stride 0x238; slot+0 bit31=free, slot+4=cScenarioMarker)
    constexpr uintptr_t kSpawnOff = 0x150;
    constexpr uintptr_t kActsBegOff = 0x23C, kActsEndOff = 0x240, kActStride = 0x534;
    constexpr uintptr_t kClsBegOff = 0x2BF4, kClsEndOff = 0x2BF8, kClsStride = 0x27E8;
    constexpr uintptr_t kMrkBegOff = 0x2C10, kMrkEndOff = 0x2C14, kMrkStride = 0x238;

    uint8_t* ab = *(uint8_t**)(res + kActsBegOff);
    uint8_t* ae = *(uint8_t**)(res + kActsEndOff);
    uint32_t num_acts = (ab && ae && ae >= ab) ? (uint32_t)std::min<size_t>((size_t)(ae - ab) / kActStride, 64u) : 0u;

    uint8_t* cb = *(uint8_t**)(res + kClsBegOff);
    uint8_t* ce = *(uint8_t**)(res + kClsEndOff);
    uint32_t num_classes = (cb && ce && ce >= cb) ? (uint32_t)std::min<size_t>((size_t)(ce - cb) / kClsStride, 1024u) : 0u;

    uint8_t* mb = *(uint8_t**)(res + kMrkBegOff);
    uint8_t* me = *(uint8_t**)(res + kMrkEndOff);
    size_t mrk_slots = (mb && me && me >= mb) ? std::min<size_t>((size_t)(me - mb) / kMrkStride, 1024u) : 0u;

    // Cache per loaded cScenarioResource blueprint so the scan runs once on adventure load and stays immutable during play.
    // BUG-1793 (GAW-06): invalidated whenever entering/leaving Edit Mode (sub == 1), sub-mode changes, play mode instance
    // changes, or on world change / session end.
    void* play_mode = adventure_play_mode();
    static uint8_t* s_res = nullptr;
    static void* s_play_mode = nullptr;
    static uint32_t s_raw_inst = 0, s_raw_grp = 0, s_acts = 0, s_cls = 0;
    static size_t s_slots = 0;
    static uint32_t s_key[3] = {};
    if (g_adv_key_valid && res == s_res && play_mode == s_play_mode && raw_inst == s_raw_inst &&
        raw_grp == s_raw_grp && num_acts == s_acts && num_classes == s_cls && mrk_slots == s_slots) {
        out[0] = s_key[0];
        out[1] = s_key[1];
        out[2] = s_key[2];
        return true;
    }

    adventure::ContentSummary sum;
    sum.num_acts = num_acts;
    sum.num_classes = num_classes;
    sum.set_spawn(*(const float*)(res + kSpawnOff + 0), *(const float*)(res + kSpawnOff + 4),
                  *(const float*)(res + kSpawnOff + 8));
    for (size_t i = 0; i < mrk_slots; i++) {
        uint8_t* slot = mb + i * kMrkStride;
        if (!skg::readable(slot, 0x28))
            break;
        if ((*(const uint32_t*)slot & 0x80000000u) != 0)
            continue; // free slot in pool
        const uint8_t* mk = slot + 4;
        int32_t cls_id = *(const int32_t*)(mk + 0x00);
        float px = *(const float*)(mk + 0x04);
        float py = *(const float*)(mk + 0x08);
        float pz = *(const float*)(mk + 0x0C);
        float sc = *(const float*)(mk + 0x20);
        sum.add_marker(cls_id, px, py, pz, sc);
    }

    uint32_t lo = 0, hi = 0;
    if (!adventure::content_signature(sum, lo, hi))
        return false;
    auto mk = adventure::content_mission_key(lo, hi);
    s_res = res;
    s_play_mode = play_mode;
    s_raw_inst = raw_inst;
    s_raw_grp = raw_grp;
    s_acts = num_acts;
    s_cls = num_classes;
    s_slots = mrk_slots;
    s_key[0] = mk.v[0];
    s_key[1] = mk.v[1];
    s_key[2] = mk.v[2];
    g_adv_key_valid = true;
    out[0] = mk.v[0];
    out[1] = mk.v[1];
    out[2] = mk.v[2];
    return true;
}

bool adventure_mission_key(uint32_t out[3])
{
    uint32_t rk[3] = {};
    if (!adventure_raw_key(rk))
        return false;
    if (g_adventure_forced) {
        out[0] = g_adventure_forced;
        out[1] = 0;
        out[2] = 0;
        return true;
    }
    if (g_content_identity_fix && adventure_sub_mode() != 1 && adventure_content_key(out))
        return true;
    out[0] = rk[0];
    out[1] = rk[1];
    out[2] = rk[2];
    return true;
}
void* adventure_play_mode()
{
    if (game::mode_id() != kScenario)
        return nullptr;
    uintptr_t p = S2("App::cScenarioMode::ptr");
    uint8_t* sm = p ? *(uint8_t**)p : nullptr;
    if (!sm || !skg::readable(sm, 0x7C))
        return nullptr;
    return *(void**)(sm + 0x78);
}
void* adventure_data()
{
    if (game::mode_id() != kScenario)
        return nullptr;
    uintptr_t p = S2("App::cScenarioMode::ptr");
    uint8_t* sm = p ? *(uint8_t**)p : nullptr;
    if (!sm || !skg::readable(sm, 0x78))
        return nullptr;
    return *(void**)(sm + 0x74);
}
int adventure_sub_mode()
{
    int sub = 0;
    if (game::mode_id() == kScenario) {
        uintptr_t p = S2("App::cScenarioMode::ptr");
        uint8_t* sm = p ? *(uint8_t**)p : nullptr;
        if (sm && skg::readable(sm, 0xD0))
            sub = *(int32_t*)(sm + 0xCC);
    }
    if (sub == 1 || sub != g_adv_last_sub) {
        g_adv_key_valid = false;
        g_adv_last_sub = sub;
    }
    return sub;
}
static uint32_t adventure_place()
{
    uint32_t inst, group;
    if (!adventure_key(inst, group))
        return 0;
    if (g_adventure_forced)
        return g_adventure_forced;
    if (g_content_identity_fix && adventure_sub_mode() != 1) {
        uint32_t ck[3] = {};
        if (adventure_content_key(ck))
            return adventure::content_place(ck[0]);
    }
    return (inst ^ (group * 0x9E3779B1u)) | 1u;
}

// ---------------------------------------------------------------- space: UFOs
// cGameDataUFO: cGameData 0x00, cLocomotiveObject 0x34 (pos +0x38, rot +0x44, vel +0x1FC),
// cCombatant 0x508 (hp +0x540, max +0x534, invincible +0x588)
constexpr uintptr_t kUfoLoco = 0x34, kUfoCombat = 0x508;

static uintptr_t S(const char* n) { return g_host_for_modes ? g_host_for_modes->sym(n) : 0; }
static uint32_t S2(const char* n) { return (uint32_t)S(n); }

static uint8_t* space_player_data()
{
    uintptr_t p = S("Simulator::SpacePlayerData::ptr");
    return p ? *(uint8_t**)p : nullptr;
}

static void* space_local()
{
    uintptr_t get = S("Simulator::cSimulatorPlayerUFO::Get");
    void* mgr = get ? skg::cdecl_call<void*>(get) : nullptr;
    return mgr ? skg::field<void*>(mgr, 0x40) : nullptr;
}

static uint32_t space_place()
{
    uint8_t* spd = space_player_data();
    if (!spd)
        return 0;
    int context = *(int*)(spd + 0x10); // 0 planet, 1 solar system, 2 galaxy
    void* planet = *(void**)(spd + 0x04);
    void* star = *(void**)(spd + 0x08);
    if (context == 0 && planet) {
        void* rec = skg::field<void*>(planet, 0x13C);                    // cPlanet::mpPlanetRecord
        return rec ? (skg::field<uint32_t>(rec, 0x184) | 0x40000000u) : 0; // PlanetID
    }
    if (context == 1 && star) {
        void* rec = skg::field<void*>(star, 0x48);                // cStar::mpStarRecord
        return rec ? (skg::field<uint32_t>(rec, 0x70) | 0x80000000u) : 0; // StarID
    }
    return 0; // galaxy view: not shown
}

static void space_fill(void* u, net::PlayerState& st)
{
    st.flags |= net::PF_IN_WORLD;
    auto& p = skg::field<skg::Vector3>(u, kUfoLoco + 0x04);
    auto& q = skg::field<skg::Quaternion>(u, kUfoLoco + 0x10);
    auto& v = skg::field<skg::Vector3>(u, kUfoLoco + 0x1C8);
    st.pos = {p.x, p.y, p.z};
    st.rot = {q.x, q.y, q.z, q.w};
    st.vel = {v.x, v.y, v.z};
    if (drive::speed(st.vel) > 0.3f)
        st.flags |= net::PF_MOVING;
    st.health = skg::field<float>(u, kUfoCombat + 0x38);
    st.max_health = skg::field<float>(u, kUfoCombat + 0x2C);
    // BUG-1796 (VIS-10): mark destroyed player UFOs as PF_DEAD (cCombatant state +0x53C == 2 or HP <= 0)
    // so remote peers hide the puppet instead of leaving a hovering ghost ship until respawn.
    if (skg::field<int>(u, kUfoCombat + 0x34) == 2 || (st.max_health > 0.f && st.health <= 0.f))
        st.flags |= net::PF_DEAD;
}

bool ufo_ident_fix = true;
COOP_FIX("drive.nudge_dt", "BUG-0175", drive::g_nudge_dt_fix, "creature, tribe: a mirror's pull to its place is per second, not per frame (low frame rates trailed more)");
COOP_FIX("drive.lead", "BUG-0425", net::g_lead_fix, "creature, tribe, civ: the host's animals, tribe members and vehicles are shown where the host has them now, not 0.2 s behind");
COOP_FIX("drive.lead_smooth", "BUG-0619", net::g_lead_smooth_fix, "tribe, creature: a remote body's lead target goes on smoothly after a late state (Tribe members jumped ~1 m per frame over a jittery network)");
COOP_FIX("drive.lead_keep", "BUG-0651", net::g_lead_keep_fix, "tribe: the members are shown where the host has them now over any link (the lead no longer goes off over 100 ms, a late state is caught up at up to twice the walk)");
COOP_FIX("drive.lead_fall", "BUG-0674", net::g_lead_fall_fix, "every stage: a remote body is moved on past its last state at a falling speed through a latency spike or a loss burst (members 8-9 m off, NPCs teleported, ships past a stop)");
COOP_FIX("drive.puppet_fall", "BUG-0680", net::g_puppet_fall_fix, "creature: the partner's creature stops where the partner stopped in a latency spike instead of walking on past it");
COOP_FIX("drive.air_keep", "BUG-1095", net::g_puppet_air_keep_fix, "creature: the partner's creature in the air flies on when its news is late instead of stopping in mid-air and jumping on");
COOP_FIX("net.send_phase", "BUG-1093", net::g_send_phase_fix, "creature: the partner's creature stops where the partner stopped on a slow PC instead of walking on past it (the own state goes out 20 times a second at any frame rate)");
COOP_FIX("drive.agl_lerp", "BUG-1092", net::g_agl_lerp_fix, "creature: the partner's creature rises with the partner at the start of a hop instead of stepping up at once");
COOP_FIX("drive.agl_extrap", "BUG-1094", net::g_agl_extrap_fix, "creature, tribe: a thrown animal's copy flies with it instead of standing and jumping about 1 m every tenth of a second");
COOP_FIX("drive.lead_throw", "BUG-0675", net::g_lead_throw_fix, "creature, tribe: the copy of a thrown NPC flies with it instead of waiting for each of its states");
COOP_FIX("drive.lead_low", "BUG-0651", net::g_lead_low_fix, "tribe: the member lead stays on over a player network and on a loaded PC (the rule reads the link's own latency, not the mean round trip)");
COOP_FIX("drive.lead_gap", "BUG-1376", net::g_lead_gap_fix, "creature, tribe: after the host's game stood (a caption, a pause) the copies of its animals go where the host's game put them at once, not over a minute");
COOP_FIX("drive.lead_late", "BUG-0650", net::g_lead_late_fix, "tribe: a member's state that arrives late (a latency spike) is brought in over time, not at once (members jumped ~0.9 m per frame at a walk start in a spike)");
COOP_FIX("drive.lead_cap", "BUG-1235", drive::g_lead_cap_fix, "tribe: a guest's copy of a member that catches up with its walk does not jump about 1 m in one frame, nor surge while it starts or stops");
COOP_FIX("drive.sender_agl", "BUG-0425", drive::g_sender_agl_fix, "creature, tribe: a partner or animal off the ground is drawn at its height over the sender's ground, over this game's ground");
COOP_FIX("drive.own_height", "BUG-0329", drive::g_own_height_fix, "tribe: a member's or animal's mirror is driven at its own ground height, not the host's absolute one");
COOP_FIX("fleet.type", "BUG-0111", ufo_ident_fix, "space: only our own puppets count as puppets, not any UfoType 6 ship (coop.fleet typefix)");
// our puppets: the model key they got and (BUG-0218) their object serial (cGameData mID)
struct UfoIdent {
    skg::ResourceKey key;
    uint32_t serial;
};
static std::unordered_map<void*, UfoIdent> g_ufo_ident;
// BUG-1736 / BUG-1751: clear stale Space partner puppet UFO pointers on session end and world change
LIFECYCLE_HOOK("modes.ufo_ident", lifecycle::kSessionEnd | lifecycle::kWorldChange, 0,
               [](const lifecycle::Ctx&) { g_ufo_ident.clear(); }, true);
// BUG-0218: the identity is the object serial, not the flags. Our puppet whose invincible byte the
// game cleared gets it back; our puppet that a game mission took (owner mission +0x800) is retired
// (held still, never sent or fired, destroyed once the mission lets go). Off: the 0.7.3.0 check
// (flags in the identity, such a ship forgotten and left in the game as an armed NPC).
bool puppet_id_fix = true;
COOP_FIX("fleet.puppet_id", "BUG-0218", puppet_id_fix,
         "space: a puppet is ours by its object serial; a cleared flag is restored, a mission's ship retired");
static std::vector<Retired> g_retired;
static std::unordered_set<void*> g_fake_mission; // tests (coop.fleet impostor_mission): as if +0x800 were set
uint32_t g_puppet_flag_restored, g_puppet_retired, g_retired_destroyed, g_retired_gone, g_retired_left;
static void* owner_mission(void* u) { return g_fake_mission.count(u) ? u : skg::field<void*>(u, 0x800); }

static void* space_spawn(const net::PlayerState& s, void* local)
{
    uintptr_t spawn = S("Simulator::SpawnUFO"), empid = S("Simulator::GetPlayerEmpireID"),
              getemp = S("Simulator::GetPlayerEmpire");
    if (!spawn || !empid || !getemp)
        return nullptr;
    uint32_t pol = skg::cdecl_call<uint32_t>(empid);
    void* emp = skg::cdecl_call<void*>(getemp);
    if (!emp)
        return nullptr;
    skg::ResourceKey model = skg::field<skg::ResourceKey>(emp, 0xB8); // cEmpire::mUFOKey
    uint32_t own[3];
    if (g_model_for_player && g_model_for_player(s.id, 2, own)) // the player's own ship
        model = {own[0], own[1], own[2]};
    // UfoType 6 = Defender: friendly to its political id (ours)
    void* u = skg::cdecl_call<void*>(spawn, 6, &pol, &model);
    if (!u)
        return nullptr;
    // Do not set mbInvincible (+0x588 = 1) when puppet_id_fix is on: Spore's UFO effect update
    // (0x00E9A340 -> cCombatant::IsInvincible 0x00BFC5C0) reads ufo+0x588 every frame on any UFO
    // with mUFOType != 1 and starts/loops SG_ufo_shield (0xDC08F952, shield bubble + looping SFX).
    // Keep mbInvincible = 1 only for the legacy fleet.puppet_id off-branch checked in space_puppet_ok().
    if (!puppet_id_fix)
        skg::field<uint8_t>(u, kUfoCombat + 0x80) = 1; // mbInvincible
    g_ufo_ident[u] = {skg::field<skg::ResourceKey>(u, 0x780), game::object_serial(u)}; // mDesiredModelKey (BUG-0111), mID (BUG-0218)
    skg::Vector3 p{s.pos.x, s.pos.y, s.pos.z};
    skg::Quaternion q{s.rot.x, s.rot.y, s.rot.z, s.rot.w};
    skg::vcall<void>((uint8_t*)u + kUfoLoco, 0x44 / 4, &p, &q); // Teleport
    (void)local;
    return u;
}

// BUG-0378: the pin that makes the game's own update draw a ship at `p`. The UFO controller update
// (0x1062CF0, every frame after our write) moves the ship to mNextPosition + mOffsetFromPosition
// (+0x740); in a star system at its destination it snaps there (SnapToDestination 0xC37FA0:
// position = mDestination + offset, mZoomAltitude = |mDestination|); in the galactic core (0x105E270)
// it keeps the offset at (0, 0, 30 * min(1, r / 400)) m and pulls the next position to its own orbit
// radius and turns it (up to the whole difference in one frame); on a planet (0x1060E00) a ship at its
// destination whose mZoomAltitude (+0x768) differs from |mDestination| leaves it and flies. So: the
// ship is marked pinned for this frame (squadron's hook of the controller update leaves a pinned ship
// where we put it, no velocity), and mNextPosition = mDestination = p minus the ship's own offset with
// the zoom altitude their length, as SnapToDestination leaves it (what the controller would draw if
// it ran). Off: the remote position itself, the controller runs (the partner drawn 20.7-30 m above or
// off its orbit point in the core, BUG-0378).
bool puppet_pin_fix = true;
COOP_FIX("space.puppet_pin", "BUG-0378", puppet_pin_fix,
         "space: a partner's ship stays where the mod puts it (its controller update skipped, pinned minus its offset): drawn where it is (core: 20-30 m off)");
// the ships pinned since the last Present (squadron's controller hook leaves them where we put them)
static std::unordered_set<void*> g_pinned;
void space_pin_frame() { g_pinned.clear(); }
bool space_pinned(void* u) { return !g_pinned.empty() && g_pinned.count(u); }

void space_pin(void* u, const float pp[3], bool fix)
{
    skg::Vector3 p{pp[0], pp[1], pp[2]}, n = p;
    if (fix) {
        g_pinned.insert(u);
        const auto& o = skg::field<skg::Vector3>(u, 0x740); // mOffsetFromPosition
        if (std::isfinite(o.x) && std::isfinite(o.y) && std::isfinite(o.z))
            n = {p.x - o.x, p.y - o.y, p.z - o.z};
        skg::field<float>(u, 0x768) = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z); // mZoomAltitude
    }
    skg::field<skg::Vector3>(u, 0x718) = n; // mNextPosition
    skg::field<skg::Vector3>(u, 0x750) = n; // mDestination
}

double g_drive_extrap;
struct DriveNote {
    float p[3];
    float extrap;
};
static std::unordered_map<void*, DriveNote> g_drive_notes;
bool space_drive_note(void* u, float p[3], float& extrap)
{
    auto it = g_drive_notes.find(u);
    if (it == g_drive_notes.end())
        return false;
    memcpy(p, it->second.p, sizeof it->second.p);
    extrap = it->second.extrap;
    return true;
}

// BUG-0697: the partner's ship was drawn at full health on the other game: space_drive wrote the puppet's own max into
// its health every frame, the sent health (space_fill) was never read. On: the partner's share of its max, at least 2 %
// (the puppet never dies by this game's hand). Off: full health (0.7.10).
static bool g_space_hp_fix = true;
COOP_FIX("drive.space_hp", "BUG-0697", g_space_hp_fix, "space: the partner's ship shows its real health on the other game");
static void space_drive(void* u, const net::PlayerState& s, drive::State&, double)
{
    if (g_drive_notes.size() > 64)
        g_drive_notes.clear();
    g_drive_notes[u] = {{s.pos.x, s.pos.y, s.pos.z}, (float)g_drive_extrap};
    // UFOs fly freely: place the puppet exactly where the remote ship is, every frame
    skg::Vector3 p{s.pos.x, s.pos.y, s.pos.z};
    skg::Quaternion q{s.rot.x, s.rot.y, s.rot.z, s.rot.w};
    skg::vcall<void>((uint8_t*)u + kUfoLoco, 0x38 / 4, &p); // SetPosition
    skg::vcall<void>((uint8_t*)u + kUfoLoco, 0x3C / 4, &q); // SetOrientation
    skg::field<skg::Vector3>(u, kUfoLoco + 0x1C8) = {s.vel.x, s.vel.y, s.vel.z};
    // the UFO update steers towards mNextPosition/mDestination: pin them to the remote state
    const float pa[3] = {p.x, p.y, p.z};
    space_pin(u, pa, puppet_pin_fix);          // mNextPosition, mDestination (BUG-0378)
    skg::field<skg::Vector3>(u, 0x724) = {s.vel.x, s.vel.y, s.vel.z}; // mNextVelocity
    skg::field<skg::Quaternion>(u, 0x730) = q; // mNextOrientation
    skg::field<uint8_t>(u, 0x74C) = 1;         // mbAtDestination
    float mh = skg::field<float>(u, kUfoCombat + 0x2C);
    if (mh > 0)
        skg::field<float>(u, kUfoCombat + 0x38) = space_puppet_health(mh, s.health, s.max_health, g_space_hp_fix);
}

float space_puppet_health(float puppet_max, float health, float max_health, bool fix)
{
    if (!fix || !(max_health > 0) || !std::isfinite(health))
        return puppet_max;
    // the partner's share of its own max, on this game's puppet's max (another design: another max); never 0 here:
    // the partner's game decides its own ship's fate (disabled, rescued, destroyed), this game must not
    float f = health / max_health;
    f = f < 0.02f ? 0.02f : f > 1.f ? 1.f : f;
    float res = puppet_max * f;
    return (puppet_max > 1.f && res < 1.f) ? 1.f : res;
}

std::string space_puppet_hp(void* u)
{
    char b[96];
    if (!u || !space_puppet_ok(u))
        return "no puppet";
    snprintf(b, sizeof b, "hp %.1f max %.1f", skg::field<float>(u, kUfoCombat + 0x38), skg::field<float>(u, kUfoCombat + 0x2C));
    return b;
}

static bool retire_mission_ship(void* u)
{
    if (!puppet_id_fix || !owner_mission(u))
        return false;
    retire_mission_ship(u, game::object_serial(u), g_retired);
    ++g_puppet_retired;
    return true;
}

// DestroyInstance works for any cGameData; a puppet the game freed already (leaving a planet or a
// system destroys every NPC UFO, the puppets too) is only forgotten
static bool space_alive(void* u);
static void space_despawn(void* u)
{
    // Check the spawning serial and mission before handing a LiveRef to the destroy queue.
    if (!space_alive(u))
        return;
    g_ufo_ident.erase(u);
    game::destroy_ship(u, retire_mission_ship);
}

// the game removes NPC UFOs on its own: driving a freed puppet crashed the host (play_space.py,
// 2026-10-23: AV in space_drive, vtable overwritten)
// (a listed pointer may be a new UFO at a reused address: it must still be a Defender, type +0x714)
// BUG-0111: and it must be the UFO space_spawn made: a game Defender (an empire's or a colony's)
// allocated at the freed puppet's address is not ours (model key, invincible, no owner mission)
bool space_puppet_ok(void* u)
{
    if (!u || !game::ufo_listed(u) || !game::object_alive(u) || skg::field<int>(u, 0x714) != 6)
        return false;
    if (!ufo_ident_fix)
        return true;
    auto it = g_ufo_ident.find(u);
    if (it == g_ufo_ident.end())
        return false;
    const skg::ResourceKey& k = skg::field<skg::ResourceKey>(u, 0x780);
    if (puppet_id_fix) // BUG-0218: the same object (serial), not taken by a game mission
        return game::object_serial(u) == it->second.serial && !memcmp(&k, &it->second.key, sizeof k) &&
               !owner_mission(u);
    return !memcmp(&k, &it->second.key, sizeof k) && skg::field<uint8_t>(u, kUfoCombat + 0x80) == 1 &&
           !skg::field<void*>(u, 0x800);
}

static bool space_alive(void* u)
{
    if (space_puppet_ok(u)) {
        if (puppet_id_fix && ufo_ident_fix) {
            // Keep mbInvincible cleared on partner UFO puppets so Spore's UFO effect update (0x00E9A340)
            // never starts/loops SG_ufo_shield (0xDC08F952) SFX; keep HP safely clamped > 1.0f instead.
            if (skg::field<uint8_t>(u, kUfoCombat + 0x80) != 0)
                skg::field<uint8_t>(u, kUfoCombat + 0x80) = 0;
            float mh = skg::field<float>(u, kUfoCombat + 0x2C);
            float& hp = skg::field<float>(u, kUfoCombat + 0x38);
            float floor_hp = mh * 0.02f;
            if (mh > 1.f && floor_hp < 1.f)
                floor_hp = 1.f;
            if (mh > 0.f && (!std::isfinite(hp) || hp < floor_hp))
                hp = floor_hp;
        }
        return true;
    }
    auto it = ufo_ident_fix ? g_ufo_ident.find(u) : g_ufo_ident.end();
    if (it != g_ufo_ident.end()) {
        uint32_t serial = it->second.serial;
        g_ufo_ident.erase(it);
        if (puppet_id_fix && game::ufo_listed(u) && game::object_alive(u) && game::object_serial(u) == serial &&
            owner_mission(u)) {
            // our ship, held by a game mission: never freed while the mission points to it; retired
            retire_mission_ship(u, serial, g_retired);
            g_puppet_retired++;
            g_host_for_modes->log(g_mod_for_modes, SK_INFO, "space: a game mission took a puppet: retired until the mission lets go");
        } else
            game::puppet_unregister(u); // Another serial at this address is forgotten, never destroyed.
    }
    game::g_ufos_freed++;
    return false;
}

bool space_retired(void* u)
{
    if (!u)
        return false;
    if (game::proxy_destroy_pending(u))
        return true;
    for (auto& r : g_retired)
        if (r.u == u && skg::readable(u, 0x28) && game::object_serial(u) == r.serial)
            return true;
    return false;
}

void space_retired_tick()
{
    for (size_t i = 0; i < g_retired.size();) {
        void* u = g_retired[i].u;
        if (!game::ufo_listed(u) || !game::object_alive(u) || game::object_serial(u) != g_retired[i].serial) {
            g_retired_gone++; // the game freed it (another object may be at the address now)
            g_fake_mission.erase(u);
            g_retired.erase(g_retired.begin() + i);
            continue;
        }
        if (!owner_mission(u)) { // the mission let go: ours to destroy (the deferred path)
            g_retired_destroyed++;
            g_retired.erase(g_retired.begin() + i);
            game::destroy_ship(u, retire_mission_ship);
            continue;
        }
        // held still where it is (its own controller would fly it)
        skg::Vector3 p = skg::field<skg::Vector3>(u, kUfoLoco + 0x04);
        skg::field<skg::Vector3>(u, 0x718) = p;
        skg::field<skg::Vector3>(u, 0x724) = {0, 0, 0};
        skg::field<skg::Vector3>(u, kUfoLoco + 0x1C8) = {0, 0, 0};
        skg::field<skg::Vector3>(u, 0x750) = p;
        i++;
    }
}

void space_retired_clear(const char* why)
{
    if (!g_retired.empty()) {
        g_retired_left += (uint32_t)g_retired.size();
        if (g_host_for_modes)
            g_host_for_modes->log(g_mod_for_modes, SK_WARN, "space: %u retired puppet(s) still held by a mission at %s: left to the game",
                   (unsigned)g_retired.size(), why);
    }
    g_retired.clear();
    g_fake_mission.clear();
}

std::string space_ident_test(void* u, const std::string& what, bool on)
{
    auto it = g_ufo_ident.find(u);
    if (what == "impostor_id") { // another object at the address: the recorded serial no longer matches
        if (it == g_ufo_ident.end())
            return "not a puppet";
        it->second.serial ^= 0x80000000u;
        return "puppet serial changed";
    }
    if (what == "impostor_mission") { // a game mission holds the ship (+0x800 seen as set), or lets go
        if (on)
            g_fake_mission.insert(u);
        else
            g_fake_mission.erase(u);
        return on ? "mission set" : "mission cleared";
    }
    char b[160];
    snprintf(b, sizeof b, "flag_restored=%u retired=%u (now %u) retired_destroyed=%u retired_gone=%u retired_left=%u",
             g_puppet_flag_restored, g_puppet_retired, (unsigned)g_retired.size(), g_retired_destroyed, g_retired_gone,
             g_retired_left);
    return b;
}

static float space_tag(void*) { return 4.f; }

// ---------------------------------------------------------------- cell stage
// cCellGame (*0x16B4BE4): mCells pool at +0x1C (mpData +0, object size +0x14), mpCellQuery +0x40FC,
// mAvatarCellIndex +0x411C. cCellObjectData (0x398 bytes): index +0, mIsIdle +4, mTargetPosition +8,
// mTransform +0x48 (offset +0x4C, scale +0x58, rotation 3x3 +0x5C), mCellResource +0x108,
// mIsInvulnerable +0x111, mChaseCellIndex +0x22C, mHealthPoints +0x244, mScale +0x358.
uint8_t* cell_game()
{
    uintptr_t p = S("Simulator::Cell::cCellGame::_ptr");
    return p ? *(uint8_t**)p : nullptr;
}

// cObjectPoolIndex = slot (low 16 bits) | generation (high 16); the object's first field holds
// its own full index while it lives (cObjectPool::GetIfNotDeleted 0xB72290)
// particle arrays of the cell soft bodies: positions at +4, velocities at +0x4654 = 4 + 1500*12
constexpr uint32_t kCellParticles = 1500;

bool cell_at_fix = true;
COOP_FIX_UNSAFE("pool.cellat", "BUG-0083", cell_at_fix, "cell: modes::cell_at refuses the slot past the pool's used range");

// BUG-0271: on the way Cell -> Creature the game frees the cell pool's memory (3.7 MB, its own
// mapping) while mode_id() still reads Cell, and later points +0x1C at junk (docs/re/cell.md 13).
// Our console commands and the keepalive's network update also run between frames, from the game's
// message pump inside that teardown (the host's coop.status read a freed puppet there). So a cell
// is read only from pool memory that is still mapped: VirtualQuery over the whole block, checked
// once per frame scope of ours (no game code runs inside it) and on every call outside one. The
// local cell and the puppets go through the same pool check (cell_usable) before cell_fill reads
// them; coop.cpp's local_now() / puppet_now() do the same for every mode before a command or a
// network callback reads the entities our last frame found.
static int g_scope_depth;
CALL_GUARD_DEPTH("modes.cell_scope", g_scope_depth); // PRB-04: recover from Win32 SEH unwinds past CellScope
static uint64_t g_scope_frame = ~0ull;
static uint8_t* g_scope_data;   // the block found mapped in this scope
static uint32_t g_scope_bytes;
static CellGoneStats g_gone;
static uint8_t* g_gone_logged; // the freed block already logged

int cell_scope_enter_guard_reset(bool& in_root_cell)
{
    // swap_guard_tick() runs inside on_frame()'s root CellScope (coop.cpp:1435), so depth 1 on the current frame is
    // the active frame's own CellScope. Subtract 1 around callguard::reset() so normal frames do not falsely clear
    // modes.cell_scope, while any leaked depth from an SEH unwind is caught, counted, and cleared.
    in_root_cell = (g_scope_depth > 0 && g_host_for_modes && g_scope_frame == g_host_for_modes->frame_index());
    if (in_root_cell)
        g_scope_depth--;
    return g_scope_depth;
}

void cell_scope_leave_guard_reset(bool in_root_cell, int leaked_cell, bool reset_on)
{
    if (leaked_cell > 0 && reset_on)
        g_scope_data = nullptr;
    if (in_root_cell)
        g_scope_depth++;
}

void cell_scope(bool enter)
{
    if (enter) {
        if (g_host_for_modes)
            g_scope_frame = g_host_for_modes->frame_index();
        if (g_scope_depth++ == 0)
            g_scope_data = nullptr; // the game ran since the last scope: check again
    } else if (!callguard::unwound(&g_scope_depth) && g_scope_depth > 0) {
        g_scope_depth--;
    }
}

// [p, p + n) is committed, readable memory (one or more regions)
static bool mapped(const uint8_t* p, size_t n)
{
    const uint8_t* end = p + n;
    while (p < end) {
        MEMORY_BASIC_INFORMATION mi;
        if (!VirtualQuery(p, &mi, sizeof mi) || mi.State != MEM_COMMIT || (mi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) ||
            !(mi.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ |
                            PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)))
            return false;
        p = (const uint8_t*)mi.BaseAddress + mi.RegionSize;
    }
    return true;
}

// the cell game's pool block is the game's live memory (BUG-0271)
static bool pool_mapped(uint8_t* data, uint32_t bytes)
{
    if (g_scope_depth > 0 && data == g_scope_data && bytes == g_scope_bytes)
        return true;
    g_gone.checks++;
    if (g_scope_depth == 0)
        g_gone.outside++;
    bool ok = mapped(data, bytes);
    if (ok && g_scope_depth > 0) {
        g_scope_data = data;
        g_scope_bytes = bytes;
    }
    if (!ok) {
        g_gone.pool_gone++;
        if (data != g_gone_logged) {
            g_gone_logged = data;
            g_host_for_modes->log(g_mod_for_modes, SK_WARN,
                                  "cell: the pool block %p (%u bytes) is no longer mapped (mode 0x%08X, %s a frame): no cell read from it",
                                  data, bytes, game::mode_id(), g_scope_depth ? "inside" : "outside");
        }
    }
    return ok;
}

// once per frame (diagnostic, whatever the switch): in the Cell stage, is the pool block still
// mapped? Logs when it goes away while the mode still reads Cell and how long that lasts.
void cell_probe_tick()
{
    static bool gone = false;
    static double gone_at = 0;
    uint8_t* g = game::mode_id() == kCell ? cell_game() : nullptr;
    if (!g) {
        if (gone)
            g_host_for_modes->log(g_mod_for_modes, SK_INFO, "cell: the mode left Cell %.3f s after the pool block was freed (%u frames)",
                                  g_host_for_modes->time_seconds() - gone_at, g_gone.frames_gone);
        gone = false;
        return;
    }
    uint8_t* data = *(uint8_t**)(g + 0x1C);
    uint32_t cap = *(uint32_t*)(g + 0x1C + 0x18);
    bool ok = data && mapped(data, (cap && cap <= 4096 ? cap : 4096) * 0x398);
    if (!ok) {
        g_gone.frames_gone++;
        if (!gone) {
            gone = true;
            gone_at = g_host_for_modes->time_seconds();
            g_gone.windows++;
            g_host_for_modes->log(g_mod_for_modes, SK_WARN, "cell: frame with the pool block %p unmapped while the mode reads Cell",
                                  data);
        }
    } else if (gone) {
        gone = false; // a new block (the pool was rebuilt)
    }
}

uint8_t* cell_at(uint32_t idx)
{
    uint8_t* g = cell_game();
    uint32_t slot = idx & 0xFFFF;
    if (!g || !idx || slot >= 4096)
        return nullptr;
    uint8_t* data = *(uint8_t**)(g + 0x1C);
    uint32_t size = *(uint32_t*)(g + 0x1C + 0x14);
    uint32_t cap = *(uint32_t*)(g + 0x1C + 0x18);
    // live slots are [0, highWater) inside [0, capacity) (docs/re/cell.md 0, BUG-0083)
    if (!data || size != 0x398 ||
        !cell_logic::slot_in_pool(slot, *(uint32_t*)(g + 0x1C + 0x10), cap, cell_at_fix))
        return nullptr;
    if (!pool_mapped(data, (cap && cap <= 4096 ? cap : 4096) * size))
        return nullptr;
    uint8_t* c = data + (size_t)slot * size;
    return *(uint32_t*)c == idx ? c : nullptr;
}

// A cell with a soft body (GFX +0x248 set, particle count +0x250 > 1) gets +0x4C and +0x90 back
// from its particles every cell step (0xE7C080 -> 0xE553B0): particle i = *(u32*)(c+0x254+4i),
// position at parts+4+12i, velocity at parts+0x4654+12i (parts = *(G+0x4108)). Moving the cell
// moves the particle positions; `still` also stops them (a teleport). Writing the velocities
// instead (as this did until 2026-10-22) made the cell glide there and overshoot by metres.
void cell_move(uint8_t* c, const net::Vec3& p, bool still)
{
    auto* pos = (float*)(c + 0x4C);
    float d[3] = {p.x - pos[0], p.y - pos[1], p.z - pos[2]};
    int n = *(int*)(c + 0x250);
    uint8_t* g = cell_game();
    uint8_t* parts = g ? *(uint8_t**)(g + 0x4108) : nullptr;
    if (*(uint32_t*)(c + 0x248) && parts && n > 1 && n <= 64) // +0x254..+0x353: at most 64 indices
        for (int i = 0; i < n; i++) {
            uint32_t k = *(uint32_t*)(c + 0x254 + 4 * i);
            if (k >= kCellParticles)
                continue;
            auto* q = (float*)(parts + 4 + 12 * (size_t)k);
            q[0] += d[0]; q[1] += d[1]; q[2] += d[2];
            if (still) {
                auto* v = (float*)(parts + 0x4654 + 12 * (size_t)k);
                v[0] = v[1] = v[2] = 0;
            }
        }
    pos[0] = p.x; pos[1] = p.y; pos[2] = p.z;
    auto* prev = (float*)(c + 0x84);
    prev[0] = p.x; prev[1] = p.y; prev[2] = p.z;
    *(uint16_t*)(c + 0x48) |= 4; // offset dirty
    (*(uint16_t*)(c + 0x4A))++;
}

static std::unordered_map<void*, uint32_t> g_cell_ids; // puppet -> its pool index

// The cell step moves and turns every cell (a puppet turns towards where it swims); poses written
// at the end of the frame were overridden before the next drawing. The last pose of each puppet is
// applied again right after the step (SimUpdate), so what is drawn is the remote pose.
struct CellPose {
    net::Vec3 pos;
    net::Vec3 vel;   // BUG-2256: interpolated velocity for +0x90 / +0x84 motion cues
    net::Vec3 accel; // BUG-2256: smoothed thrust/acceleration cue for +0x1C4
    bool moving = false;
    double last_now = 0.0;
    float rot[9];
};
static std::unordered_map<void*, CellPose> g_cell_pose;
static bool g_fix_puppet_motion_anim = true;
COOP_FIX("cell.puppet_motion_anim", "BUG-2256", g_fix_puppet_motion_anim,
         "cell: preserve velocity, previous position, and smoothed thrust cues on partner puppets so flagella/cilia animate while swimming");
typedef void(__cdecl* SimUpdate_t)(float);
static SimUpdate_t o_SimUpdate;
static uint8_t* cell_at_checked(void* cp);

static void write_cell_motion_cues(uint8_t* c, const cell_logic::PuppetMotionCues& cues)
{
    if (!g_fix_puppet_motion_anim || !c)
        return;
    auto* prev = (float*)(c + 0x84);
    prev[0] = cues.prev_pos[0];
    prev[1] = cues.prev_pos[1];
    prev[2] = cues.prev_pos[2];
    auto* vel = (float*)(c + 0x90);
    vel[0] = cues.vel[0];
    vel[1] = cues.vel[1];
    vel[2] = cues.vel[2];
    auto* acc = (float*)(c + 0x1C4);
    acc[0] = cues.accel[0];
    acc[1] = cues.accel[1];
    acc[2] = cues.accel[2];
}

// BUG-0308: a rejoined guest found a corrupt heap when the Cell pool was freed for the world reload
// (lab 20261030-104149 campaign_short#3). Between the posted quit and the mode change (~0.8 s) the
// game tears the stage down while mode_id() still reads Cell, and our code went on writing the pool:
// the guest's state handler created and moved mirrors, the guest / host ticks and the puppet poses
// wrote cells. Now none of that runs while game::leaving_stage() (not shown to be
// the corruption: a guard, like BUG-0292's).
bool cell_leaving()
{
    return game::leaving_stage();
}

// C3 (BUG-1142, host_busy.cpp): a guest's Cell waits for the host's pause menu: the cell step does not run, as under
// the game's own pause menu (the Cell stage has no cGameTimeManager pause; docs/re/host-centric.md#host-centric-pause-reasons)
static bool g_cell_hold;
static uint32_t g_cell_held_steps;
void set_cell_hold(bool on) { g_cell_hold = on; }
uint32_t cell_held_steps() { return g_cell_held_steps; }

static void (*g_cell_after_step)();
void set_cell_after_step(void (*fn)()) { g_cell_after_step = fn; }
static void __cdecl h_SimUpdate(float dt)
{
    if (g_cell_hold && !cell_leaving()) {
        g_cell_held_steps++;
        if (modsdk_hooks::has_hooks(SC_HOOK_CELL_STEP)) {
            ScEvCellStep ev{};
            ev.struct_size = static_cast<uint32_t>(sizeof(ev));
            ev.cell_count = 0u;
            ev.dt_seconds = dt;
            ev.is_host = 0u;
            ev.held = 1u;
            modsdk_hooks::dispatch(SC_HOOK_CELL_STEP, &ev);
        }
        return;
    }
    // Cache the Cell pool VirtualQuery check and skg::readable regions for the entire simulation step
    // (cuts 2,500-7,500+ raw VirtualQuery syscalls/frame in h_ContactSolve/h_PairSafe/h_PickTargets to ~1).
    CellScope cell_scope;
    skg::ReadRegionScope readable_scope(gamefixes::readable_cache_enabled()); // BUG-1800 (CORE-18): respect core.readable_cache switch
    o_SimUpdate(dt);
    if (cell_leaving())
        return;
    for (auto it = g_cell_pose.begin(); it != g_cell_pose.end();) {
        uint8_t* c = cell_at_checked(it->first);
        if (!c) {
            it = g_cell_pose.erase(it);
            continue;
        }
        cell_move(c, it->second.pos, g_fix_puppet_motion_anim);
        if (g_fix_puppet_motion_anim) {
            const float pos3[3] = {it->second.pos.x, it->second.pos.y, it->second.pos.z};
            const float vel3[3] = {it->second.vel.x, it->second.vel.y, it->second.vel.z};
            const float acc3[3] = {it->second.accel.x, it->second.accel.y, it->second.accel.z};
            auto cues = cell_logic::compute_puppet_motion_cues(pos3, vel3, it->second.moving, dt, vel3, acc3, true);
            write_cell_motion_cues(c, cues);
        }
        memcpy(c + 0x5C, it->second.rot, sizeof it->second.rot);
        *(uint16_t*)(c + 0x48) |= 2; // rotation dirty
        ++it;
    }
    if (g_cell_after_step)
        g_cell_after_step();
    if (modsdk_hooks::has_hooks(SC_HOOK_CELL_STEP)) {
        ScEvCellStep ev{};
        ev.struct_size = static_cast<uint32_t>(sizeof(ev));
        uint8_t* g = cell_game();
        ev.cell_count = (g && skg::readable(g + 0x542C, 4)) ? *(uint32_t*)(g + 0x542C) : 0u;
        ev.dt_seconds = dt;
        ev.is_host = modsdk_hooks::is_host_now() ? 1u : 0u;
        ev.held = 0u;
        modsdk_hooks::dispatch(SC_HOOK_CELL_STEP, &ev);
    }
}

static void* cell_local()
{
    uint8_t* g = cell_game();
    return g ? cell_at(*(uint32_t*)(g + 0x411C)) : nullptr;
}

void mat_to_quat(const float* m, net::Quat& q) // row-major 3x3; unit length, identity for a zero matrix (BUG-0160)
{
    cell_logic::Quat r = cell_logic::mat_to_quat(m);
    q.x = r.x, q.y = r.y, q.z = r.z, q.w = r.w;
}

void quat_to_mat(const net::Quat& q, float* m)
{
    float xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z, xy = q.x * q.y, xz = q.x * q.z, yz = q.y * q.z,
          wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;
    m[0] = 1 - 2 * (yy + zz); m[1] = 2 * (xy - wz);     m[2] = 2 * (xz + wy);
    m[3] = 2 * (xy + wz);     m[4] = 1 - 2 * (xx + zz); m[5] = 2 * (yz - wx);
    m[6] = 2 * (xz - wy);     m[7] = 2 * (yz + wx);     m[8] = 1 - 2 * (xx + yy);
}

// BUG-0271: the local cell or a puppet is still a live cell of a mapped pool (the caller may hold it
// from an earlier frame: g_local, a puppet, read by a command between frames)
bool cell_usable(void* cp)
{
    if (!cp)
        return false;
    return cp == cell_local() || cell_at_checked(cp);
}

const CellGoneStats& cell_gone_stats() { return g_gone; }

static void cell_fill(void* cp, net::PlayerState& st)
{
    uint8_t* c = (uint8_t*)cp;
    if (!cell_usable(cp)) { // BUG-0271: nothing is read, the state says "not in the world"
        g_gone.refused++;
        return;
    }
    auto* pos = (float*)(c + 0x4C);
    st.flags |= net::PF_IN_WORLD;
    if (uint8_t* g0 = cell_game()) // BUG-0519: the world scale this pose is in
        st.scale = *(float*)(g0 + 0x514C);
    st.pos = {pos[0], pos[1], pos[2]};
    mat_to_quat((float*)(c + 0x5C), st.rot);
    auto* tgt = (float*)(c + 0x08);
    net::Vec3 d{tgt[0] - pos[0], tgt[1] - pos[1], tgt[2] - pos[2]};
    if (!*(bool*)(c + 4) && drive::speed(d) > 0.05f)
        st.flags |= net::PF_MOVING;
    auto* vel = (float*)(c + 0x90);
    st.vel = {vel[0], vel[1], vel[2]};
    st.health = (float)*(int*)(c + 0x244);
    st.max_health = 6;
    if (st.health <= 0)
        st.flags |= net::PF_DEAD;
    st.species = *(uint32_t*)(c + 0x58); // transform scale (cell size) travels in the species slot
}

// CreateCellObject asks GetModelKeyForCellResource for the model; the avatar's resource
// ("PlayerCreature") maps to the species picked in the creator, not to the evolved cell the
// player has now. While spawning a puppet the hook answers with the avatar's current model.
typedef skg::ResourceKey*(__cdecl* GetModelKey_t)(skg::ResourceKey*, void*);
static GetModelKey_t o_GetModelKey;
static bool g_force_key;
CALL_GUARD("modes.force_key", g_force_key); // ERL-12: reset on SEH unwind out of CreateCellObject
static skg::ResourceKey g_key;

static void (*g_cell_model_filter)(uint32_t key[3], void* res); // BUG-1257 (cellsync_kin.cpp)

static skg::ResourceKey* __cdecl h_GetModelKey(skg::ResourceKey* ret, void* res)
{
    if (g_force_key) {
        *ret = g_key;
        return ret;
    }
    skg::ResourceKey* r = o_GetModelKey(ret, res);
    if (g_cell_model_filter && r) { // BUG-1257: the game's own answer, a partner's kin may get the partner's cell
        uint32_t k[3] = {r->instance, r->type, r->group};
        g_cell_model_filter(k, res);
        *r = {k[0], k[1], k[2]};
    }
    if (r && modsdk_hooks::has_hooks(SC_HOOK_CELL_MODEL_KEY)) {
        ScEvCellModelKey ev{};
        ev.struct_size = static_cast<uint32_t>(sizeof(ev));
        ev.flags = 0u;
        ev.model_key = {r->instance, r->type, r->group};
        ev.cell_res = res;
        if (modsdk_hooks::dispatch(SC_HOOK_CELL_MODEL_KEY, &ev) == SC_HOOK_MODIFIED)
            *r = {ev.model_key.instance, ev.model_key.type, ev.model_key.group};
    }
    return r;
}

void set_cell_model_filter(void (*fn)(uint32_t key[3], void* res)) { g_cell_model_filter = fn; }

// BUG-0342: a puppet is the cell at its address AND its pool index. Our own cell's level rebuild
// (RebuildLevel 0xE7FD00, the own cell applied at a load) frees every cell and makes the avatar
// first, often at the address the partner's puppet had: by the address alone the new avatar was
// "a puppet", so h_Pair dropped every collision pair of it (no eating, biting or being hit for
// minutes: the players' "ghost").
bool cell_is_puppet(void* c)
{
    auto it = g_cell_ids.find(c);
    if (it == g_cell_ids.end())
        return false;
    return cell_at(it->second) == (uint8_t*)c;
}

// tests (BUG-1243): every partner's puppet cell in this game with the animation it plays (+0x1B0)
std::string cell_puppet_anims()
{
    std::string out;
    char b[96];
    for (auto& [p, idx] : g_cell_ids)
        if (uint8_t* c = cell_at(idx); c == (uint8_t*)p) {
            snprintf(b, sizeof b, "anim puppet %08X anim=%X\n", skg::field<uint32_t>(c, 0), skg::field<uint32_t>(c, 0x1B0));
            out += b;
        }
    return out;
}

static CellTasks g_cell_removals, g_cell_creates, g_cell_kills;
LIFECYCLE_STATE("modes.cell_kills", lifecycle::kSession | lifecycle::kWorld, nullptr,
                [] { g_cell_kills.reset(); }, [] { return g_cell_kills.actions.size(); });
LIFECYCLE_STATE("modes.cell_creates", lifecycle::kSession | lifecycle::kWorld, nullptr,
                [] { g_cell_creates.reset(); }, [] { return g_cell_creates.actions.size(); });
WORLD_STATE("modes.cell_removals", nullptr, [] { g_cell_removals.reset(); },
            [] { return g_cell_removals.actions.size(); });

// The Cell stage was left (an editor, the Creature stage, a load): the pool the puppets lived in is
// rebuilt or gone. Stale entries could match a new cell at the same address and index in the next
// pool (h_SimUpdate would then pose an NPC as the partner); coop.cpp forgets the puppets themselves.
void cell_forget()
{
    g_cell_removals.reset();
    g_cell_creates.reset();
    g_cell_kills.reset();
    g_cell_ids.clear();
    g_cell_pose.clear();
}

void cell_forget_one(void* c)
{
    if (!c)
        return;
    g_cell_ids.erase(c);
    g_cell_pose.erase(c);
}

static uintptr_t cell_pool_base()
{
    auto* g = game::mode_id() == kCell && !cell_leaving() ? cell_game() : nullptr;
    return g ? *(uintptr_t*)(g + 0x1C) : 0;
}

static void drain_cell_creates(void* ticket)
{
    g_cell_creates.drain(ticket, cell_pool_base(), game::stage_epoch(kCell));
}

void cell_create_later(uint32_t id, std::function<void()> create)
{
    g_cell_creates.request(id, cell_pool_base(), game::stage_epoch(kCell), std::move(create),
                           g_host_for_modes->run_outside_frame, drain_cell_creates);
}

static void drain_cell_kills(void* ticket)
{
    g_cell_kills.drain(ticket, cell_pool_base(), game::stage_epoch(kCell));
}

void cell_kill_later(uint32_t idx, std::function<void(uint8_t*)> kill)
{
    g_cell_kills.kill(idx, cell_pool_base(), game::stage_epoch(kCell), cell_at, std::move(kill),
                      g_host_for_modes->run_outside_frame, drain_cell_kills);
}

bool cell_destroy_pending(uint32_t idx)
{
    return !g_cell_removals.actions.empty() &&
           g_cell_removals.pending(idx, cell_pool_base(), game::stage_epoch(kCell));
}

// Reserve the target against other guest actions, but keep transmitting its mirror until death.
uint8_t* cell_action_target(uint32_t idx)
{
    if (cell_destroy_pending(idx) ||
        (!g_cell_kills.actions.empty() && g_cell_kills.pending(idx, cell_pool_base(), game::stage_epoch(kCell))))
        return nullptr;
    return cell_at(idx);
}

static void destroy_cell_now(uint32_t idx, bool loot)
{
    // cell_at checks both halves, including the generation, against mapped pool memory.
    if (!cell_at(idx) || *(uint32_t*)(cell_game() + 0x411C) == idx)
        return;
    if (uintptr_t a = S("Simulator::Cell::DestroyCell")) {
        // The guest hook must not report a mod removal as an eat after deferral (nested-safe depth guard).
        callguard::Depth our_destroy(g_cell_destroy_depth);
        skg::cdecl_call<void>(a, idx, (int)loot, 0.f, 0);
    }
}

static void drain_cells(void* ticket)
{
    g_cell_removals.drain(ticket, cell_pool_base(), game::stage_epoch(kCell));
}

void drain_cells_on_unload()
{
    if (!g_cell_removals.actions.empty())
        drain_cells((void*)g_cell_removals.ticket);
}

void cell_destroy(uint32_t idx, bool loot)
{
    const auto pool = cell_pool_base();
    if (!pool || !idx)
        return;
    if (game::inside_frame()) {
        if (cell_at(idx))
            g_cell_removals.request(idx, pool, game::stage_epoch(kCell), [=] { destroy_cell_now(idx, loot); },
                                    g_host_for_modes->run_outside_frame, drain_cells);
    } else {
        destroy_cell_now(idx, loot);
    }
}

static uint8_t* cell_at_checked(void* cp)
{
    auto it = g_cell_ids.find(cp);
    return it != g_cell_ids.end() && cell_at(it->second) == cp ? (uint8_t*)cp : nullptr;
}

static void ensure_model_hook();
void ensure_cell_model_hook() { ensure_model_hook(); }

static void ensure_model_hook()
{
    if (!o_SimUpdate) {
        uintptr_t a = S("Simulator::Cell::SimUpdate");
        if (a)
            g_host_for_modes->hook_create(g_mod_for_modes, (void*)a, (void*)h_SimUpdate, (void**)&o_SimUpdate);
    }
    if (!o_GetModelKey) {
        uintptr_t a = S("Simulator::Cell::GetModelKeyForCellResource");
        if (a)
            g_host_for_modes->hook_create(g_mod_for_modes, (void*)a, (void*)h_GetModelKey, (void**)&o_GetModelKey);
    }
}

// BUG-0348: the cell broadphase (cCellGame+0x4104, docs/re/cell.md#cell-sap-pending) queues every
// new cell's endpoints in its pending arrays (AddObject 0xBBB290, no bound check; 2 x capacity
// entries each) and empties them only in its sweep, inside SimUpdate. A game that does not run
// SimUpdate (the pause menu) while we create cells (a guest's mirrors churning) wrote past the
// arrays: heap corruption (found when the Cell pools are freed) and a broken endpoint order (the
// ~1024 objects left open of BUG-0337). We create no cell while the pending entries are near full.
static uint32_t g_sap_held;

uint32_t cell_sap_held() { return g_sap_held; }

bool cell_sap_room()
{
    uint8_t* g = cell_game();
    uint8_t* sap = g ? *(uint8_t**)(g + 0x4104) : nullptr;
    if (!sap)
        return true;
    int cap = *(int*)(sap + 4), pend = *(int*)(sap + 0x2C);
    // 2 x cap entries per axis; each new cell takes 2; keep room for the game's own (a level change
    // or loot made by one frame of the game before its sweep)
    if (cap > 0 && pend + 2 + 512 <= 2 * cap)
        return true;
    g_sap_held++;
    return false;
}

// BUG-0455 (the class of BUG-0004): a cell made with a forced model key builds that key's cell model data
// on first use (GetCellModelData 0xE679E0 -> 0xE83E30 -> Editors::cEditor::LoadCreatureData); a key whose
// creation this game does not have yet loads nothing and the game reads the missing data at 0xE83EC8 (read
// 0x9C). A guest mirrored the host's cells of the host's new creation right after the host left its Cell
// editor, before the creation's records arrived. Every forced key is checked first: a cell of an unknown
// creation is not made (cellsync tries again with the next state round, the creation's bundle follows),
// a puppet falls back to the own avatar's model.
static uint32_t g_unknown_models, g_unknown_last;

static bool model_known(const uint32_t key[3])
{
    if (!key[0] || creations::key_known(creations::Key{key[0], key[1], key[2]}))
        return true;
    if (key[0] != g_unknown_last || g_unknown_models % 200 == 0) // (once per key, then rarely)
        g_host_for_modes->log(g_mod_for_modes, SK_INFO,
                              "cell: model %08X/%08X/%08X is not in this game (a creation not received yet): no cell with it "
                              "now (BUG-0455, %u)", key[0], key[1], key[2], g_unknown_models + 1);
    g_unknown_last = key[0];
    g_unknown_models++;
    return false;
}

uint32_t cell_unknown_models() { return g_unknown_models; }

uint32_t cell_create(const net::Vec3& pos, void* res_ref, int level, const uint32_t key[3], const net::Quat* rot)
{
    if (!model_known(key))
        return 0;
    // ERL-08: CreateCellObject (0x00E74A67) indexes a 20-entry .rdata float table [0..19] with
    // only -1 special-cased; preserve -1 sentinel (including 0xFF wire byte) and clamp others to [0, 19].
    if (level == 255)
        level = -1;
    else if (level != -1)
        level = std::clamp(level, 0, 19);
    ensure_model_hook();
    uint8_t* g = cell_game();
    uintptr_t create = S("Simulator::Cell::CreateCellObject");
    if (!g || !res_ref || !create || !cell_sap_room())
        return 0;
    skg::Vector3 p{pos.x, pos.y, pos.z};
    skg::Quaternion q{0, 0, 0, 1};
    if (rot)
        q = {rot->x, rot->y, rot->z, rot->w};
    g_key = {key[0], key[1], key[2]};
    uint32_t idx = 0;
    {
        callguard::Hold force_hold(g_force_key, o_GetModelKey && key[0] != 0);
        // (query, pos, elevation, ref, level, sizeFactor, cellSize 0 = auto, applySize, orientation, collision group -1)
        idx = skg::cdecl_call<uint32_t>(create, *(void**)(g + 0x40FC), &p, 0.f, res_ref, level, 1.f, 0.f, 1,
                                        (void*)&q, -1);
    }
    return cell_at(idx) ? idx : 0;
}

static void* cell_spawn(const net::PlayerState& s, void* local)
{
    ensure_model_hook();
    uint8_t* g = cell_game();
    uint8_t* me = (uint8_t*)local;
    uintptr_t create = S("Simulator::Cell::CreateCellObject");
    if (!g || !me || !create || !cell_sap_room())
        return nullptr;
    // BUG-1796 (VIS-22): convert initial position/size into our world scale and pass initial
    // quaternion so a freshly spawned puppet never flashes unscaled/unrotated for 1 frame.
    const float k = net::SnapshotBuffer::scale_lerp ? cell_logic::partner_scale_k(s.scale, *(float*)(g + 0x514C)) : 1.f;
    skg::Vector3 p{s.pos.x * k, s.pos.y * k, s.pos.z * k};
    net::Quat rot = s.rot;
    float qlen2 = rot.x * rot.x + rot.y * rot.y + rot.z * rot.z + rot.w * rot.w;
    if (!std::isfinite(qlen2) || qlen2 < 1e-6f)
        rot = {0.f, 0.f, 0.f, 1.f};
    skg::Quaternion q{rot.x, rot.y, rot.z, rot.w};
    void* query = *(void**)(g + 0x40FC);
    void* res = *(void**)(me + 0x108);
    // the avatar's own mScale is -1 ("player"); other cells with -1 are not drawn: use the local
    // pool's current level so spike/jaw PvP collisions and NPC hunting stay at compatible scale.
    int scale = 1;
    if (uintptr_t adv = S("Simulator::Cell::GetCurrentAdvectInfo")) {
        int lvl = -1;
        float a, b, c;
        skg::cdecl_call<uint32_t>(adv, &lvl, &a, &b, &c);
        if (lvl >= 0 && lvl < 8)
            scale = lvl;
    }
    g_key = skg::field<skg::ResourceKey>(me, 0xFC);
    uint32_t own[3];
    if (g_model_for_player && g_model_for_player(s.id, 1, own) && model_known(own)) // the player's own cell
        g_key = {own[0], own[1], own[2]};
    uint32_t forced[3] = {g_key.instance, g_key.type, g_key.group};
    if (!model_known(forced)) // (the own avatar's model: known; else the game's own choice for the resource)
        g_key.instance = 0;
    uint32_t idx = 0;
    {
        callguard::Hold force_hold(g_force_key, o_GetModelKey && g_key.instance != 0);
        idx = skg::cdecl_call<uint32_t>(create, query, &p, 0.f, res, scale, 1.f, 1.f, 1, (void*)&q, 0);
    }
    uint8_t* c = cell_at(idx);
    if (!c)
        return nullptr;
    // BUG-0342: entries of puppets that are gone (a level rebuild freed them)
    for (auto it = g_cell_ids.begin(); it != g_cell_ids.end();)
        it = cell_at(it->second) == (uint8_t*)it->first ? std::next(it) : g_cell_ids.erase(it);
    g_cell_ids[c] = idx;
    *(bool*)(c + 0x111) = true; // invulnerable: nobody eats a friend
    *(uint8_t*)(c + 0x354) = 1; // we own the lifetime: not removed outside the local active area
    quat_to_mat(rot, (float*)(c + 0x5C));
    *(uint16_t*)(c + 0x48) |= 2; // rotation dirty
    skg::field<skg::Quaternion>(c, 0x14) = q; // mTargetOrientation
    float size = 0.f;
    memcpy(&size, &s.species, 4);
    if (std::isfinite(size) && size > 0.01f && size < 1000.f) {
        float scaled = size * k;
        if (std::isfinite(scaled) && scaled > 0.01f && scaled < 1000.f) {
            *(float*)(c + 0x58) = scaled;
            *(float*)(c + 0xB4) = scaled; // mTargetSize
        }
    }
    CellPose& pose = g_cell_pose[c];
    pose.pos = {p.x, p.y, p.z};
    pose.vel = {};
    pose.accel = {};
    pose.moving = false;
    pose.last_now = 0.0;
    memcpy(pose.rot, c + 0x5C, sizeof pose.rot);
    return c;
}

static bool g_fix_puppet_level = true;
COOP_FIX("cell.puppet_level", "BUG-0910", g_fix_puppet_level, "cell: a partner's cell in this game follows the players' level, so the host's creatures hunt a guest as they hunt the host");
COOP_FIX("cell.puppet_scale", "BUG-0519", net::SnapshotBuffer::scale_lerp, "cell: the partner's cell is drawn in this game's world scale while a level change rescales either world");
static void cell_drive(void* cp, const net::PlayerState& s_in, drive::State&, double now)
{
    uint8_t* c = (uint8_t*)cp;
    // BUG-0519: the partner's pose is in its own world scale; a level change rescales each world over
    // ~3.5 s at its own moment (docs/re/cell.md#cell-world-scale): draw it in ours (as the mirrors,
    // BUG-0511)
    uint8_t* g = cell_game();
    const float k = net::SnapshotBuffer::scale_lerp && g
                        ? cell_logic::partner_scale_k(s_in.scale, *(float*)(g + 0x514C))
                        : 1.f;
    net::PlayerState sc;
    if (k != 1.f) {
        sc = s_in;
        sc.pos = {s_in.pos.x * k, s_in.pos.y * k, s_in.pos.z * k};
        sc.vel = {s_in.vel.x * k, s_in.vel.y * k, s_in.vel.z * k};
        float sz;
        memcpy(&sz, &s_in.species, 4);
        if (sz > 0.01f && sz < 1000.f) {
            sz *= k;
            memcpy(&sc.species, &sz, 4);
        }
    }
    const net::PlayerState& s = k != 1.f ? sc : s_in;
    // exactly where the remote cell is (interpolated), every frame; the target ahead along its
    // velocity keeps the swimming animation going between our writes
    bool moving = (s.flags & net::PF_MOVING) != 0;
    CellPose& pose = g_cell_pose[cp];
    float frame_dt = (pose.last_now > 0.0 && now > pose.last_now) ? (float)(now - pose.last_now) : (1.f / 60.f);
    cell_move(c, s.pos, g_fix_puppet_motion_anim);
    if (g_fix_puppet_motion_anim) {
        const float pos3[3] = {s.pos.x, s.pos.y, s.pos.z};
        const float vel3[3] = {s.vel.x, s.vel.y, s.vel.z};
        const float pvel3[3] = {pose.vel.x, pose.vel.y, pose.vel.z};
        const float pacc3[3] = {pose.accel.x, pose.accel.y, pose.accel.z};
        auto cues = cell_logic::compute_puppet_motion_cues(pos3, vel3, moving, frame_dt, pvel3, pacc3, true);
        write_cell_motion_cues(c, cues);
        pose.vel = {cues.vel[0], cues.vel[1], cues.vel[2]};
        pose.accel = {cues.accel[0], cues.accel[1], cues.accel[2]};
    } else {
        pose.vel = {};
        pose.accel = {};
    }
    pose.moving = moving;
    pose.last_now = now;
    auto* tgt = (float*)(c + 0x08);
    tgt[0] = s.pos.x + (moving ? s.vel.x * 0.3f : 0.f);
    tgt[1] = s.pos.y + (moving ? s.vel.y * 0.3f : 0.f);
    tgt[2] = s.pos.z;
    *(bool*)(c + 4) = !moving;
    // facing: the rotation itself, not only the target the game turns towards; applied again
    // after the next cell step (h_SimUpdate), before the frame is drawn
    quat_to_mat(s.rot, (float*)(c + 0x5C));
    *(uint16_t*)(c + 0x48) |= 2; // rotation dirty
    pose.pos = s.pos;
    memcpy(pose.rot, c + 0x5C, sizeof pose.rot);
    skg::field<skg::Quaternion>(c, 0x14) = {s.rot.x, s.rot.y, s.rot.z, s.rot.w}; // mTargetOrientation
    *(uint8_t*)(c + 0x354) = 1;
    float size;
    memcpy(&size, &s.species, 4);
    if (size > 0.01f && size < 1000.f) {
        *(float*)(c + 0x58) = size;
        *(float*)(c + 0xB4) = size; // mTargetSize
    }
    // Keep the puppet at the players' level (+0x358). It used to keep the level of the moment it
    // was created: after a few level-ups the host's NPCs judged the partner several levels smaller
    // than them (scale difference 0, IsPrey 0xE68910 says "too small to hunt") and hunted only the
    // host's own cell (docs/re/cell.md 9, docs/known-issues.md history).
    // The game reads the avatar's -1 as the level of the food progress (GetScaleDifference
    // 0xE57400 -> 0xE4EE50); GetCurrentAdvectInfo, which the spawn uses, does not always agree (8
    // for 7 at food 600). Ask the game: the scale difference avatar -> puppet is 2 at the same level.
    uint8_t* av = g ? cell_at(*(uint32_t*)(g + 0x411C)) : nullptr;
    // `coop.fix cell.puppet_level off`: the level of the moment the puppet was made (play_cell's hunt trial, BUG-0910)
    // Keep the local puppet's +0x358 aligned with this game's avatar level so spike/jaw PvP collisions and NPC hunting
    // work even when Cell Rivals players are at different food levels (ACT_GONE swallow validation uses remote_level_for).
    if (uintptr_t diff = S("Simulator::Cell::GetScaleDifference"); av && av != c && diff && g_fix_puppet_level) {
        int d = skg::cdecl_call<int>(diff, av, c); // clamped to 0..4: converges within a few frames
        int lvl = *(int*)(c + 0x358) + 2 - d;
        if (d != 2 && lvl >= 0 && lvl < 32)
            *(int*)(c + 0x358) = lvl;
    }
    *(int*)(c + 0x22C) = -1; // never chase anything
    *(int*)(c + 0x220) = -1; // nor flee
    *(int*)(c + 0x244) = 6;
    *(bool*)(c + 0x111) = true;
    // BUG-1686 / BUG-1793 (GAW-18): clear stale dead/dying flags on active puppets and restore opacity
    // if zeroed by PF_DEAD (without clobbering Together KO translucency >= 0.35f); hide while PF_DEAD.
    if (!(s.flags & net::PF_DEAD)) {
        *(uint8_t*)(c + 0x112) = 0;
        *(uint8_t*)(c + 0x113) = 0;
        if (!(*(float*)(c + 0xA4) >= 0.05f))
            *(float*)(c + 0xA4) = 1.f;
    } else {
        *(float*)(c + 0xA4) = 0.f;
    }
}

static bool cell_alive(void* cp)
{
    auto it = g_cell_ids.find(cp);
    bool ok = it != g_cell_ids.end() && cell_at(it->second) == cp;
    if (!ok && it != g_cell_ids.end())
        g_cell_ids.erase(it);
    return ok;
}

static void cell_despawn(void* cp)
{
    if (!cell_alive(cp))
        return;
    uint32_t idx = g_cell_ids[cp];
    g_cell_ids.erase(cp);
    g_cell_pose.erase(cp);
    *(bool*)((uint8_t*)cp + 0x111) = false;
    cell_destroy(idx); // hp 0 or opacity 0 would only hide it (docs/re/cell.md §5)
}

static float cell_tag(void* cp) { return *(float*)((uint8_t*)cp + 0x58) * 1.2f + 0.5f; }

// ---------------------------------------------------------------- tribe / civilization
// RTS stages have no single avatar: a player is shown as a pointer - the point of the planet
// under their mouse - with the name tag. Both play the same (host) world, so the tribe or the
// cities themselves already exist on every machine.
struct Marker {
    net::Vec3 pos;
    net::Vec3 still{};     // BUG-0380: where it last stood still (a move of 0.5 units starts a new one)
    double moved_at = -1e9; // ... and when it left that point (H->time_seconds)
};
static void marker_moved(Marker* m)
{
    if (net::dist(m->pos, m->still) > 0.5f) {
        m->still = m->pos;
        m->moved_at = g_host_for_modes ? g_host_for_modes->time_seconds() : 0;
    }
}
static Marker g_local_marker;
static bool g_marker_pinned; // tests (coop.marker): the pointer stays where the test put it
void test_pin_marker(bool pin, const net::Vec3& p)
{
    g_marker_pinned = pin;
    if (pin)
        g_local_marker.pos = p;
}
// tests (BUG-1457): the pointer as a game has it before the first mouse move over its window (at the planet's centre)
void test_unplace_marker()
{
    g_marker_pinned = false;
    g_local_marker.pos = {};
    mouse::forget_move();
}

// BUG-1457: in Civ a game's pointer is the planet point under the last mouse move over its window (BUG-0713); a game
// that had none (the lab's guest now and then: no WM_MOUSEMOVE ever reached its window) stayed at (0 0 0), the host
// took the host's capital for that guest's place and sent it only the city citizens there (worldobj `citizen`, 200 m,
// BUG-0476): the guest's camera at another city (its captured one, 430 m off) saw its own citizens walk elsewhere (12
// of 19 without a partner within 15 m, civ_own_species lab 20261122-194210). On: until the first mouse move, the point
// under the centre of the game window (where its camera looks). Off: (0 0 0) until the mouse moves (0.7.16).
static bool g_civ_pointer_view_fix = true;
COOP_FIX("civ.pointer_view", "BUG-1457", g_civ_pointer_view_fix,
         "civ: before the first mouse move over the game, a player is where its camera looks (the host sends the citizens of the city it looks at)");

static void* noun_manager()
{
    uintptr_t get = S("Simulator::cGameNounManager::Get");
    return get ? skg::cdecl_call<void*>(get) : nullptr;
}

// a point on the planet surface of the player's community (sets the ray-cast sphere radius); *is_civ: it is a Civ city
static bool rts_anchor(net::Vec3& p, bool* is_civ = nullptr)
{
    if (is_civ)
        *is_civ = false;
    uint32_t mode = game::mode_id();
    if (mode != kTribe && mode != kCiv)
        return false;
    void* nm = noun_manager();
    if (!nm)
        return false;
    if (mode == kTribe) {
        void* tribe = skg::field<void*>(nm, 0x70);
        if (tribe && skg::readable(tribe, 0x130)) {
            auto v = skg::field<skg::Vector3>(tribe, 0x124);
            p = {v.x, v.y, v.z};
            return drive::speed(p) > 1;
        }
        return false;
    }
    // BUG-1552: strictly gate GetPlayerCivilization on kCiv so kTribe with null mPlayerTribe never crashes in Sim_GameData_Filter
    uintptr_t f = S("Simulator::cGameNounManager::GetPlayerCivilization");
    void* civ = f ? skg::thiscall<void*>(f, nm) : nullptr;
    if (civ && skg::readable(civ, 0xA8)) {
        void** b = skg::field<void**>(civ, 0x9C); // mCities (vector begin)
        void** e = skg::field<void**>(civ, 0xA0);
        if (b && e > b && skg::readable(b, 4) && *b && skg::readable(*b, 0x130)) {
            auto v = skg::field<skg::Vector3>(*b, 0x124);
            p = {v.x, v.y, v.z};
            if (is_civ)
                *is_civ = true;
            return drive::speed(p) > 1;
        }
    }
    return false;
}

// tests (BUG-0223): frames in which Tribe's / Civ's local entity is null, as when the anchor city
// cannot be read for a moment
static int g_test_null_frames;
static bool g_test_null_now;
void test_null_local(int frames) { g_test_null_frames = frames; }
void test_tick()
{
    g_test_null_now = g_test_null_frames > 0;
    if (g_test_null_now)
        g_test_null_frames--;
}

static void* rts_local()
{
    if (g_test_null_now)
        return nullptr;
    net::Vec3 a;
    return rts_anchor(a) ? &g_local_marker : nullptr;
}

// planet point under a client-window pixel (ray from the game camera against the planet sphere)
static bool screen_point_on_planet(HWND w, void* viewer, uintptr_t ray, float sx, float sy, float R, net::Vec3& out)
{
    // BUG-1796 (VIS-07): scale client window coordinates to the render viewport (borderless / scaled windows).
    RECT rc{};
    if (GetClientRect(w, &rc) && rc.right > 0 && rc.bottom > 0) {
        float vpx = 0.f, vpy = 0.f, vpw = 0.f, vph = 0.f;
        uint8_t* cam = skg::readable((uint8_t*)viewer + 0x170, 4) ? skg::field<uint8_t*>(viewer, 0x170) : nullptr;
        if (cam && skg::readable(cam, 0x88)) {
            uint32_t x = *(uint32_t*)(cam + 0x78);
            uint32_t y = *(uint32_t*)(cam + 0x7C);
            uint32_t vw = *(uint32_t*)(cam + 0x80);
            uint32_t vh = *(uint32_t*)(cam + 0x84);
            if (vw > 0 && vh > 0 && vw <= 16384 && vh <= 16384) {
                vpx = (float)x;
                vpy = (float)y;
                vpw = (float)vw;
                vph = (float)vh;
            }
        }
        if (vpw <= 0.f || vph <= 0.f) {
            int sw = 0, sh = 0;
            g_host_for_modes->screen_size(&sw, &sh);
            if (sw > 0 && sh > 0) {
                vpw = (float)sw;
                vph = (float)sh;
            }
        }
        if (vpw > 0.f && vph > 0.f) {
            sx = vpx + sx * vpw / (float)rc.right;
            sy = vpy + sy * vph / (float)rc.bottom;
        }
    }
    skg::Vector3 o{}, d{};
    if (!skg::thiscall<bool>(ray, viewer, sx, sy, &o, &d))
        return false;
    float dl = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
    if (dl < 1e-6f)
        return false;
    d.x /= dl; d.y /= dl; d.z /= dl;
    float b = o.x * d.x + o.y * d.y + o.z * d.z;
    float c = o.x * o.x + o.y * o.y + o.z * o.z - R * R;
    float disc = b * b - c;
    if (disc < 0)
        return false;
    float t = -b - std::sqrt(disc);
    if (t < 0)
        t = -b + std::sqrt(disc);
    if (t < 0)
        return false;
    out = {o.x + d.x * t, o.y + d.y * t, o.z + d.z * t};
    return true;
}

// planet point under the mouse (falling back to the viewport center when the cursor is off-planet / over HUD: BUG-1874)
static bool mouse_on_planet(net::Vec3& out)
{
    net::Vec3 anchor;
    if (!rts_anchor(anchor))
        return false;
    HWND w = (HWND)g_host_for_modes->game_window();
    if (!w)
        return false;
    RECT rc{};
    const bool has_rc = GetClientRect(w, &rc) && rc.right > 0 && rc.bottom > 0;
    POINT pt{};
    bool used_center = false;
    // BUG-0713 (class BUG-0429): where the pointer last moved over the game window (mouse.h), not the screen cursor
    // in another program (input.window off: GetCursorPos)
    int mx = 0, my = 0;
    if (mouse::g_window_input) {
        mouse::install(w);
        if (!mouse::last_move(mx, my)) {
            // BUG-1457 (civ.pointer_view) / BUG-1796 (VIS-07): no move yet: centre of the window (Civ and Tribe)
            if (!g_civ_pointer_view_fix || !has_rc)
                return false;
            mx = rc.right / 2;
            my = rc.bottom / 2;
            used_center = true;
        }
        pt = {mx, my};
    } else if (!GetCursorPos(&pt) || !ScreenToClient(w, &pt)) {
        if (!g_civ_pointer_view_fix || !has_rc)
            return false;
        pt = {rc.right / 2, rc.bottom / 2};
        used_center = true;
    }
    uintptr_t mmget = S("App::IGameModeManager::Get"), ray = S("App::cViewer::GetCameraToPoint");
    void* mm = mmget ? skg::cdecl_call<void*>(mmget) : nullptr;
    void* viewer = mm ? skg::vcall<void*>(mm, 0x58 / 4) : nullptr;
    if (!viewer || !ray)
        return false;
    const float R = drive::speed(anchor);
    if (screen_point_on_planet(w, viewer, ray, (float)pt.x, (float)pt.y, R, out))
        return true;
    // BUG-1874: when the cursor sits over sky, HUD, or minimap while the player pans with WASD/minimap,
    // keep the RTS view sphere anchored to where the camera looks rather than freezing it far away.
    if (!used_center && g_civ_pointer_view_fix && has_rc)
        return screen_point_on_planet(w, viewer, ray, rc.right * 0.5f, rc.bottom * 0.5f, R, out);
    return false;
}

static void rts_fill(void* m, net::PlayerState& st)
{
    Marker* mk = (Marker*)m;
    net::Vec3 p;
    if (mk == &g_local_marker && !g_marker_pinned && mouse_on_planet(p))
        mk->pos = p;
    marker_moved(mk);
    st.flags |= net::PF_IN_WORLD;
    st.pos = mk->pos;
}

static void* rts_spawn(const net::PlayerState& s, void*)
{
    auto* m = new Marker;
    m->pos = s.pos;
    return m;
}

static void rts_drive(void* m, const net::PlayerState& s, drive::State&, double)
{
    ((Marker*)m)->pos = s.pos;
    marker_moved((Marker*)m);
}
static void rts_despawn(void* m) { delete (Marker*)m; }
static float rts_tag(void*) { return 0.5f; }

bool rts_marker_moving(const Adapter* a, void* e, double within)
{
    if (!a || !e || a->fill != rts_fill || !g_host_for_modes)
        return false;
    return g_host_for_modes->time_seconds() - ((Marker*)e)->moved_at < within;
}

double rts_marker_still(const Adapter* a, void* e)
{
    if (!a || !e || a->fill != rts_fill || !g_host_for_modes)
        return -1;
    return g_host_for_modes->time_seconds() - ((Marker*)e)->moved_at;
}

static const Adapter kAdapters[] = {
    {"Tribe", kTribe, nullptr, false, rts_local, rts_fill, rts_spawn, rts_drive, rts_despawn, rts_tag},
    {"Civilization", kCiv, nullptr, false, rts_local, rts_fill, rts_spawn, rts_drive, rts_despawn, rts_tag},
    {"Cell", kCell, nullptr, false, cell_local, cell_fill, cell_spawn, cell_drive, cell_despawn, cell_tag, cell_alive, true},
    {"Creature", kCreature, nullptr, false, creature_local, creature_fill, creature_spawn, creature_drive, creature_despawn, creature_tag, game::creature_listed},
    // adventures are not saves: every player starts the same adventure, puppets meet inside it
    {"Adventure", kScenario, adventure_place, true, scenario_local, creature_fill, scenario_spawn, scenario_drive, creature_despawn, creature_tag, game::creature_listed},
    {"Space", kSpace, space_place, false, space_local, space_fill, space_spawn, space_drive, space_despawn, space_tag, space_alive},
};

net::Vec3 entity_pos(const Adapter* a, void* e)
{
    net::PlayerState st;
    if (a && e)
        a->fill(e, st);
    return st.pos;
}

const Adapter* for_mode(uint32_t mode)
{
    for (auto& a : kAdapters)
        if (a.mode == mode)
            return &a;
    return nullptr;
}

const char* mode_name(uint32_t m)
{
    switch (m) {
    case kCell: return "Cell";
    case kCreature: return "Creature";
    case kTribe: return "Tribe";
    case kCiv: return "Civilization";
    case kSpace: return "Space";
    case kEdit: case kEditor: return "Editor";
    case kLoad: return "Loading";
    case kScenario: return "Adventure";
    case kMenu: return "Galaxy menu";
    case 0: return "-";
    default: return "other";
    }
}

// BUG-0258: after the live Creature -> Tribe change the game's name reads "snapshot.spo" until the
// next save; the planet before it is still the one played (world_name.h)
static bool g_snapshot_name_fix = true;
COOP_FIX("world.snapshot_name", "BUG-0258", g_snapshot_name_fix, "world: a host whose save name reads snapshot.spo after the Tribe intro keeps its planet's place");
static std::mutex g_world_name_mx;
static world_name::State g_world_name;

std::string raw_world_name()
{
    uintptr_t a = g_host_for_modes ? g_host_for_modes->sym("SporeCoop::CurrentGameName") : 0;
    if (!a)
        return {};
    const char16_t* b = skg::field<const char16_t*>((void*)a, 0);
    const char16_t* e = skg::field<const char16_t*>((void*)a, 4);
    if (!b || e < b || e - b > 260 || !skg::readable(b, (e - b) * 2))
        return {};
    // UTF-8, the way world.cpp names the files it sends: a player may type any name for a new planet
    // ("Земля"), and the save file has that name. Non-ASCII letters used to become '_', so the host did
    // not find the file of the planet it played and sent another one (docs/07-modes.md 7.2).
    int n = WideCharToMultiByte(CP_UTF8, 0, (const wchar_t*)b, (int)(e - b), nullptr, 0, nullptr, nullptr);
    std::string out(n > 0 ? n : 0, 0);
    if (n > 0)
        WideCharToMultiByte(CP_UTF8, 0, (const wchar_t*)b, (int)(e - b), out.data(), n, nullptr, nullptr);
    return out;
}

std::string current_world_name()
{
    std::string raw = raw_world_name();
    std::lock_guard<std::mutex> lk(g_world_name_mx);
    return world_name::effective(g_world_name, raw, g_snapshot_name_fix);
}

// once per frame: the memory follows the game; every change of the game's own name is logged
// (BUG-0258: when "snapshot.spo" comes and goes)
static uint32_t modsdk_stage_of(uint32_t m) noexcept
{
    switch (m) {
    case kCell: return SC_STAGE_CELL;
    case kCreature: return SC_STAGE_CREATURE;
    case kTribe: return SC_STAGE_TRIBE;
    case kCiv: return SC_STAGE_CIV;
    case kSpace: return SC_STAGE_SPACE;
    case kScenario: return SC_STAGE_ADVENTURE;
    case kEdit:
    case kEditor: return SC_STAGE_EDITOR;
    case kLoad: return SC_STAGE_LOAD;
    case kMenu: return SC_STAGE_MENU;
    default: return SC_STAGE_NONE;
    }
}

static bool g_ed_res_seen = false;
static uint32_t g_ed_res_model_type = 0u;
static ScResourceKey g_ed_res_key{};
static uint8_t g_ed_res_saved = 0u;

void note_editor_result(uint32_t model_type, uint32_t inst, uint32_t type, uint32_t grp, bool cancelled)
{
    g_ed_res_seen = true;
    g_ed_res_model_type = model_type;
    g_ed_res_key = {inst, type, grp};
    g_ed_res_saved = cancelled ? 0u : 1u;
}

void world_name_tick()
{
    static std::string seen;
    static bool s_in_editor = false;
    static uint32_t s_prev_stage = SC_STAGE_NONE;
    static uint32_t s_editor_id = 0u;
    static ScResourceKey s_entry_key{};
    static ScResourceKey s_last_key{};
    const uint32_t cur_mode = game::mode_id();
    const bool is_editor_now = (cur_mode == kEdit || cur_mode == kEditor);
    auto sample_editor = [&](uint32_t& out_ed_id, ScResourceKey& out_key) {
        if (uintptr_t ep = S("Editors::cEditor::ptr"); ep && skg::readable((const void*)ep, 4)) {
            void* ed = *(void**)ep;
            if (ed && skg::readable(ed, 0x1D0)) {
                // Verified EP1 cEditor + 0x98 = mpEditorModel (+0x58 = modelType), + 0x1CC = mpEditorRequest (+0x10..+0x18 = key).
                void* em = skg::field<void*>(ed, 0x98);
                if (em && skg::readable(em, 0x5C)) {
                    const uint32_t mt = skg::field<uint32_t>(em, 0x58);
                    if (mt != 0u)
                        out_ed_id = mt;
                }
                void* req = skg::field<void*>(ed, 0x1CC);
                if (req && skg::readable(req, 0x1C)) {
                    ScResourceKey rk{skg::field<uint32_t>(req, 0x10),
                                     skg::field<uint32_t>(req, 0x14),
                                     skg::field<uint32_t>(req, 0x18)};
                    if (rk.instance != 0u)
                        out_key = rk;
                }
            }
        }
    };
    if (!s_in_editor && is_editor_now) {
        s_in_editor = true;
        s_editor_id = cur_mode;
        s_entry_key = {};
        s_last_key = {};
        g_ed_res_seen = false;
        g_ed_res_model_type = 0u;
        g_ed_res_key = {};
        g_ed_res_saved = 0u;
        sample_editor(s_editor_id, s_entry_key);
        s_last_key = s_entry_key;
        if (modsdk_hooks::has_hooks(SC_HOOK_EDITOR_ENTER)) {
            ScEvEditorEnter ev{};
            ev.struct_size = static_cast<uint32_t>(sizeof(ev));
            ev.editor_id = s_editor_id;
            ev.stage = s_prev_stage;
            ev.is_host = modsdk_hooks::is_host_now() ? 1u : 0u;
            modsdk_hooks::dispatch(SC_HOOK_EDITOR_ENTER, &ev);
        }
    } else if (s_in_editor && is_editor_now) {
        sample_editor(s_editor_id, s_last_key);
    } else if (s_in_editor && !is_editor_now) {
        s_in_editor = false;
        if (modsdk_hooks::has_hooks(SC_HOOK_EDITOR_EXIT)) {
            ScEvEditorExit ev{};
            ev.struct_size = static_cast<uint32_t>(sizeof(ev));
            ev.editor_id = (g_ed_res_seen && g_ed_res_model_type != 0u) ? g_ed_res_model_type : s_editor_id;
            if (g_ed_res_seen) {
                ev.saved = g_ed_res_saved;
                ev.creation_key = g_ed_res_key;
            } else {
                const bool key_changed =
                    s_last_key.instance != 0u &&
                    (s_last_key.instance != s_entry_key.instance ||
                     s_last_key.type != s_entry_key.type ||
                     s_last_key.group != s_entry_key.group);
                ev.saved = key_changed ? 1u : 0u;
                ev.creation_key = s_last_key;
            }
            modsdk_hooks::dispatch(SC_HOOK_EDITOR_EXIT, &ev);
        }
        s_editor_id = 0u;
        s_entry_key = {};
        s_last_key = {};
        g_ed_res_seen = false;
    }
    if (!is_editor_now && cur_mode != 0u && cur_mode != kLoad)
        s_prev_stage = modsdk_stage_of(cur_mode);

    std::string raw = raw_world_name();
    std::string eff;
    {
        std::lock_guard<std::mutex> lk(g_world_name_mx);
        eff = world_name::effective(g_world_name, raw, g_snapshot_name_fix);
    }
    if (raw != seen) {
        if (g_host_for_modes && g_mod_for_modes)
            g_host_for_modes->log(g_mod_for_modes, SK_INFO, "world: the game's save name is now '%s' (mode %08X; the place uses '%s')",
                                  raw.c_str(), game::mode_id(), eff.c_str());
        seen = raw;
    }
}

uint32_t current_place(const Adapter* a)
{
    if (a && a->place)
        return a->place();
    return current_world();
}

uint32_t current_world()
{
    std::string n = current_world_name();
    return n.empty() ? 0 : net::crc32_update(0, (const uint8_t*)n.data(), n.size());
}

} // namespace modes

const SkHost* g_host_for_modes;
SkMod* g_mod_for_modes;
