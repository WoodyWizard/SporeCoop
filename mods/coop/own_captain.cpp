// BUG-1475 (#217 a, the idea of PR #217 by IltonBJSilva; WP-K1 of docs/plan-0.7.17.md): a guest plays its own captain
// on its own game in Space. docs/re/space.md#space-own-captain, the rules captain::own_step (captain_logic.h).
//
// A guest in the host's Space world plays the host's empire, whose captain (cEmpire +0xC4, mCaptainKey) is the host's
// (the save's). With creature.mode own and a creation of its own in play (creations::plays_own), the guest's game
// takes that creation as the empire's captain 5 s after the Space world came (the world's own start first), when this
// game can load it and has its species (BUG-1111's portrait and BUG-1278's stats read both; their guards stay). The key
// is written as cEmpire_SetCaptainKey 0xC31100 writes it, without the setter's 0xC75B40: that one writes the player's
// consequence cards into the captain creation's Sporepedia metadata in its own database (0x555F70, Ghidra 2026-11-23),
// which would change the guest's own My Creations creature for good. A captain the game sets later (the outfitter's
// result, "Name Your Captain") is the player's own: kept as its captain, remembered per world (worlds.ini [captain]).
// An own creation under a key of the host's world (BUG-0278: shadowed here) keeps the host's captain.
// Saves: mCaptainKey is a key attribute (cEmpire's table 0x1572B60, entry 0x1572D04, written by Stream_WriteResourceKey);
// while a save is written (savestrip's save hooks) the field holds the world's captain and ours again after it: the
// guest's save names the host's captain only. At the session's end the world's captain is put back.
// `coop.fix space.own_captain off`: the empire keeps the host's captain (0.7.16.1).
#include "own_captain.h"

#include <cstdio>
#include <cstring>
#include <string>

#include "captain_logic.h"
#include "creations.h"
#include "fixes.h"
#include "game.h"
#include "i18n.h"
#include "lifecycle.h"
#include "modes.h"
#include "own_world.h"
#include "savestrip.h"
#include "space_ext.h"
#include "space_rivals.h"
#include "species_line_core.h"
#include "sporekit_game.hpp"

namespace creations {
Key host_captain_orig(const Key& k);
}

