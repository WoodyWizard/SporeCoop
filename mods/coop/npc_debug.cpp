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

std::string trace_line(const net::Vec3& me, float radius)
{
    unsigned n_near = 0, total = 0, dead = 0;
    float nearest = -1;
    auto count = [&](const net::Vec3& p, bool is_dead) {
        total++;
        float d = net::dist(p, me);
        if (d > radius)
            return;
        n_near++;
        dead += is_dead;
        if (nearest < 0 || d < nearest)
            nearest = d;
    };
    if (is_host()) {
        for (auto [c, hn] : hn_walk())
            if (g_seen_now.count(c)) // alive this frame: its position is readable
                count(game::position(c), hn.dead);
    } else {
        for (auto [id, pe, px] : px_walk())
            if (!px.buf.empty())
                count(px.buf.latest().pos, px.killed);
    }
    char b[160];
    snprintf(b, sizeof b, "npcs %s: %u within %.0f m (%u dead), nearest %.0f m, %u in all", is_host() ? "simulated" : "mirrored",
             n_near, radius, dead, nearest, total);
    return b;
}

// a fingerprint of a creature's body as the game built it: its abilities (count, type and level of
// each; they come from the creation's parts). Two creations under one key give different prints
// (tests: the guest must build the host's creation, not its own of the same key)
static uint32_t body_print(void* c)
{
    if (!c || IsBadReadPtr(c, 0x1680))
        return 0;
    int n = skg::vcall<int>(c, 0xB0 / 4);
    uint32_t h = 0x811C9DC5u ^ (uint32_t)n;
    for (int i = 0; i < n && i < 64; i++) {
        uint8_t* a = skg::vcall<uint8_t*>(c, 0xB4 / 4, i);
        uint32_t v[2] = {a && !IsBadReadPtr(a, 0x14) ? *(uint32_t*)(a + 8) : 0u, a && !IsBadReadPtr(a, 0x14) ? *(uint32_t*)(a + 0xC) : 0u};
        for (int j = 0; j < 8; j++)
            h = (h ^ ((uint8_t*)v)[j]) * 0x01000193u;
    }
    return h;
}

// BUG-0917 (the class of `coop.abilities reach`): the live objects of the game's list right now. A console command
// runs between frames: the tables of the last tick (g_seen_now, the proxies, the herds) can name an object the
// game freed since, and `list` makes virtual calls on them (body_print, noun_id).
static std::unordered_set<void*> listed_now()
{
    std::unordered_set<void*> s;
    game::for_each_live_object(
        [](void* o, uint32_t, void* u) {
            ((std::unordered_set<void*>*)u)->insert(o);
            return true;
        },
        &s);
    return s;
}

std::string list()
{
    std::string out;
    char b[640];
    void* av = game::avatar();
    net::Vec3 ap = av ? game::position(av) : net::Vec3{};
    const std::unordered_set<void*> live = listed_now();
    if (is_host()) {
        double now = H->time_seconds();
        for (auto [c, hn] : hn_walk()) {
            if (!g_seen_now.count(c) || !live.count(c)) { // maybe freed already: no field reads
                snprintf(b, sizeof b, "  #%u %p not updated for %d ms\n", hn.id, c, (int)((now - hn.last_seen) * 1000));
                out += b;
                continue;
            }
            net::Vec3 p = game::position(c);
            // " DEAD" right after dist: tests match "dist=N( DEAD)?"
            snprintf(b, sizeof b, "  #%u %p species=%08X hp=%.2f dist=%.1f%s pos=(%.1f %.1f %.1f) spd=%.1f vel=(%.1f %.1f %.1f) upd=%d/64 velfr=%d/64 moved64=%.1f%s%s%s body=%08X impressed=%d agl=%.2f alpha=%d\n", hn.id,
                     c, game::species_key(c).instance, game::health(c), net::dist(p, ap), game::is_dead(c) ? " DEAD" : "",
                     p.x, p.y, p.z, drive::speed(game::velocity(c)), game::velocity(c).x, game::velocity(c).y, game::velocity(c).z,
                     __builtin_popcountll(hn.seen_bits), __builtin_popcountll(hn.vel_bits),
                     net::dist(hn.pos_hist[hn.hist_at], hn.pos_hist[(hn.hist_at + 1) & 63]), game::pack_member(c) ? " pack" : "",
                     // BUG-0390: the avatar's herd (family): a partner's hit on it is dropped (npc.party_peace)
                     game::herd_of(c) && game::herd_of(c) == game::avatar_herd() ? " family" : "",
                     g_ai_target.count(c) ? " on_partner" : "", body_print(c), (int)game::impressed(c), drive::over_ground(p),
                     (int)game::alpha(c)); // BUG-1283 (tests): the game's own alpha bit
            out += b;
        }
    } else {
        double now = H->time_seconds();
        for (auto& [k, h] : g_local_herds) {
            bool hl = live.count(h) != 0; // (a herd gone from the list: its pointer only, no call on it)
            snprintf(b, sizeof b, "  nest %08X/%08X herd=%p alive=%d noun=%08X\n", (uint32_t)k, (uint32_t)(k >> 32), h,
                     (int)hl, hl ? game::noun_id(h) : 0u);
            out += b;
        }
        for (auto [id, pe, px] : px_walk()) {
            // a proxy whose creature left the list since the last tick is printed as pending (nothing read on it)
            void* pc = pe.ref.p && live.count(pe.ref.p) ? pe.ref.p : nullptr;
            net::PlayerState st;
            bool have = px.buf.sample(now, st);
            float err = pc && have ? net::dist(game::position(pc), st.pos) : -1.f;
            net::Vec3 at = pc ? game::position(pc) : net::Vec3{};
            snprintf(b, sizeof b, "  #%u species=%08X %s hp=%.2f dist=%.1f err=%.2f age=%.2f%s want=(%.1f %.1f %.1f) at=(%.1f %.1f %.1f) "
                     "agl=%.2f want_agl=%.2f made_agl=%.2f grounded=%u rx=%d/s spd=%.1f vel=(%.1f %.1f %.1f) own=%.1f tp=%u stall=%u trail=%u nudge=%u/%u puppet=%d ptr=%p herd=%p body=%08X"
                     " game_dead=%d impressed=%d herd_sp=%d fam=%d alpha=%d\n", // (the game's own flags of the proxy, tests: BUG-0383, w33)
                     id, px.key.instance, pc ? "spawned" : "pending", pc ? game::health(pc) : 0.f,
                     pc ? net::dist(at, ap) : -1.f, err, px.buf.age(now),
                     px.killed ? " DEAD" : "", st.pos.x, st.pos.y, st.pos.z, at.x, at.y, at.z, pc ? drive::over_ground(at) : 0.f,
                     have ? drive::over_ground(st.pos) : 0.f, px.made_agl, px.drv.grounded, px.buf.received_in(1.0), drive::speed(st.vel), st.vel.x, st.vel.y, st.vel.z,
                     pc ? drive::speed(game::velocity(pc)) : 0.f, px.drv.teleports, px.drv.stalls, px.drv.trails, px.drv.nudges_kept,
                     px.drv.nudges, pc ? (int)game::is_puppet(pc) : -1, pc, pc ? game::herd_of(pc) : nullptr, body_print(pc),
                     pc ? (int)game::is_dead(pc) : -1, pc ? (int)game::impressed(pc) : -1,
                     // BUG-0843: its herd (the game's +0x1674) is a listed herd of its own species (1), of another (0)
                     pc && game::herd_of(pc) && live.count(game::herd_of(pc))
                         ? (int)(game::herd_species(game::herd_of(pc)) == game::species_profile(pc))
                         : -1,
                     pc && game::herd_of(pc) && game::herd_of(pc) == game::avatar_herd() ? 1 : 0,
                     pc ? (int)game::alpha(pc) : -1); // BUG-1283 (tests)
            out += b;
        }
    }
    return out;
}

