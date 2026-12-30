// Every player's own stage history (history.h, history_logic.h; WP-H1 of docs/plan-0.7.17.md, BUG-1470, BUG-1471).
// Ideas and RE from PR #207 (own consequence cards, the AddTraitProgress credit) and PR #217 (the own Space archetype
// tools) by IltonBJSilva, ported on the per-player store and the Actor scope.
#ifndef HISTORY_GUEST_CELL_ONLY
#include "history.h"

#include <windows.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>

#include "actor_scope.h"
#include "civ_rivals.h"
#include "fixes.h"
#include "game.h"
#include "history_logic.h"
#include "lifecycle.h"
#include "modes.h"
#include "player_life.h"
#include "net/manifest.h"
#include "own_world.h"
#include "rivals.h"
#include "sporekit_game.hpp"
#include "store.h"
#include "wire/history.h"
#include "world.h"
#include "world_name.h"

namespace coop_core {
bool host_creature_mode(); // vote.cpp: creature.mode host (one creature, one history for everybody)
}
namespace spacerivals {
bool emigration_in_progress(); // space_rivals.cpp: wait for guest homeworld emigration before SetArchetype
}
namespace tribe {
void* player_tribe(); // tribe.cpp: live Tribal player tribe check before latching consequence bar rebuild (BUG-2029)
}
using coop_core::host_creature_mode;

