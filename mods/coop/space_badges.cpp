// Space feature "badges" (MSG_SPACE kinds 85..89): a guest's own badges and captain rank across a rejoin or a
// reload (BUG-0786, docs/re/space.md#space-badges).
//
// The badges live in the game's cBadgeManager (cSimulatorSpaceGame +0x70), saved with the Space world: mBadgeMap
// (+0x2C, badge id -> state: 1 earned, 2 / 3 available), mStageMap (+0x48, the rank at which a badge was earned),
// mEventCounts (+0x64, the counters the badge requirements read) and the tracked badge card (+0xA4). The captain
// rank is not stored: it is the highest rank badge earned (BadgeManager_GetRank). Every player flies in a copy of the
// host's save, so a guest that left and joined again (or loaded the host's world again) got the host's badges,
// counters and rank: the same class as the cargo hold (BUG-0678, space_trade.cpp K_INV).
// The same scheme as the hold: the guest sends its badge tables to the host when they change (K_BADGES; the first
// one of every Space world loaded from the host is marked fresh). The host keeps the last one per player key (space_kept.h) for the
// Space world it plays; a fresh table of a player it kept one for is the host's copy: the kept one goes back
// (K_BADGES_KEPT, resent after 10 s until K_BADGES_DONE) and the guest's game gets it written into its manager the
// way the game's own Read does (the maps freed and filled again by their operator[]), then a progress refresh. (No
// record on the guest's disk as the hold has, BUG-0679: a host restart loses the kept badges.) A Space save of the guest's own (own_world::space_other) is left alone (BUG-0816).
// `coop.fix space.keep_badges off`: nothing comes back, the rejoined guest has the host's badges (0.7.12).
#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "call_guard.h"
#include "fixes.h"
#include "game.h"
#include "lifecycle.h"
#include "modes.h"
#include "net/protocol.h"
#include "own_world.h"
#include "player_life.h"
#include "space_allies.h"
#include "space_ext.h"
#include "space_logic.h"
#include "space_rivals.h"
#include "sporekit_game.hpp"
#include "space_kept.h"
#include "kept_disk.h"
#include "wire/space_badges.h"
#include "modsdk_hooks.h"

using skg::cdecl_call;
using skg::thiscall;