// debug: the living creature objects (all, or those of one species, or only those without archetype
// tuning +0xE84): ours (puppets, proxies) and any other (a creature brought back by a save made while
// ours existed, docs/re/creature.md 4)
std::string creatures(bool untuned_only, uint32_t species)
{
    struct Acc {
        std::string out;
        unsigned n = 0, untuned = 0, ours = 0, idle = 0;
        void* av;
        bool untuned_only;
        uint32_t species;
    } a{"", 0, 0, 0, 0, game::avatar(), untuned_only, species};
    game::for_each_live_object(
        [](void* o, uint32_t noun, void* u) {
            auto* a = (Acc*)u;
            if (noun != 0x18EB45Eu || IsBadReadPtr(o, 0x1680))
                return true;
            void* e84 = *(void**)((uint8_t*)o + 0xE84);
            if (!game::species_profile(o)) { // a creature object without a species: not in the world (pool)
                a->idle++;
                return true;
            }
            if ((a->untuned_only && e84) || (a->species && game::species_key(o).instance != a->species))
                return true;
            void* h = game::herd_of(o);
            bool ours = game::is_puppet(o) || is_proxy(o);
            bool hr = h && !IsBadReadPtr(h, 0x21C);
            char b[352];
            net::Vec3 p = game::position(o);
            snprintf(b, sizeof b, "  creature %p species=%08X prof=%p e84=%p herd=%p arch=%08X nest=%p flags=%08X body=%08X%s%s%s%s pos=(%.1f %.1f %.1f)\n", o,
                     game::species_key(o).instance, game::species_profile(o), e84, h, hr ? *(uint32_t*)((uint8_t*)h + 0x88) : 0u,
                     hr ? game::herd_nest(h) : nullptr, *(uint32_t*)((uint8_t*)o + 0xB58), body_print(o), ours ? " ours" : "",
                     o == a->av ? " avatar" : "", game::is_dead(o) ? " DEAD" : "", e84 ? "" : " untuned", p.x, p.y, p.z);
            a->out += b;
            a->n++;
            a->untuned += !e84;
            a->ours += ours && !e84;
            return true;
        },
        &a);
    char b[160];
    snprintf(b, sizeof b, "creatures %u: untuned %u (ours %u, other %u); %u without a species\n", a.n, a.untuned,
             a.ours, a.untuned - a.ours, a.idle);
    return b + a.out;
}

// debug: the herds (noun 0x01BE418E) without an archetype (ours: CreateHerd(.., 0, 0, 0, 0)) with
// species profile, target size, enabled flag, nest; the game's own herds are only counted
std::string herds(bool all)
{
    struct Acc {
        std::string out;
        unsigned all = 0, plain = 0;
        bool every;
        net::Vec3 at;
    } a;
    a.every = all;
    void* av = game::avatar();
    a.at = av ? game::position(av) : net::Vec3{};
    game::for_each_live_object(
        [](void* o, uint32_t noun, void* u) {
            if (noun != game::kHerdNoun || IsBadReadPtr(o, 0x21C))
                return true;
            auto* a = (Acc*)u;
            a->all++;
            if (a->every) { // every herd: archetype, species key, home and its distance from the avatar
                auto* home = (float*)((uint8_t*)o + 0x34);
                void* sp = game::herd_species(o);
                uint32_t inst = sp && !IsBadReadPtr(sp, 0x10) ? *(uint32_t*)((uint8_t*)sp + 0xC) : 0;
                // enabled (+0x218), members (+0x40 / +0x44) and how many of them stand in the world
                // (not in the creature pool at the planet's centre): BUG-0280 tests in Tribe
                int members = 0, in_world = 0, near_home = 0;
                void** m0 = *(void***)((uint8_t*)o + 0x40);
                void** m1 = *(void***)((uint8_t*)o + 0x44);
                if (m0 && m1 > m0 && m1 - m0 < 64 && !IsBadReadPtr(m0, (size_t)((uint8_t*)m1 - (uint8_t*)m0)))
                    for (void** m = m0; m != m1; ++m) {
                        members++;
                        if (*m && game::object_alive(*m) && net::dist(game::position(*m), net::Vec3{}) > 50.f) {
                            in_world++;
                            near_home += net::dist(game::position(*m), net::Vec3{home[0], home[1], home[2]}) < 100.f;
                        }
                    }
                char b[260];
                snprintf(b, sizeof b, "  herd %p arch=%08X species=%p/%08X nest=%p dist=%.0f en=%d members=%d in_world=%d "
                         "near_home=%d home=(%.1f %.1f %.1f)\n", o,
                         *(uint32_t*)((uint8_t*)o + 0x88), sp, inst, game::herd_nest(o),
                         net::dist(net::Vec3{home[0], home[1], home[2]}, a->at), (int)*(uint8_t*)((uint8_t*)o + 0x218),
                         members, in_world, near_home, home[0], home[1], home[2]);
                a->out += b;
                return true;
            }
            if (*(uint32_t*)((uint8_t*)o + 0x88))
                return true;
            a->plain++;
            char b[220];
            void* sp = game::herd_species(o); // a cSpeciesProfile: its key at +0x504
            snprintf(b, sizeof b, "  herd %p species=%p key=%08X arch=%08X target=%d enabled=%d nest=%p avatar_owned=%d\n", o,
                     sp, sp && !IsBadReadPtr(sp, 0x510) ? *(uint32_t*)((uint8_t*)sp + 0x504) : 0u,
                     *(uint32_t*)((uint8_t*)o + 0x88), *(int32_t*)((uint8_t*)o + 0xF4),
                     *(uint8_t*)((uint8_t*)o + 0x218), game::herd_nest(o), *(uint8_t*)((uint8_t*)o + 0x84));
            a->out += b;
            return true;
        },
        &a);
    char b[96];
    snprintf(b, sizeof b, "herds %u, without an archetype %u\n", a.all, a.plain);
    return b + a.out;
}

