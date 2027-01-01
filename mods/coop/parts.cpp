#include "parts.h"
#include "creature_rivals.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <set>
#include <vector>

#include "cellsync.h"
#include "fixes.h"
#include "game.h"
#include "i18n.h"
#include "lifecycle.h"
#include "modes.h"
#include "net/protocol.h"
#include "own_progress.h"
#include "sporekit_game.hpp"
#include "modsdk_hooks.h"

namespace coop_core {
bool is_host_away();
uint32_t current_stage_world();
} // namespace coop_core

namespace parts {

using namespace skg;

static const SkHost* H;
static SkMod* M;
static Ctx C;

// ---------------------------------------------------------------- BUG-0401
// A part a player finds (a skeleton's reward, a creature's drop, an evolution reward) is unlocked in
// that player's own game only: the creature stage's event handler 0xD47FC0 picks it (0xD47E50) and
// cCollectableItems 0x5976D0 -> 0x597410 sets the item's state (no UnlockPart call); loads and the
// cell->creature start go through UnlockPart 0x596DA0 (docs/re/creations.md#creations-part-pickup).
// Nothing sent a part to the other games: a guest's own editor (BUG-0368: the guest's collected parts)
// never offered the parts the host found, and the parts a guest found were lost at its next world
// load (the host's save). Now the party shares one set: every game polls its collected parts (1 Hz),
// a guest sends the parts it has and the host's set lacks to the host, the host unlocks them in its
// game (UnlockPart, cost 0) and sends its whole set to every guest (at once on a change, else every
// 10 s), a guest that plays the host's world unlocks what it lacks. Nothing is ever locked.
// `coop.fix parts.shared off`: every game keeps its own parts (0.7.3.3).
static bool g_fix = true;
COOP_FIX("parts.shared", "BUG-0401", g_fix, "creature: the parts a player finds are unlocked for the whole party (host-held union)");
// BUG-0791 (player report ashh.vynn 2026-12-03): parts::census() called skg::readable() (VirtualQuery syscall)
// per bucket inside both cCollectableItems hash-map loops (~2300 syscalls per call, ~215 ms on native Windows),
// and guest_tick() ran census() twice back-to-back every 1 s (~430 ms hitch every second). On: validate each
// bucket array once, reuse a scoped region cache across nodes, and run a single census pass in guest_tick().
static bool g_census_fast_fix = true;
COOP_FIX("parts.census_fast", "BUG-0791", g_census_fast_fix, "creature: validate parts bucket arrays once, cache regions in census, and run a single census per guest poll");
// BUG-2037: resolve localized Creature part names from PropertyList (0x8F6FC401) for partner part-unlock notices,
// coalescing rapid multi-part bursts cleanly while keeping initial join bulk sync (kKindSet) completely silent.
static bool g_part_notify_fix = true;
COOP_FIX("parts.unlock_notify", "BUG-2037", g_part_notify_fix,
         "creature: show localized part name(s) in partner part-unlock notifications with rate-limiting");

// MSG_PARTS: u8 kind, u8 origin player, u32 world (the sender's save CRC), u16 n, n x {u32 lo, u32 hi}
constexpr uint8_t kKindSet = 0;  // host -> guests: (a chunk of) the host's whole set, silent
constexpr uint8_t kKindNews = 1; // host -> guests: parts newly unlocked, found by `origin`
constexpr uint8_t kKindFound = 2; // guest -> host: parts this guest has that the host's set lacks
constexpr int kChunk = 100;       // keys per message (8 bytes each: well under one packet)
constexpr int kMaxKeys = 4096;    // a received message with more is refused
constexpr size_t kMaxPending = 1024; // BUG-1762: cap host pending queue against wire OOM flood
constexpr size_t kMaxHostSet = 2048; // BUG-1762: cap guest host-set mirror
constexpr double kPoll = 1.0, kFullEvery = 10.0, kResend = 3.0;

static uintptr_t a_IsUnlocked, a_UnlockPart, a_StrategyGet, a_ExecuteAction;
static uintptr_t a_PropMgrGet, a_PropGetText, a_LocCtor, a_LocDtor, a_LocGetText; // BUG-2037
static double g_last_part_notify_at = -100.0;
static uint8_t g_last_part_notify_origin = 0xFF;

static uint32_t g_tx_sets, g_tx_news, g_tx_found, g_rx_sets, g_rx_news, g_rx_found, g_applied, g_refused, g_stale;

// host
static std::set<Key> g_announced;              // the set the guests were last sent
static uint32_t g_announced_world = 0;
static double g_last_poll = -100, g_last_full = -100;
static std::map<Key, uint8_t> g_pending;       // guests' finds not applied yet -> who found it
static std::map<Key, uint8_t> g_origin;        // the finder of a key unlocked from g_pending (for the news)

// guest
static std::set<Key> g_host_set;               // the host's set (of g_host_world)
static uint32_t g_host_world = 0;
static bool g_have_set = false;
static double g_last_found_tx = -100;
static std::map<Key, int> g_found_tries;       // how often a key was sent (a key the host refuses stops)
constexpr int kMaxTries = 5;

static bool is_host() { return C.sess && C.sess->role() == net::Role::Host && C.sess->connected(); }
static bool is_guest() { return C.sess && C.sess->role() == net::Role::Client && C.sess->connected(); }

// ---------------------------------------------------------------- BUG-0441
// The live Cell -> Creature start (0xE83910) adds 12 creature parts, the creature twins of Cell parts
// (table 0x1485FE8: {cell instance, creature instance} x 12, types 0x40616000 / 0x40626000), to the
// unlockable map (+0x1490, AddUnlockableItem) and unlocks the twins of the Cell parts the cell had
// (state 5). A loaded save rebuilds the map from the game's data without them (312 instead of 324),
// but its item states (+0x4D04) keep them, and IsUnlocked (the palette's check 0x5C6820) reads the state
// first: a guest that loaded the host's world after the evolution offers the same parts in its editor,
// yet the census counted the map only (host parts=55 of 324, guest 49 of 312), and parts.shared never
// unlocked a twin on a guest (its locked list came from the map). Now the census goes over the map and
// the item states together: every game counts what its palette offers.

// the state map (+0x4D04 buckets, +0x4D08 count; node {u32 lo, u32 hi, u8 state (bit 0 unlocked, 4 seen),
// ..., next at +0x10}): every item the game has a state for, also items that are not in the map +0x1490
static bool states(void* items, std::vector<std::pair<Key, uint8_t>>& out)
{
    if (!items || !readable((char*)items + 0x4D04, 8))
        return false;
    void** b = field<void**>(items, 0x4D04);
    uint32_t n = field<uint32_t>(items, 0x4D08);
    if (g_census_fast_fix) {
        if (!b || n == 0 || n >= 100000 || !readable(b, (size_t)n * sizeof(void*)))
            return true;
        for (uint32_t i = 0; i < n; i++)
            for (uint32_t* nd = (uint32_t*)b[i]; nd && out.size() < 100000; nd = (uint32_t*)nd[4]) {
                if (!readable(nd, 0x14))
                    break;
                out.push_back({{nd[0], nd[1]}, (uint8_t)nd[2]});
            }
        return true;
    }
    for (uint32_t i = 0; b && n < 100000 && i < n && readable(b + i, 4); i++)
        for (uint32_t* nd = (uint32_t*)b[i]; nd && out.size() < 100000; nd = (uint32_t*)nd[4]) {
            if (!readable(nd, 0x14))
                break;
            out.push_back({{nd[0], nd[1]}, (uint8_t)nd[2]});
        }
    return true;
}

bool census(int& unlocked, uint32_t& hash, int& unlockable, std::vector<Key>* locked, std::vector<Key>* unlocked_keys,
            void* items)
{
    skg::ReadRegionScope region_scope(g_census_fast_fix);
    unlocked = unlockable = 0;
    hash = 0;
    if (!items)
        items = C.items ? C.items() : nullptr;
    if (!items || !a_IsUnlocked || !readable((char*)items + 0x1490, 8))
        return false;
    std::set<Key> seen;
    auto count = [&](uint32_t lo, uint32_t hi) {
        unlockable++;
        if (thiscall<bool>(a_IsUnlocked, items, lo, hi)) {
            unlocked++;
            uint32_t h = (lo ^ (hi * 0x9E3779B1u)) * 0x85EBCA6Bu;
            hash += h ^ (h >> 13);
            if (unlocked_keys)
                unlocked_keys->push_back({lo, hi});
        } else if (locked)
            locked->push_back({lo, hi});
    };
    void** b = field<void**>(items, 0x1490);
    uint32_t n = field<uint32_t>(items, 0x1494);
    if (g_census_fast_fix) {
        if (b && n > 0 && n < 100000 && readable(b, (size_t)n * sizeof(void*))) {
            for (uint32_t i = 0; i < n; i++)
                for (uint32_t* nd = (uint32_t*)b[i]; nd && unlockable < 100000; nd = (uint32_t*)nd[10]) {
                    if (!readable(nd, 0x2C))
                        break;
                    seen.insert({nd[0], nd[1]});
                    count(nd[0], nd[1]);
                }
        }
    } else {
        for (uint32_t i = 0; b && n < 100000 && i < n && readable(b + i, 4); i++)
            for (uint32_t* nd = (uint32_t*)b[i]; nd && unlockable < 100000; nd = (uint32_t*)nd[10]) {
                if (!readable(nd, 0x2C))
                    break;
                seen.insert({nd[0], nd[1]});
                count(nd[0], nd[1]);
            }
    }
    // the items a live Cell -> Creature start added: in the states, not in the map (BUG-0441)
    std::vector<std::pair<Key, uint8_t>> st;
    if (states(items, st))
        for (auto& [k, v] : st)
            if (!seen.count(k) && unlockable < 100000)
                count(k.first, k.second);
    return true;
}

// the keys of `want` that are unlockable here and still locked get unlocked (cost 0); returns them
static std::vector<Key> unlock_missing(const std::set<Key>& want)
{
    std::vector<Key> locked, done;
    int n, all;
    uint32_t h;
    void* items = C.items ? C.items() : nullptr;
    if (!items || !a_UnlockPart || !census(n, h, all, &locked))
        return done;
    for (auto& k : locked) {
        if (!want.count(k))
            continue;
        if (modsdk_hooks::has_hooks(SC_HOOK_CREATURE_PART_UNLOCK)) {
            ScEvCreaturePartUnlock ev{};
            ev.struct_size = static_cast<uint32_t>(sizeof(ev));
            ev.peer_id = (C.sess && C.sess->connected()) ? static_cast<uint32_t>(C.sess->my_id()) : 0u;
            ev.part_lo = k.first;
            ev.part_hi = k.second;
            ev.source = 2u; // sync
            ev.is_host = is_host() ? 1u : 0u;
            if (modsdk_hooks::dispatch(SC_HOOK_CREATURE_PART_UNLOCK, &ev) == SC_HOOK_BLOCK)
                continue;
        }
        if (thiscall<bool>(a_UnlockPart, items, k.first, k.second, 0)) {
            done.push_back(k);
            g_applied++;
        }
    }
    return done;
}

static void write_keys(net::Writer& w, uint8_t kind, uint8_t origin, uint32_t world, const Key* k, size_t n)
{
    w.u8(kind);
    w.u8(origin);
    w.u32(world);
    w.u16((uint16_t)n);
    for (size_t i = 0; i < n; i++) {
        w.u32(k[i].first);
        w.u32(k[i].second);
    }
}

static void host_send(uint8_t kind, uint8_t origin, const std::vector<Key>& keys)
{
    size_t at = 0;
    do { // an empty set still goes out (the guests learn the host's world)
        net::Writer w;
        size_t n = std::min(keys.size() - at, (size_t)kChunk);
        write_keys(w, kind, origin, g_announced_world, keys.data() + at, n);
        C.sess->broadcast_reliable(net::MSG_PARTS, w);
        (kind == kKindSet ? g_tx_sets : g_tx_news)++;
        at += n;
    } while (at < keys.size());
}

static std::string count_text(size_t n)
{
    return i18n::parts_count_text(n, false);
}

// BUG-2037: look up a Creature part's localized display name via IPropManager::GetPropertyList(hi, lo) +
// Property::GetText(0x8F6FC401) + LocalizedString::GetText(). Returns empty string on any missing resource.
static std::string resolve_part_name(Key k)
{
    if (!g_part_notify_fix || !game::on_main() || !a_PropMgrGet || !a_PropGetText || !a_LocCtor || !a_LocDtor ||
        !a_LocGetText || k.first == 0)
        return {};
    void* pm = cdecl_call<void*>(a_PropMgrGet);
    if (!pm || !readable(pm, 4))
        return {};
    void* pl = nullptr;
    const uint32_t inst = k.first; // PackPartKey (0x593980): lo (eax) = instance, hi (edx) = group
    const uint32_t grp = k.second ? k.second : 0x40626000u;
    if (!vcall<bool>(pm, 0x2C / 4, inst, grp, &pl) || !pl || !readable(pl, 4))
        return {};
    alignas(4) uint8_t ls[0x20] = {};
    thiscall<void>(a_LocCtor, ls);
    std::string out;
    if (cdecl_call<bool>(a_PropGetText, pl, 0x8F6FC401u, ls)) {
        const wchar_t* wt = thiscall<const wchar_t*>(a_LocGetText, ls);
        if (wt && readable(wt, sizeof(wchar_t))) {
            int wlen = 0;
            while (wlen < 96 && readable(wt + wlen, sizeof(wchar_t)) && wt[wlen] != L'\0')
                wlen++;
            if (wlen > 0) {
                char buf[384];
                int n = WideCharToMultiByte(CP_UTF8, 0, wt, wlen, buf, (int)sizeof(buf) - 1, nullptr, nullptr);
                if (n > 0) {
                    buf[n] = '\0';
                    for (int i = 0; i < n; i++) {
                        unsigned char ch = (unsigned char)buf[i];
                        if (ch >= 0x20 && ch != 0x7F)
                            out.push_back((char)ch);
                    }
                    while (!out.empty() && out.front() == ' ')
                        out.erase(out.begin());
                    while (!out.empty() && out.back() == ' ')
                        out.pop_back();
                }
            }
        }
    }
    thiscall<void>(a_LocDtor, ls);
    vcall<uint32_t>(pl, 1); // Release PropertyList
    return out;
}

struct PendingPartNotify {
    uint32_t gen = 0;
    std::string finder;
    std::vector<Key> keys;
};
static std::deque<PendingPartNotify> g_part_notify_q;
static bool g_part_notify_queued = false;
static uint32_t g_part_notify_gen = 1;

static void flush_part_notifies_task(void*)
{
    g_part_notify_queued = false;
    while (!g_part_notify_q.empty()) {
        PendingPartNotify item = std::move(g_part_notify_q.front());
        g_part_notify_q.pop_front();
        if (item.gen != g_part_notify_gen || !C.feed || !C.sess || !C.sess->connected() || item.keys.empty())
            continue;
        std::vector<std::string> names;
        for (const auto& k : item.keys) {
            if (names.size() >= 3)
                break;
            std::string nm = resolve_part_name(k);
            if (!nm.empty() && std::find(names.begin(), names.end(), nm) == names.end())
                names.push_back(std::move(nm));
        }
        if (names.empty()) {
            C.feed(item.finder + i18n::tr(" found ") + count_text(item.keys.size()) +
                   i18n::parts_in_editor_suffix(item.keys.size()));
            continue;
        }
        std::string joined;
        for (size_t i = 0; i < names.size(); i++) {
            if (i > 0)
                joined += ", ";
            joined += names[i];
        }
        if (item.keys.size() == 1 && names.size() == 1) {
            C.feed(item.finder + i18n::tr(" unlocked part: ") + joined +
                   i18n::parts_in_editor_suffix(1));
        } else if (names.size() >= item.keys.size()) {
            C.feed(item.finder + i18n::tr(" unlocked parts: ") + joined +
                   i18n::parts_in_editor_suffix(item.keys.size()));
        } else {
            const size_t extra = item.keys.size() - names.size();
            C.feed(item.finder + i18n::tr(" unlocked parts: ") + joined + " (+" +
                   std::to_string(extra) + i18n::tr(" more)") +
                   i18n::parts_in_editor_suffix(item.keys.size()));
        }
    }
}

static void notify_partner_parts(uint8_t origin, const std::vector<Key>& keys)
{
    if (!C.feed || !C.sess || keys.empty())
        return;
    const std::string finder = C.sess->name_of(origin);
    if (!g_part_notify_fix) {
        C.feed(finder + i18n::tr(" found ") + count_text(keys.size()) + i18n::parts_in_editor_suffix(keys.size()));
        return;
    }
    const double now = H ? H->time_seconds() : 0.0;
    if (g_last_part_notify_origin == origin && (now - g_last_part_notify_at) < 0.75)
        return; // rate-limit rapid multi-chunk partner unlock bursts
    g_last_part_notify_at = now;
    g_last_part_notify_origin = origin;
    // Bulk unlock bursts (> 8 parts at once) stay concise with the count-only toast.
    if (keys.size() > 8) {
        C.feed(finder + i18n::tr(" found ") + count_text(keys.size()) + i18n::parts_in_editor_suffix(keys.size()));
        return;
    }
    // Defer IPropManager::GetPropertyList + LocalizedString lookups out of Present() onto run_outside_frame.
    if (g_part_notify_q.size() >= 16)
        g_part_notify_q.pop_front();
    g_part_notify_q.push_back({g_part_notify_gen, finder, keys});
    if (H) {
        if (!g_part_notify_queued) {
            g_part_notify_queued = true;
            H->run_outside_frame(flush_part_notifies_task, nullptr);
        }
    } else {
        flush_part_notifies_task(nullptr);
    }
}

static void host_tick(double now)
{
    uint32_t world = C.world ? C.world() : 0;
    if (!world)
        return;
    if (world != g_announced_world) { // another world: its own set, no news for the load's difference
        g_announced.clear();
        g_origin.clear();
        g_announced_world = world;
        g_last_full = -100;
    }
    if (!g_pending.empty() && C.items && C.items() && a_UnlockPart) { // the guests' finds
        std::set<Key> want;
        for (auto& [k, o] : g_pending)
            want.insert(k);
        for (auto& k : unlock_missing(want))
            g_origin[k] = g_pending[k];
        g_pending.clear();
    }
    std::vector<Key> mine;
    int n, all;
    uint32_t h;
    if (!census(n, h, all, nullptr, &mine))
        return;
    std::set<Key> now_set(mine.begin(), mine.end());
    bool first = g_announced.empty();
    std::map<uint8_t, std::vector<Key>> news; // by finder
    for (auto& k : now_set)
        if (!g_announced.count(k)) {
            auto o = g_origin.find(k);
            news[o == g_origin.end() ? 0 : o->second].push_back(k);
        }
    g_origin.clear();
    bool changed = now_set != g_announced;
    g_announced = std::move(now_set);
    if (!first)
        for (auto& [origin, keys] : news) {
            if (modsdk_hooks::has_hooks(SC_HOOK_CREATURE_PART_UNLOCK)) {
                for (const auto& k : keys) {
                    ScEvCreaturePartUnlock ev{};
                    ev.struct_size = static_cast<uint32_t>(sizeof(ev));
                    ev.peer_id = static_cast<uint32_t>(origin);
                    ev.part_lo = k.first;
                    ev.part_hi = k.second;
                    ev.source = (origin == 0u) ? 0u : 2u;
                    ev.is_host = 1u;
                    modsdk_hooks::dispatch(SC_HOOK_CREATURE_PART_UNLOCK, &ev);
                }
            }
            host_send(kKindNews, origin, keys);
            H->log(M, SK_INFO, "parts: %zu new part(s) found by player %u, %zu in the party's set", keys.size(), origin,
                   g_announced.size());
            if (origin != 0 && C.feed)
                notify_partner_parts(origin, keys); // BUG-2037
        }
    if (changed || now - g_last_full >= kFullEvery) {
        g_last_full = now;
        host_send(kKindSet, 0, std::vector<Key>(g_announced.begin(), g_announced.end()));
    }
}

static void guest_tick(double now)
{
    // CORE-11: skip syncing Host parts in non-Rivals Own Progress (matching apply_cell_carryover_task).
    if (!should_sync_guest_creature_parts(creature_rivals::block_shared_parts(), own_progress::active()))
        return;
    uint32_t world = C.world ? C.world() : 0;
    if (!g_have_set || !world || world != g_host_world || !C.guest_in_host_world || !C.guest_in_host_world())
        return;
    std::vector<Key> mine;
    if (g_census_fast_fix) {
        // BUG-0791: collect locked and unlocked parts in a single census pass (avoids two back-to-back walks).
        void* items = C.items ? C.items() : nullptr;
        if (!items || !a_UnlockPart)
            return;
        std::vector<Key> locked;
        int n, all;
        uint32_t h;
        if (!census(n, h, all, &locked, &mine, items))
            return;
        size_t unlocked_now = 0;
        for (auto& k : locked) {
            if (!g_host_set.count(k))
                continue;
            if (modsdk_hooks::has_hooks(SC_HOOK_CREATURE_PART_UNLOCK)) {
                ScEvCreaturePartUnlock ev{};
                ev.struct_size = static_cast<uint32_t>(sizeof(ev));
                ev.peer_id = C.sess ? static_cast<uint32_t>(C.sess->my_id()) : 0u;
                ev.part_lo = k.first;
                ev.part_hi = k.second;
                ev.source = 2u; // sync
                ev.is_host = 0u;
                if (modsdk_hooks::dispatch(SC_HOOK_CREATURE_PART_UNLOCK, &ev) == SC_HOOK_BLOCK)
                    continue;
            }
            if (thiscall<bool>(a_UnlockPart, items, k.first, k.second, 0)) {
                unlocked_now++;
                g_applied++;
            }
        }
        if (unlocked_now > 0)
            H->log(M, SK_INFO, "parts: %zu part(s) of the party's set unlocked here", unlocked_now);
    } else {
        auto done = unlock_missing(g_host_set); // what the host's world has (also after our own reload)
        if (!done.empty())
            H->log(M, SK_INFO, "parts: %zu part(s) of the party's set unlocked here", done.size());
        int n, all;
        uint32_t h;
        if (!census(n, h, all, nullptr, &mine))
            return;
    }
    std::vector<Key> extra; // found here, not in the host's set yet: sent until the host's set has them
    // BUG-1772 (EARLY-09): pause sending and retry increments while Host is away (e.g. in Creature Editor)
    if (coop_core::is_host_away() || now - g_last_found_tx < kResend)
        return;
    for (auto& k : mine)
        if (!g_host_set.count(k) && g_found_tries[k] < kMaxTries)
            extra.push_back(k);
    if (extra.empty())
        return;
    g_last_found_tx = now;
    for (auto& k : extra)
        g_found_tries[k]++;
    for (size_t at = 0; at < extra.size(); at += kChunk) {
        net::Writer w;
        write_keys(w, kKindFound, C.sess->my_id(), world, extra.data() + at, std::min(extra.size() - at, (size_t)kChunk));
        C.sess->send_reliable_to(0, net::MSG_PARTS, w);
        g_tx_found++;
    }
    H->log(M, SK_INFO, "parts: sent %zu part(s) found here to the host", extra.size());
}

// ---------------------------------------------------------------- BUG-0467
// The Cell stage keeps its collected parts apart from the creature parts: 13 ints at
// cCellSerializableData +0x34 (0 locked, 1 unlocked, 2 collected and not seen in the editor yet; the
// cell editor's palette is built from them by 0xE4FAA0, docs/re/cell.md#cell-parts-shared). A part
// token is collected by 0xE5D7B0(part) in the collecting player's game only (state 2, the
// mating-call button S+0x68 / S+0x69, the part callout, the palette rebuilt), so a part the guest
// picked up was never unlocked for the host (and the other way round). The party shares them like
// the creature parts: every game polls the 13 states (1 Hz in Cell), a guest sends the parts it has
// and the host lacks (MSG_PARTS kind 4), the host collects them through the game's own 0xE5D7B0 and
// sends its set (kind 3: at once on a change, else every 10 s), a guest that plays the host's world
// collects what it lacks the same way. Nothing is locked. Older SporeCoop ignores kinds 3 and 4.
// `coop.fix parts.shared_cell off`: every game keeps its own Cell parts (0.7.3.6).
static bool g_cell_fix = true;
COOP_FIX("parts.shared_cell", "BUG-0467", g_cell_fix, "cell: the Cell parts a player collects are unlocked for the whole party (host-held union)");
constexpr uint8_t kKindCellSet = 3;   // host -> guests: the host's collected Cell parts ({index, 0} keys)
constexpr uint8_t kKindCellFound = 4; // guest -> host: Cell parts this guest has that the host's set lacks
constexpr int kCellParts = 13;
static uintptr_t a_CellCollect;
static double g_cell_last_poll = -100, g_cell_last_full = -100, g_cell_last_tx = -100;
static uint32_t g_cell_announced = 0, g_cell_announced_world = 0; // host
static bool g_cell_announced_valid = false;
static uint32_t g_cell_pending = 0;      // host: guests' finds not collected yet
static uint8_t g_cell_pending_from[kCellParts];
static uint32_t g_cell_host = 0, g_cell_host_world = 0; // guest: the host's set
static bool g_cell_have = false;
static int g_cell_tries[kCellParts];
static uint32_t g_cell_queued = 0; // parts whose collect waits for the next time outside the frame
static uint8_t g_cell_queued_from[kCellParts];
// BUG-0998: a Cell part collect queued in the last frame of a session is not collected after it (the queue is reset
// with the session, the outside-frame collect checks the session). Off: kept (0.7.13).
static bool g_cell_queue_fix = true;
COOP_FIX("parts.cell_queue_reset", "BUG-0998", g_cell_queue_fix, "cell: a Cell part collect queued at the session end is dropped with the session");
SESSION_STATE("parts.cell_queue", &g_cell_queue_fix, [] { g_cell_queued = 0; }, []() -> size_t {
    size_t n = 0;
    for (uint32_t q = g_cell_queued; q; q &= q - 1)
        n++;
    return n;
});
// BUG-0998: parts.shared (the Creature parts, BUG-0401) off also cut the Cell parts (parts.shared_cell, BUG-0467):
// on_message returned before the Cell kinds. Cell kinds answer to their own switch only (BUG-0998).
static uint32_t g_cell_collected = 0, g_cell_tx_sets = 0, g_cell_tx_found = 0, g_cell_rx_sets = 0, g_cell_rx_found = 0;

static uint32_t cell_mask(const int* st)
{
    uint32_t m = 0;
    for (int i = 0; i < kCellParts; i++)
        if (st[i] != 0)
            m |= 1u << i;
    return m;
}

static int* cell_states()
{
    int* st = C.cell_parts ? C.cell_parts() : nullptr;
    return st && readable(st, kCellParts * 4) ? st : nullptr;
}

// outside the frame (the collect shows the part callout and rebuilds the palette's items)
static void cell_collect_now(void*)
{
    uint32_t q = g_cell_queued;
    g_cell_queued = 0;
    int* st = cell_states();
    if (!st || !a_CellCollect || game::mode_id() != modes::kCell)
        return;
    if (g_cell_queue_fix && !(C.sess && C.sess->connected()))
        return; // BUG-0998: the session that queued it is over
    int got = 0;
    uint8_t from = 0;
    for (int i = 0; i < kCellParts; i++)
        if ((q & (1u << i)) && st[i] == 0) {
            if (modsdk_hooks::has_hooks(SC_HOOK_CELL_PART_UNLOCK)) {
                ScEvCellPartUnlock ev{};
                ev.struct_size = static_cast<uint32_t>(sizeof(ev));
                ev.peer_id = static_cast<uint32_t>(g_cell_queued_from[i]);
                ev.part_key = {static_cast<uint32_t>(i), 0u, 0u};
                if (modsdk_hooks::dispatch(SC_HOOK_CELL_PART_UNLOCK, &ev) == SC_HOOK_BLOCK)
                    continue;
            }
            cdecl_call<void>(a_CellCollect, i); // the game's own "a part token was collected"
            g_cell_collected++;
            got++;
            from = g_cell_queued_from[i];
        }
    if (got) {
        H->log(M, SK_INFO, "parts: %d Cell part(s) of the party collected here (found by player %u)", got, from);
        if (C.feed && C.sess)
            C.feed((from && from != C.sess->my_id() ? C.sess->name_of(from) : std::string(i18n::tr("Your partner"))) +
                   i18n::tr(" found ") + i18n::parts_count_text((size_t)got, true) +
                   i18n::parts_in_editor_suffix((size_t)got));
    }
}

static void cell_queue(uint32_t mask, uint8_t from)
{
    mask &= ~g_cell_queued;
    if (!mask)
        return;
    for (int i = 0; i < kCellParts; i++)
        if (mask & (1u << i))
            g_cell_queued_from[i] = from;
    bool was = g_cell_queued != 0;
    g_cell_queued |= mask;
    if (!was)
        H->run_outside_frame(cell_collect_now, nullptr);
}

static void cell_send(uint8_t kind, uint32_t world, uint32_t mask, bool to_host)
{
    std::vector<Key> keys;
    for (int i = 0; i < kCellParts; i++)
        if (mask & (1u << i))
            keys.push_back({(uint32_t)i, 0});
    net::Writer w;
    write_keys(w, kind, C.sess->my_id(), world, keys.data(), keys.size());
    if (to_host)
        C.sess->send_reliable_to(0, net::MSG_PARTS, w);
    else
        C.sess->broadcast_reliable(net::MSG_PARTS, w);
}

// Audit #316 #8: preserve Guest's own Cell parts_mask & leftover Cell DNA across non-Rivals Cell->Creature
// transitions (Cell Rivals carryover is handled exclusively by cell_rivals.cpp::CellCarryoverLedger).
// Verified EP1 cCollectableItems::SetState4 / Lock (0x00596D70, thiscall(items, lo, hi) ret 8, prologue 56 8B F1 8D 44 24 08)
// and cCollectableItems::ClearNewFlags (0x005942E0, thiscall(items) plain ret, prologue 8B 91 04 4D 00 00 8B 02).
constexpr uintptr_t kCollectableSetState4VA = 0x00596D70u;
constexpr uintptr_t kCollectableClearNewFlagsVA = 0x005942E0u;
static bool g_cell_carry_valid = false;
static bool g_cell_carry_own_mode = false;
static uint32_t g_cell_carry_mask = 0;
static uint32_t g_cell_carry_world = 0;
static int g_cell_carry_dna = 0;
static uint32_t g_cell_carry_applied_epoch = 0;
static bool g_cell_carry_queued = false;

static void clear_cell_carryover()
{
    g_cell_carry_valid = false;
    g_cell_carry_own_mode = false;
    g_cell_carry_mask = 0;
    g_cell_carry_world = 0;
    g_cell_carry_dna = 0;
}

LIFECYCLE_HOOK("parts.cell_carry_world", lifecycle::kWorldChange, 0,
               [](const lifecycle::Ctx& ctx) {
                   // CORE-11: clear pending Cell->Creature carryover on switch to Tribe(2)/Civ(3)/Space(4),
                   // while keeping it across kCell(0) -> kEditor -> kLoad(-1) -> kCreature(1) graduation.
                   if (ctx.to_stage >= 2)
                       clear_cell_carryover();
               },
               false);

void snapshot_cell_transition()
{
    if (cellsync::rivals_active()) {
        // Cell Rivals uses its own Host-authoritative CellCarryoverLedger (including post-Cell Winner Draft).
        clear_cell_carryover();
        return;
    }
    if (!is_guest() || game::mode_id() != modes::kCell)
        return;
    int* st = cell_states();
    if (!st)
        return;
    g_cell_carry_mask = cell_mask(st);
    g_cell_carry_world = C.world ? C.world() : 0;
    g_cell_carry_dna = cell_carryover_dna(cellsync::editor_budget());
    g_cell_carry_own_mode = own_progress::active();
    g_cell_carry_valid = true;
}

static void apply_cell_carryover_task(void*)
{
    g_cell_carry_queued = false;
    if (cellsync::rivals_active()) {
        clear_cell_carryover();
        return;
    }
    const uint32_t cur_mode = game::mode_id();
    const uint32_t cur_world = C.world ? C.world() : 0;
    if (should_clear_cell_carryover(cur_mode, g_cell_carry_world, cur_world)) {
        clear_cell_carryover();
        return;
    }
    if (!g_cell_carry_valid || !is_guest() || cur_mode != modes::kCreature || !game::avatar())
        return;
    void* items = C.items ? C.items() : nullptr;
    if (!items || !a_IsUnlocked || !a_UnlockPart)
        return;
    const uint32_t ep = game::world_epoch();
    if (ep && ep == g_cell_carry_applied_epoch)
        return;
    std::vector<Key> to_unlock, to_lock;
    partition_cell_creature_twins(g_cell_carry_mask, to_unlock, to_lock);
    int unlocked = 0, locked = 0;
    for (const Key& k : to_unlock) {
        if (!thiscall<bool>(a_IsUnlocked, items, k.first, k.second)) {
            thiscall<bool>(a_UnlockPart, items, k.first, k.second, 0);
            unlocked++;
        }
    }
    if (g_cell_carry_own_mode && H) {
        uintptr_t lock_fn = H->rebase(kCollectableSetState4VA);
        if (lock_fn && readable((const void*)lock_fn, 7)) {
            const auto* b = (const uint8_t*)lock_fn;
            if (b[0] == 0x56 && b[1] == 0x8B && b[2] == 0xF1 && b[3] == 0x8D) {
                for (const Key& k : to_lock) {
                    if (thiscall<bool>(a_IsUnlocked, items, k.first, k.second)) {
                        thiscall<void>(lock_fn, items, k.first, k.second);
                        locked++;
                    }
                }
            }
        }
        // Apply leftover Cell DNA carryover on fresh Brain 0 Creature entry when Guest owns independent progress,
        // matching both upward and downward deltas so Guest does not inherit Host's surplus.
        float cur = game::dna();
        float target = cur;
        if (std::isfinite(cur) &&
            should_apply_cell_carryover_dna(false, own_progress::active(), game::brain_level(), cur,
                                            g_cell_carry_dna, target)) {
            game::dna_set_raw(target);
        }
    }
    if ((unlocked > 0 || locked > 0) && H) {
        uintptr_t clr_fn = H->rebase(kCollectableClearNewFlagsVA);
        if (clr_fn && readable((const void*)clr_fn, 8)) {
            const auto* cb = (const uint8_t*)clr_fn;
            if (cb[0] == 0x8B && cb[1] == 0x91 && cb[2] == 0x04 && cb[3] == 0x4D &&
                cb[4] == 0x00 && cb[5] == 0x00 && cb[6] == 0x8B && cb[7] == 0x02) {
                thiscall<void>(clr_fn, items);
            }
        }
    }
    g_cell_carry_applied_epoch = ep;
    g_cell_carry_valid = false;
    if (H && M)
        H->log(M, SK_INFO,
               "parts: applied Cell->Creature carryover (mask=%04X own=%d unlocked=%d locked=%d dna=%d)",
               g_cell_carry_mask, (int)g_cell_carry_own_mode, unlocked, locked, g_cell_carry_dna);
}

static void cell_tick(double now)
{
    if (cellsync::rivals_active()) {
        g_cell_carry_valid = false;
        return;
    }
    if (is_guest())
        snapshot_cell_transition();
    if (!g_cell_fix || !a_CellCollect || now - g_cell_last_poll < kPoll)
        return;
    int* st = cell_states();
    uint32_t world = C.world ? C.world() : 0;
    if (!st || !world)
        return;
    g_cell_last_poll = now;
    uint32_t mine = cell_mask(st);
    if (is_host()) {
        if (world != g_cell_announced_world) {
            g_cell_announced_world = world;
            g_cell_announced_valid = false;
            g_cell_pending = 0;
        }
        if (uint32_t want = g_cell_pending & ~mine) {
            for (int i = 0; i < kCellParts; i++)
                if (want & (1u << i))
                    cell_queue(1u << i, g_cell_pending_from[i]);
        }
        g_cell_pending = 0;
        if (!g_cell_announced_valid || mine != g_cell_announced || now - g_cell_last_full >= kFullEvery) {
            if (g_cell_announced_valid && mine != g_cell_announced) {
                H->log(M, SK_INFO, "parts: the party's Cell parts %04X -> %04X", g_cell_announced, mine);
                const uint32_t added = mine & ~g_cell_announced;
                if (added && modsdk_hooks::has_hooks(SC_HOOK_CELL_PART_UNLOCK)) {
                    for (int i = 0; i < kCellParts; i++) {
                        if (added & (1u << i)) {
                            ScEvCellPartUnlock ev{};
                            ev.struct_size = static_cast<uint32_t>(sizeof(ev));
                            ev.peer_id = 0u;
                            ev.part_key = {static_cast<uint32_t>(i), 0u, 0u};
                            modsdk_hooks::dispatch(SC_HOOK_CELL_PART_UNLOCK, &ev);
                        }
                    }
                }
            }
            g_cell_announced = mine;
            g_cell_announced_valid = true;
            g_cell_last_full = now;
            cell_send(kKindCellSet, world, mine, false);
            g_cell_tx_sets++;
        }
        return;
    }
    if (!is_guest() || !g_cell_have || world != g_cell_host_world || !C.guest_in_host_world || !C.guest_in_host_world())
        return;
    if (uint32_t want = g_cell_host & ~mine)
        cell_queue(want, 0);
    // Audit #316 #1: pause Cell kKindCellFound sends/retries while Host is away (in editor/loading) so retries are not burned.
    if (coop_core::is_host_away())
        return;
    uint32_t extra = 0;
    for (int i = 0; i < kCellParts; i++)
        if ((mine & ~g_cell_host & (1u << i)) && g_cell_tries[i] < kMaxTries)
            extra |= 1u << i;
    if (!extra || now - g_cell_last_tx < kResend)
        return;
    g_cell_last_tx = now;
    for (int i = 0; i < kCellParts; i++)
        if (extra & (1u << i))
            g_cell_tries[i]++;
    cell_send(kKindCellFound, world, extra, true);
    g_cell_tx_found++;
    H->log(M, SK_INFO, "parts: sent Cell part(s) %04X found here to the host", extra);
}

std::string cell_debug(const std::vector<std::string>& a)
{
    int* st = cell_states();
    if (!st)
        return "not in a Cell game\n";
    if (a.size() >= 2 && a[0] == "collect") { // tests: the game's own collect of part i (outside the frame)
        int i = atoi(a[1].c_str());
        if (i < 0 || i >= kCellParts || !a_CellCollect)
            return "usage: coop.parts cell collect <0..12>\n";
        if (st[i] == 0)
            cdecl_call<void>(a_CellCollect, i);
    }
    std::string s = "cell parts=";
    for (int i = 0; i < kCellParts; i++)
        s += (char)('0' + (st[i] >= 0 && st[i] <= 9 ? st[i] : 9));
    char b[200];
    snprintf(b, sizeof b, " shared=%d host_set=%04X host_world=%08X have=%d announced=%04X collected=%u tx_sets=%u tx_found=%u rx_sets=%u rx_found=%u\n",
             g_cell_fix ? 1 : 0, g_cell_host, g_cell_host_world, g_cell_have ? 1 : 0, g_cell_announced, g_cell_collected,
             g_cell_tx_sets, g_cell_tx_found, g_cell_rx_sets, g_cell_rx_found);
    return s + b;
}

void tick(double now)
{
    const uint32_t mode = game::mode_id();
    if (g_cell_carry_valid) {
        const uint32_t cur_world = C.world ? C.world() : 0;
        if (should_clear_cell_carryover(mode, g_cell_carry_world, cur_world))
            clear_cell_carryover();
    }
    if (C.sess && mode == modes::kCell)
        cell_tick(now); // BUG-0467
    if (C.sess && is_guest() && mode == modes::kCreature && game::avatar() &&
        g_cell_carry_valid && !g_cell_carry_queued &&
        (!g_cell_carry_own_mode || own_progress::guest_synced() || !own_progress::active())) {
        if (C.items && C.items()) {
            g_cell_carry_queued = true;
            H->run_outside_frame(apply_cell_carryover_task, nullptr);
        }
    }
    if (!g_fix || !C.sess || !a_IsUnlocked || !a_UnlockPart)
        return;
    if (mode != modes::kCreature || !game::avatar() || now - g_last_poll < kPoll)
        return;
    if (creature_rivals::block_shared_parts()) // WP-R3 (BUG-1547): each rival keeps own collected parts
        return;
    g_last_poll = now;
    if (is_host())
        host_tick(now);
    else if (is_guest())
        guest_tick(now);
}

void on_message(uint8_t type, uint8_t from, net::Reader& r)
{
    if (type != net::MSG_PARTS)
        return;
    uint8_t kind = r.u8(), origin = r.u8();
    uint32_t world = r.u32();
    uint16_t n = r.u16();
    if (!r.ok() || n > kMaxKeys || r.left() < (size_t)n * 8) {
        g_refused++;
        return;
    }
    std::vector<Key> keys(n);
    for (auto& k : keys) {
        k.first = r.u32();
        k.second = r.u32();
    }
    if (kind == kKindCellFound || kind == kKindCellSet) { // BUG-0467
        if (!g_cell_fix || cellsync::rivals_active())
            return;
        uint32_t mask = 0;
        for (auto& k : keys)
            if (k.first < (uint32_t)kCellParts)
                mask |= 1u << k.first;
        if (is_host() && kind == kKindCellFound && from != 0) {
            g_cell_rx_found++;
            // Audit #316 #1: accept kKindCellFound while Host is in kCell OR temporarily in kEditor/kEdit
            // for the active Cell stage world (matching kKindFound handling).
            const uint32_t m = game::mode_id();
            const bool ok_mode = (m == modes::kCell) || (m == modes::kEditor) || (m == modes::kEdit);
            const uint32_t cur_world = C.world ? C.world() : 0;
            const uint32_t stage_world = coop_core::current_stage_world();
            const bool world_ok = (world != 0) && ((cur_world != 0 && world == cur_world) ||
                                                   (stage_world != 0 && world == stage_world));
            if (!ok_mode || !world_ok) {
                g_stale++;
                return;
            }
            for (int i = 0; i < kCellParts; i++)
                if (mask & (1u << i)) {
                    g_cell_pending |= 1u << i;
                    g_cell_pending_from[i] = from;
                }
        } else if (is_guest() && from == 0 && kind == kKindCellSet) {
            g_cell_rx_sets++;
            if (world != g_cell_host_world) {
                g_cell_host_world = world;
                memset(g_cell_tries, 0, sizeof g_cell_tries);
            }
            g_cell_host = mask; // the whole set every time
            g_cell_have = true;
        }
        return;
    }
    if (!g_fix || creature_rivals::block_shared_parts())
        return; // the Creature parts (BUG-0998: below the Cell kinds; BUG-1547: own parts in Creature Rivals)
    if (is_host() && kind == kKindFound && from != 0) {
        g_rx_found++;
        // BUG-1762 / BUG-1772 (EARLY-09): accept kKindFound in Creature mode OR while Host is temporarily
        // in Creature Editor for the same active stage world, queuing into g_pending until returning to Creature.
        const uint32_t m = game::mode_id();
        const bool ok_mode = (m == modes::kCreature) || (m == modes::kEditor) || (m == modes::kEdit);
        const uint32_t cur_world = C.world ? C.world() : 0;
        const uint32_t stage_world = coop_core::current_stage_world();
        const bool world_ok = (world != 0) && ((cur_world != 0 && world == cur_world) ||
                                               (stage_world != 0 && world == stage_world));
        if (!ok_mode || !world_ok) {
            g_stale++;
            return;
        }
        for (auto& k : keys) {
            if (g_pending.size() >= kMaxPending)
                break;
            g_pending.emplace(k, from); // applied by the next poll in Creature
        }
        return;
    }
    if (is_guest() && from == 0 && (kind == kKindSet || kind == kKindNews)) {
        (kind == kKindSet ? g_rx_sets : g_rx_news)++;
        if (world != g_host_world) { // the host plays another world now: its set starts over
            g_host_set.clear();
            g_found_tries.clear();
            g_host_world = world;
        }
        g_have_set = true;
        for (const auto& k : keys) {
            if (g_host_set.size() >= kMaxHostSet)
                break;
            g_host_set.insert(k);
        }
        if (kind == kKindNews && origin != C.sess->my_id() && C.feed && !keys.empty())
            notify_partner_parts(origin, keys); // BUG-2037
    }
}

void on_session_end()
{
    g_announced.clear();
    g_announced_world = 0;
    g_pending.clear();
    g_origin.clear();
    g_host_set.clear();
    g_host_world = 0;
    g_have_set = false;
    g_found_tries.clear();
    g_last_full = g_last_poll = g_last_found_tx = -100;
    g_last_part_notify_at = -100.0;
    g_last_part_notify_origin = 0xFF;
    ++g_part_notify_gen;
    g_part_notify_q.clear();
    g_cell_announced = g_cell_announced_world = g_cell_pending = 0; // BUG-0467
    g_cell_announced_valid = false;
    g_cell_host = g_cell_host_world = 0;
    g_cell_have = false;
    memset(g_cell_tries, 0, sizeof g_cell_tries);
    g_cell_last_full = g_cell_last_poll = g_cell_last_tx = -100;
    clear_cell_carryover();
    g_cell_carry_applied_epoch = 0;
}
LIFECYCLE_HOOK("parts.session", lifecycle::kSessionEnd, -80, [](const lifecycle::Ctx&) { on_session_end(); }, true); // C2 (BUG-1141): end_session

int find_part(int level)
{
    void* av = game::avatar();
    if (!av || !a_StrategyGet || !a_ExecuteAction || game::mode_id() != modes::kCreature)
        return -1;
    void* st = cdecl_call<void*>(a_StrategyGet);
    if (!st)
        return -1;
    // as 0xD46BE0 case 6 (a skeleton / bone pile reward) builds it: {creature, 0, level}
    uint32_t msg[3] = {(uint32_t)(uintptr_t)av, 0, (uint32_t)level};
    thiscall<void>(a_ExecuteAction, st, 0x5371F11u, (void*)msg);
    int n, all;
    uint32_t h;
    return census(n, h, all) ? n : -1;
}

bool unlock_key(Key k)
{
    void* items = C.items ? C.items() : nullptr;
    if (!items || !a_UnlockPart || !a_IsUnlocked)
        return false;
    if (thiscall<bool>(a_IsUnlocked, items, k.first, k.second))
        return true;
    bool ok = thiscall<bool>(a_UnlockPart, items, k.first, k.second, 0);
    if (ok)
        g_applied++;
    return ok;
}

std::string dump(const std::string& what)
{
    std::string s;
    char b[64];
    if (what == "keys") { // the unlocked unlockable items (the census)
        std::vector<Key> mine;
        int n, all;
        uint32_t h;
        if (!census(n, h, all, nullptr, &mine))
            return "no collected parts\n";
        std::sort(mine.begin(), mine.end());
        for (auto& k : mine) {
            snprintf(b, sizeof b, "%08X:%08X ", k.first, k.second);
            s += b;
        }
        return s + "\n";
    }
    std::vector<std::pair<Key, uint8_t>> st;
    void* items = C.items ? C.items() : nullptr;
    // BUG-1774 (CORE-16): guard readable(items, 0x10) and a_IsUnlocked != 0 before dereferencing/calling.
    if (!items || !readable(items, 0x10) || !states(items, st))
        return "no collected parts\n";
    std::sort(st.begin(), st.end());
    snprintf(b, sizeof b, "states=%zu default(+0xC)=%u\n", st.size(), (unsigned)field<uint8_t>(items, 0xC));
    s = b;
    for (auto& [k, v] : st) {
        bool unlocked = a_IsUnlocked != 0 && thiscall<bool>(a_IsUnlocked, items, k.first, k.second);
        snprintf(b, sizeof b, "%08X:%08X=%X%s ", k.first, k.second, v, unlocked ? "u" : "");
        s += b;
    }
    return s + "\n";
}

std::string status()
{
    char b[400];
    snprintf(b, sizeof b,
             "shared=%d set=%zu host_set=%zu host_world=%08X have_set=%d pending=%zu tx_sets=%u tx_news=%u tx_found=%u "
             "rx_sets=%u rx_news=%u rx_found=%u applied=%u stale=%u refused=%u",
             g_fix ? 1 : 0, g_announced.size(), g_host_set.size(), g_host_world, g_have_set ? 1 : 0, g_pending.size(),
             g_tx_sets, g_tx_news, g_tx_found, g_rx_sets, g_rx_news, g_rx_found, g_applied, g_stale, g_refused);
    return b;
}

void init(const SkHost* host, SkMod* mod, const Ctx& ctx)
{
    H = host;
    M = mod;
    C = ctx;
    a_IsUnlocked = H->sym("Simulator::cCollectableItems::IsUnlocked");
    a_UnlockPart = H->sym("Simulator::cCollectableItems::UnlockPart");
    a_StrategyGet = H->sym("App::cCreatureModeStrategy::Get");
    a_ExecuteAction = H->sym("App::cCreatureModeStrategy::ExecuteAction");
    a_CellCollect = H->sym("Simulator::Cell::CollectPart"); // BUG-0467
    a_PropMgrGet = H->sym("App::IPropManager::Get");        // BUG-2037
    a_PropGetText = H->sym("App::Property::GetText");       // BUG-2037
    a_LocCtor = H->sym("_ZN15LocalizedStringC2Ev");         // BUG-2037
    a_LocDtor = H->sym("_ZN15LocalizedStringD2Ev");         // BUG-2037
    a_LocGetText = H->sym("LocalizedString::GetText");      // BUG-2037
}

} // namespace parts
