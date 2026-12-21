#include "npc.h"
#include "npc_internal.h"
#include "adventure.h"
#include "call_guard.h"
#include "lifecycle.h"
#include "modes.h"
#include "tribe.h"
#include "tribe_rivals.h"
#include "settings.h"
#include "teamplay.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <windows.h>

#include "sporekit_game.hpp"
#include "creations.h"
#include "creature_hp.h"
#include "creature_rivals.h"
#include "drama.h"
#include "rivals.h"
#include "social.h"
#include "driver.h"
#include "game.h"
#include "net/validate.h"
#include "npc_ids.h"
#include "npc_logic.h"
#include "npc_proxy_rules.h"
#include "mirror_registry.h"
#include "fixes.h"
#include "gamefixes.h"
#include "trace.h"

namespace npc {

// ---- coop.npctrack (BUG-0361): what a guest shows of the host's NPCs, frame by frame, as coop.track
// does for the partner's puppet (BUG-0360). One row per proxy within the radius of the guest's avatar
// per frame: the position the game drew (the proxy's position before this frame's driving: the mod's
// frame runs at Present, after the drawing), the interpolated host state (the target), the game's
// speed, the animation and its walk gait, whether it is on the screen.
struct NpcTrackRow {
    float t;
    uint16_t id;
    uint8_t how;   // 0 driven (drive::step), 1 placed (BUG-0281), 2 killed, 3 walked (BUG-0361)
    uint8_t flags; // the host state's NF_*
    uint16_t tp;   // the driver's teleports so far
    net::Vec3 d, p, tgt;
    net::Vec3 m; // the model's position (AnimatedCreature +0x04): where a corpse's body lies
    float gv, rv, da; // the game's speed, the host's speed, the distance to the guest's avatar
    uint32_t anim;
    int16_t gait = -1, gait2 = -1;
    int8_t moving = -1, speed_state = -1;
    int8_t vis = 0;
    float sx = 0, sy = 0;
    float ag = 0; // BUG-0550: the drawn position's height over this game's terrain (m)
    float mag = 0; // and the model's (AnimatedCreature +0x04)
    int32_t lm = -1; // BUG-0409: the locomotion mode (+0x2B0: 0 normal, 3 thrown by a hit, 4 abducted)
    int8_t gr = -1;  // the grounded byte (+0x137)
    // BUG-1357 (test of npc_air_under): the host state's height over the HOST's terrain as this guest received it (the
    // agl trailer, interpolated), 99 = none (an older host, the host's own rows). The host's own rows cannot show an
    // NPC pressed under its ground: its game puts it back onto the terrain in its update before it draws it
    float sa = 99.f;
    // BUG-1360 diagnostics (a walked proxy playing the standing idle 02481DE5 on a straight 30 fps run): the locomotion's
    // own request, read without a call (docs/re/creature.md, the fork's `?` offsets: spatial +0x1E0 desired speed, the
    // current movement request creature +0x2C8 destination / +0x310 mode, 1 MoveTo, 0 Stop); -1 = not readable
    float dsp = -1.f;  // desired speed (creature +0xC0 +0x1E0)
    int8_t mmode = -1; // movement request mode (creature +0x310)
    float gdist = -1.f; // m from the drawn position to the request's destination (creature +0x2C8)
};
static std::deque<NpcTrackRow> g_ntrack;
bool g_ntrack_on = false;
static double g_ntrack_t0 = 0;
static float g_ntrack_r = 40.f;
static constexpr size_t kNtrackMax = 200000;

// the guest's avatar, in Tribe the player tribe (no avatar there)
static net::Vec3 g_ntrack_c{}; // tests (BUG-1228): `start <r> x y z` measures around this point (Civ: no avatar)
static bool g_ntrack_c_set = false;
static bool ntrack_centre(net::Vec3& c)
{
    if (g_ntrack_c_set) {
        c = g_ntrack_c;
        return true;
    }
    if (void* av = game::avatar()) {
        c = game::position(av);
        return true;
    }
    return rts_stage() && tribe::center(c);
}

void ntrack_push(uint16_t id, void* c, uint8_t how, uint8_t flags, uint16_t tp, const net::Vec3& drawn,
                 const net::Vec3& tgt, float rv, double now, float sa)
{
    net::Vec3 ctr;
    if (!g_ntrack_on || !c || !ntrack_centre(ctr))
        return;
    NpcTrackRow x{};
    x.p = game::position(c);
    x.da = net::dist(x.p, ctr);
    if (x.da > g_ntrack_r)
        return;
    x.t = (float)(now - g_ntrack_t0);
    x.id = id;
    x.how = how;
    x.flags = flags;
    x.tp = tp;
    x.d = drawn;
    x.tgt = tgt;
    x.gv = drive::speed(game::velocity(c));
    x.rv = rv;
    game::drawn_state(c, &x.m, &x.anim);
    int g = -1, g2 = -1, mv = -1, ss = -1;
    if (game::gait_state(c, &g, &g2, &mv, &ss)) {
        x.gait = (int16_t)g;
        x.gait2 = (int16_t)g2;
        x.moving = (int8_t)mv;
        x.speed_state = (int8_t)ss;
    }
    float w[3] = {drawn.x, drawn.y, drawn.z}, sc[2] = {0, 0};
    x.vis = H->world_to_screen(w, sc) ? 1 : 0;
    x.sx = sc[0];
    x.sy = sc[1];
    x.ag = drive::over_ground(drawn);
    x.mag = drive::over_ground(x.m);
    x.lm = *(int32_t*)((uint8_t*)c + game::kLocoModeOff);
    x.gr = (int8_t)*((uint8_t*)c + 0x137);
    x.sa = sa;
    if (skg::readable(c, 0x318)) {
        const uint8_t* b = (const uint8_t*)c;
        x.dsp = *(const float*)(b + game::kSpatialOff + 0x1E0);
        x.mmode = (int8_t)*(const int32_t*)(b + 0x310);
        x.gdist = net::dist(drawn, *(const net::Vec3*)(b + 0x2C8));
    }
    g_ntrack.push_back(x);
    while (g_ntrack.size() > kNtrackMax)
        g_ntrack.pop_front();
}

void ntrack_row(uint16_t id, const PxE& pe, const net::PlayerState& s, const net::Vec3& drawn, uint8_t how,
                double now, float rv)
{
    ntrack_push(id, pe.ref.p, how, s.flags, (uint16_t)pe.data.drv.teleports, drawn, s.pos, rv, now,
                net::agl_known(s.agl) ? s.agl : 99.f);
}

int c_npctrack(void*, int argc, const char* const* argv, SkOut* out)
{
    const char* a = argc > 1 ? argv[1] : "count";
    if (!strcmp(a, "start")) {
        g_ntrack.clear();
        g_ntrack_on = true;
        g_ntrack_t0 = H->time_seconds();
        if (argc > 2)
            g_ntrack_r = (float)atof(argv[2]);
        g_ntrack_c_set = argc > 5;
        if (g_ntrack_c_set)
            g_ntrack_c = {(float)atof(argv[3]), (float)atof(argv[4]), (float)atof(argv[5])};
    } else if (!strcmp(a, "stop"))
        g_ntrack_on = false;
    else if (!strcmp(a, "dump")) {
        // dump [from] [n] (how: 0 driven, 1 placed, 2 killed, 3 walked, 4 an NPC of the host itself, 5 in the air): t id how flags tp dx dy dz px py pz tx ty tz gv rv da anim gait gait2 moving ss vis sx sy mx my mz ag mag lm gr sa dsp mmode gdist
        size_t from = argc > 2 ? (size_t)atol(argv[2]) : 0, n = argc > 3 ? (size_t)atol(argv[3]) : 2000;
        for (size_t i = from; i < g_ntrack.size() && i < from + n; i++) {
            const auto& x = g_ntrack[i];
            H->out_printf(out, "%.4f %u %u %u %u %.3f %.3f %.3f %.3f %.3f %.3f %.3f %.3f %.3f %.2f %.2f %.1f %08X %d %d %d %d %d %.0f %.0f %.3f %.3f %.3f %.3f %.3f %d %d %.3f %.2f %d %.2f\n",
                          x.t, x.id, x.how, x.flags, x.tp, x.d.x, x.d.y, x.d.z, x.p.x, x.p.y, x.p.z, x.tgt.x, x.tgt.y,
                          x.tgt.z, x.gv, x.rv, x.da, x.anim, x.gait, x.gait2, x.moving, x.speed_state, x.vis, x.sx, x.sy, x.m.x,
                          x.m.y, x.m.z, x.ag, x.mag, x.lm, x.gr, x.sa, x.dsp, (int)x.mmode, x.gdist);
        }
        return 0;
    } else if (!strcmp(a, "objects")) {
        // objects [r] [noun hex]: every game object within r m of the centre: noun, its position, its height over
        // the ground (cPlanetModel::GetHeightAt), alive (tests: nest eggs, corpses; player report 2026-11-01)
        net::Vec3 ctr{};
        if (!ntrack_centre(ctr)) {
            H->out_printf(out, "no centre\n");
            return 1;
        }
        struct U {
            net::Vec3 c;
            float r;
            uint32_t noun;
            SkOut* out;
            int n;
        } u{ctr, argc > 2 ? (float)atof(argv[2]) : 30.f, argc > 3 ? (uint32_t)strtoul(argv[3], nullptr, 16) : 0u, out, 0};
        game::for_each_object(
            [](void* o, uint32_t noun, void* p) {
                auto* u = (U*)p;
                net::Vec3 q;
                if ((u->noun && noun != u->noun) || !game::object_position(o, q) || net::dist(q, u->c) > u->r || u->n >= 400)
                    return true;
                float rad = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z), gr = game::ground_radius(q);
                H->out_printf(u->out, "obj %p noun=%08X pos=(%.2f %.2f %.2f) over_ground=%.2f alive=%d dist=%.1f\n", o, noun, q.x,
                              q.y, q.z, gr > 1 ? rad - gr : -999.f, (int)game::object_alive(o), net::dist(q, u->c));
                u->n++;
                return true;
            },
            &u);
        return 0;
    } else if (!strcmp(a, "novel")) {
        if (argc > 2) {
            g_npc_novel = atoi(argv[2]) != 0;
            if (g_walk_gait_fix) // BUG-1360: no proxy keeps a reported walk's speed into the test's unreported walks
                for (auto [id, pe, px] : px_walk())
                    px.walk_sp = 0;
        }
        H->out_printf(out, "npc novel %d\n", (int)g_npc_novel);
        return 0;
    } else if (!strcmp(a, "walksp") && argc > 2) { // tests (BUG-1360): every proxy as if its last reported walk ran at V m/s
        const float v = (float)atof(argv[2]);
        int n = 0;
        for (auto [id, pe, px] : px_walk()) {
            px.walk_sp = v;
            n++;
        }
        H->out_printf(out, "npc walksp %.2f on %d proxies\n", v, n);
        return 0;
    } else if (!strcmp(a, "variant") && argc > 2) { // tests (BUG-0361): how a walked proxy moves
        g_walk_variant = atoi(argv[2]);
        H->out_printf(out, "npc.walk variant %d (0 walk goal + place, 1 place only, 2 walk goal + teleport, 3 no teleport when the place was lost)\n", g_walk_variant);
        return 0;
    } else if (!strcmp(a, "shove") && argc > 7) {
        // host (tests, BUG-0997): host NPC #id put <m> metres to the side at once (as a hit throws it), then walked
        // on to x y z at <m/s>: shove <id> <m> x y z <m/s>
        void* c = host_npc((uint16_t)atoi(argv[2]));
        if (!is_host() || !c) {
            H->out_printf(out, "no such host npc\n");
            return 1;
        }
        net::Vec3 p = game::position(c);
        float l = std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z);
        if (l < 1.f) {
            H->out_printf(out, "no position\n");
            return 1;
        }
        net::Vec3 n{p.x / l, p.y / l, p.z / l};
        net::Vec3 ax = std::fabs(n.z) < 0.9f ? net::Vec3{0, 0, 1} : net::Vec3{1, 0, 0};
        net::Vec3 u{n.y * ax.z - n.z * ax.y, n.z * ax.x - n.x * ax.z, n.x * ax.y - n.y * ax.x};
        float ul = std::sqrt(u.x * u.x + u.y * u.y + u.z * u.z), m = (float)atof(argv[3]);
        net::Vec3 q{p.x + u.x / ul * m, p.y + u.y / ul * m, p.z + u.z / ul * m};
        float g = game::ground_radius(q), ql = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z);
        if (g > 1.f && ql > 1.f)
            q = {q.x / ql * g, q.y / ql * g, q.z / ql * g};
        game::teleport(c, q, game::orientation(c));
        net::Vec3 to{(float)atof(argv[4]), (float)atof(argv[5]), (float)atof(argv[6])};
        game::set_speed(c, (float)atof(argv[7]));
        game::move_to(c, to, 0.5f);
        H->out_printf(out, "npc %s put from (%.1f %.1f %.1f) to (%.1f %.1f %.1f), walks on to (%.1f %.1f %.1f)\n", argv[2], p.x,
                      p.y, p.z, q.x, q.y, q.z, to.x, to.y, to.z);
        return 0;
    } else if (!strcmp(a, "put") && argc > 5) {
        // host (tests, BUG-1228): host NPC #id put onto this game's ground at x y z and stopped there, held there for secs
        // (put every frame, no velocity): put <id> x y z [secs]
        void* c = host_npc((uint16_t)atoi(argv[2]));
        if (!is_host() || !c) {
            H->out_printf(out, "no such host npc\n");
            return 1;
        }
        net::Vec3 q{(float)atof(argv[3]), (float)atof(argv[4]), (float)atof(argv[5])};
        float g = game::ground_radius(q), ql = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z);
        if (g > 1.f && ql > 1.f)
            q = {q.x / ql * g, q.y / ql * g, q.z / ql * g};
        game::teleport(c, q, game::orientation(c));
        *(net::Vec3*)((uint8_t*)c + game::kVelOff) = {0, 0, 0};
        g_pin_id = (uint16_t)atoi(argv[2]);
        g_pin_at = q;
        g_pin_until = argc > 6 ? H->time_seconds() + atof(argv[6]) : 0;
        H->out_printf(out, "npc %s put at (%.2f %.2f %.2f) ground %.2f\n", argv[2], q.x, q.y, q.z, g);
        return 0;
    } else if (!strcmp(a, "walk") && argc > 6) {
        // host (tests): the game walks host NPC #id to x y z at <m/s> (its own locomotion, MoveTo)
        void* c = host_npc((uint16_t)atoi(argv[2]));
        if (!is_host() || !c) {
            H->out_printf(out, "no such host npc\n");
            return 1;
        }
        net::Vec3 to{(float)atof(argv[3]), (float)atof(argv[4]), (float)atof(argv[5])};
        game::set_speed(c, (float)atof(argv[6]));
        game::move_to(c, to, 0.5f);
        net::Vec3 p = game::position(c);
        H->out_printf(out, "npc %s at (%.1f %.1f %.1f) walks to (%.1f %.1f %.1f) at %s m/s\n", argv[2], p.x, p.y, p.z,
                      to.x, to.y, to.z, argv[6]);
        return 0;
    }
    net::Vec3 ctr{};
    bool have = ntrack_centre(ctr);
    H->out_printf(out, "npctrack %s samples=%u r=%.0f centre=%s(%.1f %.1f %.1f)\n", g_ntrack_on ? "on" : "off",
                  (unsigned)g_ntrack.size(), g_ntrack_r, have ? "" : "none", ctr.x, ctr.y, ctr.z);
    return 0;
}


} // namespace npc