static bool g_test_hit = false;
bool test_hit_now() { return g_test_hit; }

bool debug_hit(uint16_t id, float damage)
{
    if (is_host()) { // tests (BUG-0926): the host's own creature hits its NPC #id (the game's TakeDamage, the filter)
        void* h = hn_obj(id);
        if (!h || !g_seen_now.count(h) || !game::avatar())
            return false;
        g_test_hit = true;
        game::hit(h, damage, 0, game::avatar());
        g_test_hit = false;
        return true;
    }
    auto it = px_find(id);
    if (it == nullptr || !it->ref.p || !game::avatar())
        return false;
    g_test_hit = true; // (BUG-0021: a test's hit passes in the social stance)
    game::hit(it->ref.p, damage, 0, game::avatar());
    g_test_hit = false;
    return true;
}

// tests (BUG-0426 class, L1 of 0.7.13): an address the game freed is given to a new object. `reuse <ptr> [frames]
// [species]`: from now on, once per frame, a creature of `species` (default: the one the target had; then the avatar's)
// is made in a herd of its own next to the avatar; one at the target's address stays (the reuse), any other is
// destroyed again at once (so its block goes back too). Ends at the reuse or after `frames` frames.
struct ReuseHunt {
    uint8_t* target = nullptr;
    void* species = nullptr;
    int left = 0, tries = 0, unlisted_at = -1;
    void* hit = nullptr;
    uint32_t hit_serial = 0;
    uint64_t hit_frame = 0;
    int burst = 1;          // creatures made per tick
    bool herds = false;     // the tries are herds (CreateHerd), not creatures
    bool pool = false;      // Create with its reuse flag (a pooled creature of the species)
    void* herd = nullptr;   // the herd they are made in (null: a herd of their own each)
    bool keep = false;      // k: the misses stay alive until the hunt ends (their blocks do not go back while it runs)
    int every = 1;          // e<N>: a try every N frames
    std::vector<void*> kept;
    net::Vec3 at{};         // where (without an avatar: Tribe)
    std::vector<void*> made;
    // the heap chunk of the target (tests, BUG-0825: why a round got no reuse): the dlmalloc-style header before it
    // (size | 1 = the chunk before in use), the next chunk's header (bit 0: the target in use) and the size kept
    // at its end once free (the size of the free chunk, larger when merged with the one before)
    uint32_t hdr0 = 0, hdr_free = 0, next_free = 0, foot_free = 0;
    int freed_at = -1;     // the try count when its chunk was seen free
    uint64_t freed_frame = 0;
    int wait_free = 0;     // f<N>: once the chunk is free, at most N more tries (the game frees a destroyed creature when
                           // its last reference goes; the first creation after it takes the block, or none will)
    bool free_first = false; // w (BUG-1099): no creation until the chunk is seen free (the frames still count), then the
                             // tries at once (docs/re/creature.md#creature-reuse-merged): the creations before the
                             // free only fed other free blocks
    int free_wait = 60, waited = 0; // w<N>: at most N frames waiting for the free
    // BUG-1406 (defer_identity): the queued puppet's block is let go only while creatures are made and destroyed (0 of
    // 17 freed with no creation, 1 of 4 with the misses kept: docs/re/creature.md#creature-freed-in-cinematic), and once
    // free the next creations take it best 4 a frame with the misses kept (BUG-1099: 21 of 27). B<N>: N creatures per
    // tick once the chunk is free; K: the misses kept from the free on (destroyed at once before it)
    int burst_free = 0;
    bool keep_free = false;
};
static ReuseHunt g_reuse;
static void reuse_watch_chunk()
{
    uint8_t* t = g_reuse.target;
    if (!t || g_reuse.freed_at >= 0 || !g_reuse.hdr0)
        return;
    uint32_t sz = g_reuse.hdr0 & ~7u;
    if (sz < 16 || sz > 0x100000 || !skg::readable(t - 8, sz + 8))
        return;
    uint32_t next = *(uint32_t*)(t - 8 + sz + 4);
    // free: the next chunk's header says so, or (BUG-1099) the target's own header changed: the block was freed and
    // merged with the free chunk after it (the creature's own blocks behind it, freed with it), the old next header
    // is stale then (it read "in use" in 13 of 14 rounds that looked never freed, the header had grown: lab 2026-11-14)
    if ((next & 1) && *(uint32_t*)(t - 4) == g_reuse.hdr0)
        return;
    g_reuse.freed_at = g_reuse.tries;
    g_reuse.freed_frame = H->frame_index();
    g_reuse.hdr_free = *(uint32_t*)(t - 4);
    g_reuse.next_free = next;
    g_reuse.foot_free = *(uint32_t*)(t - 8 + sz);
}
static void reuse_release_kept()
{
    std::sort(g_reuse.kept.begin(), g_reuse.kept.end());
    g_reuse.kept.erase(std::unique(g_reuse.kept.begin(), g_reuse.kept.end()), g_reuse.kept.end());
    for (void* c : g_reuse.kept)
        if (game::listed(c))
            game::destroy_untracked(c);
    g_reuse.kept.clear();
}
void reuse_tick()
{
    if (!g_reuse.kept.empty() && (g_reuse.left <= 0 || g_reuse.hit))
        reuse_release_kept();
    reuse_watch_chunk(); // (also after the hunt: when the block is freed at all)
    if (g_reuse.left <= 0 || !g_reuse.target)
        return;
    g_reuse.left--;
    if (g_reuse.free_first && g_reuse.freed_at < 0) {
        // (BUG-1099: the frames run, no creation yet; a block the game has not freed within free_wait frames: the
        // round ends)
        if (++g_reuse.waited >= g_reuse.free_wait)
            g_reuse.left = 0;
        return;
    }
    if (g_reuse.every > 1 && g_reuse.left % g_reuse.every)
        return;
    if (g_reuse.unlisted_at < 0 && !game::listed(g_reuse.target))
        g_reuse.unlisted_at = g_reuse.tries;
    if (g_reuse.wait_free > 0 && g_reuse.freed_at >= 0) // (freed: the next creations take it or the round is lost)
        g_reuse.left = std::min(g_reuse.left, g_reuse.wait_free - (g_reuse.tries - g_reuse.freed_at));
    void* av = game::avatar();
    void* sp = g_reuse.species ? g_reuse.species : av ? game::species_profile(av) : nullptr;
    if (!sp)
        return;
    net::Vec3 p = av ? game::position(av) : g_reuse.at;
    p.x += 6.f;
    std::vector<void*> miss;
    // burst: up to `burst` creatures in this one tick (the misses stay until the end of it, so each takes a new block)
    const bool freed = g_reuse.freed_at >= 0;
    const int burst = freed && g_reuse.burst_free > 0 ? g_reuse.burst_free : g_reuse.burst;
    const bool keep = g_reuse.keep || (g_reuse.keep_free && freed);
    for (int k = 0; k < std::max(1, burst) && !g_reuse.hit; k++) {
        void* herd = g_reuse.herd ? g_reuse.herd : game::create_herd(p, sp);
        if (keep && !g_reuse.herds && !g_reuse.herd)
            g_reuse.herd = herd; // (one herd for the kept misses)
        void* c = g_reuse.herds ? herd : herd ? game::spawn_creature(p, sp, herd, g_reuse.pool) : nullptr; // (herds: the herd is the try)
        g_reuse.tries++;
        if (!c)
            break;
        if ((uint8_t*)c == g_reuse.target) {
            g_reuse.hit = c;
            g_reuse.hit_serial = game::object_serial(c);
            g_reuse.hit_frame = H->frame_index();
            g_reuse.left = 0;
            if (g_console_npc_fix && !g_reuse.herds)
                g_console_npcs.insert(c);
            H->log(M, SK_INFO, "npc reuse: the freed address %p holds a new %s now (serial %u, try %d)", c,
                   g_reuse.herds ? "herd" : "creature",
                   g_reuse.hit_serial, g_reuse.tries);
            break;
        }
        miss.push_back(c);
    }
    for (void* c : miss) {
        if (g_reuse.made.size() < 8)
            g_reuse.made.push_back(c);
        if (keep && !g_reuse.herds)
            g_reuse.kept.push_back(c);
        else
            game::destroy_untracked(c);
    }
    if (g_reuse.left <= 0 || g_reuse.hit)
        reuse_release_kept();
}
std::string debug_reuse_hunt(void* target, int frames, void* species, int now_tries, int burst, void* herd,
                             const net::Vec3* at, bool herds, bool pool, bool keep, int every)
{
    reuse_release_kept();
    g_reuse = ReuseHunt{};
    g_reuse.keep = keep;
    g_reuse.every = std::max(1, every);
    g_reuse.target = (uint8_t*)target;
    g_reuse.hdr0 = target && skg::readable((uint8_t*)target - 4, 4) ? *(uint32_t*)((uint8_t*)target - 4) : 0;
    g_reuse.left = frames;
    g_reuse.species = species;
    g_reuse.burst = burst;
    g_reuse.herd = herd;
    g_reuse.herds = herds;
    g_reuse.pool = pool;
    if (at)
        g_reuse.at = *at;
    // now_tries > 0: the tries in this call (between two frames: no tick of ours sees the freed address before)
    for (int i = 0; i < now_tries && g_reuse.left > 0; i++) {
        g_reuse.left++; // (reuse_tick counts a frame)
        reuse_tick();
    }
    char b[160];
    snprintf(b, sizeof b, "reuse hunt for %p: %d frames, species %p\n", target, frames, species);
    return b;
}
std::string debug_chunk(void* obj)
{
    // tests (BUG-1099): the heap chunk of an object (docs/re/creature.md#creature-freed-in-cinematic): its size, whether
    // the chunk before it and the one after it are in use. A freed block merges with a free neighbour: then no new
    // object of the size starts at its address (the reuse hunts miss)
    uint8_t* t = (uint8_t*)obj;
    char b[160];
    if (!t || !skg::readable(t - 4, 4)) {
        snprintf(b, sizeof b, "chunk %p: not readable\n", obj);
        return b;
    }
    uint32_t hdr = *(uint32_t*)(t - 4), sz = hdr & ~7u;
    int self = -1, next = -1;
    if (sz >= 16 && sz <= 0x100000 && skg::readable(t - 8 + sz, 8)) {
        uint32_t nh = *(uint32_t*)(t - 8 + sz + 4), nsz = nh & ~7u; // the next chunk's header (bit 0: this one in use)
        self = (int)(nh & 1);
        if (nsz >= 16 && nsz <= 0x1000000 && skg::readable(t - 8 + sz + nsz + 4, 4))
            next = (int)(*(uint32_t*)(t - 8 + sz + nsz + 4) & 1);
    }
    int refs = skg::readable(t + 8, 4) ? *(int*)(t + 8) : -1; // the object's reference count (+8)
    snprintf(b, sizeof b, "chunk %p size=%X prev_used=%d used=%d next_used=%d refs=%d\n", obj, sz, (int)(hdr & 1), self,
             next, refs);
    return b;
}
void debug_reuse_free_first(int frames)
{
    g_reuse.free_wait = frames > 0 ? frames : 60;
    // (only with a heap chunk header that reads as one in use; otherwise the hunt tries at once, as before)
    uint32_t sz = g_reuse.hdr0 & ~7u;
    g_reuse.free_first = sz >= 16 && sz <= 0x100000;
    if (g_reuse.free_first && !(g_reuse.hdr0 & 1))
        g_reuse.left = 0; // the chunk before is free: the freed block merges into it, no creation starts at the target
}
void debug_reuse_wait_free(int tries)
{
    // (only with a heap chunk header that reads as one)
    uint32_t sz = g_reuse.hdr0 & ~7u;
    if (sz >= 16 && sz <= 0x100000 && (g_reuse.hdr0 & 1))
        g_reuse.wait_free = std::max(1, tries);
}
void debug_reuse_after_free(int burst, bool keep, bool end_merged)
{
    g_reuse.burst_free = std::max(0, burst);
    g_reuse.keep_free = keep;
    // M: a target whose chunk before is free (header bit 0 clear) merges backward when freed: no creation starts at its
    // address (docs/re/creature.md#creature-reuse-merged), the round ends at once
    uint32_t sz = g_reuse.hdr0 & ~7u;
    if (end_merged && sz >= 16 && sz <= 0x100000 && !(g_reuse.hdr0 & 1))
        g_reuse.left = 0;
}
uint32_t handler_dropped() { return g_handler_dropped; }
void* debug_proxy_creature(uint16_t id)
{
    auto it = px_find(id);
    return it == nullptr ? nullptr : it->ref.p;
}
std::string debug_reuse_status()
{
    char b[200];
    snprintf(b, sizeof b, "reuse target=%p left=%d tries=%d unlisted_at=%d hit=%p serial=%u hit_frame=%llu frame=%llu listed_now=%d kept=%u\n",
             (void*)g_reuse.target, g_reuse.left, g_reuse.tries, g_reuse.unlisted_at, g_reuse.hit, g_reuse.hit_serial,
             (unsigned long long)g_reuse.hit_frame, (unsigned long long)H->frame_index(), (int)game::listed(g_reuse.target), (unsigned)g_reuse.kept.size());
    std::string s = b;
    uint8_t* tt = g_reuse.target;
    uint32_t hsz = g_reuse.hdr0 & ~7u;
    uint32_t hdr_now = tt && skg::readable(tt - 4, 4) ? *(uint32_t*)(tt - 4) : 0;
    uint32_t next_now = tt && hsz >= 16 && hsz <= 0x100000 && skg::readable(tt - 8 + hsz + 4, 4) ? *(uint32_t*)(tt - 8 + hsz + 4) : 0;
    int refs_now = tt && skg::readable(tt + 8, 4) ? *(int*)(tt + 8) : -1;
    snprintf(b, sizeof b, "chunk hdr=%08X freed_at=%d freed_frame=%llu hdr_free=%08X next_free=%08X foot_free=%08X"
             " hdr_now=%08X next_now=%08X refs_now=%d\n",
             g_reuse.hdr0, g_reuse.freed_at, (unsigned long long)g_reuse.freed_frame, g_reuse.hdr_free, g_reuse.next_free,
             g_reuse.foot_free, hdr_now, next_now, refs_now);
    s += b;
    if (g_reuse.hit && !g_reuse.herds) { // the new object at the freed address: what the game does with it now
        bool l = game::listed(g_reuse.hit, 0x18EB45Eu) && game::object_serial(g_reuse.hit) == g_reuse.hit_serial;
        net::Vec3 q = l ? game::position(g_reuse.hit) : net::Vec3{};
        uint16_t pid = 0;
        const bool as_proxy = l && px_id_of(g_reuse.hit, pid);
        snprintf(b, sizeof b, "hit alive=%d pos=(%.2f %.2f %.2f) puppet=%d as_proxy=%d\n", (int)l, q.x, q.y, q.z,
                 (int)(l && game::is_puppet(g_reuse.hit)), as_proxy ? (int)pid : -1);
        s += b;
    }
    for (void* m : g_reuse.made) {
        snprintf(b, sizeof b, "  made %p\n", m);
        s += b;
    }
    return s;
}