namespace history {

static const SkHost* H;
static SkMod* M;
static net::Session* S;

#define LOG(...) H->log(M, SK_INFO, __VA_ARGS__)

// BUG-1470: on = in creature.mode own every guest has its own consequence cards and Creature trait progress (the host
// keeps them in the per-player store, sends each guest its own, the guest's game shows and plays them); off = every
// game shows the host's (the wsync row "stages"), as 0.7.16.1
static bool g_own_fix = true;
COOP_FIX("core.own_history", "BUG-1470",
         g_own_fix, "core: every player has its own stage history (consequence cards and Creature trait progress) in creature.mode own");
// BUG-1471: on = the trait progress of a guest's kill or social win landed on the host's game goes to that guest
// (own history) or, in the shared history, a social win counts at all; off = a guest's kill raises the host's
// progress, its social win nobody's (0.7.16.1)
static bool g_credit_fix = true;
COOP_FIX("core.trait_credit", "BUG-1471", g_credit_fix,
         "creature: a guest's kills and social wins count for that guest's own trait progress, not the host's");
// BUG-1470 (#217 b): on = in Space a guest's empire gets the archetype of its own Space card (its index and tools,
// SpaceGame_SetArchetype once per world); off = the empire keeps the archetype of the host's save
static bool g_arch_fix = true;
COOP_FIX("space.own_archetype", "BUG-1470", g_arch_fix,
         "space: a guest's empire plays the archetype of its own stage history (its own archetype tools)");
// BUG-1557: on = in Rivals mode guests earn independent Tribe and Civ consequence cards from their own Tribe/Civ
// outcomes, producing distinct Space philosophy/archetypes; off = Tribe and Civ cards copy the host's (Together)
static bool g_rivals_own_history_fix = true;
COOP_FIX("rivals.own_history", "BUG-1557", g_rivals_own_history_fix,
         "rivals: per-player Tribe and Civ consequence cards and independent Space philosophy/archetype");
// BUG-1565: on = guests in worlds started past Cell can pick their own prior-stage consequence cards or starting
// Space philosophy (K_PICK, coop.history pick, F9 Rivals UI); off = guests keep the host's seeded cards
static bool g_midgame_pick_fix = true;
COOP_FIX("history.midgame_pick", "BUG-1565", g_midgame_pick_fix,
         "history: per-player starting evolutionary path and Space philosophy picker for worlds started past Cell");

// ---- symbols
static uintptr_t a_AddTrait, a_SetCard, a_GetCard, a_CreatureCard, a_CellCard, a_SpaceFromTraits, a_SetArchetype,
    a_SpaceGame, a_PlayerEmpire, a_NounGet, a_CellGame, a_RemoveProp, a_SpeciesGoalUpdate, a_BarPtr, a_BarRebuild,
    a_CreatureDenom, a_DispClamp, a_GetPlayerCiv, a_CivRefreshUnlocks, a_GenDelete, a_MsgMgr;
using AddTrait_t = void(SK_THISCALL*)(void*, float, bool);
static AddTrait_t o_AddTrait;
// Audit #316 #9: verified EP1 cSPUITimeline::GetStageDisposition (0x00E3F7A0, thiscall float(self, uint32_t stageId) ret 4)
constexpr uintptr_t kTimelineGetStageDispositionVA = 0x00E3F7A0u;
using GetStageDisp_t = float(SK_THISCALL*)(void*, uint32_t);
static GetStageDisp_t o_GetStageDisp;
// Audit #311 #3 + #320 #1 (Guardrail #3): verified EP1 consequence card -> ability IDs expander (0x00555E80, cdecl)
constexpr uintptr_t kExpandConsequenceAbilitiesVA = 0x00555E80u;
static bool g_unlock_refresh_queued = false;
static uint32_t g_unlock_refresh_mode = 0;

// ---- host
static Book g_book;
static uint32_t g_book_serial;
static std::map<uint8_t, wire::history::Record> g_sent; // player -> the record sent last
static std::map<uint8_t, double> g_sent_at;
PLAYER_STATE(
    "history.sent",
    [](uint8_t id) {
        g_sent.erase(id);
        g_sent_at.erase(id);
    },
    [](uint8_t id) -> size_t { return g_sent.count(id) + g_sent_at.count(id); });
static double g_host_next;
static uint32_t g_hook_calls, g_redirected[2], g_redirect_fails, g_seeded, g_decided[kStages], g_tx, g_cell_rx,
    g_released, g_social_wins, g_loaded, g_pick_rx;
// ---- guest
#endif // !HISTORY_GUEST_CELL_ONLY
static bool g_have;
static wire::history::Record g_mine;
static double g_guest_next, g_cell_next, g_space_since;
static uint32_t g_cell_sent, g_cell_sent_world, g_last_cell_card, g_prev_guest_mode;
// BUG-2181: carry a Cell diet report across a same-campaign Cell->Creature graduation until host K_RECORD or switch.
static uint32_t g_cell_grad_card, g_cell_grad_world;
static uint32_t g_cell_pre_reset_card, g_cell_pre_reset_world;
static uint32_t g_last_stage_mode, g_last_host_cards[kStages];
static uint32_t g_rx, g_card_writes, g_progress_writes, g_cell_tx, g_local_calls, g_arch_calls, g_pick_tx,
    g_conseq_cache_flushes;
static uint32_t g_conseq_cache_epoch, g_conseq_cache_mode; // BUG-1875: once-per-(world,mode) consequence cache flush
static uint32_t g_space_passives_epoch, g_civ_unlocks_epoch; // Audit #311 #3 / #320 #1 & #2
static uint32_t g_arch_applied;             // the Space card whose archetype this campaign got (0: none yet)
static bool g_space_archetype_applied_once; // GD-40 (BUG-1817): SpaceGame_SetArchetype runs AT MOST ONCE per campaign
static bool g_pick_arch_pending;            // GD-40: guest sent its one-time mid-game pick in Space; apply once on K_RECORD
static bool g_picked_arch_applied;          // GD-40: one-time post-pick SpaceGame_SetArchetype already consumed
static uint8_t g_guest_picked_mask;         // GD-40 (BUG-1817): local bitmask of prior stages already picked once
struct PendingArchetype {
    bool queued = false;
    uint32_t gen = 0;
    uint32_t epoch = 0;
    uint32_t own = 0;
};
static PendingArchetype g_arch_pending;
static uint32_t g_arch_gen = 1;

static uint32_t guest_campaign_world()
{
    return world_name::is_planet(modes::current_world_name()) ? modes::current_world() : 0u;
}

SESSION_STATE("history.session", nullptr, [] {
    g_have = false;
    g_mine = {};
    g_guest_next = 0; // BUG-2029: apply incoming K_RECORD immediately after session/world reset
    g_cell_next = 0;
    g_cell_sent = 0;
    g_cell_sent_world = 0;
    g_cell_grad_card = 0;
    g_cell_grad_world = 0;
    g_cell_pre_reset_card = 0;
    g_cell_pre_reset_world = 0;
    g_last_cell_card = 0;
    g_prev_guest_mode = 0;
    g_last_stage_mode = 0;
    g_guest_picked_mask = 0;
    g_conseq_cache_epoch = 0;
    g_conseq_cache_mode = 0;
    g_space_passives_epoch = 0;
    g_civ_unlocks_epoch = 0;
    g_space_archetype_applied_once = false;
    g_pick_arch_pending = false;
    g_picked_arch_applied = false;
    g_arch_applied = 0;
    g_arch_pending = {};
    ++g_arch_gen;
    g_space_since = 0;
    memset(g_last_host_cards, 0, sizeof g_last_host_cards);
    g_sent.clear();
    g_sent_at.clear();
}, []() -> size_t {
    return (g_have ? 1 : 0) + g_sent.size() + (g_arch_pending.queued ? 1 : 0) +
           ((g_cell_sent || g_cell_grad_card || g_last_cell_card) ? 1 : 0);
});
WORLD_STATE("history.archetype", nullptr, [] {
    g_arch_applied = 0;
    g_arch_pending = {};
    ++g_arch_gen;
    g_guest_next = 0; // BUG-2029: apply K_RECORD immediately on world load instead of waiting 0.5 s
    g_cell_next = 0;
    g_cell_sent = 0;
    g_cell_sent_world = 0;
    g_cell_grad_card = 0;
    g_cell_grad_world = 0;
    g_last_cell_card = 0;
    g_prev_guest_mode = 0;
    g_conseq_cache_epoch = 0;
    g_conseq_cache_mode = 0;
    g_space_passives_epoch = 0;
    g_civ_unlocks_epoch = 0;
    g_space_archetype_applied_once = false;
    g_pick_arch_pending = false;
    g_picked_arch_applied = false;
    g_guest_picked_mask = 0;
    g_space_since = 0;
}, []() -> size_t {
    return (g_arch_applied || g_space_archetype_applied_once || g_conseq_cache_mode || g_arch_pending.queued ||
            g_cell_sent || g_cell_grad_card || g_last_cell_card)
               ? 1
               : 0;
});

static void on_world_change_pre(const lifecycle::Ctx& c)
{
    g_cell_pre_reset_card = 0;
    g_cell_pre_reset_world = 0;
    const uint32_t m = game::mode_id();
    const uint32_t cur_w = guest_campaign_world();
    if (m == modes::kMenu || c.to_stage == kCell)
        return;
    // BUG-2181: preserve the Cell diet lock only across a legitimate same-campaign Cell -> (kLoad ->) Creature
    // transition (same planet save CRC) until host K_RECORD arrives or the campaign changes.
    if (c.from_stage == kCell && (c.to_stage == kCreature || (c.to_stage < 0 && m == modes::kLoad))) {
        if (g_cell_sent != 0 && g_cell_sent_world != 0 && (!cur_w || cur_w == g_cell_sent_world)) {
            g_cell_pre_reset_card = g_cell_sent;
            g_cell_pre_reset_world = g_cell_sent_world;
        }
    } else if (c.from_stage < 0 && c.to_stage == kCreature && g_cell_grad_card != 0 && g_cell_grad_world != 0 &&
               cur_w != 0 && cur_w == g_cell_grad_world) {
        g_cell_pre_reset_card = g_cell_grad_card;
        g_cell_pre_reset_world = g_cell_grad_world;
    }
}

static void on_world_change_post(const lifecycle::Ctx&)
{
    g_cell_grad_card = g_cell_pre_reset_card;
    g_cell_grad_world = g_cell_pre_reset_world;
    g_cell_pre_reset_card = 0;
    g_cell_pre_reset_world = 0;
}

LIFECYCLE_HOOK("history.cell_world_pre", lifecycle::kWorldChange, -10, on_world_change_pre, false);
LIFECYCLE_HOOK("history.cell_world_post", lifecycle::kWorldChange, 10, on_world_change_post, false);
#ifndef HISTORY_GUEST_CELL_ONLY

static bool is_host() { return S && S->role() == net::Role::Host; }
static bool is_guest() { return S && S->connected() && S->role() == net::Role::Client; }
// BUG-1679 (#2): enable per-player history/cards/philosophy in Rivals even under creature.mode host.
static bool own_on() { return g_own_fix && (!host_creature_mode() || rivals::config().any_rivals()); }

static void* cplayer()
{
    void* nm = a_NounGet ? skg::cdecl_call<void*>(a_NounGet) : nullptr;
    void* p = nm && skg::readable((uint8_t*)nm + 0x74, 4) ? skg::field<void*>(nm, 0x74) : nullptr;
    return p && skg::readable(p, 0x1280) ? p : nullptr;
}
static bool stage_mode(uint32_t m)
{
    return m == modes::kCell || m == modes::kCreature || m == modes::kTribe || m == modes::kCiv || m == modes::kSpace;
}
static int stage_index_of(uint32_t m)
{
    if (m == modes::kCell)
        return kCell;
    if (m == modes::kCreature)
        return kCreature;
    if (m == modes::kTribe)
        return kTribe;
    if (m == modes::kCiv)
        return kCiv;
    if (m == modes::kSpace)
        return kSpace;
    return -1;
}
static void read_cards(void* p, uint32_t (&c)[kStages])
{
    for (int i = 0; i < kStages; i++)
        c[i] = skg::field<uint32_t>(p, kCardsOff + 4 * i);
}

// the peer's mod reads MSG_PLAYER_HISTORY (session 1.3): the host asks peer_families, a guest host_families
static bool reads(bool has, const std::vector<net::FamilyRev>& v)
{
    const net::FamilyRev* t = nullptr;
    for (auto& x : v)
        if (x.family == (uint8_t)net::Family::session)
            t = &x;
    const net::FamilyInfo* mine = net::family_info((uint8_t)net::Family::session);
    return peer_reads(has, t != nullptr, t ? t->rev : 0, t ? t->minor : 0, mine ? mine->rev : 0);
}
static bool peer_reads_history(uint8_t id)
{
    bool has = false;
    std::vector<net::FamilyRev> v;
    return S && S->peer_families(id, has, v) && reads(has, v);
}
static bool host_reads_history()
{
    bool has = false;
    std::vector<net::FamilyRev> v;
    return S && S->host_families(has, v) && reads(has, v);
}
static std::string key_of(uint8_t id)
{
    std::string k = store::key_of(id);
    return k.empty() ? "id:" + std::to_string(id) : k; // no stable key: memory only
}

// ---- host: the store (record `history` v1 per player), read when the host's world opens
static void book_load()
{
    pstore::Store* s = store::world();
    uint32_t ser = store::serial();
    if (!s) {
        // BUG-1793 (GAW-16): when returning to Galaxy Menu (no open world), drop World A's in-memory
        // history so a newly created unsaved world never inherits or flushes World A's records.
        if (game::mode_id() == modes::kMenu && (!g_book.recs.empty() || !g_book.world.empty() || g_book_serial)) {
            g_book.recs.clear();
            g_book.world.clear();
            g_book_serial = 0;
            g_sent.clear();
            g_sent_at.clear();
        }
        return;
    }
    std::string w = store::world_name();
    if (ser == g_book_serial && g_book.world == w)
        return;
    // BUG-1875: when a brand-new unsaved campaign (e.g. started in Cell Stage, g_book.world empty) first binds a
    // named store, adopt that world name before g_book.load() so guest Cell-stage records stay intact until saved.
    if (g_book.world.empty() && !w.empty())
        g_book.world = w;
    g_book_serial = ser;
    std::string prev_world = g_book.world;
    int n = g_book.load(*s, w);
    if (!prev_world.empty() && prev_world != w) {
        g_sent.clear();
        g_sent_at.clear();
    }
    g_loaded += (uint32_t)n;
    if (n)
        LOG("history: the own stage history of %d players read from the store of %s", n, w.c_str());
}
static void book_opened()
{
    // BUG-1793 (GAW-16): store::after_save() opened a world's store before host_tick() ran; load it
    // now so World A's records are cleared before book_save(), while preserving records earned on a
    // brand-new unsaved world (g_book.world empty) at its very first save.
    pstore::Store* s = store::world();
    if (!s)
        return;
    std::string w = store::world_name();
    if (g_book.world.empty() && !w.empty())
        g_book.world = w;
    book_load();
}
static void book_save(pstore::Store& s, int64_t now)
{
    if (!g_own_fix || !is_host())
        return;
    // BUG-1793 (GAW-16): refuse to flush into another world's store or before the store is bound.
    if (&s != store::world() || !g_book_serial || g_book_serial != store::serial() || g_book.world.empty() ||
        g_book.world != s.world)
        return;
    for (auto& [k, r] : g_book.recs) {
        if (k.rfind("s:", 0) != 0 || r == Record{})
            continue;
        std::string name;
        for (auto& p : S->players())
            if (p.id != 0 && store::key_of(p.id) == k)
                name = p.name;
        s.put(k, name, kStoreFeature, kStoreVersion, encode(r), now);
    }
}
static bool g_store_reg = store::add({kStoreFeature, book_save,
                                      [](const std::string& from, const std::string& to) { g_book.adopt(from, to); },
                                      book_opened});

// host: the record of a present guest, made on first sight from the host's cPlayer (`p`)
static Record* record_of(uint8_t id, void* p)
{
    std::string k = key_of(id);
    auto it = g_book.recs.find(k);
    if (it != g_book.recs.end())
        return &it->second;
    if (!p)
        return nullptr;
    uint32_t c[kStages];
    read_cards(p, c);
    // BUG-1875: in Rivals mode do not seed Host's Creature social/combat progress into a newly seen guest.
    Record r = seed_for_mode(c, skg::field<float>(p, kSocialOff), skg::field<float>(p, kCombatOff),
                             rivals::config().any_rivals());
    g_seeded++;
    LOG("history: %s starts its own stage history from the host's: cards %08X %08X %08X %08X %08X social=%.1f "
        "combat=%.1f", S->name_of(id).c_str(), r.cards[0], r.cards[1], r.cards[2], r.cards[3], r.cards[4], r.social,
        r.combat);
    return &(g_book.recs[k] = r);
}

// the trait progress of guest `who`'s act goes to its own record (own history, its mod reads it)
static bool redirect(uint8_t who, void* self, bool social, float amount)
{
    if (!is_host() || who == S->my_id() || !own_on() || !peer_reads_history(who))
        return false;
    Record* r = record_of(who, self);
    if (!r || !credit(*r, social, amount)) {
        g_redirect_fails++;
        return false;
    }
    g_redirected[social ? 0 : 1]++;
    LOG("history: %s's %s +%.2f goes to its own progress (social=%.1f combat=%.1f; the host's stays)",
        S->name_of(who).c_str(), social ? "social win" : "kill", amount, r->social, r->combat);
    return true;
}

// cPlayer::AddTraitProgress (thiscall(cPlayer*, float amount, bool social) ret 8): the kill in TakeDamage 0xC07C0C,
// the species goals 0xC2EFE9 / 0xC2F0F1, the social win 0xD9BD36
static void SK_THISCALL h_AddTrait(void* self, float amount, bool social)
{
    g_hook_calls++;
    if (is_guest())
        g_local_calls++; // (diagnostics: the guest's game adds its own; the host's record overwrites it)
    const uint8_t who = actor::current();
    if (who != actor::kNone && g_credit_fix && redirect(who, self, social, amount))
        return; // a guest's act: its own progress, not the host's
    // BUG-1850: in Together mode, when SpeciesGoal_Update fires on Host with actor::current() == kNone,
    // share the species-goal trait delta with all active co-op guests so their timeline does not diverge/jump.
    if (who == actor::kNone && g_credit_fix && is_host() && own_on() && !rivals::active_in_stage() && S &&
        a_SpeciesGoalUpdate) {
        uintptr_t ret = (uintptr_t)__builtin_return_address(0);
        if (ret >= a_SpeciesGoalUpdate && ret < a_SpeciesGoalUpdate + 0x400u) {
            for (const auto& pl : S->players()) {
                if (pl.id == S->my_id() || own_world::peer_elsewhere(pl.id) || !peer_reads_history(pl.id))
                    continue;
                if (Record* r = record_of(pl.id, self); r && credit(*r, social, amount)) {
                    g_redirected[social ? 0 : 1]++;
                    LOG("history: shared SpeciesGoal %s +%.2f with %s (social=%.1f combat=%.1f, BUG-1850)",
                        social ? "social" : "combat", amount, pl.name.c_str(), r->social, r->combat);
                }
            }
        }
    }
    o_AddTrait(self, amount, social);
}

void social_win(uint8_t player, float worth)
{
    if (!g_credit_fix || !a_AddTrait || !is_host() || !(worth > 0) || worth >= 10000)
        return;
    void* p = cplayer();
    if (!p)
        return;
    actor::Scope scope(player);
    skg::thiscall<void>(a_AddTrait, p, worth, true); // through the hook: the guest's own (own history) or the party's
    g_social_wins++;
}

void combat_win(uint8_t player, float worth)
{
    if (!g_credit_fix || !a_AddTrait || !is_host() || !(worth > 0) || worth >= 10000)
        return;
    void* p = cplayer();
    if (!p)
        return;
    actor::Scope scope(player);
    skg::thiscall<void>(a_AddTrait, p, worth, false);
}

bool rivals_own_history_enabled() { return g_rivals_own_history_fix && own_on(); }

void record_tribe_outcome(uint8_t player, bool allied)
{
    if (!is_host() || player == 0 || !own_on())
        return;
    book_load();
    Record* r = record_of(player, cplayer());
    if (!r)
        return;
    add_tribe_outcome(*r, allied);
    g_host_next = 0;
    LOG("history: %s recorded Tribe %s (allied=%u conquered=%u -> card %08X)", S->name_of(player).c_str(),
        allied ? "ally" : "conquer", (unsigned)r->tribe_allied, (unsigned)r->tribe_conquered,
        tribe_card_for(r->tribe_allied, r->tribe_conquered));
}

void set_civ_start_specialty(uint8_t player, uint8_t spec_1_based)
{
    if (!is_host() || player == 0 || !own_on())
        return;
    book_load();
    Record* r = record_of(player, cplayer());
    if (!r || !set_civ_start(*r, spec_1_based))
        return;
    g_host_next = 0;
    LOG("history: %s Civ starting specialty=%u (card %08X)", S->name_of(player).c_str(), (unsigned)r->civ_start_spec,
        civ_card_for(r->civ_military, r->civ_economic, r->civ_religious, r->civ_start_spec));
}

void record_civ_outcome(uint8_t player, uint8_t spec_1_based)
{
    if (!is_host() || player == 0 || !own_on())
        return;
    book_load();
    Record* r = record_of(player, cplayer());
    if (!r || !add_civ_outcome(*r, spec_1_based))
        return;
    g_host_next = 0;
    LOG("history: %s recorded Civ outcome spec=%u (mil=%u eco=%u rel=%u start=%u -> card %08X)",
        S->name_of(player).c_str(), (unsigned)spec_1_based, (unsigned)r->civ_military, (unsigned)r->civ_economic,
        (unsigned)r->civ_religious, (unsigned)r->civ_start_spec,
        civ_card_for(r->civ_military, r->civ_economic, r->civ_religious, r->civ_start_spec));
}

uint32_t player_card(uint8_t player, int stage)
{
    if (stage < 0 || stage >= kStages)
        return 0;
    if (player == 0) {
        void* p = cplayer();
        if (!p)
            return 0;
        uint32_t v = skg::field<uint32_t>(p, kCardsOff + 4 * stage);
        return valid_card(stage, v) ? v : 0;
    }
    if (!is_host())
        return 0;
    book_load();
    auto it = g_book.recs.find(key_of(player));
    if (it == g_book.recs.end())
        return 0;
    const Record& r = it->second;
    if (valid_card(stage, r.cards[stage]))
        return r.cards[stage];
    if (g_rivals_own_history_fix) {
        if (stage == kTribe && r.has_tribe_own())
            return tribe_card_for(r.tribe_allied, r.tribe_conquered);
        if (stage == kCiv && r.has_civ_own())
            return civ_card_for(r.civ_military, r.civ_economic, r.civ_religious, r.civ_start_spec);
    }
    return 0;
}

bool player_has_own_tribe(uint8_t player)
{
    if (!is_host() || player == 0)
        return false;
    book_load();
    auto it = g_book.recs.find(key_of(player));
    return it != g_book.recs.end() && it->second.has_tribe_own();
}

// BUG-1857 / BUG-1875: Clear Spore's cached Creature (0x05FF7927/0x05FF7928) and Tribal (0x05FF7BAF/0x05FF7BB6)
// consequence ability bitmasks from cPlayer+0x698 and rebuild the HUD AbilityBar so consequence abilities match
// this player's own Cell/Creature cards rather than stale host values loaded from world.spo.
static bool invalidate_consequence_ability_cache(void* p, uint32_t mode)
{
    if (!p)
        return false;
    if (a_RemoveProp) {
        skg::thiscall<void>(a_RemoveProp, p, kPropCreatureConseqLo);
        skg::thiscall<void>(a_RemoveProp, p, kPropCreatureConseqHi);
        skg::thiscall<void>(a_RemoveProp, p, kPropTribeConseqLo);
        skg::thiscall<void>(a_RemoveProp, p, kPropTribeConseqHi);
    }
    if (mode != modes::kCreature && mode != modes::kTribe)
        return true;
    if (!a_BarPtr || !a_BarRebuild || !skg::readable((void*)a_BarPtr, 4))
        return false;
    uint8_t* bar = *(uint8_t**)a_BarPtr;
    if (!bar || !skg::readable(bar, 0xD8))
        return false;
    if (mode == modes::kCreature && !game::avatar())
        return false;
    if (mode == modes::kTribe) {
        // BUG-2029: Do not latch g_conseq_cache_mode = kTribe during Tribal intro cinematic or before
        // player_tribe() has a live leader (+0x11C), or AbilityBar_Rebuild creates an empty bar for the epoch.
        if (world::cinematic_playing())
            return false;
        void* pt = tribe::player_tribe();
        if (!pt || !skg::readable(pt, 0x120))
            return false;
        void* leader = skg::field<void*>(pt, 0x11C);
        if (!leader || !game::listed(leader) || game::is_dead(leader))
            return false;
    }
    skg::cdecl_call<void>(a_BarRebuild);
    g_conseq_cache_flushes++;
    return true;
}

static float live_creature_denom()
{
    if (a_CreatureDenom && skg::readable((const void*)a_CreatureDenom, 16)) {
        const auto* f = (const float*)a_CreatureDenom;
        float sum = f[0] + f[1] + f[2] + f[3];
        if (std::isfinite(sum) && sum > 0.f)
            return sum;
    }
    return kDefaultCreatureDenom;
}

static float live_disp_clamp()
{
    if (a_DispClamp && skg::readable((const void*)a_DispClamp, 4)) {
        float v = *(const float*)a_DispClamp;
        if (std::isfinite(v) && v > 0.f && v <= 1.f)
            return v;
    }
    return kDefaultCellBiasClamp;
}

static bool guest_here(uint32_t m);

// Audit #316 #9: on Guests with own history active, return Guest's own Cell/Creature stage bias instead of
// Host's cached UITimeline m_boundsTree (+0x250).
static float SK_THISCALL h_GetStageDisp(void* self, uint32_t stage_id)
{
    if (game::on_main() && is_guest() && guest_owns() && guest_here(game::mode_id()) &&
        (stage_id == kStageId[kCell] || stage_id == kStageId[kCreature])) {
        return stage_disposition_bias(stage_id, g_mine.cards[kCell], g_mine.cards[kCreature], live_disp_clamp());
    }
    return o_GetStageDisp(self, stage_id);
}

// Audit #311 #3 + #320 #1 (Guardrail #3): rebuild cSimulatorSpaceGame+0xC4 passive bitmask directly from
// cPlayer+0x10FC..+0x110C via EP1 0x00555E80 without calling SpaceGame_SetArchetype / 0x010056A0.
static bool rebuild_space_passives_now(void* p)
{
    if (!H || !p || !a_SpaceGame || !a_GenDelete || game::mode_id() != modes::kSpace)
        return false;
    void* sg = skg::cdecl_call<void*>(a_SpaceGame);
    if (!sg || !skg::readable(sg, 0xC8))
        return false;
    uintptr_t expand_fn = H->rebase(kExpandConsequenceAbilitiesVA);
    if (!expand_fn || !skg::readable((const void*)expand_fn, 6))
        return false;
    const auto* eb = (const uint8_t*)expand_fn;
    if (eb[0] != 0x55 || eb[1] != 0x8B || eb[2] != 0xEC || eb[3] != 0x83 || eb[4] != 0xEC)
        return false;
    struct EastlVecU32 {
        uint32_t* begin = nullptr;
        uint32_t* end = nullptr;
        uint32_t* cap = nullptr;
        void* alloc = nullptr;
    } vec{};
    for (int i = 0; i < kStages; ++i) {
        uint32_t cid = skg::field<uint32_t>(p, kCardsOff + 4 * i);
        if (cid)
            skg::cdecl_call<void>(expand_fn, cid, &vec);
    }
    size_t count = (vec.begin && vec.end >= vec.begin && (vec.end - vec.begin) <= 256)
                       ? (size_t)(vec.end - vec.begin)
                       : 0;
    uint32_t mask = (count > 0 && skg::readable(vec.begin, count * sizeof(uint32_t)))
                        ? compute_space_passives_mask(vec.begin, count)
                        : 0u;
    if (vec.begin && skg::readable(vec.begin - 1, 4) && *(vec.begin - 1) != 0)
        skg::cdecl_call<void>(a_GenDelete, (void*)vec.begin);
    uint32_t prev = skg::field<uint32_t>(sg, 0xC4);
    skg::field<uint32_t>(sg, 0xC4) = mask;
    if (prev != mask) {
        LOG("history: rebuilt Space consequence passives [sg+0xC4] 0x%03X -> 0x%03X (Guardrail #3)", prev, mask);
        // CORE-08: post kMsgInventoryChanged (0x057F3749) so cSPSimulatorPlayerUFO::HandleMessage (0x00FFF490)
        // refreshes cached mMaxHealth (+0x534) and mMaxEnergy (+0x7F8) without calling 0x010056A0 (Guardrail #3).
        if (a_MsgMgr && game::mode_id() == modes::kSpace) {
            if (void* mm = skg::cdecl_call<void*>(a_MsgMgr);
                mm && skg::readable(mm, 4) && skg::readable(*(void**)mm, 0x1C)) {
                constexpr uint32_t kMsgInventoryChanged = 0x057F3749u;
                skg::vcall<void>(mm, 0x18 / 4, kMsgInventoryChanged, (void*)nullptr, (void*)nullptr, 0);
            }
        }
    }
    return true;
}

static bool refresh_civ_unlocks_now()
{
    if (!a_NounGet || !a_GetPlayerCiv || !a_CivRefreshUnlocks || game::mode_id() != modes::kCiv)
        return false;
    void* nm = skg::cdecl_call<void*>(a_NounGet);
    if (!nm)
        return false;
    void* civ = skg::thiscall<void*>(a_GetPlayerCiv, nm);
    if (!civ || !skg::readable(civ, 0x490))
        return false;
    skg::thiscall<void>(a_CivRefreshUnlocks, civ);
    return true;
}

static void refresh_stage_unlocks_task(void*)
{
    g_unlock_refresh_queued = false;
    uint32_t m = game::mode_id();
    if (!m || m != g_unlock_refresh_mode)
        return;
    void* p = cplayer();
    if (!p)
        return;
    if (m == modes::kCreature || m == modes::kTribe) {
        if (invalidate_consequence_ability_cache(p, m)) {
            g_conseq_cache_epoch = game::world_epoch();
            g_conseq_cache_mode = m;
        }
    } else if (m == modes::kCiv) {
        if (refresh_civ_unlocks_now())
            g_civ_unlocks_epoch = game::world_epoch();
    } else if (m == modes::kSpace) {
        if (rebuild_space_passives_now(p))
            g_space_passives_epoch = game::world_epoch();
    }
}

void refresh_stage_unlocks(uint32_t mode)
{
    if (!H || (mode != modes::kCreature && mode != modes::kTribe && mode != modes::kCiv && mode != modes::kSpace))
        return;
    g_unlock_refresh_mode = mode;
    if (!g_unlock_refresh_queued) {
        g_unlock_refresh_queued = true;
        H->run_outside_frame(refresh_stage_unlocks_task, nullptr);
    }
}

// the Creature card the game's rule gives this progress now (Creature_GetConsequenceTrait 0xD38780 reads cPlayer
// +0x1278 / +0x127C and UITimeline+0x250 Cell bias): when the player's own Cell card differs from the host's
// cPlayer+0x10FC, compute via creature_card_from_progress() using live Creature_TraitDenom & Timeline_DispositionClamp
// so the host's cached UITimeline+0x250 Cell bias never poisons the guest's Creature card (BUG-1875).
static uint32_t creature_card_for(float social, float combat, uint32_t cell_card = 0)
{
    void* p = cplayer();
    if (!p || !sane(social) || !sane(combat))
        return 0;
    const uint32_t cell0 = skg::field<uint32_t>(p, kCardsOff);
    // Audit #316 P2 #2: include blank cell_card == 0 (Wanderer/fresh start) when host cell0 != 0 so native
    // a_CreatureCard() never leaks Host's +/-0.55 Cell disposition bias onto a blank-Cell Guest.
    if (cell_card != cell0) {
        uint32_t v = creature_card_from_progress(social, combat, cell_card, live_creature_denom(), live_disp_clamp());
        return valid_card(kCreature, v) ? v : 0;
    }
    if (!a_CreatureCard)
        return creature_card_from_progress(social, combat, cell_card, live_creature_denom(), live_disp_clamp());
    uint32_t& s = skg::field<uint32_t>(p, kSocialOff);
    uint32_t& c = skg::field<uint32_t>(p, kCombatOff);
    const uint32_t s0 = s, c0 = c;
    size_t mark = game::swap_open(game::swap_undo_u32, &s, s0, "history: trait progress (social)");
    game::swap_open(game::swap_undo_u32, &c, c0, "history: trait progress (combat)");
    memcpy(&s, &social, 4);
    memcpy(&c, &combat, 4);
    uint32_t v = skg::cdecl_call<uint32_t>(a_CreatureCard);
    s = s0;
    c = c0;
    game::swap_close(mark, 2);
    return valid_card(kCreature, v) ? v : 0;
}
// the Space archetype of four cards (SpaceArchetype_FromTraits 0x556440, cdecl, 4 args; 0 = none, all 0 -> Wanderer)
static uint32_t space_card_for(const uint32_t* c)
{
    for (int i = 0; i < 4; i++)
        if (!card_ok(i, c[i]))
            return 0;
    uint32_t v = a_SpaceFromTraits ? skg::cdecl_call<uint32_t>(a_SpaceFromTraits, c[0], c[1], c[2], c[3]) : 0;
    return valid_card(kSpace, v) ? v : 0;
}

// The spare low bits report earned locks not otherwise visible in K_RECORD.
// Creature progress already travels with the record. Keep picked bits separate.
#endif // !HISTORY_GUEST_CELL_ONLY
static constexpr uint8_t kEarnedFlags[4] = {2, 0, 4, 8};
static uint8_t record_flags(const Record& r)
{
    uint8_t flags = wire::history::kFlagOwn | ((r.picked_mask & 0x0Fu) << 4);
    for (int i = 0; i < 4; ++i)
        if (has_own_stage(r, i))
            flags |= kEarnedFlags[i];
    return flags;
}
#ifndef HISTORY_GUEST_CELL_ONLY

static void send_record(uint8_t to, const wire::history::Record& rec, double now)
{
    net::Writer w;
    w.u8(wire::history::K_RECORD);
    rec.write(w);
    if (S->send_reliable_to(to, net::MSG_PLAYER_HISTORY, w)) {
        g_sent[to] = rec;
        g_sent_at[to] = now;
        g_tx++;
    }
}
static bool same(const wire::history::Record& a, const wire::history::Record& b)
{
    return a.flags == b.flags && !memcmp(a.cards, b.cards, sizeof a.cards) && a.social == b.social && a.combat == b.combat;
}

static void host_tick(double now)
{
    book_load();
    if (now < g_host_next)
        return;
    g_host_next = now + 0.5;
    const bool on = own_on();
    void* p = cplayer();
    const bool stage = stage_mode(game::mode_id()) && p;
    uint32_t host[kStages] = {};
    if (stage) {
        read_cards(p, host);
        g_last_stage_mode = game::mode_id();
        memcpy(g_last_host_cards, host, sizeof host);
    }
    for (auto& pl : S->players()) {
        if (pl.id == S->my_id())
            continue;
        auto sent = g_sent.find(pl.id);
        if (!on || !peer_reads_history(pl.id)) { // the shared history (again): tell a guest that had its own
            if (sent != g_sent.end() && (sent->second.flags & wire::history::kFlagOwn)) {
                send_record(pl.id, {}, now);
                g_released++;
                LOG("history: %s plays the shared stage history again", pl.name.c_str());
            }
            continue;
        }
        if (!stage)
            continue; // an editor, a load: the host's cards are not readable now
        Record* r = record_of(pl.id, p);
        if (!r)
            continue;
        const int cur_st = stage_index_of(game::mode_id());
        const bool own_tribe = g_rivals_own_history_fix && (rivals::stage_is_rivals(rivals::Stage::Tribe) || r->has_tribe_own());
        const bool own_civ = g_rivals_own_history_fix && (rivals::stage_is_rivals(rivals::Stage::Civ) || r->has_civ_own());
        unsigned ch = update(*r, host, [&](int st, const Record& x) -> uint32_t {
            uint32_t v = 0;
            if (st == kCell)
                v = x.cell_own;
            else if (st == kCreature)
                v = creature_card_for(x.social, x.combat, valid_card(kCell, x.cards[kCell]) ? x.cards[kCell] : x.cell_own);
            else if (st == kTribe)
                v = tribe_card_for(x.tribe_allied, x.tribe_conquered);
            else if (st == kCiv)
                v = civ_card_for(x.civ_military, x.civ_economic, x.civ_religious, x.civ_start_spec);
            else if (st == kSpace)
                v = space_card_for(x.cards);
            if (v != x.cards[st] && (valid_card(st, v) || !valid_card(st, x.cards[st]))) {
                g_decided[st]++;
                LOG("history: %s's own card of stage %d: %08X (the host's %08X)", pl.name.c_str(), st, v, host[st]);
            }
            return v;
        }, own_tribe, own_civ, g_midgame_pick_fix ? cur_st : -1, g_midgame_pick_fix);
        if (ch)
            LOG("history: %s's cards now %08X %08X %08X %08X %08X (changed %X)", pl.name.c_str(), r->cards[0], r->cards[1],
                r->cards[2], r->cards[3], r->cards[4], ch);
        wire::history::Record rec;
        rec.flags = record_flags(*r);
        memcpy(rec.cards, r->cards, sizeof rec.cards);
        rec.social = r->social;
        rec.combat = r->combat;
        if (sent == g_sent.end() || !same(sent->second, rec) || now - g_sent_at[pl.id] > 5)
            send_record(pl.id, rec, now);
    }
}

void host_sync_now()
{
    if (!is_host() || !S || !a_NounGet)
        return;
    g_host_next = 0;
    host_tick(H ? H->time_seconds() : 0.0);
}

// ---- guest
static bool guest_here(uint32_t m)
{
    if (!stage_mode(m) || own_world::elsewhere())
        return false;
    return !(m == modes::kSpace && own_world::space_other());
}

bool guest_owns()
{
    return g_own_fix && is_guest() && g_have && (g_mine.flags & wire::history::kFlagOwn) &&
           (!host_creature_mode() || rivals::config().any_rivals());
}

bool guest_awaits_own()
{
    return g_own_fix && is_guest() && !g_have && own_on() && host_reads_history();
}

bool midgame_pick_enabled() { return g_midgame_pick_fix && own_on(); }

#endif // !HISTORY_GUEST_CELL_ONLY
bool stage_pick_locked(int stage)
{
    if (stage < 0 || stage >= 4)
        return true;
    const int cur = stage_index_of(game::mode_id());
    if (cur <= stage)
        return true;
    if ((guest_pick_locks(g_guest_picked_mask, g_mine.flags) & (1u << stage)) ||
        (g_have && (g_mine.flags & kEarnedFlags[stage])))
        return true;
    if (stage == kCell) {
        const uint32_t cur_w = guest_campaign_world();
        const bool sent_here = g_cell_sent != 0 && (g_cell_sent_world == 0 || cur_w == 0 || g_cell_sent_world == cur_w);
        const bool grad_here =
            g_cell_grad_card != 0 && g_cell_grad_world != 0 && cur_w != 0 && g_cell_grad_world == cur_w;
        if (sent_here || grad_here)
            return true;
    }
    if (stage == kCreature && g_have && (g_mine.social > 0.f || g_mine.combat > 0.f))
        return true;
    return false;
}
#ifndef HISTORY_GUEST_CELL_ONLY

bool can_pick_ui()
{
    if (!g_midgame_pick_fix || !guest_owns())
        return false;
    const uint32_t m = game::mode_id();
    if (!guest_here(m) || !host_reads_history())
        return false;
    const int cur = stage_index_of(m);
    if (cur <= kCell)
        return false;
    for (int i = 0; i < std::min(cur, 4); i++)
        if (!stage_pick_locked(i))
            return true;
    return false;
}

uint32_t guest_card(int stage)
{
    if (stage < 0 || stage >= kStages)
        return 0;
    if (g_have && (g_mine.flags & wire::history::kFlagOwn))
        return g_mine.cards[stage];
    if (void* p = cplayer())
        return skg::field<uint32_t>(p, kCardsOff + 4 * stage);
    return 0;
}

static unsigned guest_locked_stages()
{
    unsigned mask = 0;
    for (int i = 0; i < 4; ++i)
        if (stage_pick_locked(i))
            mask |= 1u << i;
    return mask;
}

std::vector<PhilosophyChoice> guest_philosophies()
{
    return philosophy_choices(g_mine.cards, guest_locked_stages(), space_card_for);
}

bool pick_cards(const uint32_t cards[4])
{
    if (!g_midgame_pick_fix || !is_guest() || !own_on() || !host_reads_history() || !cards)
        return false;
    if (!guest_here(game::mode_id()))
        return false;
    const int cur = stage_index_of(game::mode_id());
    if (cur <= kCell)
        return false;
    bool all_zero = true;
    for (int i = 0; i < 4; i++) {
        if (cards[i] != 0) {
            all_zero = false;
            if (!valid_card(i, cards[i]))
                return false;
        }
    }
    // GD-40 (BUG-1817): reject locally if every requested prior stage is already one-time locked.
    bool any_unlocked = false;
    if (all_zero) {
        if (cur == kSpace) {
            for (int i = 0; i < 4; i++)
                if (!stage_pick_locked(i))
                    any_unlocked = true;
        }
    } else {
        for (int i = 0; i < 4; i++)
            if (cards[i] != 0 && i < cur && !stage_pick_locked(i))
                any_unlocked = true;
    }
    if (!any_unlocked || (cur == kSpace &&
        !compatible_philosophy(cards, g_mine.cards, guest_locked_stages(), space_card_for)))
        return false;
    net::Writer w;
    w.u8(wire::history::K_PICK);
    wire::history::Pick pk;
    memcpy(pk.cards, cards, sizeof pk.cards);
    pk.write(w);
    if (!S->send_reliable_to(0, net::MSG_PLAYER_HISTORY, w))
        return false;
    for (int i = 0; i < 4; i++) {
        if (cards[i] != 0) {
            if (i < cur)
                g_guest_picked_mask |= (uint8_t)(1u << i);
        }
    }
    if (all_zero && cur == kSpace) {
        for (int i = 0; i < 4; i++)
            g_guest_picked_mask |= (uint8_t)(1u << i);
    }
    if (cur == kSpace && !g_picked_arch_applied && !g_space_archetype_applied_once && g_arch_applied == 0)
        g_pick_arch_pending = true;
    g_pick_tx++;
    LOG("history: sent mid-game path pick %08X %08X %08X %08X to host (mask=%X)", pk.cards[0], pk.cards[1],
        pk.cards[2], pk.cards[3], (unsigned)g_guest_picked_mask);
    return true;
}

bool pick_philosophy(const std::string& name)
{
    const PhilosophyPreset* p = find_philosophy(name);
    if (!p)
        return false;
    return pick_cards(p->cards);
}

// this game's own Cell card now (Cell_GetConsequenceTrait 0xE5C9D0 reads cCellGame +0x5190, its own diet)
static uint32_t own_cell_card()
{
    if (!a_CellCard || !a_CellGame || game::mode_id() != modes::kCell || !skg::readable((void*)a_CellGame, 4))
        return 0;
    void* g = *(void**)a_CellGame;
    void* data = g && skg::readable((uint8_t*)g + 0x5190, 4) ? skg::field<void*>(g, 0x5190) : nullptr;
    if (!data || !skg::readable(data, 0x30))
        return 0;
    uint32_t v = skg::cdecl_call<uint32_t>(a_CellCard);
    return valid_card(kCell, v) ? v : 0;
}

static void* player_empire() { return a_PlayerEmpire ? skg::cdecl_call<void*>(a_PlayerEmpire) : nullptr; }
static int empire_archetype()
{
    void* e = player_empire();
    return e && skg::readable((uint8_t*)e + kArchetypeOff, 4) ? skg::field<int>(e, kArchetypeOff) : -1;
}

// CORE-09: run SpaceGame_SetArchetype (0x01005C20 -> 0x00C75E60 -> 0x00555F70 disk writes + tool grants)
// outside D3D9 Present() with full re-validation of generation, session, mode, world_epoch, empire, and own card.
static void apply_space_archetype_task(void*)
{
    PendingArchetype req = g_arch_pending;
    g_arch_pending.queued = false;
    if (!req.queued || req.gen != g_arch_gen)
        return;
    if (!g_arch_fix || !a_SetArchetype || !a_SpaceGame || !is_guest() || !guest_owns())
        return;
    if (game::mode_id() != modes::kSpace || !guest_here(modes::kSpace))
        return;
    if (game::world_epoch() != req.epoch || spacerivals::emigration_in_progress())
        return;
    void* p = cplayer();
    void* empire = player_empire();
    void* game = skg::cdecl_call<void*>(a_SpaceGame);
    if (!p || !empire || !game || !skg::readable((uint8_t*)empire + kArchetypeOff, sizeof(int)))
        return;
    const uint32_t own = g_mine.cards[kSpace];
    if (!own || own != req.own)
        return;
    const int before = skg::field<int>(empire, kArchetypeOff);
    const uint32_t card = skg::field<uint32_t>(p, kCardsOff + 4 * kSpace);
    const bool allow_picked = g_pick_arch_pending && !g_picked_arch_applied && own != g_arch_applied;
    if (!should_apply_space_archetype(own, card, before, g_arch_applied, g_space_archetype_applied_once, allow_picked,
                                      g_guest_picked_mask, g_picked_arch_applied))
        return;
    g_arch_applied = own; // once per campaign, whatever the call does
    g_space_archetype_applied_once = true;
    if (allow_picked || g_guest_picked_mask != 0) {
        g_picked_arch_applied = true;
        g_pick_arch_pending = false;
    }
    skg::thiscall<void>(a_SetArchetype, game, false, false); // the cPlayer's Space card: index +0x58 and its tools
    g_arch_calls++;
    LOG("history: our empire takes its own archetype %08X (index %d -> %d, once per campaign, GD-40)", own, before,
        empire_archetype());
}

static void guest_space(void* p, double now)
{
    if (!g_space_since)
        g_space_since = now;
    if (!g_arch_fix || !a_SetArchetype || !a_SpaceGame || now - g_space_since < 5)
        return; // the world's own Space start first
    if (spacerivals::emigration_in_progress() && now - g_space_since < 20)
        return; // BUG-1557: wait for Space Rivals guest homeworld emigration before applying archetype
    if (g_arch_pending.queued)
        return; // CORE-09: dedup guard so 0.5 s guest_tick never double-queues SetArchetype (GD-40)
    const uint32_t own = g_mine.cards[kSpace];
    void* empire = player_empire();
    if (!empire || !skg::readable((uint8_t*)empire + kArchetypeOff, sizeof(int)))
        return;
    int& idx = skg::field<int>(empire, kArchetypeOff);
    const int before = idx;
    const uint32_t card = skg::field<uint32_t>(p, kCardsOff + 4 * kSpace);
    const bool allow_picked = g_pick_arch_pending && !g_picked_arch_applied && own != g_arch_applied;
    if (!should_apply_space_archetype(own, card, idx, g_arch_applied, g_space_archetype_applied_once, allow_picked,
                                      g_guest_picked_mask, g_picked_arch_applied)) {
        if (g_space_archetype_applied_once || g_arch_applied != 0) {
            if (g_pick_arch_pending) {
                g_pick_arch_pending = false;
                if (g_guest_picked_mask != 0)
                    g_picked_arch_applied = true;
            }
            // BUG-1888: SetArchetype would also grant tools again (GD-40). Only advance the empire index
            // and rebuild Space consequence passives [sg+0xC4] directly (Guardrail #3).
            if (follow_archetype(own, card, idx, g_arch_applied)) {
                idx = archetype_index(own);
                g_arch_applied = own;
                refresh_stage_unlocks(modes::kSpace);
                LOG("history: followed Space card %08X (index %d -> %d, no tool grant)", own, before, idx);
            }
        }
        return;
    }
    if (!H)
        return;
    g_arch_pending = {true, g_arch_gen, game::world_epoch(), own};
    H->run_outside_frame(apply_space_archetype_task, nullptr);
}

#endif // !HISTORY_GUEST_CELL_ONLY
static void send_cell_card_if_changed(uint32_t v)
{
    if (!v || !S || !is_guest() || !own_on() || !host_reads_history())
        return;
    const uint32_t cur_w = guest_campaign_world();
    if (v == g_cell_sent && (g_cell_sent_world == 0 || cur_w == 0 || g_cell_sent_world == cur_w))
        return;
    net::Writer w;
    w.u8(wire::history::K_CELL);
    wire::history::Cell{v}.write(w);
    if (S->send_reliable_to(0, net::MSG_PLAYER_HISTORY, w)) {
        g_cell_sent = v;
        g_cell_sent_world = cur_w;
        g_cell_grad_card = 0;
        g_cell_grad_world = 0;
        g_cell_tx++;
        LOG("history: our own Cell card now %08X (told the host)", v);
    }
}

static void guest_cell_tick(uint32_t m, double now)
{
    // BUG-1687 (#1): capture Guest own_cell_card() promptly in kCell and flush immediately on kCell exit so
    // fast Cell->Creature transitions never leave Guest with a blank or Host-overwritten Cell card.
    if (m == modes::kCell && guest_here(m) && own_on() && host_reads_history()) {
        if (now >= g_cell_next) {
            g_cell_next = now + 0.25;
            if (uint32_t v = own_cell_card()) {
                g_last_cell_card = v;
                send_cell_card_if_changed(v);
            }
        }
    } else if (g_prev_guest_mode == modes::kCell) {
        if (uint32_t v = own_cell_card())
            g_last_cell_card = v;
        send_cell_card_if_changed(g_last_cell_card);
    }
    g_prev_guest_mode = m;
}
#ifndef HISTORY_GUEST_CELL_ONLY

static void guest_tick(double now)
{
    const uint32_t m = game::mode_id();
    guest_cell_tick(m, now);
    if (now < g_guest_next)
        return;
    g_guest_next = now + 0.5;
    if (m != modes::kSpace)
        g_space_since = 0;
    if (!guest_owns() || !guest_here(m))
        return;
    void* p = cplayer();
    if (!p || !a_SetCard)
        return;
    uint32_t mine[kStages];
    read_cards(p, mine);
    Record r;
    memcpy(r.cards, g_mine.cards, sizeof r.cards);
    r.social = g_mine.social;
    r.combat = g_mine.combat;
    const uint32_t cur_epoch = game::world_epoch();
    if (unsigned d = card_diff(mine, r)) {
        for (int i = 0; i < kStages; i++) {
            if (!(d & (1u << i)))
                continue;
            // Audit #316 #2: on Space Guests write cPlayer+0x10FC+4*i directly instead of calling
            // cPlayer::SetConsequenceTrait (0x00C75E60 -> 0x00555F70 mutates EditorSaves.package on disk in Present).
            if (m == modes::kSpace)
                skg::field<uint32_t>(p, kCardsOff + 4 * i) = r.cards[i];
            else
                skg::thiscall<void>(a_SetCard, p, kStageId[i], r.cards[i]);
        }
        if (d & ((1u << kCell) | (1u << kCreature))) {
            // BUG-1857 / BUG-1875 / CORE-09: defer clearing cached Creature & Tribal consequence bitmask keys
            // and rebuilding the HUD AbilityBar out of Present() via refresh_stage_unlocks(m).
            g_conseq_cache_mode = 0;
            g_conseq_cache_epoch = 0;
            if (m == modes::kCreature || m == modes::kTribe)
                refresh_stage_unlocks(m);
        }
        // Audit #320 #1 & #2: refresh Civ consequence tool unlocks (0x00BF2510) and Space passives ([sg+0xC4]).
        if (m == modes::kCiv) {
            g_civ_unlocks_epoch = 0;
            refresh_stage_unlocks(modes::kCiv);
        } else if (m == modes::kSpace) {
            g_space_passives_epoch = 0;
            refresh_stage_unlocks(modes::kSpace);
        }
        g_card_writes++;
        LOG("history: our own cards %08X %08X %08X %08X %08X written (were %08X %08X %08X %08X %08X)", r.cards[0],
            r.cards[1], r.cards[2], r.cards[3], r.cards[4], mine[0], mine[1], mine[2], mine[3], mine[4]);
    }
    // BUG-1875 / CORE-09 / Audit #320 #1 & #2: ensure stage unlocks/passives refresh outside Present() once per
    // (world_epoch, mode) in Creature, Tribe, Civ (both Together and Rivals), and Space even when card_diff was 0.
    if ((m == modes::kCreature || m == modes::kTribe) &&
        (g_conseq_cache_epoch != cur_epoch || g_conseq_cache_mode != m)) {
        refresh_stage_unlocks(m);
    } else if (m == modes::kCiv && g_civ_unlocks_epoch != cur_epoch) {
        refresh_stage_unlocks(modes::kCiv);
    } else if (m == modes::kSpace && g_space_passives_epoch != cur_epoch) {
        refresh_stage_unlocks(modes::kSpace);
    }
    float& s = skg::field<float>(p, kSocialOff);
    float& c = skg::field<float>(p, kCombatOff);
    if (progress_differs(s, c, r)) {
        s = r.social;
        c = r.combat;
        g_progress_writes++;
    }
    if (m == modes::kSpace)
        guest_space(p, now);
}

void tick(double now)
{
    if (!S || !a_NounGet)
        return;
    if (is_host())
        host_tick(now);
    else if (is_guest() && g_own_fix)
        guest_tick(now);
}

#endif // !HISTORY_GUEST_CELL_ONLY
static void apply_guest_record(const wire::history::Record& v)
{
    bool was = g_have && (g_mine.flags & wire::history::kFlagOwn);
    g_mine = v;
    g_guest_picked_mask = (uint8_t)((v.flags >> 4) & 0x0Fu);
    g_have = true;
    g_rx++;
    g_guest_next = 0;
    if (game::mode_id() != modes::kCell && (v.flags & wire::history::kFlagOwn)) {
        g_cell_grad_card = 0;
        g_cell_grad_world = 0;
    }
    if (was != ((v.flags & wire::history::kFlagOwn) != 0))
        LOG("history: the host says we play %s stage history", v.flags & wire::history::kFlagOwn ? "our own" : "the shared");
}
#ifndef HISTORY_GUEST_CELL_ONLY

void on_message(uint8_t from, net::Reader& r)
{
    if (!S || !g_own_fix)
        return;
    const uint8_t kind = r.u8();
    if (kind == wire::history::K_RECORD && from == 0 && S->role() == net::Role::Client) {
        wire::history::Record v;
        if (!v.read(r) || !sane(v.social) || !sane(v.combat))
            return;
        for (int i = 0; i < kStages; i++)
            if (!card_ok(i, v.cards[i]))
                return;
        apply_guest_record(v);
    } else if (kind == wire::history::K_CELL && is_host() && from != 0) {
        wire::history::Cell c;
        if (!c.read(r) || !valid_card(kCell, c.card) || !own_on() || own_world::peer_elsewhere(from))
            return;
        book_load();
        Record* x = record_of(from, cplayer());
        if (!x) {
            std::string k = key_of(from);
            x = &g_book.recs[k];
        }
        bool had_own = valid_card(kCell, x->cell_own);
        x->cell_own = c.card;
        // BUG-1875: also accept a guest's final Cell-stage report arriving just after Host enters Editor/Creature
        // (as long as the guest has not mid-game picked Cell or finished Creature yet).
        const bool cell_still_open = ((x->picked_mask & (1u << kCell)) == 0) && !valid_card(kCreature, x->cards[kCreature]);
        if (!valid_card(kCell, x->cards[kCell]) || !had_own || game::mode_id() == modes::kCell || cell_still_open)
            x->cards[kCell] = c.card;
        g_cell_rx++;
        g_host_next = 0;
    } else if (kind == wire::history::K_PICK && is_host() && from != 0) {
        wire::history::Pick pk;
        if (!pk.read(r) || !g_midgame_pick_fix || !own_on() || own_world::peer_elsewhere(from))
            return;
        void* p = cplayer();
        const uint32_t m = game::mode_id();
        // BUG-1681 (#5): accept and store Guest K_PICK even while Host is temporarily in an Editor.
        const bool in_editor = (m == modes::kEditor || m == modes::kEdit);
        const uint32_t eff_m = stage_mode(m) ? m : (in_editor ? g_last_stage_mode : 0u);
        if (!eff_m || (!p && !in_editor))
            return;
        book_load();
        Record* x = p ? record_of(from, p) : nullptr;
        if (!x) {
            std::string k = key_of(from);
            auto it = g_book.recs.find(k);
            if (it != g_book.recs.end())
                x = &it->second;
            else
                x = &(g_book.recs[k] = seed(g_last_host_cards, 0.f, 0.f));
        }
        uint32_t host[kStages] = {};
        if (p)
            read_cards(p, host);
        else
            memcpy(host, g_last_host_cards, sizeof host);
        const int cur_st = stage_index_of(eff_m);
        bool accepted = false;
        unsigned ch = apply_midgame_pick(*x, host, pk.cards, cur_st, &accepted, space_card_for);
        if (!accepted) {
            g_sent.erase(from); // resend authoritative locks after a stale preview
            g_host_next = 0;
            LOG("history: rejected mid-game path pick from %s (stage=%d cards=%08X %08X %08X %08X)",
                S->name_of(from).c_str(), cur_st, pk.cards[0], pk.cards[1], pk.cards[2], pk.cards[3]);
            return;
        }
        if ((valid_card(kSpace, host[kSpace]) || cur_st == kSpace) && !valid_card(kSpace, x->cards[kSpace])) {
            uint32_t sp = space_card_for(x->cards);
            if (valid_card(kSpace, sp))
                x->cards[kSpace] = sp;
            else if (valid_card(kSpace, host[kSpace]))
                x->cards[kSpace] = host[kSpace];
        }
        g_pick_rx++;
        LOG("history: %s picked starting path -> cards %08X %08X %08X %08X %08X (mask=%X ch=%X)",
            S->name_of(from).c_str(), x->cards[0], x->cards[1], x->cards[2], x->cards[3], x->cards[4],
            (unsigned)x->picked_mask, ch);
        if ((ch & (1u << kTribe)) && eff_m == modes::kCiv)
            civ_rivals::on_tribe_card_picked(from, x->cards[kTribe]);
        if (peer_reads_history(from)) {
            wire::history::Record rec;
            rec.flags = record_flags(*x);
            memcpy(rec.cards, x->cards, sizeof rec.cards);
            rec.social = x->social;
            rec.combat = x->combat;
            send_record(from, rec, H ? H->time_seconds() : 0.0);
        }
    }
}

// ---- coop.history
static uint8_t parse_civ_spec_arg(const char* s)
{
    if (!s)
        return kCivSpecNone;
    if (!strcmp(s, "mil") || !strcmp(s, "military") || !strcmp(s, "1"))
        return kCivSpecMilitary;
    if (!strcmp(s, "eco") || !strcmp(s, "economic") || !strcmp(s, "2"))
        return kCivSpecEconomic;
    if (!strcmp(s, "rel") || !strcmp(s, "religious") || !strcmp(s, "3"))
        return kCivSpecReligious;
    return kCivSpecNone;
}

static std::string status()
{
    char b[768];
    std::string out;
    snprintf(b, sizeof b,
             "history: own_fix=%d credit_fix=%d arch_fix=%d rivals_fix=%d midgame_pick_fix=%d role=%s active=%d\n"
             "  host: hook calls=%u redirected social=%u combat=%u fails=%u social_wins=%u seeded=%u loaded=%u "
             "decided=%u,%u,%u,%u,%u sent=%u released=%u cell_reports=%u picks_rx=%u records=%u world=%s\n"
             "  guest: have=%d own=%d owns=%d rx=%u card_writes=%u progress_writes=%u local_calls=%u cell_sent=%08X "
             "cell_tx=%u picks_tx=%u arch_calls=%u arch_applied=%08X conseq_flushes=%u\n"
             "  mine %08X %08X %08X %08X %08X social=%.1f combat=%.1f\n",
             (int)g_own_fix, (int)g_credit_fix, (int)g_arch_fix, (int)g_rivals_own_history_fix, (int)g_midgame_pick_fix,
             is_host() ? "host" : is_guest() ? "guest" : "none",
             (int)own_on(), g_hook_calls, g_redirected[0], g_redirected[1], g_redirect_fails, g_social_wins, g_seeded,
             g_loaded, g_decided[0], g_decided[1], g_decided[2], g_decided[3], g_decided[4], g_tx, g_released, g_cell_rx,
             g_pick_rx, (unsigned)g_book.recs.size(), g_book.world.empty() ? "-" : g_book.world.c_str(), (int)g_have,
             (int)(g_mine.flags & 1), (int)guest_owns(), g_rx, g_card_writes, g_progress_writes, g_local_calls,
             g_cell_sent, g_cell_tx, g_pick_tx, g_arch_calls, g_arch_applied, g_conseq_cache_flushes, g_mine.cards[0],
             g_mine.cards[1], g_mine.cards[2], g_mine.cards[3], g_mine.cards[4], g_mine.social, g_mine.combat);
    out = b;
    if (void* p = cplayer()) {
        // the game's own getter (cPlayer::GetConsequenceTrait 0xC75880), what the game's History and powers read
        uint32_t g[kStages] = {};
        for (int i = 0; i < kStages && a_GetCard; i++)
            g[i] = skg::thiscall<uint32_t>(a_GetCard, p, kStageId[i]);
        snprintf(b, sizeof b, "  game cards %08X %08X %08X %08X %08X social=%.2f combat=%.2f\n", g[0], g[1], g[2], g[3],
                 g[4], skg::field<float>(p, kSocialOff), skg::field<float>(p, kCombatOff));
        out += b;
    }
    if (game::mode_id() == modes::kSpace) {
        snprintf(b, sizeof b, "  empire archetype=%d\n", empire_archetype());
        out += b;
    }
    for (auto& [k, r] : g_book.recs) {
        snprintf(b, sizeof b,
                 "  record %s %08X %08X %08X %08X %08X social=%.1f combat=%.1f cell_own=%08X "
                 "tribe=%u/%u civ=%u/%u/%u start=%u picked=%X\n",
                 k.c_str(), r.cards[0], r.cards[1], r.cards[2], r.cards[3], r.cards[4], r.social, r.combat, r.cell_own,
                 (unsigned)r.tribe_allied, (unsigned)r.tribe_conquered, (unsigned)r.civ_military,
                 (unsigned)r.civ_economic, (unsigned)r.civ_religious, (unsigned)r.civ_start_spec,
                 (unsigned)(r.picked_mask & 0x0Fu));
        out += b;
    }
    return out;
}

static int command(int argc, const char* const* argv, std::string& out)
{
    char b[200];
    const char* a = argc > 1 ? argv[1] : "";
    if (!strcmp(a, "status")) {
        out = status();
        return 0;
    }
    if (!strcmp(a, "tribe") && argc >= 4) {
        uint8_t who = (uint8_t)atoi(argv[2]);
        bool is_ally = !strcmp(argv[3], "ally") || !strcmp(argv[3], "friendly");
        bool is_conq = !strcmp(argv[3], "conquer") || !strcmp(argv[3], "aggressive");
        if (!is_host() || who == 0 || (!is_ally && !is_conq)) {
            out = "usage: coop.history tribe <guest_id> ally|conquer (host only)\n";
            return 0;
        }
        record_tribe_outcome(who, is_ally);
        Record* r = record_of(who, cplayer());
        if (!r) {
            out = "not recorded (host must be in a stage)\n";
            return 0;
        }
        snprintf(b, sizeof b, "tribe p=%u allied=%u conquered=%u card=%08X\n", (unsigned)who,
                 (unsigned)r->tribe_allied, (unsigned)r->tribe_conquered,
                 tribe_card_for(r->tribe_allied, r->tribe_conquered));
        out = b;
        return 0;
    }
    if (!strcmp(a, "civ") && argc >= 4) {
        uint8_t who = (uint8_t)atoi(argv[2]);
        uint8_t sp = parse_civ_spec_arg(argv[3]);
        if (!is_host() || who == 0 || sp == kCivSpecNone) {
            out = "usage: coop.history civ <guest_id> mil|eco|rel (host only)\n";
            return 0;
        }
        record_civ_outcome(who, sp);
        Record* r = record_of(who, cplayer());
        if (!r) {
            out = "not recorded (host must be in a stage)\n";
            return 0;
        }
        snprintf(b, sizeof b, "civ p=%u mil=%u eco=%u rel=%u start=%u card=%08X\n", (unsigned)who,
                 (unsigned)r->civ_military, (unsigned)r->civ_economic, (unsigned)r->civ_religious,
                 (unsigned)r->civ_start_spec,
                 civ_card_for(r->civ_military, r->civ_economic, r->civ_religious, r->civ_start_spec));
        out = b;
        return 0;
    }
    if (!strcmp(a, "civ_start") && argc >= 4) {
        uint8_t who = (uint8_t)atoi(argv[2]);
        uint8_t sp = parse_civ_spec_arg(argv[3]);
        if (!is_host() || who == 0 || sp == kCivSpecNone) {
            out = "usage: coop.history civ_start <guest_id> mil|eco|rel (host only)\n";
            return 0;
        }
        set_civ_start_specialty(who, sp);
        Record* r = record_of(who, cplayer());
        if (!r) {
            out = "not set (host must be in a stage)\n";
            return 0;
        }
        snprintf(b, sizeof b, "civ_start p=%u start=%u card=%08X\n", (unsigned)who, (unsigned)r->civ_start_spec,
                 civ_card_for(r->civ_military, r->civ_economic, r->civ_religious, r->civ_start_spec));
        out = b;
        return 0;
    }
    // tests: `credit <player> social|combat <amount>` as the game credits a kill / social win of that player on this
    // (host) game: the game's AddTraitProgress inside an actor::Scope naming it (player 0: the host's own)
    if (!strcmp(a, "credit") && argc >= 5) {
        void* p = cplayer();
        if (!p || !a_AddTrait || !is_host()) {
            out = "not credited (host only, in a stage)\n";
            return 0;
        }
        uint8_t who = (uint8_t)atoi(argv[2]);
        bool social = !strcmp(argv[3], "social");
        float amount = (float)atof(argv[4]);
        uint32_t before = g_redirected[0] + g_redirected[1];
        if (who == S->my_id()) {
            skg::thiscall<void>(a_AddTrait, p, amount, social);
        } else {
            actor::Scope scope(who);
            skg::thiscall<void>(a_AddTrait, p, amount, social);
        }
        out = g_redirected[0] + g_redirected[1] != before ? "credited to the player's own progress\n"
                                                           : "credited through the game (the host's cPlayer)\n";
        return 0;
    }
    // tests (host): `end creature`: the Creature stage's end as the game writes it (0xD2C7D3): the host's Creature card
    // by the game's own rule on its own progress
    if (!strcmp(a, "end") && argc >= 3 && !strcmp(argv[2], "creature")) {
        void* p = cplayer();
        if (!p || !a_CreatureCard || !a_SetCard || !is_host() || game::mode_id() != modes::kCreature) {
            out = "not ended (host only, in Creature)\n";
            return 0;
        }
        uint32_t v = skg::cdecl_call<uint32_t>(a_CreatureCard);
        skg::thiscall<void>(a_SetCard, p, kStageId[kCreature], v);
        invalidate_consequence_ability_cache(p, game::mode_id());
        snprintf(b, sizeof b, "the host's Creature card %08X\n", v);
        out = b;
        return 0;
    }
    // tests (host): `set <player> <stage 0..4> <hex>` one card of a player's record (0: host's cPlayer card; guest: 0 = decided again)
    if (!strcmp(a, "set") && argc >= 5) {
        uint8_t who = (uint8_t)atoi(argv[2]);
        int i = atoi(argv[3]);
        uint32_t v = (uint32_t)strtoul(argv[4], nullptr, 16);
        if (who == 0) {
            void* p = cplayer();
            if (!is_host() || !p || !a_SetCard || i < 0 || i >= kStages || !card_ok(i, v)) {
                out = "not set (host only, in a stage, a card of the stage)\n";
                return 0;
            }
            skg::thiscall<void>(a_SetCard, p, kStageId[i], v);
            if (i == kCell || i == kCreature)
                invalidate_consequence_ability_cache(p, game::mode_id());
            out = "set\n";
            return 0;
        }
        Record* r = is_host() && i >= 0 && i < kStages && card_ok(i, v) ? record_of(who, cplayer()) : nullptr;
        if (!r) {
            out = "not set (host only, a present guest, a card of the stage)\n";
            return 0;
        }
        r->cards[i] = v;
        if (i < kSpace)
            r->cards[kSpace] = 0; // the archetype follows the four cards: decided again
        out = "set\n";
        return 0;
    }
    if (!strcmp(a, "space") && argc >= 6) { // the archetype of four cards (the game's rule)
        uint32_t c[4];
        for (int i = 0; i < 4; i++)
            c[i] = (uint32_t)strtoul(argv[2 + i], nullptr, 16);
        snprintf(b, sizeof b, "space card %08X index %d\n", space_card_for(c), archetype_index(space_card_for(c)));
        out = b;
        return 0;
    }
    if (!strcmp(a, "decide") && argc >= 4) { // host: the Creature card this progress would give now (optional cell card)
        uint32_t cell_c = argc >= 5 ? (uint32_t)strtoul(argv[4], nullptr, 16) : 0u;
        snprintf(b, sizeof b, "creature card %08X\n", creature_card_for((float)atof(argv[2]), (float)atof(argv[3]), cell_c));
        out = b;
        return 0;
    }
    if (!strcmp(a, "pick") && argc >= 4) {
        if (!g_midgame_pick_fix) {
            out = "not picked (disabled by history.midgame_pick)\n";
            return 0;
        }
        if (!is_guest()) {
            out = "usage: coop.history pick <cell|creature|tribe|civ> <card> | philosophy <name> (guest only)\n";
            return 0;
        }
        if (!strcmp(argv[2], "philosophy") || !strcmp(argv[2], "phil")) {
            const PhilosophyPreset* p = find_philosophy(argv[3]);
            if (!p) {
                out = "unknown philosophy (use warrior|trader|scientist|shaman|bard|zealot|diplomat|ecologist|knight|wanderer)\n";
                return 0;
            }
            if (!pick_cards(p->cards)) {
                out = (guest_owns() && guest_here(game::mode_id()))
                          ? "not picked (already locked for this campaign)\n"
                          : "not picked (guest must be connected in host world with own history active)\n";
                return 0;
            }
            snprintf(b, sizeof b, "picked philosophy %s (%08X %08X %08X %08X -> space %08X)\n", p->key, p->cards[0],
                     p->cards[1], p->cards[2], p->cards[3], p->space_card);
            out = b;
            return 0;
        }
        int st = parse_stage_name(argv[2]);
        uint32_t card = st >= 0 ? parse_card_name(st, argv[3]) : 0;
        if (st < 0 || !card) {
            out = "usage: coop.history pick <cell|creature|tribe|civ> <card_name> | philosophy <name>\n";
            return 0;
        }
        uint32_t cards[4] = {};
        cards[st] = card;
        if (!pick_cards(cards)) {
            out = (guest_owns() && guest_here(game::mode_id()))
                      ? "not picked (already locked for this campaign)\n"
                      : "not picked (guest must be connected in host world with own history active)\n";
            return 0;
        }
        snprintf(b, sizeof b, "picked stage %d card %08X (%s)\n", st, card, card_label(st, card, false));
        out = b;
        return 0;
    }
    if (!strcmp(a, "presets")) {
        for (const auto& p : kPhilosophies) {
            uint32_t sp = space_card_for(p.cards);
            snprintf(b, sizeof b, "%-10s cards=%08X,%08X,%08X,%08X want=%08X got=%08X idx=%d match=%d\n", p.key,
                     p.cards[0], p.cards[1], p.cards[2], p.cards[3], p.space_card, sp, archetype_index(sp),
                     (int)(sp == p.space_card));
            out += b;
        }
        return 0;
    }
    if (!strcmp(a, "cell")) { // this game's own Cell card now (Cell only)
        snprintf(b, sizeof b, "own cell card %08X\n", own_cell_card());
        out = b;
        return 0;
    }
    out = status();
    return 0;
}

void init(const SkHost* host, SkMod* mod, net::Session* sess)
{
    H = host;
    M = mod;
    S = sess;
    a_NounGet = H->sym("Simulator::cGameNounManager::Get");
    a_AddTrait = H->sym("SporeCoop::cPlayer_AddTraitProgress");
    a_SetCard = H->sym("SporeCoop::cPlayer_SetConsequenceTrait");
    a_GetCard = H->sym("SporeCoop::cPlayer_GetConsequenceTrait");
    a_CreatureCard = H->sym("SporeCoop::Creature_GetConsequenceTrait");
    a_CellCard = H->sym("SporeCoop::Cell_GetConsequenceTrait");
    a_SpaceFromTraits = H->sym("SporeCoop::SpaceArchetype_FromTraits");
    a_SetArchetype = H->sym("SporeCoop::SpaceGame_SetArchetype");
    a_SpaceGame = H->sym("Simulator::cSimulatorSpaceGame::Get");
    a_PlayerEmpire = H->sym("Simulator::GetPlayerEmpire");
    a_CellGame = H->sym("Simulator::Cell::cCellGame::_ptr");
    a_RemoveProp = H->sym("SporeCoop::Player_RemoveProperty");
    a_SpeciesGoalUpdate = H->sym("SporeCoop::SpeciesGoal_Update");
    a_BarPtr = H->sym("SporeCoop::AbilityBar_ptr");
    a_BarRebuild = H->sym("SporeCoop::AbilityBar_Rebuild");
    a_CreatureDenom = H->sym("SporeCoop::Creature_TraitDenom");
    a_DispClamp = H->sym("SporeCoop::Timeline_DispositionClamp");
    a_GetPlayerCiv = H->sym("Simulator::cGameNounManager::GetPlayerCivilization");
    a_CivRefreshUnlocks = H->sym("SporeCoop::Civilization_RefreshUnlocks");
    a_GenDelete = H->sym("GeneralAllocator::delete_");
    a_MsgMgr = H->sym("App::IMessageManager::Get");
    if (a_AddTrait)
        H->hook_create(M, (void*)a_AddTrait, (void*)h_AddTrait, (void**)&o_AddTrait);
    if (uintptr_t gsd = H->rebase(kTimelineGetStageDispositionVA); gsd && skg::readable((const void*)gsd, 8)) {
        const auto* gb = (const uint8_t*)gsd;
        if (gb[0] == 0x55 && gb[1] == 0x8B && gb[2] == 0xEC && gb[3] == 0x83 && gb[4] == 0xE4 && gb[5] == 0xF0)
            H->hook_create(M, (void*)gsd, (void*)h_GetStageDisp, (void**)&o_GetStageDisp);
    }
    H->command_add(M, "coop.history",
                   "coop.history [status | pick <cell|creature|tribe|civ> <card> | pick philosophy <name> | presets | "
                   "credit <player> social|combat <amount> | tribe <pid> ally|conquer | "
                   "civ <pid> mil|eco|rel | civ_start <pid> mil|eco|rel | end creature | set <player> <stage> <hex> | "
                   "space <c1> <c2> <c3> <c4> | decide <social> <combat> | cell] - every player's own stage history "
                   "(BUG-1470, BUG-1557, BUG-1565)",
                   [](void*, int argc, const char* const* argv, SkOut* out) {
                       std::string s;
                       int rc = command(argc, argv, s);
                       H->out_printf(out, "%s", s.c_str());
                       return rc;
                   },
                   nullptr, SK_CMD_MAIN_THREAD);
}

} // namespace history
#endif // !HISTORY_GUEST_CELL_ONLY