namespace own_captain {

static const SkHost* H;
static SkMod* M;
static net::Session* S;
static uintptr_t a_Empire;

static bool g_fix = true;
COOP_FIX("space.own_captain", "BUG-1475", g_fix,
         "space: a guest's empire has the guest's own creature as its captain on the guest's game (the host's in saves)");

struct K3 {
    uint32_t i = 0, t = 0, g = 0;
};
static K3 g_orig, g_mine;             // the world's captain, ours (instance 0: none set)
static K3 g_save_prev, g_save_written; // exact key swapped out/in during save_start -> save_end
static uint32_t g_epoch, g_world;     // the Space world they belong to
static uint32_t g_note_world;         // world crc where g_adopted captain was last persisted
static uint32_t g_note_remap_src;     // cached shadowed captain note instance -> unshadowed local key
static creations::Key g_note_remap_dst;
static uint32_t g_note_remap_pending; // CORE-10: deferred line_pack/line_register outside Present()
static uint32_t g_note_remap_failed;
static bool g_note_remap_queued;
static uint32_t g_note_remap_gen = 1;
static double g_since, g_next;
static bool g_saving;                 // the save hooks put the world's captain in
static bool g_adopted;                // g_mine is a captain the game made for this player
static bool g_orig_read;              // g_orig holds the world's captain
static unsigned g_sets, g_adopts, g_saves, g_puts, g_shadowed, g_unknown;
static const char* g_why = "";

static uint8_t* empire()
{
    uint8_t* e = a_Empire ? skg::cdecl_call<uint8_t*>(a_Empire) : nullptr;
    return e && skg::readable(e + 0xC4, 12) ? e : nullptr;
}
static K3 at(uint8_t* e)
{
    K3 k;
    memcpy(&k, e + 0xC4, 12);
    return k;
}
static void write(uint8_t* e, const K3& k) { memcpy(e + 0xC4, &k, 12); }
static bool same(const K3& a, const K3& b) { return a.i == b.i && a.t == b.t && a.g == b.g; }
static bool is_remapped_host_key(const K3& k) { return (k.i & 0xFF000000u) == 0x7D000000u; }
static K3 unmap_host_captain(const K3& k)
{
    if (!is_remapped_host_key(k))
        return k;
    creations::Key orig = creations::host_captain_orig({k.i, k.t, k.g});
    return {orig.instance, orig.type, orig.group};
}

creations::Key real_own_captain_for_shadow(const creations::Key& k)
{
    if (!k.instance || !creations::is_ephemeral_instance(k.instance))
        return {};
    if (g_note_remap_src && !creations::is_ephemeral_instance(g_note_remap_src) &&
        g_note_remap_dst.instance == k.instance) {
        return {g_note_remap_src, k.type ? k.type : g_note_remap_dst.type,
                k.group ? k.group : g_note_remap_dst.group};
    }
    creations::Key orig = creations::ephemeral_orig(k);
    if (orig.instance && !creations::is_ephemeral_instance(orig.instance))
        return orig;
    if (g_mine.i == k.instance) {
        creations::Option mo = creations::mine(creations::kCreature);
        if (!mo.from_host && mo.key.instance && !creations::is_ephemeral_instance(mo.key.instance))
            return mo.key;
    }
    return {};
}

static uint32_t persistable_captain_inst(const K3& k)
{
    if (!k.i)
        return 0;
    if (!creations::is_ephemeral_instance(k.i))
        return k.i;
    creations::Key real = real_own_captain_for_shadow({k.i, k.t, k.g});
    return real.instance && !creations::is_ephemeral_instance(real.instance) ? real.instance : 0u;
}

static bool guest() { return S && S->role() == net::Role::Client && S->connected() && !own_world::space_other(); }

// CORE-10: run creations::line_pack + creations::line_register outside Present() with generation guard.
static void resolve_saved_captain_task(uint32_t note, uint32_t gen)
{
    g_note_remap_queued = false;
    if (gen != g_note_remap_gen || !g_fix || !guest() || game::mode_id() != modes::kSpace || !note ||
        note != g_note_remap_pending)
        return;
    g_note_remap_pending = 0;
    creations::Key n{note, captain::kCreatureType, captain::kCreatureGroup};
    if (!creations::host_shadows(creations::kCreature, n))
        return;
    std::vector<uint8_t> data;
    uint32_t content = 0;
    if (creations::line_pack(n, data, content) && content) {
        uint32_t shared = species::shared_instance(content);
        // CORE-07: local_own=true so real_own_captain_for_shadow and save restore resolve our shadowed own captain.
        creations::Key reg = creations::line_register(data, shared, "our own captain", true);
        if (reg.instance) {
            g_note_remap_src = note;
            g_note_remap_dst = reg;
            g_note_remap_failed = 0;
            g_next = 0;
            return;
        }
    }
    g_note_remap_failed = note;
}

// Resolve a saved per-world captain note (worlds.ini [captain]) to a loadable unshadowed key.
static creations::Key resolve_saved_captain(uint32_t note)
{
    creations::Key n{note, captain::kCreatureType, captain::kCreatureGroup};
    if (!creations::host_shadows(creations::kCreature, n))
        return n;
    if (creations::mine(creations::kCreature).key == n) {
        creations::Key oh = creations::own_here(creations::kCreature);
        if (oh.instance && !creations::host_shadows(creations::kCreature, oh))
            return oh;
    }
    if (g_note_remap_src == note && g_note_remap_dst.instance && creations::key_known(g_note_remap_dst))
        return g_note_remap_dst;
    if (g_note_remap_failed == note)
        return {};
    if (!g_note_remap_queued && H && H->run_outside_frame) {
        g_note_remap_pending = note;
        g_note_remap_queued = true;
        const uint32_t gen = g_note_remap_gen;
        if (!sk_post_outside_frame(H, [note, gen]() { resolve_saved_captain_task(note, gen); }))
            g_note_remap_queued = false;
    }
    return {};
}

// the creation this game would take as its captain now ({} with g_why: none)
static K3 wanted()
{
    // Always check a per-world saved captain note FIRST, before creature.mode / plays_own gates:
    // a guest who customized their captain in the Space Captain Outfitter keeps it across rehost/rejoin.
    const uint32_t note = creations::world_note("captain", g_world);
    if (note_overrides_mode_gates(note)) {
        creations::Key nk = resolve_saved_captain(note);
        if (nk.instance && !creations::host_shadows(creations::kCreature, nk) && creations::key_known(nk) &&
            game::species_by_key({nk.instance, nk.type, nk.group})) {
            g_why = "";
            return {nk.instance, nk.type, nk.group};
        }
        if (g_note_remap_queued && g_note_remap_pending == note) {
            g_why = "resolving shadowed saved captain";
            return {};
        }
        if (creations::one_creature() || !creations::plays_own(creations::kCreature)) {
            if (!nk.instance) {
                g_shadowed++;
                g_why = "saved captain key is shadowed by host world (BUG-0278)";
            } else {
                g_unknown++;
                g_why = "saved captain is not loadable here yet";
            }
            return {};
        }
    }
    if (creations::one_creature()) {
        g_why = "creature.mode host";
        return {};
    }
    if (!creations::plays_own(creations::kCreature)) {
        g_why = "no own creature in play";
        return {};
    }
    // Use own_here() so a guest creature whose raw key is shadowed by the host's world (BUG-0278)
    // resolves to its unshadowed remapped key instead of giving up.
    creations::Key k = creations::own_here(creations::kCreature);
    if (!k.instance || !captain::is_creature(k.type, k.group)) {
        g_why = "no own creature key";
        return {};
    }
    if (creations::host_shadows(creations::kCreature, k)) {
        g_shadowed++;
        g_why = "the own key is one of the host's world here (BUG-0278)";
        return {};
    }
    if (!creations::key_known(k) || !game::species_by_key({k.instance, k.type, k.group})) {
        g_unknown++;
        g_why = "the own creature is not loadable here yet";
        return {};
    }
    g_why = "";
    return {k.instance, k.type, k.group};
}

// the world's captain back (session end, the switch turned off)
static void put_back()
{
    // BUG-1786 (SPACE-19) & audit #303 #1: in Space Together restore g_orig; in unified Space Rivals
    // keep non-ephemeral own captains, but ALWAYS restore ephemeral (0x7A..0x7D) captain keys back to
    // their real non-ephemeral My Creations key before creations::on_session_end (-46) drops g_line_pkgs.
    uint8_t* e = empire();
    if (e) {
        const K3 cur = at(e);
        const creations::Key real = real_own_captain_for_shadow({cur.i, cur.t, cur.g});
        uint32_t target_i = 0;
        if (should_restore_captain_on_save_or_end(spacerivals::active(), own_world::space_other(), cur.i, g_mine.i,
                                                  g_orig.i, real.instance, target_i)) {
            K3 dst = cur;
            if (target_i == g_orig.i && g_orig.i)
                dst = g_orig;
            else if (target_i == real.instance && real.instance)
                dst = {real.instance, real.type ? real.type : cur.t, real.group ? real.group : cur.g};
            else
                dst.i = target_i;
            write(e, dst);
            g_puts++;
        }
    }
    g_mine = {};
    ++g_note_remap_gen;
    g_note_remap_src = 0;
    g_note_remap_dst = {};
    g_note_remap_pending = 0;
    g_note_remap_failed = 0;
}

void tick(double now)
{
    // Never race ahead of savestrip::tick() -> save_end() while a save is temporarily holding g_orig.
    if (g_saving)
        return;
    if (now < g_next)
        return;
    g_next = now + 0.5;
    const uint32_t mode = game::mode_id();
    const bool space = mode == modes::kSpace;
    if (!mode_keeps_captain_state(mode)) {
        g_epoch = 0;
        g_world = 0;
        g_note_world = 0;
        g_since = now;
        g_orig = g_mine = {};
        g_adopted = g_orig_read = false;
        return;
    }
    if (!space)
        return; // keep g_epoch, g_world, g_orig, g_mine across Captain Outfitter / editor / adventure
    const uint32_t ep = game::stage_epoch(modes::kSpace);
    if (ep != g_epoch) { // another Space world: its own captain and empire
        ++g_note_remap_gen;
        g_note_remap_pending = 0;
        g_note_remap_failed = 0;
        g_epoch = ep;
        g_world = modes::current_world();
        g_note_world = 0;
        g_since = now;
        g_orig = g_mine = {};
        g_adopted = g_orig_read = false;
    }
    if (own_world::space_other()) {
        // Guest loaded its own separate Space save: never overwrite cEmpire+0xC4 or worlds.ini [captain].
        g_orig = g_mine = {};
        g_adopted = g_orig_read = false;
        g_note_world = 0;
        return;
    }
    if (g_world == 0)
        g_world = modes::current_world();
    if (g_adopted && g_mine.i && g_world != 0 && g_note_world != g_world) {
        if (uint32_t save_i = persistable_captain_inst(g_mine)) {
            creations::world_note_set("captain", g_world, save_i);
            g_note_world = g_world;
            H->log(M, SK_INFO, "own captain: saved adopted guest captain %08X for world %08X (BUG-1475)", save_i,
                   g_world);
        }
    }
    uint8_t* e = empire();
    if (!e)
        return;
    if (!g_fix || !guest()) {
        if (g_mine.i)
            put_back();
        return;
    }
    if (spacerivals::emigration_in_progress())
        return;
    const K3 cur = at(e);
    if (now - g_since < captain::kSettle)
        return; // (the world's own start: its captain is set at the Space enter, "Name Your Captain" may ask)
    const bool cur_remapped = is_remapped_host_key(cur);
    const K3 cur_world = cur_remapped ? unmap_host_captain(cur) : cur;
    const bool cur_is_host_cap = cur_remapped || creations::is_host_captain_key({cur.i, cur.t, cur.g});
    if (!g_orig_read) {
        if (cur_remapped && !cur_world.i)
            return; // never capture an unmapped 0x7D host remap key as the world's captain
        g_orig = cur_world;
        g_orig_read = true;
    }
    if (should_track_host_captain_update(g_adopted, g_orig_read, cur_world.i, g_orig.i, cur_is_host_cap))
        g_orig = cur_world;
    const K3 want = wanted();
    if (!want.i && g_mine.i && !g_adopted) { // no own creature any more (host mode, another choice): the world's
        put_back();
        return;
    }
    if (g_mine.i && !g_adopted && want.i && want.i != g_mine.i && same(cur, g_mine)) {
        write(e, want); // another own creature chosen: it is the captain now
        g_mine = want;
        g_sets++;
        return;
    }
    const bool eligible =
        is_adopt_or_set_eligible(want.i, g_mine.i, g_orig_read, cur_world.i, g_orig.i, cur_is_host_cap);
    switch (captain::own_step(true, eligible, now - g_since, cur_world.i, g_mine.i, g_orig.i, want.i)) {
    case captain::Own::kSet:
        write(e, want);
        g_mine = want;
        if (++g_sets <= 8)
            H->log(M, SK_INFO, "own captain: our empire's captain is our own %08X here (the world's %08X, BUG-1475)", want.i,
                   g_orig.i);
        break;
    case captain::Own::kAdopt: // the game made a new captain for us (the outfitter): ours
        if (cur_remapped || cur_is_host_cap || creations::is_ephemeral_instance(cur.i))
            break; // never adopt a host captain or ephemeral key as our own
        g_mine = cur;
        g_adopted = true;
        g_adopts++;
        if (g_world != 0) {
            if (uint32_t save_i = persistable_captain_inst(cur)) {
                creations::world_note_set("captain", g_world, save_i);
                g_note_world = g_world;
            }
        }
        H->log(M, SK_INFO, "own captain: guest's edited captain %08X adopted and saved for world %08X (BUG-1475)", cur.i,
               g_world);
        break;
    case captain::Own::kHold:
        if (!g_mine.i && !cur_remapped)
            g_mine = cur;
        break;
    case captain::Own::kNone:
        break;
    }
}

// savestrip's save hooks (main thread): non-ephemeral captain for the save, ours after it
static void save_start()
{
    uint8_t* e = empire();
    if (!e)
        return;
    const K3 cur = at(e);
    const creations::Key real = real_own_captain_for_shadow({cur.i, cur.t, cur.g});
    uint32_t target_i = 0;
    if (!should_restore_captain_on_save_or_end(spacerivals::active(), own_world::space_other(), cur.i, g_mine.i,
                                               g_orig.i, real.instance, target_i))
        return;
    K3 dst = cur;
    if (target_i == g_orig.i && g_orig.i)
        dst = g_orig;
    else if (target_i == real.instance && real.instance)
        dst = {real.instance, real.type ? real.type : cur.t, real.group ? real.group : cur.g};
    else
        dst.i = target_i;
    g_save_prev = cur;
    g_save_written = dst;
    write(e, dst);
    g_saving = true;
    g_saves++;
}
static void save_end()
{
    uint8_t* e = g_saving ? empire() : nullptr;
    if (e && same(at(e), g_save_written))
        write(e, g_save_prev);
    g_save_prev = g_save_written = {};
    g_saving = false;
}

static void on_session_end()
{
    put_back();
    g_orig = {};
    g_save_prev = g_save_written = {};
    g_orig_read = false;
    g_adopted = false;
    g_epoch = 0;
    g_world = 0;
    g_note_world = 0;
    g_saving = false;
    g_since = 0.0;
    g_next = 0.0;
}

LIFECYCLE_HOOK("own_captain.session", lifecycle::kSessionEnd, -47, [](const lifecycle::Ctx&) { on_session_end(); }, true);

creations::Key current_captain()
{
    if (game::mode_id() == modes::kSpace) {
        if (uint8_t* e = empire()) {
            K3 k = at(e);
            if (k.i)
                return {k.i, k.t, k.g};
        }
    }
    return g_mine.i ? creations::Key{g_mine.i, g_mine.t, g_mine.g} : creations::Key{};
}

bool pick_captain(const creations::Key& key, std::string* err)
{
    if (game::mode_id() != modes::kSpace) {
        if (err)
            *err = i18n::tr("Switch to Space stage to change your captain");
        return false;
    }
    uint8_t* e = empire();
    if (!e) {
        if (err)
            *err = i18n::tr("No active empire in Space");
        return false;
    }
    if (!key.instance) {
        if (g_orig_read && g_orig.i) {
            write(e, g_orig);
            g_mine = {};
            g_adopted = false;
            return true;
        }
        if (err)
            *err = i18n::tr("Pick a captain from the gallery");
        return false;
    }
    const K3 cur = at(e);
    if (!g_orig_read && cur.i && !is_remapped_host_key(cur)) {
        g_orig = cur;
        g_orig_read = true;
    }
    K3 want{key.instance, key.type ? key.type : 0x2B978C46u, key.group ? key.group : 0x40626200u};
    write(e, want);
    if (guest()) {
        g_mine = want;
        g_adopted = true;
        if (g_world != 0 && !creations::is_ephemeral_instance(want.i)) {
            creations::world_note_set("captain", g_world, want.i);
            g_note_world = g_world;
        }
    }
    H->log(M, SK_INFO, "own captain: picked captain %08X/%08X/%08X from F9 gallery", want.i, want.t, want.g);
    return true;
}

std::string status()
{
    uint8_t* e = game::mode_id() == modes::kSpace ? empire() : nullptr;
    K3 cur = e ? at(e) : K3{};
    char b[400];
    snprintf(b, sizeof b,
             "own captain: fix=%d guest=%d captain=%08X/%08X/%08X mine=%08X world=%08X sets=%u adopts=%u saves=%u "
             "puts=%u shadowed=%u unknown=%u why='%s'\n",
             (int)g_fix, (int)guest(), cur.i, cur.t, cur.g, g_mine.i, g_orig.i, g_sets, g_adopts, g_saves, g_puts,
             g_shadowed, g_unknown, g_why);
    return b;
}

void init(const SkHost* host, SkMod* mod, net::Session* sess)
{
    H = host;
    M = mod;
    S = sess;
    a_Empire = H->sym("Simulator::GetPlayerEmpire");
    savestrip::add_save_hooks(save_start, save_end);
    H->command_add(M, "coop.owncaptain",
                   "coop.owncaptain [save] - this guest's own captain in Space (BUG-1475); save: the save hooks once "
                   "(tests: the key a save would write)",
                   [](void*, int argc, const char* const* argv, SkOut* out) {
                       if (argc > 1 && !strcmp(argv[1], "save")) {
                           save_start();
                           uint8_t* e = empire();
                           K3 k = e ? at(e) : K3{};
                           save_end();
                           H->out_printf(out, "a save would write captain %08X\n", k.i);
                       }
                       H->out_printf(out, "%s", status().c_str());
                       return 0;
                   },
                   nullptr, SK_CMD_MAIN_THREAD);
}

} // namespace own_captain