// host: an NPC of the given species (crt instance) a few metres from the avatar, in a herd of its
// own (tests: a species only the host's profile has, like a creation of its My Creations)
void* debug_spawn(uint32_t instance)
{
    void* av = game::avatar();
    void* sp = av ? game::species_by_key({instance, 0x2B978C46u, 0x40626200u}) : nullptr;
    if (!sp)
        return nullptr;
    net::Vec3 p = game::position(av);
    p.x += 4.f;
    void* herd = game::create_herd(p, sp);
    void* c = herd ? game::spawn_creature(p, sp, herd) : nullptr;
    if (c && g_console_npc_fix)
        g_console_npcs.insert(c); // BUG-0673: not a saved stray
    return c;
}

// host (tests, BUG-0044): dead NPC #id's object becomes a living creature of its species again, the
// state host_tick meets when the game builds a new creature in a freed one (cCreatureAnimal::Create
// with its reuse flag takes a free slot of the creature pool whose object had the same species
// profile, 0xAD2020). A natural reuse could not be forced: DestroyInstance on a corpse, then up to 8
// Create(reuse) of its species over 8 frames, never returned the freed object (2026-10-28, lane 5).
// So the object itself is made alive again: the death flag cleared, full health.
std::string debug_reuse(uint16_t id)
{
    void* c = host_npc(id);
    if (!is_host() || !c)
        return "not the host or no such npc";
    char b[160];
    snprintf(b, sizeof b, "npc #%u %p species %08X dead=%d: alive again (as a new creature in its object)", id, c,
             game::species_instance(c), (int)game::is_dead(c));
    *((uint8_t*)c + game::kDeadOff) = 0;
    game::set_health(c, game::max_health(c));
    return b;
}