namespace spacebadges {

enum Kind : uint8_t {
    K_BADGES = 85,      // guest -> host {to 0, serial, fresh u8, tables}: my badges now
    K_BADGES_KEPT = 86, // host -> guest {to, serial, have u8[, tables]}: your own badges, kept since you were here
    K_BADGES_DONE = 87, // guest -> host {to 0, serial}: written (or not needed)
    K_BADGE_PROGRESS = 88, // BUG-1672: any -> all {i32 event_id, i32 delta} co-op badge credit in Space Together
};

static const SkHost* H;
static SkMod* M;
static uintptr_t a_SpaceGame, a_MapBadge, a_MapStage, a_MapEvent, a_FreeNodes, a_Next, a_Progress, a_Rank,
    a_Trading, a_MarkNPCStores, a_ShowBadgeCard, a_PlayerUFOGet, a_CalcMaxTravelDistance, a_SetToolPaletteBit;
// Verified EP1 VAs (SporebinEP1/SporeApp.exe dc04aee5, rebased via H->rebase in init):
// - cSPSpaceTrading::MarkNPCStores(bool bAll) = 0x01039B10 (thiscall void(void*, uint8_t), ret 4;
//   called by cBadgeManager rank-up at 0x00FE5D9F with bAll=1 to mark all cached NPC stores dirty).
// - cBadgeManager::ShowBadgeCard(uint32_t badge) = 0x00FE3CB0 (thiscall void(void*, uint32_t), ret 4 at 0x00FE3CF7;
//   removes old card from cUIMissionCardPanel and adds new card; decomp 0x00FE3CC0 is mid-function in EP1).
// - cSPSimulatorPlayerUFO::CalcMaxTravelDistance() = 0x00FFC580 (thiscall void(void*), plain ret;
//   called by GiveBadge at 0x00FE5CBA).
// - cGameDataUFO::SetToolPaletteBit(int idx, bool on) = 0x00C38B20 (thiscall void(void*, int, uint8_t), ret 8;
//   called by cSPUISpace 0x0106B2E8/0x0106B2FF with idx=4,6 and on=1 to refresh Space palettes 4 & 6).
constexpr uintptr_t kEP1_SpaceTrading_MarkNPCStores = 0x01039B10u;
constexpr uintptr_t kEP1_BadgeManager_ShowBadgeCard = 0x00FE3CB0u;
constexpr uintptr_t kEP1_PlayerUFO_CalcMaxTravelDistance = 0x00FFC580u;
constexpr uintptr_t kEP1_GameDataUFO_SetToolPaletteBit = 0x00C38B20u;
static spacelogic::MirrorProtectorDedup g_protector_dedup;
using AddProgress_t = void(SK_THISCALL*)(void*, int, int);
static AddProgress_t o_Progress;
static bool g_applying_progress = false;
CALL_GUARD("space_badges.applying_progress", g_applying_progress);
static bool g_coop_badges_fix = true;
COOP_FIX("space.coop_badges", "BUG-1672", g_coop_badges_fix,
         "space: share co-op badge progress across partners in Space Together");
[[maybe_unused]] static uint32_t g_prog_tx, g_prog_rx;

static bool g_fix = true;
COOP_FIX("space.keep_badges", "BUG-0786", g_fix, "space: a guest's own badges and captain rank come back when it rejoins or reloads (the host keeps them)");

template <typename T>
static T& F(void* p, uintptr_t off) { return *(T*)((uint8_t*)p + off); }

constexpr uintptr_t kBadgeMap = 0x2C, kStageMap = 0x48, kEventMap = 0x64, kCard = 0xA4;
namespace bw = wire::space_badges; // the payloads (C6)
using bw::kMaxEntries;
using Badges = bw::Badges;

static void* manager()
{
    if (!spaceext::in_space())
        return nullptr;
    void* sg = a_SpaceGame ? *(void**)a_SpaceGame : nullptr;
    void* m = sg ? F<void*>(sg, 0x70) : nullptr;
    return m && !IsBadReadPtr(m, 0xC0) ? m : nullptr;
}

// an eastl::map<uint32, int>: +4 the anchor (its +4 left = begin), +0x14 size; a node: +0x10 key, +0x14 value
static bool read_map(void* mgr, uintptr_t off, std::vector<std::pair<uint32_t, int32_t>>& out)
{
    uint8_t* map = (uint8_t*)mgr + off;
    void* anchor = map + 4;
    uint32_t n = F<uint32_t>(map, 0x14);
    if (n > kMaxEntries)
        return false;
    out.clear();
    void* node = F<void*>(map, 8);
    for (uint32_t i = 0; node && node != anchor && i <= n; i++) {
        if (IsBadReadPtr(node, 0x18))
            return false;
        out.push_back({F<uint32_t>(node, 0x10), F<int32_t>(node, 0x14)});
        node = cdecl_call<void*>(a_Next, node);
    }
    return out.size() == n;
}

static bool read_badges(Badges& b)
{
    void* m = manager();
    if (!m || !read_map(m, kBadgeMap, b.badge) || !read_map(m, kStageMap, b.stage) || !read_map(m, kEventMap, b.event))
        return false;
    b.card = F<uint32_t>(m, kCard);
    return true;
}

// the map made again as the game's own Read does (0xFE40C6..0xFE40E9): its nodes freed, the anchor reset, then the
// map's operator[] per key
static void write_map(void* mgr, uintptr_t off, uintptr_t at, const std::vector<std::pair<uint32_t, int32_t>>& v)
{
    uint8_t* map = (uint8_t*)mgr + off;
    thiscall<void>(a_FreeNodes, map, F<void*>(map, 0xC));
    F<void*>(map, 4) = map + 4;
    F<void*>(map, 8) = map + 4;
    F<void*>(map, 0xC) = nullptr;
    F<uint8_t>(map, 0x10) = 0;
    F<uint32_t>(map, 0x14) = 0;
    // two passes: operator[] of a key it inserts gives back the value of the node before it (seen in the lab: every
    // badge got its successor's state); for a key that is there it gives that node's value (0xBAE0A1)
    for (auto& [k, val] : v) {
        uint32_t key = k;
        thiscall<int32_t*>(at, map, &key);
    }
    for (auto& [k, val] : v) {
        uint32_t key = k;
        if (int32_t* p = thiscall<int32_t*>(at, map, &key))
            *p = val;
    }
}

// Lookup badge_id in cBadgeManager's property list map (+0x10) and check bool prop 0x05D25642 (max posse +1).
// Verified against EP1 0x00FE59D0..0x00FE5BF0: anchor at mgr+0x14, root at mgr+0x1C, node +0 right, +4 left,
// +0x10 key, +0x14 cPropertyList*.
static bool badge_grants_posse_slot(void* mgr, uint32_t badge_id)
{
    if (!mgr || !skg::readable(mgr, 0x28))
        return false;
    void* anchor = (uint8_t*)mgr + 0x14;
    void* cur = F<void*>(mgr, 0x1C);
    void* best = anchor;
    for (int depth = 0; depth < 64 && cur && cur != anchor; depth++) {
        if (!skg::readable(cur, 0x18))
            return false;
        uint32_t k = F<uint32_t>(cur, 0x10);
        if (k < badge_id) {
            cur = F<void*>(cur, 0x00);
        } else {
            best = cur;
            cur = F<void*>(cur, 0x04);
        }
    }
    if (!best || best == anchor || !skg::readable(best, 0x18) || F<uint32_t>(best, 0x10) != badge_id)
        return false;
    void* plist = F<void*>(best, 0x14);
    if (!plist || !skg::readable(plist, 4))
        return false;
    void* vt = *(void**)plist;
    if (!vt || !skg::readable(vt, 0x28))
        return false;
    void* prop = nullptr;
    if (!skg::vcall<bool>(plist, 0x24 / 4, 0x05D25642u, &prop) || !prop || !skg::readable(prop, 0x14))
        return false;
    if (F<uint16_t>(prop, 0x12) != 1u)
        return false;
    uint8_t* bp = (F<uint8_t>(prop, 0x10) & 0x30u) ? F<uint8_t*>(prop, 0x00) : (uint8_t*)prop;
    return bp && skg::readable(bp, 1) && *bp != 0;
}

static void recompute_max_posse_from_badges(void* mgr, const Badges& b)
{
    void* nm = game::noun_manager();
    void* pl = (nm && skg::readable(nm, 0x78)) ? F<void*>(nm, 0x74) : nullptr;
    if (!pl || !skg::readable(pl, 0x1254))
        return;
    int32_t earned_posse = 0;
    for (const auto& [badge_id, state] : b.badge) {
        // In mStatus (+0x2C), 1 = current earned tier and 0 = superseded previously-earned tier.
        if ((state == 0 || state == 1) && badge_grants_posse_slot(mgr, badge_id))
            earned_posse++;
    }
    int32_t temp_posse = F<int32_t>(pl, 0x1250);
    F<int32_t>(pl, 0x124C) = spacelogic::compute_max_posse_size(earned_posse, temp_posse);
}

static bool write_badges(const Badges& b)
{
    void* m = manager();
    if (!m)
        return false;
    write_map(m, kBadgeMap, a_MapBadge, b.badge);
    write_map(m, kStageMap, a_MapStage, b.stage);
    write_map(m, kEventMap, a_MapEvent, b.event);
    // Pass 2 (#303 #6): Call ShowBadgeCard (EP1 0x00FE3CB0) instead of raw-writing +0xA4 so the old
    // card is cleanly removed from cUIMissionCardPanel and the restored card is added.
    if (a_ShowBadgeCard)
        thiscall<void>(a_ShowBadgeCard, m, b.card);
    else
        F<uint32_t>(m, kCard) = b.card;
    // Pass 2 (#278 #21): Recompute cPlayer::mMaxPosseSize (+0x124C) from earned 0x5d25642 badges + mTempPosseCount.
    recompute_max_posse_from_badges(m, b);
    // Refresh CalcMaxTravelDistance() and Space tool palettes 4 & 6 (matching EP1 0x00FE5CBA & 0x0106B2E8/0x0106B2FF).
    if (a_PlayerUFOGet) {
        if (void* um = cdecl_call<void*>(a_PlayerUFOGet); um && skg::readable(um, 0x44)) {
            if (a_CalcMaxTravelDistance)
                thiscall<void>(a_CalcMaxTravelDistance, um);
            void* ufo = F<void*>(um, 0x40);
            if (ufo && a_SetToolPaletteBit && skg::readable(ufo, 0x7E0)) {
                thiscall<void>(a_SetToolPaletteBit, ufo, 4, (uint8_t)1);
                thiscall<void>(a_SetToolPaletteBit, ufo, 6, (uint8_t)1);
            }
        }
    }
    F<uint8_t>(m, 0xA0) = 1;
    {
        callguard::Hold guard(g_applying_progress);
        if (o_Progress)
            o_Progress(m, 0xC, 0);
        else
            thiscall<void>(a_Progress, m, 0xC, 0); // badge progress changed: the game's own refresh (message 0x38CF2FB)
    }
    // P2-06: Mark all cached NPC stores dirty so rank-gated stock refreshes after Guest rank restoration.
    if (a_Trading && a_MarkNPCStores) {
        if (void* tr = cdecl_call<void*>(a_Trading); tr && skg::readable(tr, 0x50))
            thiscall<void>(a_MarkNPCStores, tr, (uint8_t)1);
    }
    return true;
}

// Pass 3 (SGA-13): Unified Space Rivals gate across space_badges, space_planets, and space_trade.
static bool is_rivals_mode()
{
    return spaceext::rivals() || spacerivals::active() || spacerivals::stage_rivals_wanted();
}

static void SK_THISCALL h_AddProgress(void* mgr, int event_id, int delta)
{
    if (spaceext::in_space() && modsdk_hooks::has_hooks(SC_HOOK_SPACE_BADGE)) {
        ScEvSpaceBadge ev{};
        ev.struct_size = static_cast<uint32_t>(sizeof(ev));
        ev.peer_id = static_cast<uint32_t>(spaceext::my_id());
        ev.badge_id = static_cast<uint32_t>(event_id);
        ev.badge_level = delta > 0 ? static_cast<uint32_t>(delta) : 0u;
        ev.archetype_id = 0u;
        ev.is_joker_lock = (event_id == 0x1D) ? 1u : 0u;
        ev.is_host = spaceext::is_host() ? 1u : 0u;
        const ScHookResult rc = modsdk_hooks::dispatch(SC_HOOK_SPACE_BADGE, &ev);
        if (rc == SC_HOOK_BLOCK || (event_id == 0x1D && rc == SC_HOOK_MODIFIED && ev.is_joker_lock == 0u))
            return;
    }
    bool coop_share = !g_applying_progress && !spaceext::applying_remote_action() && g_coop_badges_fix &&
                      spaceext::in_space() && spaceext::connected() && !is_rivals_mode() &&
                      !own_world::space_other() && delta > 0 && mgr == manager();
    bool suppress_local = false;
    bool suppress_broadcast = false;
    if (coop_share && event_id == 0x12) {
        // Pass 2 (#302 #12): Prevent Protector (0x12) 2x double-counting on mirror-colony raid defense.
        double now = H ? H->time_seconds() : 0.0;
        g_protector_dedup.on_local(now, spaceallies::on_mirror_planet(), delta, suppress_local, suppress_broadcast);
    }
    if (!suppress_local)
        o_Progress(mgr, event_id, delta);
    if (!coop_share || suppress_broadcast || !spacelogic::is_syncable_badge_event((uint32_t)event_id))
        return;
    int clamped = std::min(delta, 25);
    net::Writer w;
    w.u32((uint32_t)event_id);
    w.u32((uint32_t)clamped);
    spaceext::send(K_BADGE_PROGRESS, w);
    g_prog_tx++;
}

static int rank()
{
    void* m = manager();
    return m ? thiscall<int>(a_Rank, m) : -1;
}

// ---- host: the badges kept per player (spaceext::kept_key: its rejoin token, BUG-1107), space_kept.h (C5) ----
static uint32_t g_tables, g_sent_back, g_done;
static spacekept::KeptStore<Badges> g_store;
struct BadgeRate {
    double window_start = 0.0;
    int sum = 0;
};
static std::map<std::pair<uint8_t, uint32_t>, BadgeRate> g_badge_rate;
constexpr int kMaxBadgeProgressDelta = 25;
constexpr double kBadgeRateWindowSecs = 10.0;
constexpr int kBadgeRateMaxPerWindow = 25;

// BUG-1833: a leave and a new join can reuse the same id before tick() sees it missing.
// Cancel retries to that slot immediately, keeping the original player's saved state.
PLAYER_STATE(
    "space_badges_kept",
    [](uint8_t id) {
        g_store.leave(id);
        std::erase_if(g_badge_rate, [id](const auto& kv) { return kv.first.first == id; });
    },
    [](uint8_t id) -> size_t {
        size_t rc = 0;
        for (const auto& [k, _] : g_badge_rate)
            if (k.first == id)
                rc++;
        return g_store.bound(id) + rc;
    });

// E1 (BUG-1149): the kept badges also go into the per-player store on the host's disk (store.h, written with every
// save of the game) and are read from it when the Space world opens: a guest's badges and rank come back the next
// evening, not only after a rejoin. `coop.fix store.space_badges off`: memory only (a host restart loses them, 0.7.14).
static bool g_disk_fix = true;
COOP_FIX("store.space_badges", "BUG-1149", g_disk_fix,
         "space: a guest's own badges and rank are kept on the host's disk next to its save and come back in the next session");
static kept_disk::Backend<Badges> g_disk{"space.badges", 1,
                                         [](const Badges& b) {
                                             net::Writer w;
                                             bw::put_badges(w, b);
                                             return w.data;
                                         },
                                         [](const std::vector<uint8_t>& d, Badges& b) {
                                             net::Reader r(d.data(), d.size());
                                             return bw::get_badges(r, b) && r.left() == 0;
                                         }};
static void send_kept(spacekept::Entry<Badges>& k);
static bool g_store_reg = store::add({"space.badges",
                                      [](pstore::Store& s, int64_t now) {
                                          if (g_disk_fix && g_fix)
                                              g_disk.save(g_store, s, now, false);
                                      },
                                      [](const std::string& from, const std::string& to) {
                                          if (!g_store.rekey(from, to))
                                              return;
                                          for (auto& [k, e] : g_store.entries())
                                              if (k == to && e.id != spacekept::kNoId)
                                                  send_kept(e);
                                      },
                                      [] { // NET-3 (BUG-1499): the save opened the store itself
                                          if (g_fix && g_disk_fix && spaceext::connected() && spaceext::is_host())
                                              g_disk.sync(g_store, g_store.world(spaceext::world_epoch()),
                                                          spaceext::in_space());
                                      }});
// ---- guest: the Space world of its join, the fresh and restored worlds (C5: space_kept.h) ----
static spacekept::RestoreWindow g_win;
static uint32_t g_sent, g_restored, g_own_held;
static Badges g_last;
static bool g_have_last;
static double g_next, g_epoch_t;
static uint32_t g_epoch_seen;
constexpr double kSettle = 3.0; // s of a new Space world before its badges count (the load's own writes are done)

static bool partner_here(uint8_t id)
{
    if (!spaceext::connected())
        return false;
    for (auto& p : spaceext::ctx().sess->players())
        if (p.id == id)
            return true;
    return false;
}

static bool own_save() { return own_world::space_other(); } // BUG-0816: a Space save of the guest's own

// the host's side: space_kept.h (C5)
static void send_kept(spacekept::Entry<Badges>& k)
{
    bw::Kept m;
    m.to = k.id;
    m.serial = g_store.begin(k, H->time_seconds());
    m.have = true;
    m.b = k.value;
    net::Writer w;
    m.write(w);
    spaceext::send(K_BADGES_KEPT, w);
    g_sent_back++;
    H->log(M, SK_INFO, "badges: the own badges of %s (%u badges, %u counters) sent back to it (BUG-0786)",
           spaceext::name_of(k.id).c_str(), (unsigned)k.value.badge.size(), (unsigned)k.value.event.size());
}

// the badges of a world now mine: written, the record follows them
static bool apply(const Badges& b, uint32_t e, const char* from)
{
    int r0 = rank();
    if (!write_badges(b))
        return false;
    g_win.applied = e;
    g_restored++;
    g_have_last = false; // the badges now go to the host at once
    g_next = 0;
    H->log(M, SK_INFO, "badges: own badges back from %s: %u badges (%u earned), rank %d -> %d (BUG-0786)", from,
           (unsigned)b.badge.size(), (unsigned)std::count_if(b.badge.begin(), b.badge.end(), [](auto& x) { return x.second == 1; }),
           r0, rank());
    spaceext::notice(spaceext::tr("Your badges and rank are back."));
    return true;
}

static void maybe_schedule_badge_progress();

static bool badge_restore_pending()
{
    if (!g_fix || !spaceext::connected() || spaceext::is_host() || !spaceext::in_space() || own_save())
        return false;
    uint32_t e = spaceext::world_epoch();
    if (!g_win.open(e))
        return false;
    return g_win.pending(e, H ? H->time_seconds() : 0.0, 20.0);
}

static void tick(double now)
{
    if (!spaceext::connected())
        return;
    maybe_schedule_badge_progress();
    if (!g_fix)
        return; // the personal badge store can be off independently of Together credit
    if (spaceext::is_host()) {
        bool emptied = g_store.world(spaceext::world_epoch()); // another Space world: the badges kept were of the old one
        if (g_disk_fix)
            g_disk.sync(g_store, emptied, spaceext::in_space()); // E1: what the host's disk keeps for this world
        g_store.tick(now, partner_here, [](spacekept::Entry<Badges>& k) { send_kept(k); });
        return;
    }
    g_win.joined(spaceext::in_space(), spaceext::world_epoch());
    if (own_save()) {
        g_own_held++;
        return;
    }
    if (spaceext::in_space() && !modes::current_world())
        return; // which save this is is not known yet
    uint32_t e = spaceext::world_epoch();
    if (!spaceext::in_space() || !e || e == g_win.join || now < g_next)
        return;
    g_next = now + 1.0;
    if (e != g_epoch_seen)
        g_epoch_seen = e, g_epoch_t = now;
    if (now - g_epoch_t < kSettle)
        return; // the first table of a world after its load has settled: what comes back is not overwritten by it
    Badges b;
    if (!read_badges(b))
        return;
    bool fresh = g_win.is_fresh(e);
    if (!fresh && g_have_last && b == g_last)
        return;
    g_last = b;
    g_have_last = true;
    g_win.sent(e, fresh, now);
    bw::Table m;
    m.to = 0;
    m.serial = ++g_sent;
    m.fresh = fresh;
    m.b = std::move(b);
    net::Writer w;
    m.write(w);
    spaceext::send(K_BADGES, w);
}

// K_BADGES / K_BADGES_DONE on the host
static void host_message(uint8_t kind, uint8_t origin, net::Reader& r)
{
    std::string key = spaceext::kept_key(origin);
    if (key.empty() || key == "?")
        return;
    if (kind == K_BADGES_DONE) {
        bw::Done d;
        if (d.read(r) && d.to == 0 && g_store.done(origin, d.serial, true))
            g_done++;
        return;
    }
    bw::Table m;
    if (!m.read(r) || m.to != 0)
        return;
    auto& k = g_store.bind(key, origin, spaceext::name_of(origin), true);
    if (m.fresh && k.have && g_fix) { // the host's copy: the player's own go back
        send_kept(k);
        return;
    }
    if (m.fresh) { // nothing kept (a first join): the save's badges stay
        bw::Kept none;
        none.to = origin;
        none.serial = 0;
        none.have = false;
        net::Writer w;
        none.write(w);
        spaceext::send(K_BADGES_KEPT, w);
    }
    if (!g_store.keep(k, std::move(m.b)))
        return; // the old copy, sent before it got its own back
    g_tables++;
    const Badges& b = k.value;
    H->log(M, SK_INFO, "badges: %s's table kept: %u badges (%u earned), %u counters%s", k.name.c_str(), (unsigned)b.badge.size(),
           (unsigned)std::count_if(b.badge.begin(), b.badge.end(), [](auto& x) { return x.second == 1; }), (unsigned)b.event.size(),
           m.fresh ? " (fresh)" : "");
}

struct PendingBadgeProg {
    int event_id = 0;
    int delta = 0;
};
static spacelogic::EpochQueue<PendingBadgeProg> g_pending_badge_prog;
static bool g_badge_prog_queued = false;
constexpr size_t kPendingBadgeProgMax = 64;

static void flush_badge_progress(void*)
{
    g_badge_prog_queued = false;
    // BUG-1908: the editor can open between scheduling and running this callback.
    if (!spaceext::in_space() || badge_restore_pending() || spaceext::hold_grants())
        return;
    void* m = manager();
    if (!m)
        return;
    auto todo = g_pending_badge_prog.take_if_epoch(spaceext::world_epoch());
    if (!g_coop_badges_fix || is_rivals_mode() || own_world::space_other() || !o_Progress)
        return;
    double now = H ? H->time_seconds() : 0.0;
    for (const auto& item : todo) {
        int apply_delta = item.delta;
        if (item.event_id == 0x12)
            apply_delta = g_protector_dedup.on_remote(now, spaceallies::on_mirror_planet(), apply_delta);
        if (apply_delta <= 0)
            continue;
        g_prog_rx++;
        callguard::Hold guard(g_applying_progress);
        o_Progress(m, item.event_id, apply_delta);
    }
}

static void maybe_schedule_badge_progress()
{
    if (g_pending_badge_prog.empty())
        return;
    // An editor retains the Space world, a menu or another save does not.
    if (!spaceext::space_open() || g_pending_badge_prog.epoch != spaceext::world_epoch() ||
        !g_coop_badges_fix || is_rivals_mode() || own_world::space_other()) {
        g_pending_badge_prog.clear();
        return;
    }
    if (spaceext::in_space() && !g_badge_prog_queued && !badge_restore_pending() && !spaceext::hold_grants() && H) {
        g_badge_prog_queued = true;
        H->run_outside_frame(flush_badge_progress, nullptr);
    }
}

struct PendingBadgesKept {
    bool valid = false;
    uint32_t epoch = 0;
    uint32_t serial = 0;
    Badges b;
};
static PendingBadgesKept g_pending_kept;
static bool g_kept_apply_queued = false;

static void flush_badges_kept(void*)
{
    g_kept_apply_queued = false;
    if (!g_pending_kept.valid)
        return;
    PendingBadgesKept p = std::move(g_pending_kept);
    g_pending_kept = {};
    if (!spaceext::connected() || spaceext::is_host())
        return;
    uint32_t e = spaceext::world_epoch();
    if (!e || e != p.epoch)
        return;
    if (own_save())
        g_own_held++;
    else if (g_fix && spaceext::in_space() && g_win.may_apply(e)) {
        if (!apply(p.b, e, "the host"))
            return; // no manager now: the host sends it again
    } else if (e != g_win.applied && g_fix)
        return; // not in this world yet: the host sends it again
    bw::Done d;
    d.to = 0;
    d.serial = p.serial;
    net::Writer w;
    d.write(w);
    spaceext::send(K_BADGES_DONE, w);
    maybe_schedule_badge_progress();
}

// decode -> check -> apply (wire/space_badges.h)
static void on_message(uint8_t kind, uint8_t origin, net::Reader& r)
{
    if (kind == K_BADGE_PROGRESS) {
        int event_id = (int)r.u32(), delta = (int)r.u32();
        if (!r.ok() || !g_coop_badges_fix || !spaceext::space_open() || is_rivals_mode() ||
            own_world::space_other() || (spaceext::is_host() && origin != 0 && own_world::peer_elsewhere(origin)) ||
            delta <= 0 || delta > kMaxBadgeProgressDelta || !spacelogic::is_syncable_badge_event((uint32_t)event_id) ||
            !o_Progress)
            return;
        double now = H ? H->time_seconds() : 0.0;
        std::pair<uint8_t, uint32_t> rk{origin, (uint32_t)event_id};
        auto rit = g_badge_rate.find(rk);
        if (rit == g_badge_rate.end() && g_badge_rate.size() >= 256)
            return;
        BadgeRate& br = g_badge_rate[rk];
        if (now - br.window_start >= kBadgeRateWindowSecs || br.window_start <= 0.0) {
            br.window_start = now;
            br.sum = 0;
        }
        if (br.sum + delta > kBadgeRateMaxPerWindow)
            return;
        br.sum += delta;
        g_pending_badge_prog.push(spaceext::world_epoch(), {event_id, delta}, kPendingBadgeProgMax);
        maybe_schedule_badge_progress();
        return;
    }
    net::Reader peek = r;
    bw::Head h;
    if (!h.read(peek))
        return;
    if (kind == K_BADGES || kind == K_BADGES_DONE) {
        if (!spaceext::is_host() || h.to != 0)
            return;
        return host_message(kind, origin, r);
    }
    if (kind != K_BADGES_KEPT || spaceext::is_host() || h.to != spaceext::my_id())
        return;
    bw::Kept m;
    if (!m.read(r))
        return;
    if (!m.have) { // nothing kept for me: the badges of this world are mine
        uint32_t e = spaceext::world_epoch();
        if (e && e == g_win.fresh)
            g_win.none = e;
        maybe_schedule_badge_progress();
        return;
    }
    // BUG-1735: defer write_badges / o_Progress out of Present onto the main loop with world_epoch check.
    g_win.received(spaceext::world_epoch(), H->time_seconds());
    g_pending_kept.valid = true;
    g_pending_kept.epoch = spaceext::world_epoch();
    g_pending_kept.serial = m.serial;
    g_pending_kept.b = std::move(m.b);
    if (!g_kept_apply_queued && H) {
        g_kept_apply_queued = true;
        H->run_outside_frame(flush_badges_kept, nullptr);
    }
}

// lifecycle-exempt: a Space feature (space_ext.h), run by spaceext::session_end_all from the spacecoop.session hook
static void on_session_end()
{
    g_win.session_end();
    g_store.session_end();
    g_have_last = false;
    g_next = 0;
    g_pending_badge_prog.clear();
    g_badge_prog_queued = false;
    g_pending_kept = {};
    g_kept_apply_queued = false;
    g_badge_rate.clear();
    g_protector_dedup.clear();
}

LIFECYCLE_HOOK("space_badges.world", lifecycle::kWorldChange, -35,
               [](const lifecycle::Ctx&) { g_protector_dedup.clear(); }, true);

static std::string status()
{
    char b[300];
    snprintf(b, sizeof b,
             "badges: fix=%d rank=%d kept=%u tables=%u sent_back=%u done=%u | guest sent=%u restored=%u own_save=%u",
             (int)g_fix, rank(), (unsigned)g_store.size(), g_tables, g_sent_back, g_done, g_sent, g_restored, g_own_held);
    return std::string(b) + " | disk fix=" + std::to_string((int)g_disk_fix) + " " + g_disk.status();
}

static std::string debug(const std::vector<std::string>& a)
{
    // coop.space badges [give <id> | event <k> <n> | kept]: this game's badge manager
    void* m = manager();
    if (!m)
        return "badges: no badge manager (not in Space)";
    if (a.size() >= 2 && a[0] == "give") {
        uint32_t id = (uint32_t)strtoul(a[1].c_str(), nullptr, 16);
        uintptr_t give = H->sym("SporeCoop::BadgeManager_GiveBadge");
        if (!give)
            return "badges: no GiveBadge symbol";
        thiscall<void>(give, m, id);
        return "badges: gave " + a[1] + ", rank now " + std::to_string(rank());
    }
    if (a.size() >= 3 && a[0] == "event") {
        thiscall<void>(a_Progress, m, (int)strtol(a[1].c_str(), nullptr, 0), (int)strtol(a[2].c_str(), nullptr, 0));
        return "badges: event " + a[1] + " += " + a[2];
    }
    std::string s = status() + "\n";
    char b[96];
    if (a.size() >= 1 && a[0] == "kept") {
        for (auto& [n, k] : g_store.entries()) {
            snprintf(b, sizeof b, "kept %s: %u badges, id %u, restoring %d\n", k.name.c_str(), (unsigned)k.value.badge.size(), k.id,
                     (int)k.restoring);
            s += b;
        }
        return s;
    }
    Badges t;
    if (!read_badges(t))
        return s + "unreadable";
    snprintf(b, sizeof b, "rank=%d card=%08X\n", rank(), t.card);
    s += b;
    for (auto& [k, v] : t.badge) {
        snprintf(b, sizeof b, "badge %08X %d\n", k, v);
        s += b;
    }
    for (auto& [k, v] : t.stage) {
        snprintf(b, sizeof b, "stage %08X %d\n", k, v);
        s += b;
    }
    for (auto& [k, v] : t.event) {
        snprintf(b, sizeof b, "event %d %d\n", (int)k, v);
        s += b;
    }
    return s;
}

static bool init(const SkHost* h, SkMod* m)
{
    H = h;
    M = m;
    a_SpaceGame = H->sym("Simulator::cSimulatorSpaceGame::ptr");
    a_MapBadge = H->sym("SporeCoop::MapU32Int_BadgeMap_At");
    a_MapStage = H->sym("SporeCoop::MapU32Int_StageMap_At");
    a_MapEvent = H->sym("SporeCoop::MapU32Int_EventCounts_At");
    a_FreeNodes = H->sym("SporeCoop::RbTree_FreeNodes");
    a_Next = H->sym("SporeCoop::RbTree_Next");
    a_Progress = H->sym("Simulator::cBadgeManager::AddToBadgeProgress");
    a_Rank = H->sym("SporeCoop::BadgeManager_GetRank");
    a_Trading = H->sym("Simulator::cSpaceTrading::Get");
    a_MarkNPCStores = H->rebase(kEP1_SpaceTrading_MarkNPCStores);
    a_ShowBadgeCard = H->rebase(kEP1_BadgeManager_ShowBadgeCard);
    a_PlayerUFOGet = H->sym("Simulator::cSimulatorPlayerUFO::Get");
    a_CalcMaxTravelDistance = H->rebase(kEP1_PlayerUFO_CalcMaxTravelDistance);
    a_SetToolPaletteBit = H->rebase(kEP1_GameDataUFO_SetToolPaletteBit);
    if (a_Progress)
        H->hook_create(M, (void*)a_Progress, (void*)h_AddProgress, (void**)&o_Progress);
    return a_SpaceGame && a_MapBadge && a_MapStage && a_MapEvent && a_FreeNodes && a_Next && a_Progress && a_Rank;
}

static bool reg = spaceext::add({.name = "badges",
                                 .kind_lo = 85,
                                 .kind_hi = 89,
                                 .init = init,
                                 .tick = tick,
                                 .on_message = on_message,
                                 .on_session_end = on_session_end,
                                 .status = status,
                                 .debug = debug});

} // namespace spacebadges

bool spaceext::badge_restore_pending()
{
    return spacebadges::g_win.join_seen && spacebadges::badge_restore_pending();
}
