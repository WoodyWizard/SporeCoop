#include "tribe.h"
#include "tribe_internal.h"
#include "tribe_rivals.h"
#include "tribe_rivals_logic.h"
#include "party_difficulty.h"
#include "tribe_logic.h"
#include "wire/tribe_cmd.h"
#include "wire/tribe_anim.h"
#include "call_guard.h"
#include "lifecycle.h"
#include "mirror_registry.h"
#include "player_life.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "civ.h"
#include "coop_ui.h"
#include "creations.h"
#include "creature_rivals.h"
#include "effects.h"
#include "fixes.h"
#include "game.h"
#include "gamefixes.h"
#include "history.h"
#include "history_logic.h"
#include "i18n.h"
#include "modes.h"
#include "npc.h"
#include "savestrip.h"
#include "settings.h"
#include "social.h"
#include "sporekit_game.hpp"
#include "wsync.h"
#include "net/validate.h"

using skg::thiscall;
using skg::vcall;

namespace tribe {

// BUG-1988: Strip g_epic in-place during SaveGame (Ctrl+S quicksave, Pause->Save, autosave, world-share, Outfitter)
// via savestrip compaction instead of destroying the live co-op epic in before_save().
struct SavedEpic {
    game::LiveRef herd{};
    game::LiveRef epic{};
    uint8_t prev_enabled = 0;
    bool valid = false;
};
static SavedEpic g_saved_epic;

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
uint32_t g_epic_herd_reused;
uint32_t g_epic_saved_out;
static double g_epic_next;

std::unordered_map<void*, EpicBlows> g_epic_blows; // BUG-0515 (diagnostics): an epic -> its blows on members
bool is_epic_animal(void* a)
{
    static uintptr_t is_epic = H->sym("SporeCoop::cCreatureAnimal_IsEpic");
    return a && is_epic && !IsBadReadPtr(a, 8) && game::noun_id(a) == 0x18EB45E && thiscall<bool>(is_epic, a);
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

static bool g_epic_spawn_queued = false;
static uint32_t g_epic_spawn_epoch = 0;

static void spawn_epic_task(void*)
{
    g_epic_spawn_queued = false;
    if (!is_host() || !active() || game::mode_id() != modes::kTribe ||
        game::stage_epoch(modes::kTribe) != g_epic_spawn_epoch)
        return;
    if (g_epic || world::save_busy() || world::cinematic_playing() || !C.sess ||
        C.sess->players().size() < 2 || !settings::on(settings::kTribeEpic))
        return;
    spawn_epic();
}

void epic_tick(double now)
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
    if (!g_epic && now > g_epic_next && C.sess->players().size() >= 2 && settings::on(settings::kTribeEpic) &&
        !g_epic_spawn_queued && !world::save_busy() && !world::cinematic_playing() && H) { // F3 / Pass 3 TC-09
        g_epic_next = now + 600;
        g_epic_spawn_epoch = game::stage_epoch(modes::kTribe);
        g_epic_spawn_queued = true;
        H->run_outside_frame(spawn_epic_task, nullptr);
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
    "tribe.epic_stash", lifecycle::kSession | lifecycle::kWorld, nullptr,
    [] {
        g_epic_stash = StashedEpic{};
        g_epic_restore_pending = StashedEpic{};
        g_epic_restore_queued = false;
        g_epic_spawn_queued = false;
        g_epic_spawn_epoch = 0;
    },
    []() -> size_t {
        return (g_epic_stash.valid ? 1 : 0) + (g_epic_restore_pending.valid ? 1 : 0) +
               (g_epic_restore_queued ? 1 : 0) + (g_epic_spawn_queued ? 1 : 0);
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

void epic_stash_tick(double now)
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

// BUG-1988: In-place savestrip compaction of the live co-op epic (g_epic) inside savestrip::h_SaveGame.
// Removes g_epic from g_epic_herd's member vector and marks it in g_strip_now so SaveGame writes nullptr for it
// (absent from .spo saves and shared worlds), then restores it back into g_epic_herd synchronously in save_end().
// Keeps the live nearby epic completely uninterrupted across Ctrl+S Quicksave, Pause->Save, Autosave, Share, and Outfitter.
bool epic_save_strip_start()
{
    g_saved_epic = {};
    // BUG-2005: Save & Quit / Editor-exit saves can run after mode_id() already left kTribe while g_epic is still live.
    if (!g_ok || !g_fix_epic_herd || !is_host() || !g_epic || !epic_listed())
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

void epic_save_strip_end()
{
    if (!g_saved_epic.valid)
        return;
    if (game::alive(g_saved_epic.herd) && game::alive(g_saved_epic.epic)) {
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

void epic_init()
{
    a_SpecRelMgrGet = H->sym("Simulator::cSpeciesRelationshipManager::Get");
    a_SpecRelGet = H->sym("Simulator::cSpeciesRelationshipManager::GetRelationship");
    a_SpecRelRecord = H->sym("SporeCoop::SpeciesRelationMap_Record");
    a_RelIs2or5 = H->sym("SporeCoop::cCreature_RelationIs2or5");
    a_GetDomHerd = H->sym("Simulator::cTribe::GetDomesticatedAnimalsHerd");
    a_Domesticate = H->sym("SporeCoop::DomesticateAnimal");
    if (a_SpecRelGet)
        H->hook_create(M, (void*)a_SpecRelGet, (void*)h_SpecRelGet, (void**)&o_SpecRelGet);
}

void epic_forget()
{
    g_saved_epic = {};
    g_epic_blows.clear();
    g_epic = nullptr;
    g_epic_herd = nullptr;
    g_epic_herd_serial = 0;
    g_epic_hitters.clear();
    g_epic_player_dmg.clear();
    g_epic_max_hp = 0.0f;
    g_epic_last_hp = 0.0f;
    g_epic_last_hitter = 0xFF;
    if (g_fix_epic_herd)
        g_epic_next = 0; // BUG-0067: the first epic of the next session comes after 8 minutes again
}

void epic_session_end()
{
    // the co-op epic ends with the session (BUG-0121 / BUG-2005: destroy even if Host is in Tribal Outfitter)
    if (g_fix_epic_herd && g_epic && epic_listed()) {
        game::destroy_creature(g_epic);
        g_epic = nullptr;
        g_epic_serial = 0;
    }
    epic_herd_release();
}

} // namespace tribe