// host (tests, BUG-1100): NPC #id's object marked dead (the death flag set, health 0): the state debug_reuse starts from,
// where no hit reaches the NPC (Civ: the host's own blows are not a creature's)
std::string debug_kill(uint16_t id)
{
    void* c = host_npc(id);
    if (!is_host() || !c)
        return "not the host or no such npc";
    game::set_health(c, 0.f);
    *((uint8_t*)c + game::kDeadOff) = 1;
    char b[96];
    snprintf(b, sizeof b, "npc #%u %p species %08X: dead (flag set)", id, c, game::species_instance(c));
    return b;
}

// host (tests): an epic creature (archetype 0xFC811218, isEpic: always hostile to the player,
// docs/re/tribe.md E) `dist` m from player `player`'s creature (0: the host's avatar), of the species
// of the nearest NPC (everybody has its model)
void* debug_spawn_epic(uint8_t player, float dist, uint32_t arch, uint32_t species)
{
    void* av = game::avatar();
    void* who = player ? (C.puppet_of ? C.puppet_of(player) : nullptr) : av;
    if (!is_host() || !av || !who)
        return nullptr;
    net::Vec3 at = game::position(who);
    void* prof = nullptr;
    float bd = 1e9f;
    for (auto [c, hn] : hn_walk()) {
        if (!g_seen_now.count(c) || game::is_dead(c) || game::herd_of(c) == game::avatar_herd() || !game::species_profile(c))
            continue;
        float d = net::dist(game::position(c), at);
        if (d < bd) {
            bd = d;
            prof = game::species_profile(c);
        }
    }
    if (species) // a given species (crt instance), e.g. the one of an epic of the planet
        prof = game::species_by_key({species, 0x2B978C46u, 0x40626200u});
    if (!prof)
        return nullptr;
    float r = std::sqrt(at.x * at.x + at.y * at.y + at.z * at.z);
    net::Vec3 up = r > 1 ? net::Vec3{at.x / r, at.y / r, at.z / r} : net::Vec3{0, 0, 1};
    net::Vec3 side = std::fabs(up.x) < 0.9f ? net::Vec3{0, -up.z, up.y} : net::Vec3{-up.z, 0, up.x};
    float sl = std::sqrt(side.x * side.x + side.y * side.y + side.z * side.z);
    net::Vec3 p{at.x + side.x / sl * dist + up.x, at.y + side.y / sl * dist + up.y, at.z + side.z / sl * dist + up.z};
    static uintptr_t herd_fn = H->sym("Simulator::cGameNounManager::CreateHerd"),
                     create = H->sym("Simulator::cCreatureAnimal::Create");
    void* nm = game::noun_manager();
    float pp[3] = {p.x, p.y, p.z};
    void* herd = nm && herd_fn && create ? skg::thiscall<void*>(herd_fn, nm, pp, prof, 0, false, 0, false) : nullptr;
    if (!herd)
        return nullptr;
    *(uint32_t*)((uint8_t*)herd + 0x88) = arch;  // e.g. 0x95511253 / 0xFC811218: isEpic = 1
    *(uint32_t*)((uint8_t*)herd + 0xF0) = 0;     // generation
    // as an epic herd of the planet has them (runtime 2026-10-25): archetype group 2, territory 50 m,
    // personality 9 (without these the spawned epic wandered and never attacked anybody)
    *(uint32_t*)((uint8_t*)herd + 0x8C) = 2;
    *(float*)((uint8_t*)herd + 0x108) = 50.f;
    *(uint32_t*)((uint8_t*)herd + 0x15C) = 9;
    void* c = skg::cdecl_call<void*>(create, pp, prof, 1, herd, false, false);
    *(int32_t*)((uint8_t*)herd + 0xF4) = 0; // no more members
    static uintptr_t enable = H->sym("Simulator::cHerd::SetEnabled");
    if (enable && c)
        skg::thiscall<void>(enable, herd, true); // CreateHerd leaves it disabled in the creature stage
    return c;
}

