// WP-K (BUG-1303): a partner in an editor of its own is shown in the game's cocoon (cocoon.h).
#include "cocoon.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <vector>

#include "creations.h"
#include "fixes.h"
#include "game.h"
#include "lifecycle.h"
#include "modes.h"
#include "net/interp.h"

namespace cocoon {
namespace {
const SkHost* H;
SkMod* M;

bool g_on = true;
COOP_FIX("creature.cocoon", "BUG-1303", g_on,
         "creature: a partner in an editor of its own stays in the game's cocoon where it stood and comes out with its new body (it disappeared before)");

constexpr double kEnterSeconds = 2.4;  // gen_evolve_cocoon, then the hold (the fork's runtime, 2026-11-12)
constexpr double kShellEvery = 1.8;    // the woven shell lasts ~2 s: the next one before it fades
constexpr double kGlowAgain = 0.5;     // the glow is made again this soon after it faded
constexpr double kBodyWait = 15.0;     // back with a new design: until the puppet wears it, this long at most
constexpr double kNoDesignWait = 6.0;  // back and no new design (left with the red cross): this long
constexpr double kEmergeSeconds = 2.5; // the emerge animation plays where the cocoon stood, then the driving goes on
constexpr float kShrunk = 0.12f;       // the creature's size inside (the fork's BUG-9181: nothing shows through the shell)
constexpr float kShellFits = 0.9f;     // the shell at scale 1 holds a creature of bounding radius ~0.9 (fork, 2026-11-13)
constexpr float kDrift = 0.2f;         // a held body moved farther than this from its spot is put back

enum Phase : int { kNone = 0, kEnter = 1, kHold = 2, kWait = 3, kEmerge = 4 };
const char* phase_name(int p)
{
    static const char* n[] = {"none", "enter", "hold", "wait", "emerge"};
    return p >= 0 && p <= 4 ? n[p] : "?";
}

// a world effect of ours and the mode / world it was made in: called (IsActive, Stop, Release) only while this game is
// still there; after a change the game tore it down and the pointer is dropped (effects.cpp, BUG-0451 review item 7)
using Fx = FxHandle;
bool fx_here(const Fx& f) { return fx_in_world(f, game::mode_id(), modes::current_world()); }
void fx_end(Fx& f, bool stop)
{
    release_fx_handle(f, game::mode_id(), modes::current_world(), stop, game::effect_active, game::stop_world_effect,
                      game::release_world_effect);
}

struct Cocoon {
    int phase = kNone;
    uint32_t owner_serial = 0; // BUG-2223: slot incarnation (join_serial) that owns this cocoon
    double at = 0;       // when the phase began
    double played = 0;   // the last play of the hold animation
    double shell_at = -1e9, glow_at = -1e9;
    Fx glow;             // crg_cocoon_hold, ours to stop and release
    void* puppet = nullptr; // the body in it (a new body of the partner is a new puppet: it goes in too)
    uint32_t body0 = 0;  // the species the puppet wore when it went in
    float size = 0;      // the body's scale before it was shrunk (given back as it comes out)
    float radius = 0;    // the bounding radius of the first body: the shell keeps that size
    net::Vec3 spot;      // where it went in: every shell there, every body held there (fork BUG-9194)
    net::Quat rot;
    // tests (coop.cocoon): the game's own state read back right after the mod's plays
    uint32_t seen_hold = 0, seen_emerge = 0, emerged_body = 0;
    int hatch = -1;      // the burst an active effect right after it was made (1), not made (0)
    float scale_out = 0; // the body's scale as the game has it when the cocoon ended
};
std::map<uint8_t, Cocoon> g_c;
std::map<uint8_t, Cocoon> g_last; // tests (coop.cocoon): each partner's last finished cocoon (no pointers used)
std::vector<Fx> g_once; // shells and bursts: released once they ended
FxDisposalQueue g_pending_fx; // BUG-2220: detached COM effects awaiting safe game-phase stop & release
SlotTable g_slots;            // BUG-2223: per-slot occupant incarnation tracking
uint32_t g_wraps, g_new_bodies, g_emerges, g_emerges_new, g_waited_out, g_shells, g_glows, g_dropped;
// CORRECTION of the fork's note (lab lane 6, 2026-11-19, GOG 2024): cCreatureBase::PlayAnimation answers 0 for the three
// cocoon animations on the Creature stage's avatar and puppets (a known one, 0265D18B, answers 259 and plays), so does
// AnimatedCreature::PlayAnimation 0xA0C5D0: they are not in the creature's animation set there. The body is shrunk
// inside the shell instead (its pose is held: no walk or idle shows through); the plays are asked once per game and
// dropped after the game's first 0 (no call every second for nothing). docs/re/creature.md#creature-cocoon.
int g_anims = -1; // -1 not asked yet, 0 the game has none, 1 played
uint32_t g_anim_plays;
bool play(void* p, uint32_t anim)
{
    if (g_anims == 0)
        return false;
    g_anim_plays++;
    int r = game::play_animation(p, anim, -1, true);
    if (g_anims < 0) {
        g_anims = r ? 1 : 0;
        H->log(M, SK_INFO, "cocoon: the game %s the cocoon animation %08X (answer %d) (BUG-1303)", r ? "plays" : "does not play",
               anim, r);
    }
    return r != 0;
}
// one of the game's cocoon effects at `at`, its up (local z) along the planet's up there (with the world's z the effects
// lay on their side, fork 2026-11-12); the 3x3 holds the local axes as rows (the fork's runtime check)
void* effect_at(const net::Vec3& at, uint32_t id, float scale)
{
    float len = std::sqrt(at.x * at.x + at.y * at.y + at.z * at.z);
    if (!(len > 1.f))
        len = 1.f;
    const float u[3] = {at.x / len, at.y / len, at.z / len};
    float r[3] = {u[1], -u[0], 0.f};
    float rl = std::sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
    if (rl < 1e-3f) {
        r[0] = 1.f, r[1] = 0.f, r[2] = 0.f;
        rl = 1.f;
    }
    for (float& v : r)
        v /= rl;
    const float fw[3] = {u[1] * r[2] - u[2] * r[1], u[2] * r[0] - u[0] * r[2], u[0] * r[1] - u[1] * r[0]};
    uint8_t xf[0x44] = {};
    // BUG-1774 (VIS-02): Transform.flags bits 0..2 = hasOffset | hasScale | hasRotation; leaving 0 makes Spore ignore rotation & scale.
    *(uint16_t*)xf = 7;
    float* f = (float*)(xf + 4);
    f[0] = at.x, f[1] = at.y, f[2] = at.z;
    f[3] = scale;
    float* m = f + 4;
    const float* axes[3] = {r, fw, u};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            m[i * 3 + j] = axes[i][j];
    return game::create_world_effect(id, xf);
}

float shell_scale(const Cocoon& c)
{
    const float r = c.radius;
    return std::isfinite(r) && r > 0 ? std::clamp(r / kShellFits, 0.8f, 4.f) : 1.f;
}

Fx make(const Cocoon& c, uint32_t id)
{
    Fx f;
    f.fx = effect_at(c.spot, id, shell_scale(c));
    if (f.fx) {
        f.mode = game::mode_id();
        f.world = modes::current_world();
        f.id = id;
    }
    return f;
}

bool once(const Cocoon& c, uint32_t id)
{
    Fx f = make(c, id);
    if (f.fx) {
        g_once.push_back(f);
        if (id == kFxShell)
            g_shells++;
    }
    return f.fx && game::effect_active(f.fx);
}

void shell(Cocoon& c, double now)
{
    once(c, kFxShell);
    c.shell_at = now;
}

void glow(Cocoon& c, double now)
{
    fx_end(c.glow, true);
    c.glow = make(c, kFxGlow);
    c.glow_at = now;
    if (c.glow.fx)
        g_glows++;
}

uint32_t anim_now(void* p)
{
    uint32_t a = 0;
    return p && game::drawn_state(p, nullptr, &a) ? a : 0;
}

// (game::place: no teleport mark, which restarts the creature's animation with the locomotion's idle, BUG-0360)
void hold_at_spot(void* p, const Cocoon& c)
{
    if (net::dist(game::position(p), c.spot) > kDrift)
        game::place(p, c.spot, c.rot);
}

void shrink(void* p, Cocoon& c, float k)
{
    if (!(c.size > 0)) {
        c.size = game::scale(p);
        if (!(c.size > 0) || !std::isfinite(c.size))
            c.size = 1.f;
    }
    const float want = c.size * k;
    if (std::fabs(game::scale(p) - want) > 0.002f)
        game::set_scale(p, want);
}

// body p goes into the cocoon. fresh: the partner just went into its editor (the curl in, then the hold); else a body
// already inside (a new body of the partner: shrunk at once, the hold pose, the glow)
void wrap(uint8_t id, void* p, Cocoon& c, double now, bool fresh)
{
    if (fresh) {
        c.spot = game::position(p);
        c.rot = game::orientation(p);
        c.radius = game::bounding_radius(p);
        c.body0 = game::species_instance(p);
        c.phase = kEnter;
        c.at = now;
        g_wraps++;
    } else {
        g_new_bodies++;
        game::teleport(p, c.spot, c.rot); // (a new body is made where the partner is now: into the same cocoon)
    }
    // BUG-1714 (CRE-20): release pose hold on any previous puppet before replacing c.puppet
    if (c.puppet && c.puppet != p)
        game::hold_pose(c.puppet, false);
    c.puppet = p;
    if (fresh) {
        c.size = 0; // captured from the unshrunk body in shrink()
    } else {
        // Re-wrap: only adopt the new puppet's scale if it is clearly unshrunk; never capture an already-shrunk scale.
        float sc = game::scale(p);
        if (!(c.size > 0) || (std::isfinite(sc) && sc > c.size * (kShrunk * 2.f)))
            c.size = (std::isfinite(sc) && sc > 0) ? sc : (c.size > 0 ? c.size : 1.f);
    }
    game::hold_pose(p, true);
    play(p, fresh ? kAnimEnter : kAnimHold);
    c.played = now;
    if (!fresh) {
        shrink(p, c, kShrunk);
        c.seen_hold = anim_now(p);
    }
    if (now - c.shell_at >= kShellEvery || fresh)
        shell(c, now);
    if (!fresh)
        glow(c, now);
    H->log(M, SK_INFO, "cocoon: partner %u %s (body %p species %08X, radius %.2f, at %.1f %.1f %.1f) (BUG-1303)", id,
           fresh ? "goes into the cocoon" : "has a new body: it goes into the same cocoon", p, game::species_instance(p),
           c.radius, c.spot.x, c.spot.y, c.spot.z);
}

// inside: the shell laid again in time, the glow made again when it faded, the hold pose played again
void keep(void* p, Cocoon& c, double now)
{
    hold_at_spot(p, c);
    shrink(p, c, kShrunk);
    if (now - c.shell_at >= kShellEvery)
        shell(c, now);
    if ((!c.glow.fx || !fx_here(c.glow) || !game::effect_active(c.glow.fx)) && now - c.glow_at >= kGlowAgain)
        glow(c, now);
    // the hold played again when the game has left it (its idle refresh is held, a sync or a received animation may
    // still play another one), at most once a second; a running hold is not restarted
    uint32_t a = anim_now(p);
    if (g_anims != 0 && a != kAnimHold && now - c.played >= 1.0) {
        play(p, kAnimHold);
        c.played = now;
        a = anim_now(p);
    }
    if (a)
        c.seen_hold = a;
}

void release(uint8_t id, bool grow)
{
    auto it = g_c.find(id);
    if (it == g_c.end())
        return;
    Cocoon& c = it->second;
    fx_end(c.glow, true);
    if (c.puppet && game::creature_listed(c.puppet)) {
        game::hold_pose(c.puppet, false);
        if (grow && c.size > 0)
            game::set_scale(c.puppet, c.size);
        c.scale_out = game::scale(c.puppet);
    } else if (c.puppet)
        game::hold_pose(c.puppet, false); // (only the list entry: never a call on a freed body)
    c.glow = {};
    g_last[id] = c;
    g_c.erase(it);
}

void extract_session_fx()
{
    // BUG-2220: detach live COM effect handles from active cocoon state into g_pending_fx before reset_all()
    // runs (including Disconnect with game_ok=false), so deferred teardown stops and releases them once.
    for (auto& [id, c] : g_c) {
        g_pending_fx.enqueue(c.glow);
        if (c.puppet)
            game::hold_pose(c.puppet, false);
    }
    g_pending_fx.enqueue_all(g_once);
    g_dropped += (uint32_t)g_c.size();
    g_c.clear();
    g_last.clear();
}
void flush_pending_fx()
{
    g_pending_fx.drain(game::mode_id(), modes::current_world(), game::effect_active, game::stop_world_effect,
                       game::release_world_effect);
}
void release_session_fx()
{
    // BUG-1714 (CRE-19) / BUG-2220: extract any remaining live COM effects and stop/release them in a valid phase.
    extract_session_fx();
    flush_pending_fx();
}
void detach_partner(uint8_t id)
{
    auto it = g_c.find(id);
    if (it == g_c.end())
        return;
    g_pending_fx.enqueue(it->second.glow);
    if (it->second.puppet)
        game::hold_pose(it->second.puppet, false);
    g_c.erase(it);
}
void on_player_detach(const lifecycle::Ctx& c)
{
    // BUG-1714 (CRE-20) / BUG-2223: detach departing or replaced slot synchronously before any
    // replaceable needs_game hook so same-pass Leave+Join reuse never preserves an old cocoon.
    if (c.event == lifecycle::kPlayerLeave) {
        detach_partner(c.player);
        g_slots.on_leave(c.player, c.join_serial);
    } else if (c.event == lifecycle::kPlayerJoin) {
        g_slots.on_join(c.player, c.join_serial);
        auto it = g_c.find(c.player);
        if (it != g_c.end() && !g_slots.matches(c.player, it->second.owner_serial))
            detach_partner(c.player);
    }
}
void reset_all()
{
    // lifecycle reset: mod state only (no game calls): extract live effect handles for deferred disposal
    extract_session_fx();
}
size_t held_n() { return g_c.size() + g_once.size(); }
LIFECYCLE_HOOK("cocoon.session_extract", lifecycle::kSessionEnd | lifecycle::kWorldChange, -60,
               [](const lifecycle::Ctx& c) {
                   extract_session_fx();
                   if (c.event == lifecycle::kSessionEnd)
                       g_slots.reset();
               },
               false);
LIFECYCLE_HOOK("cocoon.session_end_fx", lifecycle::kSessionEnd, -50, [](const lifecycle::Ctx&) { flush_pending_fx(); }, true);
LIFECYCLE_HOOK("cocoon.world_change_fx", lifecycle::kWorldChange, -50, [](const lifecycle::Ctx&) { flush_pending_fx(); }, true); // BUG-1858
LIFECYCLE_HOOK("cocoon.player_detach", lifecycle::kPlayerLeave | lifecycle::kPlayerJoin, -40, on_player_detach, false);
LIFECYCLE_HOOK("cocoon.player_fx", lifecycle::kPlayerLeave | lifecycle::kPlayerJoin, 0,
               [](const lifecycle::Ctx&) { flush_pending_fx(); }, true);
LIFECYCLE_STATE("cocoon.partners", lifecycle::kSession | lifecycle::kWorld, nullptr, reset_all, held_n);

} // namespace

void init(const SkHost* host, SkMod* mod)
{
    H = host;
    M = mod;
}

bool on() { return g_on; }
bool active(uint8_t id)
{
    auto it = g_c.find(id);
    return it != g_c.end() && g_slots.matches(id, it->second.owner_serial);
}

bool editing(uint8_t id, void* p, double now)
{
    if (!g_on || !p) {
        if (g_c.count(id))
            release(id, true);
        return false;
    }
    auto it = g_c.find(id);
    if (it != g_c.end() && !g_slots.matches(id, it->second.owner_serial)) {
        detach_partner(id);
        flush_pending_fx();
        it = g_c.end();
    }
    if (it == g_c.end()) {
        Cocoon& c = g_c[id];
        c.owner_serial = g_slots.current_or_bind(id);
        wrap(id, p, c, now, true);
        return true;
    }
    Cocoon& c = it->second;
    if (c.puppet != p) { // a new body while it edits
        wrap(id, p, c, now, false);
        c.phase = kHold;
        c.at = now;
        return true;
    }
    if (c.phase == kWait || c.phase == kEmerge) { // into its editor again before it came out
        if (c.phase == kEmerge) {
            shrink(p, c, kShrunk);
            game::hold_pose(p, true);
        }
        c.phase = kHold;
        c.at = now;
        c.played = -1e9;
    }
    if (c.phase == kEnter) {
        hold_at_spot(p, c);
        // the curl in: the creature shrinks with it, one shell laid again in time (fork BUG-9194: no second cocoon)
        const float t = (float)std::clamp((now - c.at) / kEnterSeconds, 0.0, 1.0);
        shrink(p, c, 1.f - (1.f - kShrunk) * t);
        if (now - c.shell_at >= kShellEvery)
            shell(c, now);
        if (now - c.at >= kEnterSeconds) {
            c.phase = kHold;
            c.at = now;
            c.played = -1e9; // the hold pose at once
            glow(c, now);
            keep(p, c, now);
        }
        return true;
    }
    keep(p, c, now);
    return true;
}

bool back(uint8_t id, void* p, uint32_t reported, double now)
{
    auto it = g_c.find(id);
    if (it == g_c.end())
        return false;
    if (!g_slots.matches(id, it->second.owner_serial)) {
        detach_partner(id);
        flush_pending_fx();
        return false;
    }
    if (!g_on || !p) {
        release(id, true);
        return false;
    }
    Cocoon& c = it->second;
    if (c.puppet != p) { // its new look made a new body: into the same cocoon first
        wrap(id, p, c, now, false);
        if (c.phase == kEnter || c.phase == kHold || c.phase == kEmerge) {
            c.phase = kWait;
            c.at = now;
        }
    }
    if (c.phase == kEnter || c.phase == kHold) {
        c.phase = kWait;
        c.at = now;
        H->log(M, SK_INFO, "cocoon: partner %u is back: in the cocoon until it wears its new design (BUG-1303)", id);
    }
    if (c.phase == kWait) {
        const uint32_t key = creations::player_key(id, creations::kCreature).instance;
        const uint32_t host_k = creations::player_key(0, creations::kCreature).instance;
        const uint32_t host_orig = creations::player_orig(0, creations::kCreature).instance;
        const uint32_t av_k = game::avatar() ? game::species_instance(game::avatar()) : 0u;
        auto is_host_species = [&](uint32_t inst) {
            return id != 0 && inst != 0 && (inst == host_k || inst == host_orig || (!host_k && inst == av_k));
        };
        // A guest returning from its own editor transiently wears the host/world species until EditorSaves flushes
        // and its new bundle arrives; never unwrap prematurely on that transient host species.
        uint32_t target = key ? key : (is_host_species(reported) ? 0u : reported);
        if (is_host_species(target) && !is_host_species(c.body0))
            target = 0;
        const uint32_t wears = game::species_instance(p);
        const bool designed = target && target != c.body0;
        const bool worn = designed && wears == target;
        const bool out = worn || (designed ? now - c.at >= kBodyWait : now - c.at >= kNoDesignWait);
        if (!out) {
            keep(p, c, now);
            return true;
        }
        if (!worn)
            g_waited_out++;
        // out: the game's emerge, the burst, the body grows back to its size
        c.phase = kEmerge;
        c.at = now;
        fx_end(c.glow, true);
        c.hatch = once(c, kFxHatch) ? 1 : 0;
        game::hold_pose(p, true);
        play(p, kAnimEmerge);
        c.seen_emerge = anim_now(p);
        c.emerged_body = wears;
        g_emerges++;
        if (wears != c.body0)
            g_emerges_new++;
        H->log(M, SK_INFO, "cocoon: partner %u comes out of the cocoon with body %08X (it went in as %08X; %s) (BUG-1303)", id,
               wears, c.body0, worn ? "its new design" : designed ? "the new design did not come in time" : "no new design");
        return true;
    }
    if (c.phase == kEmerge) {
        hold_at_spot(p, c);
        const float t = (float)std::clamp((now - c.at) / (kEmergeSeconds * 0.6), 0.0, 1.0);
        shrink(p, c, kShrunk + (1.f - kShrunk) * t);
        if (now - c.at < kEmergeSeconds)
            return true;
        release(id, true);
        return false;
    }
    release(id, true);
    return false;
}

void puppet_gone(uint8_t id, void* p, bool keep_state)
{
    auto it = g_c.find(id);
    if (p)
        game::hold_pose(p, false);
    if (it == g_c.end())
        return;
    if (!g_slots.can_preserve_relook(id, it->second.owner_serial, keep_state)) {
        detach_partner(id);
        return;
    }
    fx_end(it->second.glow, true); // (the new body gets its own at once)
    it->second.puppet = nullptr;
}

void tick(double)
{
    flush_pending_fx();
    // BUG-1858: release live cocoon shell/glow COM effects right as the stage starts leaving
    // (before mode/world change invalidates fx_here() or transitions into Tribe).
    if (game::leaving_stage() && (!g_c.empty() || !g_once.empty())) {
        release_session_fx();
        return;
    }
    size_t w = 0;
    for (size_t i = 0; i < g_once.size(); i++) {
        Fx f = g_once[i];
        if (!fx_here(f)) // the game tore it down with its world: dropped
            continue;
        if (!game::effect_active(f.fx)) {
            game::release_world_effect(f.fx);
            continue;
        }
        g_once[w++] = f;
    }
    g_once.resize(w);
    for (auto& [id, c] : g_c)
        if (c.glow.fx && !fx_here(c.glow))
            c.glow = {};
}

// tests (coop.cocoon play <hex> [bhv] [<player id>]): an animation on the own creature or a partner's puppet, the
// game's answer and the current animation right after it
std::string probe_play(uint32_t anim, int how, int pid)
{
    void* p = pid < 0 ? game::avatar() : nullptr;
    auto it = pid >= 0 ? g_c.find((uint8_t)pid) : g_c.end();
    if (it != g_c.end())
        p = it->second.puppet;
    if (!p || !game::creature_listed(p))
        return "no creature\n";
    uint32_t before = anim_now(p);
    int r = how == 1 ? (int)game::play_behaviour_anim(p, anim, 0, 1, -1) : game::play_animation(p, anim, -1, true);
    char b[160];
    snprintf(b, sizeof b, "played %08X on %p (%s): answer %d, animation %08X -> %08X\n", anim, p, how == 1 ? "CreaturePlayAnim" : "PlayAnimation", r,
             before, anim_now(p));
    return b;
}
std::string anim_of(int pid)
{
    void* p = pid < 0 ? game::avatar() : nullptr;
    auto it = pid >= 0 ? g_c.find((uint8_t)pid) : g_c.end();
    if (it != g_c.end())
        p = it->second.puppet;
    char b[96];
    snprintf(b, sizeof b, "animation %08X on %p\n", p && game::creature_listed(p) ? anim_now(p) : 0u, p);
    return b;
}

// the woven shells of every cocoon that are active effects in the game now
int shells_active()
{
    int n = 0;
    for (const Fx& f : g_once)
        if (f.id == kFxShell && fx_here(f) && game::effect_active(f.fx))
            n++;
    return n;
}

std::string status(uint8_t only)
{
    char b[400];
    snprintf(b, sizeof b,
             "cocoon: fix=%d wraps=%u new_bodies=%u emerges=%u emerges_new=%u waited_out=%u shells=%u glows=%u dropped=%u "
             "effects=%zu pending_fx=%zu held_poses=%zu anims=%s plays=%u\n",
             (int)g_on, g_wraps, g_new_bodies, g_emerges, g_emerges_new, g_waited_out, g_shells, g_glows, g_dropped,
             g_once.size(), g_pending_fx.size(), game::poses_held(),
             g_anims < 0 ? "unasked" : g_anims ? "played" : "none", g_anim_plays);
    std::string out = b;
    for (auto& [id, c] : g_c) {
        if (only != 0xFF && id != only)
            continue;
        void* p = c.puppet && game::creature_listed(c.puppet) ? c.puppet : nullptr;
        float w[3] = {c.spot.x, c.spot.y, c.spot.z}, sc[2] = {0, 0};
        bool vis = H->world_to_screen(w, sc) != 0;
        snprintf(b, sizeof b,
                 "partner %u phase=%s for=%.1f puppet=%p anim=%08X held=%d glow=%d scale=%.3f size=%.3f species=%08X body0=%08X "
                 "seen_hold=%08X seen_emerge=%08X emerged_body=%08X spot=(%.2f %.2f %.2f) screen=%s%.0f %.0f off=%.2f "
                 "shells_active=%d\n",
                 id, phase_name(c.phase), H->time_seconds() - c.at, p, anim_now(p), (int)(p && game::pose_held(p)),
                 (int)(fx_here(c.glow) && game::effect_active(c.glow.fx)), p ? game::scale(p) : 0.f, c.size,
                 p ? game::species_instance(p) : 0u, c.body0, c.seen_hold, c.seen_emerge, c.emerged_body, c.spot.x, c.spot.y,
                 c.spot.z, vis ? "" : "off ", sc[0], sc[1], p ? net::dist(game::position(p), c.spot) : -1.f, shells_active());
        out += b;
    }
    for (auto& [id, c] : g_last) {
        if (only != 0xFF && id != only)
            continue;
        snprintf(b, sizeof b, "last %u body0=%08X seen_hold=%08X seen_emerge=%08X emerged_body=%08X hatch=%d size=%.3f scale_out=%.3f\n",
                 id, c.body0, c.seen_hold, c.seen_emerge, c.emerged_body, c.hatch, c.size, c.scale_out);
        out += b;
    }
    return out;
}

} // namespace cocoon
