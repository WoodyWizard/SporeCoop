#include "creature_hp.h"
#include "lifecycle.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unordered_map>
#include <vector>

#include "creations.h"
#include "creature_rivals.h"
#include "fixes.h"
#include "game.h"
#include "max_hp_rule.h"
#include "npc.h"
#include "rivals.h"
#include "view_centres.h"
#include "net/interp.h"
#include "sporekit_game.hpp"

namespace creature_hp {

static const SkHost* H;
static SkMod* M;
static Ctx C;

// ---------------------------------------------------------------- BUG-0373
// The partner's puppet used to be pinned to its own full health every frame ("puppets mirror the
// remote health, never die locally"): the other player's health bar never moved, whatever hit the
// partner on its own screen ("we don't see each other's HP"). Now the puppet carries the partner's
// health and its max health (GetMaxHitPoints answers the partner's for a puppet), never below 1 % of
// it (a puppet never dies locally; a dead partner's puppet is hidden).
// `coop.fix creature.partner_hp off`: the puppet stays at its own full health (0.7.3.3).
static bool g_partner_hp = true;
COOP_FIX("creature.partner_hp", "BUG-0373", g_partner_hp, "creature: a partner's creature shows the partner's health and max health");

// ---------------------------------------------------------------- BUG-0374
// The host's pack (posse, +0xB58 & 0x100) and family (the avatar's herd) fought a partner: a guest's
// hit on one of them is applied on the host with the guest's puppet as the attacker, and the game's
// TakeDamage makes the victim (and its herd) fight back against the puppet; the damage filter
// forwarded every NPC hit on a puppet to its player, so the pack hurt and killed the guest. Now a
// partner's hit on the host's party is dropped (no friendly fire, as hits between players are), and a
// hit of the host's party on a puppet is not forwarded.
// `coop.fix npc.party_peace off`: both as in 0.7.3.3.
static bool g_party_peace = true;
COOP_FIX("npc.party_peace", "BUG-0374", g_party_peace, "creature: the host's pack and family never fight a partner");

// ---------------------------------------------------------------- BUG-0375
// The base max hit points of a creature (creature vt 0x7C, 0xC04170) add the brain level's health
// (table 0x150C890 by level, 0x4D1310) only for the world's player species (cSpeciesManager +0xA4);
// another species gets the herd's / tuning's value or level 0's. A guest playing its own creature in
// the host's world is such a species in its own game: its max health stayed at level 0's (14 while
// the host had 29 and 44). Its own avatar now gets what the player species gets.

constexpr uint32_t kAvatarBit = 0x200, kPackBit = 0x100;

typedef float(SK_THISCALL* MaxHp_t)(void*);
static MaxHp_t o_BaseMaxHp, o_GetMaxHp;
static uintptr_t a_SpeciesMgrGet, a_PlayerSpecies, a_LevelHealth;

struct PuppetHp {
    float hp = 0, max = 0;
    uint32_t serial = 0; // BUG-1715 (CRE-26): object_serial prevents ABA stale max_hp on reused address
};
static std::unordered_map<void*, PuppetHp> g_puppets;
// BUG-1055: the reported health of a puppet address ends with the session and the world (h_GetMaxHp answered the
// kept max for any creature at that address that was a puppet again)
LIFECYCLE_STATE("creature_hp.puppets", lifecycle::kSession | lifecycle::kWorld, nullptr, [] { g_puppets.clear(); },
                []() -> size_t { return g_puppets.size(); });
static uint32_t g_partner_hits_dropped, g_party_hits_dropped, g_puppet_sets;

static void* player_species()
{
    void* mgr = a_SpeciesMgrGet && a_PlayerSpecies ? skg::cdecl_call<void*>(a_SpeciesMgrGet) : nullptr;
    return mgr ? skg::thiscall<void*>(a_PlayerSpecies, mgr) : nullptr;
}

static int brain_level(void* c) { return skg::vcall<int>(c, 0xD8 / 4); } // 0xC02A60: [0x169E370] for the avatar / pack

// the player species' rule for our own avatar (and rival players' family herds in Creature Rivals):
// LevelHealth(level) + species health (+0x56C)
static bool own_base(void* c, float& out)
{
    if (!a_LevelHealth || !c || !game::in_creature_stage())
        return false;
    uint32_t flags = skg::field<uint32_t>(c, game::kFlagsOff);
    if (flags & kAvatarBit) {
        void* sp = skg::field<void*>(c, game::kSpeciesOff);
        void* ps = player_species();
        if (!sp || !ps || sp == ps)
            return false; // the world's species: the game adds the level itself
        out = skg::cdecl_call<float>(a_LevelHealth, brain_level(c)) + skg::field<float>(sp, 0x56C);
        return true;
    }
    if (creature_rivals::active()) {
        uint8_t fam = creature_rivals::creature_family_owner(c);
        if (fam >= 1 && fam < rivals::kMaxPlayers) {
            void* sp = skg::readable((uint8_t*)c + game::kSpeciesOff, 4) ? skg::field<void*>(c, game::kSpeciesOff) : nullptr;
            if (!sp || !skg::readable((uint8_t*)sp + 0x56C, 4))
                return false;
            int lvl = -1;
            // On the guest's own machine, match own avatar species for immediate live brain level.
            void* av = game::avatar();
            if (av && skg::readable((uint8_t*)av + game::kSpeciesOff, 4) &&
                skg::field<void*>(av, game::kSpeciesOff) == sp) {
                lvl = std::clamp(brain_level(av), 0, 5);
            }
            if (lvl < 0) {
                const auto& race = rivals::race_state();
                if (race.stage == rivals::Stage::Creature && race.players[fam].present)
                    lvl = std::clamp((int)std::lround(race.players[fam].primary), 0, 5);
            }
            if (lvl < 0 && C.puppet_of) {
                if (void* p = C.puppet_of(fam)) {
                    auto it = g_puppets.find(p);
                    if (it != g_puppets.end() && it->second.max > 0.f) {
                        out = it->second.max;
                        return true;
                    }
                }
            }
            if (lvl < 0)
                lvl = 0;
            out = skg::cdecl_call<float>(a_LevelHealth, lvl) + skg::field<float>(sp, 0x56C);
            return true;
        }
    }
    return false;
}

// ---------------------------------------------------------------- BUG-1292
// Found by the Lineages fork (PR #196, its BUG-9157): the base (0xC04170) reads species (+0xB20) +0x56C with no null
// check in three of its branches (max_hp_rule.h, docs/re/creature.md#creature-max-hp-null-species); the fork saw a
// creature without a species fault at 0xC04252 twice, from a herd update after a guest that joined dead confirmed its
// death caption. A creature without a species on such a branch now keeps the max health it has (at least 1).
// `coop.fix creature.max_hp_species off`: the game's base as it is (the fault).
static bool g_species_guard = true;
COOP_FIX("creature.max_hp_species", "BUG-1292", g_species_guard,
         "creature: a creature without a species keeps its max health instead of faulting in the game's base max health");
static uint32_t g_species_guarded;

static bool base_guarded(void* c, float& out)
{
    if (!g_species_guard || !c || !skg::readable((uint8_t*)c + game::kSpeciesOff, 4) ||
        skg::field<void*>(c, game::kSpeciesOff))
        return false;
    void* herd = skg::field<void*>(c, game::kHerdOff);
    float herd_hp = herd && skg::readable((uint8_t*)herd + 0x154, 4) ? skg::field<float>(herd, 0x154) : 0.f;
    if (!max_hp_rule::guard(true, true, game::mode_id() == 0x1654C10, player_species() == nullptr, herd != nullptr,
                            herd_hp, skg::field<void*>(c, 0xE84) != nullptr))
        return false;
    g_species_guarded++;
    out = max_hp_rule::fallback(skg::field<float>(c, game::kMaxHpOff));
    return true;
}

static float SK_THISCALL h_BaseMaxHp(void* c)
{
    float v;
    if (base_guarded(c, v))
        return v;
    if (own_base(c, v))
        return v;
    return o_BaseMaxHp(c);
}

// ---------------------------------------------------------------- BUG-0732 (class BUG-0418)
// A creature's size is creature vt 0x80 (0xC04B50, thiscall(creature, bool) -> float, applied with SetScale by the
// callers: the brain upgrade 0xD3FCA0 gives the avatar SetScale(vt 0x80(0))): the avatar normalizing scale
// (0xD2E800 / 0xD2E720 from cSpeciesManager PlayerSpecies +0x55C) and the brain factor (0xC0B5A0: 1.0 .. 1.5 by level)
// only for a creature of the world's player species (PlayerSpecies 0x4DF490). A guest playing its own creature is
// another species in its own game: it never grew with its brain upgrades (docs/re/creature.md#creature-player-species-callers).
// Now vt 0x80 of the own avatar of another species runs with PlayerSpecies answering the avatar's own species (the
// game's rule with its own species), and the normalizing global the call recomputed is put back (the world's species
// keep theirs). `coop.fix creature.own_scale off`: the size of a stranger (0.7.10).
static bool g_own_scale = true;
COOP_FIX("creature.own_scale", "BUG-0732", g_own_scale, "creature: an own creature of another species grows with its brain upgrades as the world's species does");
typedef float(SK_THISCALL* Scale_t)(void*, uint32_t);
typedef void*(SK_THISCALL* PlayerSpecies_t)(void*);
static Scale_t o_Scale;
static PlayerSpecies_t o_PlayerSpecies;
static void* g_ps_override; // (main thread: vt 0x80 of the own avatar is running)
static bool g_test_scale_unwind; // tests (BUG-0882)
static float* g_norm_global;
static uintptr_t a_CalcNormScale;
static uint32_t g_own_scales;
static void* g_own_avatar_species = nullptr;
// VA-P2-11: verified EP1 return addresses inside sUpdateMinimap & Nest Rollover that call GetPlayerSpecies (0x4DF490).
static uintptr_t g_ps_minimap_ret, g_ps_rollover1_ret, g_ps_rollover2_ret;

static void* SK_THISCALL h_PlayerSpecies(void* mgr)
{
    if (g_ps_override)
        return g_ps_override;
    if (creature_rivals::active() && g_own_avatar_species && game::in_creature_stage() &&
        (!C.is_host || !C.is_host())) {
        uintptr_t ret = (uintptr_t)__builtin_return_address(0);
        if ((g_ps_minimap_ret && ret == g_ps_minimap_ret) ||
            (g_ps_rollover1_ret && ret == g_ps_rollover1_ret) ||
            (g_ps_rollover2_ret && ret == g_ps_rollover2_ret))
            return g_own_avatar_species;
    }
    return o_PlayerSpecies(mgr);
}

static void swap_undo_herd_scale(void* p, uintptr_t v)
{
    if (!p)
        return;
    void* herd = (uint8_t*)p - 0x150;
    if (game::listed(herd, game::kHerdNoun) && !IsBadWritePtr(p, 4))
        *(uint32_t*)p = (uint32_t)v;
}

static float SK_THISCALL h_Scale(void* c, uint32_t arg)
{
    if (!g_own_scale || !o_PlayerSpecies || g_ps_override || !c || !game::in_creature_stage())
        return o_Scale(c, arg);
    bool is_avatar = (skg::field<uint32_t>(c, game::kFlagsOff) & kAvatarBit) != 0;
    bool is_rival_fam = false;
    uint8_t rival_fam_owner = 255;
    if (!is_avatar && creature_rivals::active()) {
        uint8_t fam = creature_rivals::creature_family_owner(c);
        if (fam >= 1 && fam < rivals::kMaxPlayers) {
            is_rival_fam = true;
            rival_fam_owner = fam;
        }
    }
    if (!is_avatar && !is_rival_fam)
        return o_Scale(c, arg);
    auto adjust_rival_brain_scale = [&](float val) -> float {
        if (!is_rival_fam)
            return val;
        // BUG-1711 (CRE-23): ComputeScale multiplies player-species creatures by BrainScaleFactor(host_brain).
        // Rescale rival family creatures to match their owning Guest's brain level instead of Host's.
        void* av = game::avatar();
        int host_brain = av ? std::clamp(brain_level(av), 0, 5) : 0;
        int guest_brain = -1;
        void* c_sp = skg::readable((uint8_t*)c + game::kSpeciesOff, 4) ? skg::field<void*>(c, game::kSpeciesOff) : nullptr;
        if (av && c_sp && skg::readable((uint8_t*)av + game::kSpeciesOff, 4) &&
            skg::field<void*>(av, game::kSpeciesOff) == c_sp) {
            guest_brain = host_brain; // on the guest's own machine, av IS the guest's avatar
        }
        if (guest_brain < 0) {
            const auto& race = rivals::race_state();
            if (race.stage == rivals::Stage::Creature && race.players[rival_fam_owner].present)
                guest_brain = std::clamp((int)std::lround(race.players[rival_fam_owner].primary), 0, 5);
        }
        if (guest_brain < 0)
            guest_brain = 0;
        return creature_rivals_logic::rescale_rival_family_scale(val, guest_brain, host_brain);
    };
    // In Creature Rivals, a guest's avatar and family occupy a taken-over wild nest herd whose +0x150
    // scale multiplier may differ from 1.0 (causing giant starter creatures). Neutralize it during ComputeScale.
    const bool use_ledger = views::lend_ledger_on();
    size_t herd_mark = 0;
    void* herd = game::herd_of(c);
    float* herd_scale_ptr = nullptr;
    float keep_herd_scale = 1.f;
    if (herd && skg::readable((uint8_t*)herd + 0x150, 4) && !IsBadWritePtr((uint8_t*)herd + 0x150, 4)) {
        float hs = skg::field<float>(herd, 0x150);
        if (!std::isfinite(hs) || std::fabs(hs - 1.f) > 0.001f) {
            herd_scale_ptr = (float*)((uint8_t*)herd + 0x150);
            keep_herd_scale = hs;
            if (use_ledger) {
                uint32_t hs_bits = 0;
                memcpy(&hs_bits, &keep_herd_scale, sizeof hs_bits);
                herd_mark = game::swap_open(swap_undo_herd_scale, herd_scale_ptr, (uintptr_t)hs_bits,
                                            "herd scale override (own scale)");
            }
            *herd_scale_ptr = 1.f;
        }
    }
    void* sp = skg::field<void*>(c, game::kSpeciesOff);
    void* mgr = a_SpeciesMgrGet ? skg::cdecl_call<void*>(a_SpeciesMgrGet) : nullptr;
    void* ps = mgr ? o_PlayerSpecies(mgr) : nullptr;
    if (!sp || !ps || sp == ps) {
        float r = o_Scale(c, arg);
        if (herd_scale_ptr) {
            *herd_scale_ptr = keep_herd_scale;
            if (use_ledger)
                game::swap_close(herd_mark, 1);
        }
        if (sp && ps && sp == ps)
            r = adjust_rival_brain_scale(r);
        return r;
    }
    float keep = g_norm_global ? *g_norm_global : 0.f;
    // BUG-0882: a fault inside the call that the game's handler catches unwinds past the reset below: PlayerSpecies
    // then answered this species for good (and h_Scale bailed out on it). The override, normalizing global, and
    // temporary herd+0x150 scale all go into the swap ledger; the frame's swap guard restores them on SEH unwind.
    // Off: game.lend_ledger (view_centres.cpp) also switches these entries off.
    size_t mark = 0;
    size_t own = 0;
    if (use_ledger) {
        mark = game::swap_open(game::swap_undo_ptr_if, &g_ps_override, (uintptr_t)sp,
                               "player species override (own scale)");
        own = 1;
        if (g_norm_global) {
            uint32_t keep_bits = 0;
            memcpy(&keep_bits, &keep, sizeof keep_bits);
            game::swap_open(game::swap_undo_u32, g_norm_global, (uintptr_t)keep_bits,
                            "avatar normalizing scale (own scale)");
            own = 2;
        }
    }
    g_ps_override = sp;
    // Recompute g_AvatarNormalizingScale for this species (+0x55C) so neither the own avatar nor rival
    // nestmates ever inherit the host world species' normalizing scale.
    if (a_CalcNormScale)
        skg::cdecl_call<void>(a_CalcNormScale);
    float r = o_Scale(c, arg);
    if (g_test_scale_unwind) { // tests (BUG-0882, `coop.hp scaleunwind`): as if a fault unwound past us
        g_test_scale_unwind = false;
        return adjust_rival_brain_scale(r);
    }
    if (g_norm_global)
        *g_norm_global = keep;
    g_ps_override = nullptr;
    if (use_ledger)
        game::swap_close(mark, own);
    if (herd_scale_ptr) {
        *herd_scale_ptr = keep_herd_scale;
        if (use_ledger)
            game::swap_close(herd_mark, 1);
    }
    g_own_scales++;
    return adjust_rival_brain_scale(r);
}

static float SK_THISCALL h_GetMaxHp(void* combatant)
{
    if (g_partner_hp && !g_puppets.empty()) {
        void* c = (uint8_t*)combatant - game::kCombatOff;
        auto it = g_puppets.find(c);
        if (it != g_puppets.end() && it->second.max > 0 && game::is_puppet(c) &&
            (it->second.serial == 0 || game::object_serial(c) == it->second.serial))
            return it->second.max;
    }
    return o_GetMaxHp(combatant);
}

// ---------------------------------------------------------------- BUG-0462
// The game asks "is this creature of the player's species" through creature vt 0xD0 (0xC0C430: +0xB20 ==
// cSpeciesManager PlayerSpecies, the world's species). GetRelationship 0xBA40E0 takes the species record or
// the NPC's archetype tuning (+0xE84 +0x390) only when one of the two creatures is of the player species;
// otherwise it falls back to a diet / size rule (0xBA2900). A guest playing its own creature in the host's
// world is another species in its own game: every NPC's relation to it came from that rule (4 instead of the
// tuning's 3 for the fixture's herbivores, 1 "hostile" for others), and CreatureSocialMode (the click, the
// face) differed from the host's. On the host the same happened to the guests' puppets the NPCs' AI looks at
// (npc.cpp ai_target). Now every player's species counts as the player species: the own
// avatar's and the partners' puppets' (refreshed every frame in tick()).

typedef bool(SK_THISCALL* IsPlayerSpecies_t)(void*);
static IsPlayerSpecies_t o_IsPlayerSpecies;
static void* g_party_species[8];
static int g_party_n = 0;
static std::vector<void*> g_party_species_hist;  // BUG-2025: Together party species profiles across evolved generations
static std::vector<uint32_t> g_party_key_hist;   // BUG-2025: Together party species instance keys across evolved generations
static uint32_t g_party_answers = 0;
LIFECYCLE_STATE("creature_hp.party_species", lifecycle::kSession | lifecycle::kWorld, nullptr,
                [] {
                    for (auto& s : g_party_species)
                        s = nullptr;
                    g_own_avatar_species = nullptr;
                    g_party_n = 0;
                    g_party_species_hist.clear();
                    g_party_key_hist.clear();
                },
                []() -> size_t {
                    return (size_t)g_party_n + (g_own_avatar_species ? 1u : 0u) + g_party_species_hist.size() +
                           g_party_key_hist.size();
                });

// BUG-1674: validate puppet pointers against the live creature list before dereferencing.
static void* live_puppet(uint8_t id)
{
    void* p = C.puppet_of ? C.puppet_of(id) : nullptr;
    return (p && game::creature_listed(p) && game::is_puppet(p)) ? p : nullptr;
}

// BUG-0462 follow-up: the hook answered "player species" for the partners' species in every caller of vt 0xD0;
// the family / hatchling / pack / nest code reads the same predicate, and a guest's hatchling no longer stepped
// out of its egg after a death (puppet_jump). Now only the two relation paths get the party answer: calls from
// inside GetRelationship 0xBA40E0 (736 bytes) and CreatureSocialMode 0xC0E800 (522 bytes), which the click, the
// cursor (0xD2FFD0) and the face reach through GetRelationship / CreatureSocialMode. BUG-2025 adds the two
// goal/discovery call sites (cCreatureGoalManager::Update and cSpeciesRelationshipManager discovery) so party
// species (including prior evolved generations) never spawn bogus 0/6 friendship quests. Every other caller gets
// the game's own answer (docs/re/creature.md#creature-relations-scope).
static uintptr_t g_rel_lo, g_rel_hi, g_mode_lo, g_mode_hi;
static uintptr_t g_goal_lo, g_goal_hi, g_disc_lo, g_disc_hi;
static uint32_t g_party_other_callers = 0;

static void note_party_hist_sp(void* sp)
{
    if (!sp || g_party_species_hist.size() >= 64)
        return;
    if (std::find(g_party_species_hist.begin(), g_party_species_hist.end(), sp) == g_party_species_hist.end())
        g_party_species_hist.push_back(sp);
}

static void note_party_hist_key(uint32_t inst)
{
    if (!inst || g_party_key_hist.size() >= 64)
        return;
    if (std::find(g_party_key_hist.begin(), g_party_key_hist.end(), inst) == g_party_key_hist.end())
        g_party_key_hist.push_back(inst);
}

static bool SK_THISCALL h_IsPlayerSpecies(void* c)
{
    uintptr_t ret = (uintptr_t)__builtin_return_address(0);
    bool r = o_IsPlayerSpecies(c);
    if (!c)
        return r;
    bool in_mode = (ret >= g_mode_lo && ret < g_mode_hi);
    bool in_rel = (ret >= g_rel_lo && ret < g_rel_hi);
    // BUG-1678 / EARLY-12 / VA-P1-28: in Creature Rivals, evaluate BOTH CreatureSocialMode and GetRelationship
    // BEFORE `if (r)` and enforce player ownership so War Host / same-species rivals are never treated as own species.
    if ((in_mode || in_rel) && creature_rivals::active()) {
        const uint8_t my = creature_rivals::local_player_id();
        if (c == game::avatar())
            return true;
        if (game::is_puppet(c) && !npc::is_proxy(c))
            return false;
        const uint8_t po = npc::pack_owner_of_creature(c);
        if (po < 8u)
            return po == my;
        const uint8_t fo = creature_rivals::creature_family_owner(c);
        if (fo < 8u)
            return fo == my;
        if (g_own_avatar_species) {
            void* sp = skg::readable(c, game::kSpeciesOff + 4) ? *(void**)((uint8_t*)c + game::kSpeciesOff) : nullptr;
            if (sp == g_own_avatar_species) {
                if (!r)
                    g_party_answers++;
                return true;
            }
        }
        return false;
    }
    // BUG-2025: suppress bogus 0/6 species discovery & cSpeciesGoal quests for Together party species
    // (including prior evolved generations), without hiding rival players' species in Creature Rivals.
    bool in_goal_disc = (ret >= g_goal_lo && ret < g_goal_hi) || (ret >= g_disc_lo && ret < g_disc_hi);
    if (in_goal_disc) {
        if (r)
            return true;
        void* sp = skg::readable(c, game::kSpeciesOff + 4) ? *(void**)((uint8_t*)c + game::kSpeciesOff) : nullptr;
        if (creature_rivals::active()) {
            if (g_own_avatar_species && sp == g_own_avatar_species) {
                g_party_answers++;
                return true;
            }
            return false;
        }
        if (game::is_puppet(c) && !npc::is_proxy(c)) {
            g_party_answers++;
            return true;
        }
        for (int i = 0; i < g_party_n; i++) {
            if (sp && sp == g_party_species[i]) {
                g_party_answers++;
                return true;
            }
        }
        if (sp && std::find(g_party_species_hist.begin(), g_party_species_hist.end(), sp) != g_party_species_hist.end()) {
            g_party_answers++;
            return true;
        }
        uint32_t inst = game::species_instance(c);
        if (inst && std::find(g_party_key_hist.begin(), g_party_key_hist.end(), inst) != g_party_key_hist.end()) {
            g_party_answers++;
            return true;
        }
        return false;
    }
    if (r || !g_party_n)
        return r;
    if (!in_rel && !in_mode) {
        g_party_other_callers++;
        return r;
    }
    void* sp = *(void**)((uint8_t*)c + game::kSpeciesOff);
    for (int i = 0; i < g_party_n; i++)
        if (sp == g_party_species[i]) {
            g_party_answers++;
            return true;
        }
    return false;
}

void tick()
{
    int n = 0;
    g_own_avatar_species = nullptr;
    if (o_IsPlayerSpecies && game::in_creature_stage()) {
        void* ps = player_species();
        const bool together = !creature_rivals::active();
        auto add = [&](void* c) {
            void* sp = c && skg::readable(c, 0xB24) ? skg::field<void*>(c, game::kSpeciesOff) : nullptr;
            if (together && c) {
                note_party_hist_sp(sp);
                note_party_hist_key(game::species_instance(c));
            }
            if (!sp || sp == ps || n >= 8)
                return;
            for (int i = 0; i < n; i++)
                if (g_party_species[i] == sp)
                    return;
            g_party_species[n++] = sp;
        };
        void* av = game::avatar();
        if (av && skg::readable(av, game::kSpeciesOff + 4))
            g_own_avatar_species = skg::field<void*>(av, game::kSpeciesOff);
        // VA-P1-14: keep avatar's home herd mDamageMultiplier (+0x158) normalized to 1.0f in Creature Rivals.
        if (!together && av) {
            void* ah = game::herd_of(av);
            if (ah && skg::readable(ah, 0x15C) && !IsBadWritePtr((uint8_t*)ah + 0x158, 4)) {
                float dm = skg::field<float>(ah, 0x158);
                if (!std::isfinite(dm) || std::fabs(dm - 1.f) > 0.001f)
                    skg::field<float>(ah, 0x158) = 1.f;
            }
        }
        add(av);
        if (C.puppet_of)
            for (uint8_t id = 0; id < 8; id++)
                if (void* p = live_puppet(id))
                    add(p);
        if (together) {
            note_party_hist_sp(ps);
            for (uint8_t id = 0; id < 8; id++) {
                note_party_hist_sp(creations::player_species(id));
                creations::Key k = creations::player_key(id, creations::kCreature);
                creations::Key orig = creations::player_orig(id, creations::kCreature);
                note_party_hist_key(k.instance);
                note_party_hist_key(orig.instance);
                if (orig.instance)
                    note_party_hist_key(creations::local_species(orig).instance);
                if (k.instance)
                    note_party_hist_key(creations::host_species(k).instance);
            }
        }
    }
    g_party_n = n;
}

bool drive_puppet(void* p, float health, float max_health)
{
    if (!g_partner_hp || !o_GetMaxHp) {
        g_puppets.erase(p);
        return false;
    }
    if (max_health <= 0 || !std::isfinite(max_health) || !std::isfinite(health)) {
        g_puppets.erase(p); // nothing reported (yet): its own full health
        return false;
    }
    auto& e = g_puppets[p];
    e.max = max_health;
    e.hp = std::clamp(health, 0.01f * max_health, max_health);
    e.serial = game::object_serial(p); // BUG-1715 (CRE-26)
    game::set_health(p, e.hp);
    g_puppet_sets++;
    return true;
}

void forget_puppet(void* p) { g_puppets.erase(p); }

bool host_party(void* c)
{
    if (!c)
        return false;
    if (skg::field<uint32_t>(c, game::kFlagsOff) & kPackBit)
        return true;
    void* herd = game::herd_of(c);
    return herd && herd == game::avatar_herd();
}

// ---------------------------------------------------------------- BUG-0735 (class BUG-0418)
// The pack defends the avatar in TakeDamage 0xC075E0: a hit on the avatar (+0xB58 & 0x200) posts 0x400 {attacker} on it
// and cPosseSimulator 0xD52E40(0x400, 0) gives every pack member that is not allied with the attacker the attack
// command stimulus 0x10 aimed at it (0xC0C070: clear 0x20030030 / 0x40040000, post 0x10, FLT_MAX, sender the
// attacker; docs/re/creature.md#creature-player-species-callers). A partner's puppet is no avatar: the host's pack (and
// the creatures a guest recruited, who are host pack members) stood by while an NPC fought the guest. Now an NPC's
// hit on a puppet gives the host's pack members (within kDefendRange of it) the same call.
// `coop.fix npc.pack_defends_partner off`: nobody defends the guest (0.7.10).
static bool g_pack_defends = true;
COOP_FIX("npc.pack_defends_partner", "BUG-0735", g_pack_defends, "creature: the host's pack goes for an animal that attacks a partner, as it does for the host's own creature");
static uintptr_t a_CmdStim, a_CanDefend;
static constexpr float kDefendRange = 80.f; // (the game's relay has no range; PosseMemberCanDefend decides)
static uint32_t g_defends, g_defend_posts;
static std::unordered_map<uint64_t, double> g_defend_at; // (attacker, victim_pid) -> last defend stimulus time
LIFECYCLE_STATE("creature_hp.defend_at", lifecycle::kSession | lifecycle::kWorld, nullptr, [] { g_defend_at.clear(); },
                []() -> size_t { return g_defend_at.size(); });

static uint8_t rivals_pack_member_owner(void* c)
{
    // BUG-1711 (CRE-35): use pack_owner_of_creature so g_pack_rebind members are also resolved accurately
    uint8_t po = npc::pack_owner_of_creature(c);
    if (po >= 1 && po < rivals::kMaxPlayers)
        return po;
    return 0; // In host cPosseSimulator and not in guest pack owners -> host's own pack
}

static uint8_t rivals_attacker_owner(void* attacker)
{
    if (!attacker)
        return 255;
    if (attacker == game::avatar())
        return 0;
    if (game::is_puppet(attacker)) {
        if (C.puppet_of) {
            for (uint8_t id = 1; id < rivals::kMaxPlayers; id++)
                if (C.puppet_of(id) == attacker)
                    return id;
        }
        return 255;
    }
    uint8_t po = npc::pack_owner_of_creature(attacker);
    if (po < rivals::kMaxPlayers)
        return po;
    return creature_rivals::creature_family_owner(attacker);
}

void pack_defend(void* puppet, void* attacker, uint8_t victim_pid)
{
    if (!g_pack_defends || !a_CmdStim || !a_CanDefend || !puppet || !attacker || !game::in_creature_stage())
        return;
    if ((attacker == game::avatar() || game::is_puppet(attacker)) && game::sneaking(attacker))
        return; // BUG-1770 (EARLY-17): invisible sneaking player (Host or Guest) does not trigger pack defend aggro
    bool crivals = creature_rivals::active();
    if (crivals) {
        if (!rivals::valid_player(victim_pid))
            return;
    } else {
        if (attacker == game::avatar() || game::is_puppet(attacker) || host_party(attacker))
            return;
    }
    uint8_t att_owner = crivals ? rivals_attacker_owner(attacker) : 255;
    if (crivals && att_owner == victim_pid)
        return;
    double now = H->time_seconds();
    uint64_t key = ((uint64_t)(uintptr_t)attacker << 3) | (uint64_t)(crivals ? (victim_pid & 7u) : 0u);
    auto it = g_defend_at.find(key);
    if (it != g_defend_at.end() && now - it->second < 1.5)
        return;
    if (g_defend_at.size() > 64)
        g_defend_at.clear();
    g_defend_at[key] = now;
    void* nm = game::noun_manager();
    net::Vec3 at = game::position(puppet);
    unsigned n = 0;
    for (void** m = nm ? skg::field<void**>(nm, 0x5C) : nullptr, **e = nm ? skg::field<void**>(nm, 0x60) : nullptr;
         m && m < e && m - skg::field<void**>(nm, 0x5C) < 32; ++m) {
        void* c = *m;
        if (!c || c == attacker || IsBadReadPtr(c, 0x1680) || game::is_dead(c) || net::dist(game::position(c), at) > kDefendRange)
            continue;
        uint8_t c_owner = rivals_pack_member_owner(c);
        if (crivals) {
            // BUG-1770 (EARLY-17): Spore's native cPosseSimulator already defends Host (victim_pid == 0) with Host's own pack;
            // only allied Guest packs (c_owner >= 1) need manual defend stimuli when Host is attacked.
            if (victim_pid == 0 && c_owner == 0)
                continue;
            // EARLY-05: only victim_pid's own pack (or an allied player's pack) defends victim_pid,
            // and never against the pack member's own owner or a non-hostile rival.
            if (c_owner != victim_pid && !rivals::allied(c_owner, victim_pid))
                continue;
            if (att_owner != 255 &&
                (att_owner == c_owner || rivals::allied(c_owner, att_owner) ||
                 !creature_rivals::allow_pvp_damage(c_owner, att_owner, true)))
                continue;
        }
        uint8_t* ai = skg::field<uint8_t*>(c, 0xB4C);
        if (!ai || IsBadReadPtr(ai, 0x200))
            continue;
        // BUG-1709 (CRE-02): PosseMemberCanDefend (0x00D7D0E0) checks distance to GetAvatar() (Host).
        // For Guest-owned pack members, swap mpAvatar to owner's live puppet across a_CanDefend(c)
        // so packs > 50 m away from Host still defend their Guest owner.
        bool can_def = false;
        if (c_owner >= 1 && nm) {
            void* owner_pup = live_puppet(c_owner);
            if (!owner_pup)
                owner_pup = puppet;
            void*& av_slot = skg::field<void*>(nm, game::kNounAvatarOff);
            void* real_av = av_slot;
            size_t mark = game::lend_ledger_on()
                              ? game::swap_open(game::swap_undo_u32, &av_slot, (uintptr_t)real_av, "pack defend avatar")
                              : 0;
            av_slot = owner_pup;
            can_def = skg::cdecl_call<bool>(a_CanDefend, c);
            av_slot = real_av;
            if (game::lend_ledger_on())
                game::swap_close(mark);
        } else {
            can_def = skg::cdecl_call<bool>(a_CanDefend, c);
        }
        if (!can_def)
            continue;
        // as cPosseSimulator 0xD52E40 does for the avatar's attacker (case 0x400)
        skg::thiscall<void*>(a_CmdStim, c, 0x10u, 0u, 0x20030030u, 0x40040000u, 0x7F7FFFFFu, 0x100000u, 0u, 0u, 0u,
                             attacker, (uint32_t)0);
        n++;
    }
    // BUG-1687: in Creature Rivals, Guest's home family nestmates also defend Guest against wild predators
    // (or War rivals) attacking Guest near their own nest.
    if (crivals) {
        if (void* herd = creature_rivals::player_herd(victim_pid); herd && skg::readable(herd, 0x48)) {
            void** hb = skg::field<void**>(herd, 0x40);
            void** he = skg::field<void**>(herd, 0x44);
            for (void** m = hb; hb && he > hb && m < he && m - hb < 32; ++m) {
                void* c = *m;
                if (!c || c == attacker || c == puppet || !game::creature_listed(c) || game::is_dead(c) ||
                    game::pack_member(c) || net::dist(game::position(c), at) > kDefendRange)
                    continue;
                // BUG-1711 (CRE-35): never order baby nestmates (+0xB34 != 1) to attack
                if (!skg::readable(c, 0xB38) || skg::field<int>(c, 0xB34) != 1)
                    continue;
                if (att_owner != 255 &&
                    (att_owner == victim_pid || rivals::allied(victim_pid, att_owner) ||
                     !creature_rivals::allow_pvp_damage(victim_pid, att_owner, true)))
                    continue;
                uint8_t* ai = skg::readable(c, 0xB50) ? skg::field<uint8_t*>(c, 0xB4C) : nullptr;
                if (!ai || IsBadReadPtr(ai, 0x200))
                    continue;
                skg::thiscall<void*>(a_CmdStim, c, 0x10u, 0u, 0x20030030u, 0x40040000u, 0x7F7FFFFFu, 0x100000u, 0u, 0u,
                                     0u, attacker, (uint32_t)0);
                n++;
            }
        }
    }
    if (n) {
        g_defends++;
        g_defend_posts += n;
    }
}

// ---------------------------------------------------------------- BUG-0734 (class BUG-0418), not reproduced
// The behaviour tree's condition 0xD7D9F0 (node 0x04A1A1E6) compares a candidate's species with PlayerSpecies directly;
// a hook answering for the party was written and taken out again: in the lab the node never ran (0 calls in 40 s
// next to four animals of a species hostile to the players), and those animals went for the guest anyway, through the
// npc.partners AI swap (docs/re/creature.md#creature-player-species-callers). `coop.hp hostiles <player>` stays (tests).
// a puppet of the partner's own creature has no archetype tuning (+0xE84): GetRelationship's diet rule then read a
// null (IsHerbivore 0xC0B8E8, data 0x608, lab 20261108-034334). While the game is asked about the party, each such
// puppet borrows the avatar's tuning, as in the NPC AI swap (game.cpp h_NPCTickAI).
struct Lent { void* p[8]; int n = 0; };
static Lent lend_tuning()
{
    Lent l;
    void* av = game::avatar();
    void* tun = av ? skg::field<void*>(av, 0xE84) : nullptr;
    if (!tun || !C.puppet_of)
        return l;
    for (uint8_t id = 1; id < 8 && l.n < 8; id++)
        if (void* p = live_puppet(id))
            if (skg::readable(p, 0xE88) && !skg::field<void*>(p, 0xE84)) {
                skg::field<void*>(p, 0xE84) = tun;
                l.p[l.n++] = p;
            }
    return l;
}
static void give_back(const Lent& l)
{
    void* av = game::avatar();
    void* tun = av ? skg::field<void*>(av, 0xE84) : nullptr;
    for (int i = 0; i < l.n; i++)
        if (game::creature_listed(l.p[i]) && skg::readable(l.p[i], 0xE88) && skg::field<void*>(l.p[i], 0xE84) == tun)
            skg::field<void*>(l.p[i], 0xE84) = nullptr;
}
bool drop_partner_hit(void* npc)
{
    if (!g_party_peace || !host_party(npc))
        return false;
    g_partner_hits_dropped++;
    return true;
}

bool drop_party_hit(void* attacker)
{
    if (!g_party_peace || !attacker || game::is_puppet(attacker) || !host_party(attacker))
        return false;
    g_party_hits_dropped++;
    return true;
}

// the stimuli of a creature's behaviour tree naming `sender` (AI block +0xB4C, +8: 8 slots of 0x38
// bytes, masks +0 / +4, sender +0x2C; docs/re/creature.md 14.2)
static int stimuli_from(void* c, void* sender)
{
    uint8_t* ai = skg::field<uint8_t*>(c, 0xB4C);
    if (!ai || IsBadReadPtr(ai + 8, 8 * 0x38))
        return 0;
    int n = 0;
    for (int i = 0; i < 8; i++) {
        uint8_t* s = ai + 8 + i * 0x38;
        if ((*(uint32_t*)s || *(uint32_t*)(s + 4)) && *(void**)(s + 0x2C) == sender)
            n++;
    }
    return n;
}

std::string status()
{
    char b[512];
    std::string out;
    void* av = game::avatar();
    if (av) {
        void* sp = skg::field<void*>(av, game::kSpeciesOff);
        void* ps = player_species();
        float base = -1.f;
        if (o_BaseMaxHp && !base_guarded(av, base)) // BUG-1292: the diagnostic never calls the base on a null species
            base = o_BaseMaxHp(av);
        snprintf(b, sizeof b, "own: hp=%.2f/%.2f level=%d species=%p player_species=%p %s base_game=%.2f scale=%.3f\n",
                 game::health(av), game::max_health(av), brain_level(av), sp, ps, sp == ps ? "same" : "other", base,
                 game::scale(av));
        out += b;
    }
    if (C.puppet_of)
        for (uint8_t id = 0; id < 8; id++) {
            void* p = live_puppet(id);
            if (!p)
                continue;
            auto it = g_puppets.find(p);
            snprintf(b, sizeof b, "puppet %u: hp=%.2f/%.2f reported=%.2f/%.2f scale=%.3f\n", id, game::health(p),
                     game::max_health(p), it != g_puppets.end() ? it->second.hp : -1.f,
                     it != g_puppets.end() ? it->second.max : -1.f, game::scale(p));
            out += b;
        }
    snprintf(b, sizeof b, "relations: party_species=%d answers=%u other_callers=%u\n", g_party_n, g_party_answers,
             g_party_other_callers);
    out += b;
    snprintf(b, sizeof b, "fixes: partner_hp=%d party_peace=%d sets=%u partner_hits_dropped=%u party_hits_dropped=%u own_scale=%d own_scales=%u\n",
             (int)g_partner_hp, (int)g_party_peace, g_puppet_sets, g_partner_hits_dropped, g_party_hits_dropped,
             (int)g_own_scale, g_own_scales);
    out += b;
    snprintf(b, sizeof b, "max_hp_species=%d guarded=%u\n", (int)g_species_guard, g_species_guarded); // BUG-1292
    out += b;
    snprintf(b, sizeof b, "party rules: pack_defends=%d defends=%u posts=%u\n", (int)g_pack_defends, g_defends,
             g_defend_posts);
    out += b;
    return out;
}

// the pack (cGameNounManager +0x5C begin / +0x60 end, docs/re/creature.md 11): each member's health
// and how many of its AI's stimuli name a partner's puppet as the sender
static std::string pack()
{
    std::string out;
    void* nm = game::noun_manager();
    if (!nm)
        return "no noun manager\n";
    void** b = skg::field<void**>(nm, 0x5C);
    void** e = skg::field<void**>(nm, 0x60);
    char line[256];
    for (void** it = b; it && it < e && it - b < 32; ++it) {
        void* c = *it;
        if (!c || IsBadReadPtr(c, 0x1680))
            continue;
        int from = 0;
        if (C.puppet_of)
            for (uint8_t id = 1; id < 8; id++)
                if (void* p = live_puppet(id))
                    from += stimuli_from(c, p);
        void* av = game::avatar();
        float dp = -1;
        if (C.puppet_of)
            for (uint8_t id = 1; id < 8; id++)
                if (void* p = live_puppet(id))
                    if (dp < 0 || net::dist(game::position(c), game::position(p)) < dp)
                        dp = net::dist(game::position(c), game::position(p));
        snprintf(line, sizeof line, "pack %p hp=%.2f from_partner=%d dead=%d target=%p d_avatar=%.1f d_puppet=%.1f\n", c,
                 game::health(c), from, (int)game::is_dead(c), skg::field<void*>(c, 0xE7C),
                 av ? net::dist(game::position(c), game::position(av)) : -1.f, dp);
        out += line;
    }
    return out.empty() ? "pack empty\n" : out;
}

static int c_hp(void*, int argc, const char* const* argv, SkOut* out)
{
    auto say = [&](const std::string& s) { H->out_printf(out, "%s", s.c_str()); };
    // tests (BUG-0882): species: what the game's PlayerSpecies answers now and the avatar's species; scaleunwind: the own
    // avatar's scale call (vt 0x80, as the game makes it) runs once and leaves like a fault unwound past the reset
    if (argc > 1 && (!strcmp(argv[1], "species") || !strcmp(argv[1], "scaleunwind"))) {
        void* av = game::in_creature_stage() ? game::avatar() : nullptr;
        unsigned before = g_own_scales;
        if (!strcmp(argv[1], "scaleunwind") && av && o_Scale) {
            g_test_scale_unwind = true;
            skg::vcall<float>(av, 0x80 / 4, false);
            g_test_scale_unwind = false;
        }
        void* ps = player_species();
        void* own = av ? skg::field<void*>(av, game::kSpeciesOff) : nullptr;
        H->out_printf(out, "player_species=%p avatar_species=%p same=%d override=%p own_scales=%u (+%u) lend_fix=%d\n", ps, own,
                      (int)(ps && ps == own), g_ps_override, g_own_scales, g_own_scales - before, (int)views::lend_ledger_on());
        return 0;
    }
    // tests (BUG-1292): the own avatar's base max health (vt 0x7C, through the game's vtable) asked once in the state the
    // fork's fault had: no species (+0xB20), no herd (+0x1674), no tuning (+0xE84); the three are put back right after.
    // With creature.max_hp_species off the game's base reads species +0x56C at 0xC04252 and faults
    if (argc > 1 && !strcmp(argv[1], "nullspecies")) {
        void* av = game::in_creature_stage() ? game::avatar() : nullptr;
        if (!av) {
            say("no avatar\n");
            return 1;
        }
        void* sp = skg::field<void*>(av, game::kSpeciesOff);
        void* herd = skg::field<void*>(av, game::kHerdOff);
        void* tuning = skg::field<void*>(av, 0xE84);
        const unsigned before = g_species_guarded;
        skg::field<void*>(av, game::kSpeciesOff) = nullptr;
        skg::field<void*>(av, game::kHerdOff) = nullptr;
        skg::field<void*>(av, 0xE84) = nullptr;
        float base = skg::vcall<float>(av, 0x7C / 4);
        skg::field<void*>(av, game::kSpeciesOff) = sp;
        skg::field<void*>(av, game::kHerdOff) = herd;
        skg::field<void*>(av, 0xE84) = tuning;
        H->out_printf(out, "nullspecies: base=%.2f max=%.2f guarded=%u (+%u) fix=%d\n", base, game::max_health(av),
                      g_species_guarded, g_species_guarded - before, (int)g_species_guard);
        return 0;
    }
    if (argc > 1 && !strcmp(argv[1], "pack")) {
        say(pack());
        return 0;
    }
    if (argc > 2 && !strcmp(argv[1], "attack")) { // host (tests): the avatar "attacks" a partner's puppet
        static uintptr_t get = H->sym("App::cCreatureModeStrategy::Get"), exec = H->sym("App::cCreatureModeStrategy::ExecuteAction");
        void* av = game::avatar();
        void* p = C.puppet_of ? C.puppet_of((uint8_t)atoi(argv[2])) : nullptr;
        void* strat = get && exec ? skg::cdecl_call<void*>(get) : nullptr;
        if (!av || !p || !strat) {
            say("no avatar, puppet or strategy\n");
            return 1;
        }
        void* msg[3] = {av, p, nullptr};
        skg::thiscall<void>(exec, strat, 0xD335362Cu, (void*)msg);
        say("attack message sent\n");
        return 0;
    }
    if (argc > 2 && !strcmp(argv[1], "packtarget")) { // host (tests, BUG-0512): every pack member takes a partner's
        void* p = C.puppet_of ? C.puppet_of((uint8_t)atoi(argv[2])) : nullptr; // puppet as its target (SetTarget
        void* nm = game::noun_manager();                                        // vt 0x84, as the attack node's enter)
        bool sub = argc > 3 && !strcmp(argv[3], "combatant"); // the combatant (+0x5A8) instead of the creature
        int n = 0;
        for (void** it = nm && p ? skg::field<void**>(nm, 0x5C) : nullptr, **e = nm ? skg::field<void**>(nm, 0x60) : nullptr;
             it && it < e; ++it)
            if (*it && !IsBadReadPtr(*it, 0x1680) && !game::is_dead(*it)) {
                skg::vcall<void>(*it, 0x84 / 4, sub ? (void*)((uint8_t*)p + 0x5A8) : p, 1, 0);
                char b[96];
                snprintf(b, sizeof b, "pack %p target %p (puppet %p)\n", *it, skg::field<void*>(*it, 0xE7C), p);
                say(b);
                n++;
            }
        if (!n)
            say("no puppet or no pack member\n");
        return n ? 0 : 1;
    }
    if (argc > 1 && !strcmp(argv[1], "dmglog")) { // RE / tests: the last hits through the game's TakeDamage
        say(game::damage_log(argc > 2 && !strcmp(argv[2], "clear")));
        return 0;
    }
    if (argc > 2 && !strcmp(argv[1], "hostiles")) { // host (tests, BUG-0734): the adult animals hostile to a puppet
        void* p = C.puppet_of ? C.puppet_of((uint8_t)atoi(argv[2])) : nullptr;  // (relation 2 / 5), nearest first, and
        static uintptr_t rget = H->sym("Simulator::cSpeciesRelationshipManager::Get"); // how many creatures target it
        void* rm = rget ? skg::cdecl_call<void*>(rget) : nullptr;
        if (!p || !rm || !g_rel_lo) {
            say("no puppet or relationship manager\n");
            return 1;
        }
        struct Q { void* p; void* rm; std::vector<std::pair<float, void*>> v; int targeting; std::vector<void*> who; int rel[8]; } q{p, rm, {}, 0, {}, {}};
        Lent l = lend_tuning();
        game::for_each_object(
            [](void* o, uint32_t noun, void* u) {
                auto* q = (Q*)u;
                if (noun != 0x018EB45E || o == q->p || !game::object_alive(o) || IsBadReadPtr(o, 0x1680) ||
                    game::is_puppet(o) || game::is_dead(o) || o == game::avatar())
                    return true;
                void* t = skg::field<void*>(o, 0xE7C);
                if (t == q->p || t == (uint8_t*)q->p + 0x5A8) { // the creature or its combatant
                    q->targeting++;
                    q->who.push_back(o);
                }
                if (!skg::field<void*>(o, 0xE84))
                    return true; // (no tuning: not an animal of the world)
                int rel = skg::thiscall<int>(g_rel_lo, q->rm, (uint8_t*)o + 0xB28, o, q->p);
                q->rel[rel >= 0 && rel < 7 ? rel : 7]++;
                if ((rel == 2 || rel == 5) && skg::field<int>(o, 0xB34) == 1)
                    q->v.push_back({net::dist(game::position(o), game::position(q->p)), o});
                return true;
            },
            &q);
        give_back(l);
        std::sort(q.v.begin(), q.v.end());
        char b[160];
        snprintf(b, sizeof b, "hostiles %u targeting=%d picks=0 relations 0..6,other: %d %d %d %d %d %d %d %d\n",
                 (unsigned)q.v.size(), q.targeting, q.rel[0], q.rel[1], q.rel[2], q.rel[3], q.rel[4], q.rel[5], q.rel[6],
                 q.rel[7]);
        std::string s = b;
        for (void* w : q.who) {
            snprintf(b, sizeof b, "  targeting %p\n", w);
            s += b;
        }
        for (size_t i = 0; i < q.v.size() && i < 8; i++) {
            net::Vec3 at = game::position(q.v[i].second);
            snprintf(b, sizeof b, "  hostile %p d=%.1f at=(%.1f %.1f %.1f)\n", q.v[i].second, q.v[i].first, at.x, at.y, at.z);
            s += b;
        }
        say(s);
        return 0;
    }
    if (argc > 3 && !strcmp(argv[1], "npchit")) { // host (tests, BUG-0735): the nearest wild animal hits a puppet
        // (player 0: the host's own creature, BUG-1473's test of the party difficulty)
        uint8_t who = (uint8_t)atoi(argv[2]);
        void* p = who == 0 ? game::avatar() : C.puppet_of ? C.puppet_of(who) : nullptr;
        struct Q { void* p; void* best; float d; } q{p, nullptr, 60.f};
        if (p)
            game::for_each_object(
                [](void* o, uint32_t noun, void* u) {
                    auto* q = (Q*)u;
                    if (noun != 0x018EB45E || o == q->p || o == game::avatar() || !game::object_alive(o) ||
                        IsBadReadPtr(o, 0x1680) || game::is_puppet(o) || game::is_dead(o) || host_party(o))
                        return true;
                    float d = net::dist(game::position(o), game::position(q->p));
                    if (d < q->d) {
                        q->d = d;
                        q->best = o;
                    }
                    return true;
                },
                &q);
        if (!q.best) {
            say("no puppet or no animal near it\n");
            return 1;
        }
        if (q.d > 6.f) { // an attacker is next to its victim: brought within 3 m
            net::Vec3 pp = game::position(p), ap = game::position(q.best);
            float k = 3.f / q.d;
            net::Vec3 at{pp.x + (ap.x - pp.x) * k, pp.y + (ap.y - pp.y) * k, pp.z + (ap.z - pp.z) * k};
            game::teleport(q.best, at, game::orientation(q.best));
        }
        game::hit(p, (float)atof(argv[3]), 0, q.best); // through the damage filter (npc::damage_filter)
        char b[96];
        snprintf(b, sizeof b, "animal %p (%.1f m) hit the puppet\n", q.best, q.d);
        say(b);
        return 0;
    }
    if (argc > 3 && !strcmp(argv[1], "ufohit")) { // host (tests, BUG-0790): the nearest UFO's combatant hits a puppet
        void* p = C.puppet_of ? C.puppet_of((uint8_t)atoi(argv[2])) : nullptr;
        struct Q { void* p; void* best; float d; } q{p, nullptr, 1e9f};
        if (p)
            game::for_each_object(
                [](void* o, uint32_t noun, void* u) {
                    auto* q = (Q*)u;
                    net::Vec3 v;
                    if (noun != 0x018EBADCu || !game::object_alive(o) || !game::object_position(o, v))
                        return true;
                    float d = net::dist(v, game::position(q->p));
                    if (d < q->d) {
                        q->d = d;
                        q->best = o;
                    }
                    return true;
                },
                &q);
        if (!q.best) {
            say("no puppet or no UFO\n");
            return 1;
        }
        // the UFO's cCombatant is at +0x508 (its vtable 0x146BB48: vt 0x0C = lea [ecx - 0x508], vt 0x18 TakeDamage)
        game::hit_by_combatant(p, (float)atof(argv[3]), 0, (uint8_t*)q.best + 0x508, 0xFFFFFFFFu);
        char b[96];
        snprintf(b, sizeof b, "ufo %p (%.0f m) hit the puppet\n", q.best, q.d);
        say(b);
        return 0;
    }
    if (argc > 3 && !strcmp(argv[1], "packhit")) { // host (tests, the monitor's posse_damage): a pack member hits a puppet
        void* p = C.puppet_of ? C.puppet_of((uint8_t)atoi(argv[2])) : nullptr;
        void* nm = game::noun_manager();
        void* member = nullptr;
        for (void** it = nm ? skg::field<void**>(nm, 0x5C) : nullptr, **e = nm ? skg::field<void**>(nm, 0x60) : nullptr;
             it && it < e && !member; ++it)
            if (*it && !IsBadReadPtr(*it, 0x1680) && !game::is_dead(*it))
                member = *it;
        if (!p || !member) {
            say("no puppet or no pack member\n");
            return 1;
        }
        game::hit(p, (float)atof(argv[3]), 0, member); // through the damage filter (npc::damage_filter)
        say("pack member hit the puppet\n");
        return 0;
    }
    say(status());
    return 0;
}

// tests (BUG-0463): coop.sneak [on|off|ability] - the sneak state the game holds for the own avatar and the
// partners' puppets (+0xBB1, noise radius +0xB80, alpha +0xB7C, energy +0xE58); on / off: the game's setter on
// the own avatar without force (it needs the sneak ability, as the ability key does)
static int c_sneak(void*, int argc, const char* const* argv, SkOut* out)
{
    char b[256];
    std::string s;
    void* av = game::avatar();
    if (argc > 1 && (!strcmp(argv[1], "on") || !strcmp(argv[1], "off") || !strcmp(argv[1], "force"))) {
        uintptr_t a = H->sym("SporeCoop::CreatureSetSneaking");
        if (!av || !a) {
            H->out_printf(out, "no avatar\n");
            return 1;
        }
        // force: the setter's own force flag (a creature without the sneak ability, tests only)
        skg::thiscall<void>(a, av, (int)(argv[1][1] != 'f'), (int)(argv[1][0] == 'f'));
    }
    auto line = [&](const char* who, int id, void* c) {
        uint8_t* model = skg::field<uint8_t*>(c, 0xB54);
        snprintf(b, sizeof b, "%s %d: sneak=%d noise=%.2f alpha=%.2f energy=%.2f model_alpha=%.2f b5e=%d b58=%X ptr=%p\n", who, id,
                 (int)game::sneaking(c), game::noise_radius(c), game::sneak_alpha(c),
                 skg::readable(c, 0xE5C) ? skg::field<float>(c, 0xE58) : -1.f,
                 model && skg::readable(model + 0x80, 4) ? *(float*)(model + 0x80) : -1.f, (int)skg::field<uint8_t>(c, 0xB5E),
                 skg::field<uint32_t>(c, 0xB58), c);
        s += b;
    };
    if (av)
        line("own", -1, av);
    if (C.puppet_of)
        for (uint8_t id = 0; id < 8; id++)
            if (void* p = live_puppet(id))
                line("puppet", id, p);
    H->out_printf(out, "%s", s.c_str());
    return 0;
}

void init(const SkHost* host, SkMod* mod, Ctx ctx)
{
    H = host;
    M = mod;
    C = std::move(ctx);
    a_SpeciesMgrGet = H->sym("Editors::cSpeciesManager::Get");
    a_PlayerSpecies = H->sym("SporeCoop::cSpeciesManager_PlayerSpecies");
    a_LevelHealth = H->sym("SporeCoop::CreatureLevelHealth");
    if (uintptr_t a = H->sym("SporeCoop::cCreatureAnimal_BaseMaxHitPoints"))
        H->hook_create(M, (void*)a, (void*)h_BaseMaxHp, (void**)&o_BaseMaxHp);
    g_rel_lo = H->sym("Simulator::cSpeciesRelationshipManager::GetRelationship");
    g_rel_hi = g_rel_lo ? g_rel_lo + 736 : 0;
    g_mode_lo = H->sym("SporeCoop::CreatureSocialMode");
    g_mode_hi = g_mode_lo ? g_mode_lo + 522 : 0;
    if (uintptr_t goal_base = H->sym("SporeCoop::CreatureGoalUI_Get")) {
        g_goal_lo = goal_base + 0x4A0;
        g_goal_hi = goal_base + 0x650;
    }
    if (uintptr_t disc_base = H->sym("Simulator::cSpeciesRelationshipManager::ApplyEvent")) {
        g_disc_lo = disc_base + 0x680;
        g_disc_hi = disc_base + 0x840;
    }
    if (uintptr_t a = H->sym("SporeCoop::cCreatureBase_IsPlayerSpecies"))
        H->hook_create(M, (void*)a, (void*)h_IsPlayerSpecies, (void**)&o_IsPlayerSpecies);
    if (uintptr_t a = H->sym("SporeCoop::cCreatureAnimal_GetMaxHitPoints"))
        H->hook_create(M, (void*)a, (void*)h_GetMaxHp, (void**)&o_GetMaxHp);
    // BUG-0732: the size rule of the own avatar (PlayerSpecies is hooked with it: it answers the override only inside)
    g_norm_global = (float*)H->sym("SporeCoop::g_AvatarNormalizingScale");
    a_CalcNormScale = H->sym("Simulator::cCreatureGameData::CalculateAvatarNormalizingScale");
    g_ps_minimap_ret = H->rebase ? H->rebase(0x00D427CBu) : 0;
    g_ps_rollover1_ret = H->rebase ? H->rebase(0x00B6BE9Au) : 0;
    g_ps_rollover2_ret = H->rebase ? H->rebase(0x00B6CC0Cu) : 0;
    uintptr_t a_scale = H->sym("SporeCoop::cCreatureAnimal_ComputeScale");
    if (a_scale && a_PlayerSpecies && g_norm_global &&
        H->hook_create(M, (void*)a_PlayerSpecies, (void*)h_PlayerSpecies, (void**)&o_PlayerSpecies) == 0) {
        H->hook_create(M, (void*)a_scale, (void*)h_Scale, (void**)&o_Scale);
    }
    a_CmdStim = H->sym("SporeCoop::CreatureCommandStimulus"); // BUG-0735
    a_CanDefend = H->sym("SporeCoop::PosseMemberCanDefend");
    H->command_add(M, "coop.hp", "coop.hp [pack|nullspecies|attack <player>|packhit <player> <hp>|packtarget <player> [combatant]] - creature health of the own avatar, partners' puppets, the pack (tests)",
                   c_hp, nullptr, SK_CMD_MAIN_THREAD);
    H->command_add(M, "coop.sneak", "coop.sneak [on|off|force] - the sneak state of the own avatar and the partners' puppets (tests, BUG-0463)",
                   c_sneak, nullptr, SK_CMD_MAIN_THREAD);
}

} // namespace creature_hp