bool debug_host_hit(uint16_t id, float damage, float push)
{
    void* it = hn_obj(id);
    if (!it || !g_seen_now.count(it) || !game::avatar())
        return false;
    if (push > 0) { // BUG-0383 (tests): a hit that throws it, away from the avatar and up (as a charge does)
        net::Vec3 a = game::position(game::avatar()), b = game::position(it);
        float r = std::sqrt(b.x * b.x + b.y * b.y + b.z * b.z);
        net::Vec3 up = r > 1 ? net::Vec3{b.x / r, b.y / r, b.z / r} : net::Vec3{0, 0, 1};
        net::Vec3 d{b.x - a.x, b.y - a.y, b.z - a.z};
        float dl = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
        d = dl > 0.1f ? net::Vec3{d.x / dl, d.y / dl, d.z / dl} : up;
        game::hit_push(it, damage, 0, game::avatar(),
                       {(d.x + up.x * 0.5f) * push, (d.y + up.y * 0.5f) * push, (d.z + up.z * 0.5f) * push});
        return true;
    }
    game::hit(it, damage, 0, game::avatar()); // through the damage filter
    return true;
}

// tests: the message an attack of the avatar on host NPC `id` posts (FUN_00C02B40, the creature's
// attack vt 0xB8: ExecuteAction(0xD335362C, {attacker, target, 0}) to every creature-stage
// listener, CreatureStageEventHandler among them; docs/re/creature.md 4)
bool debug_attack_msg(uint16_t id)
{
    void* it = hn_obj(id);
    void* av = game::avatar();
    static uintptr_t get = H->sym("App::cCreatureModeStrategy::Get"),
                     exec = H->sym("App::cCreatureModeStrategy::ExecuteAction");
    if (!it || !g_seen_now.count(it) || !av || !get || !exec)
        return false;
    void* strat = skg::cdecl_call<void*>(get);
    if (!strat)
        return false;
    void* msg[3] = {av, it, nullptr};
    skg::thiscall<void>(exec, strat, 0xD335362Cu, (void*)msg);
    return true;
}

bool debug_hurt(uint8_t player, uint16_t id, float damage)
{
    void* it = hn_obj(id);
    void* pup = C.puppet_live ? C.puppet_live(player) : C.puppet_of(player); // BUG-1674
    if (!it || !g_seen_now.count(it) || !pup)
        return false;
    g_test_hit = true;
    game::hit(pup, damage, 0, it);
    g_test_hit = false;
    return true;
}
void for_each_diag(void (*fn)(const char* key, const net::Vec3& p, void* user), void* user)
{
    if (!is_guest())
        return;
    char k[8];
    const double now = H->time_seconds();
    for (auto [id, pe, px] : px_walk())
        if (px_live(pe) && px.diag_have && px_alive(pe) && !px.killed) {
            snprintf(k, sizeof k, "q%u", (unsigned)id);
            fn(k, px.diag_want, user);
            if (!px.buf.empty()) { // u<id>: M1's raw lead now (const: no late_time, no smoothing; changes no state)
                snprintf(k, sizeof k, "u%u", (unsigned)id);
                fn(k, px.buf.raw_lead(now), user);
            }
        }
}


// `damage: <victim> hit by <kind> owner=<host|guest id|npc|-> posse=<0|1|?> amount=<hp>[ <how>]`, where a hit
// on a player (its avatar, or its puppet on the host) is applied, forwarded or dropped. kind: none (no
// attacker), avatar, player (a partner's puppet), proxy (guest: a host NPC's copy), pack / family (the
// host's own party, cCreatureAnimal +0xB58 & 0x100 / the avatar's herd), object (a UFO, vehicle, turret or
// building, BUG-1077), npc. posse=1: the attacker is
// of the hit game's player's party (BUG-0374 class); `?`: not known here (a guest knows only the host's
// family flag). posse=1 hits that land are written every time, the others rate limited (trace::ev).
// BUG-1077: since BUG-0790 the attacker of a hit may be a vehicle, UFO, turret or building (the combatant's owner
// object); the line still read the creature flags (+0xB58 & 0x100 pack, the herd) of every attacker, in a UFO the
// bytes of whatever lies there: a UFO's hit on the guest's puppet was written "hit by pack ... posse=1" in 3 of 6
// attacker_owner runs (the monitor's posse_damage gate failed; the hit itself was forwarded as it should). Now an
// attacker that is no creature or citizen (noun) is written as `object`, never of the party.
// `coop.fix npc.hit_log_object off`: read as a creature (0.7.13).
static bool g_hit_log_object = true;
COOP_FIX("npc.hit_log_object", "BUG-1077", g_hit_log_object,
         "monitor: a hit by a UFO, vehicle, turret or building is written as an object's hit, not read as a creature's (no false posse=1)");

void log_hit(uint8_t victim, void* a, float amount, const char* how, bool from_host)
{
    if (!trace::on() || !C.sess)
        return;
    const char* kind = "npc";
    std::string owner = "npc";
    bool posse = false, known = true;
    void* av = game::avatar();
    if (!a) {
        kind = "none";
        owner = "-";
        known = !from_host; // the host's NPC that hit is not mirrored here
    } else if (a == av) {
        kind = "avatar";
        owner = is_host() ? "host" : std::to_string(C.sess->my_id());
    } else if (uint16_t pid; px_id_of(a, pid)) {
        kind = "proxy";
        const PxE* px = px_find(pid);
        posse = px != nullptr && (px->data.flags & net::NF_FAMILY);
        known = posse;
    } else if (game::is_puppet(a)) {
        kind = "player";
        owner = "-";
        for (auto& p : C.sess->players())
            if (C.puppet_of && C.puppet_of(p.id) == a)
                owner = p.id == 0 ? "host" : std::to_string(p.id);
    } else if (uint32_t noun = g_hit_log_object && game::attacker_owner_fix() ? game::noun_id(a) : 0u;
               noun && noun != 0x18EB45Eu && noun != 0x18EB4B7u) { // BUG-1077: not a creature (UFO, vehicle, ...)
        kind = "object";
        owner = "-";
    } else {
        bool pack = (skg::field<uint32_t>(a, game::kFlagsOff) & 0x100) != 0;
        posse = creature_hp::host_party(a);
        kind = pack ? "pack" : posse ? "family" : "npc";
    }
    char b[200];
    snprintf(b, sizeof b, "%u hit by %s owner=%s posse=%s amount=%.1f%s%s", victim, kind, owner.c_str(),
             !known ? "?" : posse ? "1" : "0", amount, *how ? " " : "", how);
    if (posse && amount > 0)
        trace::line("damage", "%s", b);
    else {
        char key[64];
        snprintf(key, sizeof key, "%u hit by %s%s", victim, kind, amount > 0 ? "" : " (none)");
        trace::ev("damage", key, "%s", b);
    }
}

struct ProxyAudit {
    double under_since = -1, off_since = -1;
    double seen = 0;
    // BUG-0440 (diagnostics): the host's NPC between two audits (0.25 s): its largest step in the last 3 s and when,
    // and where the proxy and its error were when it went off (a host snap or a proxy that falls behind)
    net::Vec3 last_t{};
    bool have_t = false;
    float jump = 0;
    double jump_at = -1;
    net::Vec3 off_p0{};
    float off_e0 = 0;
};
static std::unordered_map<uint16_t, ProxyAudit> g_audit;
static std::set<uint16_t> g_audit_under, g_audit_stuck; // since the last trace line
static double g_audit_at = 0;

void clear_proxy_audit()
{
    g_audit.clear();
    g_audit_under.clear();
    g_audit_stuck.clear();
    g_audit_at = 0;
}

void monitor_tick(double now)
{
    if (!g_enabled || !is_guest() || !npc_stage() || g_host_away || now - g_audit_at < 0.25)
        return;
    g_audit_at = now;
    for (auto [id, pe, px] : px_walk()) {
        auto& a = g_audit[id];
        a.seen = now;
        net::PlayerState s;
        if (!px_live(pe) || px.killed || game::is_destroyed(pe.ref.p) || !px_alive(pe) ||
            game::destroy_pending(pe.ref.p) || game::is_dead(pe.ref.p) || !px.buf.sample(now, s) || (s.flags & net::NF_DEAD)) {
            a.under_since = a.off_since = -1;
            continue;
        }
        net::Vec3 p = game::position(pe.ref.p);
        float r = drive::speed(p), rt = drive::speed(s.pos), g = game::ground_radius(p);
        bool under = g > 0 && r - g < -0.5f;
        // off: from the host's NPC taken to this proxy's distance from the centre (each game its own
        // ground: Tribe drives at its own height, BUG-0329)
        net::Vec3 t = rt > 1 && r > 1 ? net::Vec3{s.pos.x * r / rt, s.pos.y * r / rt, s.pos.z * r / rt} : s.pos;
        bool off = net::dist(p, t) > 3.f;
        if (a.have_t) {
            float st = net::dist(a.last_t, t);
            if (st >= a.jump || now - a.jump_at > 3.0) {
                a.jump = st;
                a.jump_at = now;
            }
        }
        a.last_t = t;
        a.have_t = true;
        if (off && a.off_since < 0) {
            a.off_p0 = p;
            a.off_e0 = net::dist(p, t);
        }
        a.under_since = under ? (a.under_since < 0 ? now : a.under_since) : -1;
        a.off_since = off ? (a.off_since < 0 ? now : a.off_since) : -1;
        // which one and where (players' reports too): the first of each kind per line
        if (under && now - a.under_since >= 1.0 && g_audit_under.insert(id).second && g_audit_under.size() == 1)
            trace::line("npc", "proxy %u (species %08X) %.2f m under this game's ground at (%.1f %.1f %.1f) for %.1f s, the "
                        "host's NPC %.1f m from it (%s%s), made %.1f s ago at %.2f m over the ground", id, px.key.instance,
                        g - r, p.x, p.y, p.z, now - a.under_since, net::dist(p, t),
                        px.kinematic ? "placed on the host's path" : "driven", now < px.manual_until ? ", test walk" : "",
                        now - px.made_at, px.made_agl);
        if (off && now - a.off_since >= 2.0 && g_audit_stuck.count(id) == 0 && g_audit_stuck.empty()) {
            // BUG-0440 / BUG-0386 (diagnostics): the driving's own view (its error to the target it walks to, the place
            // lost / held by the game, teleports) and the nearest other proxy (a herd mate holding it?)
            float near_d = 1e9f;
            uint16_t near_id = 0;
            for (auto [oid, oe, ox] : px_walk())
                if (oid != id && px_live(oe) && !ox.killed && px_alive(oe)) {
                    float d = net::dist(game::position(oe.ref.p), p);
                    if (d < near_d) {
                        near_d = d;
                        near_id = oid;
                    }
                }
            uint32_t cur_anim = 0;
            game::drawn_state(pe.ref.p, nullptr, &cur_anim);
            // BUG-1106 (diagnostics): what stands where the host's NPC is (a building or rock of this game only?) and
            // whether a hold in the air puts the body back
            net::Vec3 hold_at{};
            const bool air_held = game::air_held(pe.ref.p, &hold_at);
            char hold_b[48];
            snprintf(hold_b, sizeof hold_b, air_held ? "%.1f m from it" : "none", net::dist(hold_at, p));
            trace::line("npc", "proxy %u: walk err %.2f m, held %d, place lost %u, teleports %u, walked %d, nearest proxy %u at "
                        "%.1f m; objects within 3 m: %s; pushed back %.1f m/s, off its placing after the call %.2f m, game "
                        "speed %.1f m/s; raised ground (surface over the terrain) under it %.2f m, at its target %.2f m; anim %08X, "
                        "loco mode %d, grounded %d, nest herd %d, host's speed %.1f, walk speed %.1f; objects within 3 m of its target: %s; "
                        "air hold %s (BUG-0440, BUG-1106)", id, px.drv.last_err, (int)px.drv.held, (unsigned)px.drv.place_lost,
                        (unsigned)px.drv.teleports, (int)px.drv.kinematic, near_id, near_d,
                        game::objects_near(p, 3.f, pe.ref.p).c_str(), px.drv.back_ema, px.drv.readback_ema,
                        drive::speed(game::velocity(pe.ref.p)), game::surface_radius(p) - game::ground_radius(p),
                        game::surface_radius(t) - game::ground_radius(t), cur_anim, *(int32_t*)((uint8_t*)pe.ref.p + game::kLocoModeOff),
                        (int)game::grounded(pe.ref.p), game::herd_of(pe.ref.p) && game::herd_nest(game::herd_of(pe.ref.p)) ? 1 : 0,
                        drive::speed(s.vel), px.walk_sp, game::objects_near(t, 3.f, pe.ref.p).c_str(), hold_b);
        }
        if (off && now - a.off_since >= 2.0 && g_audit_stuck.insert(id).second && g_audit_stuck.size() == 1)
            trace::line("npc", "proxy %u (species %08X) %.1f m off the host's NPC for %.1f s at (%.1f %.1f %.1f), host's speed "
                        "%.1f m/s (%s%s); went off at %.1f m, the proxy moved %.1f m since; the host's NPC's largest step "
                        "between two audits (0.25 s) %.1f m, %.1f s ago (BUG-0440)", id, px.key.instance, net::dist(p, t),
                        now - a.off_since, p.x, p.y, p.z, drive::speed(s.vel),
                        px.kinematic ? "placed on the host's path" : px.air ? "in the air" : "driven",
                        now < px.manual_until ? ", test walk" : "", a.off_e0, net::dist(p, a.off_p0), a.jump, now - a.jump_at);
    }
    for (auto it = g_audit.begin(); it != g_audit.end();)
        it = now - it->second.seen > 5.0 ? g_audit.erase(it) : std::next(it);
}

std::string monitor_fields()
{
    if (!is_guest() || !npc_stage())
        return "";
    char b[64];
    snprintf(b, sizeof b, " proxy_under=%u proxy_stuck=%u", (unsigned)g_audit_under.size(), (unsigned)g_audit_stuck.size());
    g_audit_under.clear();
    g_audit_stuck.clear();
    return b;
}



} // namespace npc
