#ifndef SHARED_CORE_ONLY
#include "civ_rivals.h"
#include "civ_wallet.h"
#include "lifecycle.h"
#include "shared.h"
#include "game.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>

#include "i18n.h"
#include "modes.h"
#include "net/shared_ledger.h"
#include "own_world.h"
#include "rivals.h"
#include "space_ext.h"
#include "space_rivalry.h"
#include "space_rivals.h"
#include "tribe_rivals.h"
#include "sporekit_game.hpp"
#include "fixes.h"
#include "wire/shared_res.h"

namespace coop_core {
bool guest_elsewhere();   // coop.cpp (BUG-0231)
bool guest_space_other(); // coop.cpp (BUG-0709)
}

namespace shared {

static const SkHost* H;
static SkMod* M;

static uintptr_t S(const char* n) { return H ? H->sym(n) : 0; }

static void* noun_manager()
{
    uintptr_t get = S("Simulator::cGameNounManager::Get");
    return get ? skg::cdecl_call<void*>(get) : nullptr;
}

// ---- resource accessors (nullptr address = not available in this mode/state)
// tribe food = sum of the food bundles in the tribe's cGameBundleContainer (+0x20C, verified:
// cTribe::GetTotalFood 0xC8E850 sums it); bundle list = vector at container +4, amount (float) at
// bundle +0x134. cGameNounManager::mpPlayerTribe is at +0x70.
static void* player_tribe()
{
    void* nm = noun_manager();
    void* t = nm ? skg::field<void*>(nm, 0x70) : nullptr;
    return t && skg::readable(t, 0x230) ? t : nullptr;
}
#else
namespace shared {
#endif

// BUG-0572: the game's own spending (cTribe::AddFood -n -> cBundleManager::RemoveBundles) removes the emptied
// bundles: the vector at tribe+0x210 is then empty (begin == end), and s_food only edited the amounts of the bundles
// there, so a guest whose game spent its last food kept 0 for good while the host's total went up. On: a positive
// change the bundles cannot hold is made by the game's own AddFood (it creates the bundles, as for an NPC tribe's
// gathering), and a never-filled container (both pointers null) reads as 0 food. Off: the code before.
static bool g_food_add_fix = true;
COOP_FIX("res.food_add", "BUG-0572", g_food_add_fix,
         "shared: a guest's tribe that has no food bundles left takes the host's food through the game's AddFood");

#ifndef SHARED_CORE_ONLY
static bool food_bundles(void* tribe, float**& b, float**& e)
{
    uint8_t* cont = (uint8_t*)tribe + 0x20C;
    b = *(float***)(cont + 4);
    e = *(float***)(cont + 8);
    if (g_food_add_fix && !b && !e)
        return true; // an empty container that never held a bundle
    return b && e >= b && e - b < 64 && skg::readable(b, (e - b) * 4 + 1);
}
#endif

static bool g_food(double& v)
{
    void* t = player_tribe();
    float **b, **e;
    if (!t || !food_bundles(t, b, e))
        return false;
    v = 0;
    for (float** it = b; it < e; it++)
        if (*it && skg::readable(*it, 0x138))
            v += *(float*)((uint8_t*)*it + 0x134);
    return true;
}

static uint32_t g_food_created; // tests: totals the game's AddFood made bundles for (BUG-0572)

// Defer SporeCoop::cTribe_AddFood and game::tribe_food_visuals out of Present() onto run_outside_frame.
static float g_food_vis_delta = 0.f;
static bool g_food_vis_queued = false;
static uint32_t g_food_vis_epoch = 0;

enum class FoodPendingKind : uint8_t { None = 0, HostDelta = 1, GuestTarget = 2, LocalTarget = 3 };
enum class ApplyFoodResult : uint8_t { Failed = 0, Applied = 1, Deferred = 2 };

struct FoodPending {
    FoodPendingKind kind = FoodPendingKind::None;
    double target = 0.0;     // GuestTarget: authoritative target total
    double host_delta = 0.0; // HostDelta: accepted unapplied host delta (accounted once)
    uint32_t epoch = 0;      // game::stage_epoch(modes::kTribe) when scheduled
    uint32_t world = 0;      // modes::current_world() when scheduled
    bool from_owed = false;  // HostDelta originated from paying r.owed
    bool active() const { return kind != FoodPendingKind::None; }
    void cancel()
    {
        kind = FoodPendingKind::None;
        target = 0.0;
        host_delta = 0.0;
        epoch = 0;
        world = 0;
        from_owed = false;
    }
};

static FoodPending g_food_pending;
static bool g_food_pending_queued = false;
static bool g_food_last_deferred = false;

static void food_visuals_task(void*)
{
    g_food_vis_queued = false;
    const float shown = g_food_vis_delta;
    g_food_vis_delta = 0.f;
    if (std::fabs(shown) < 1.f || game::mode_id() != modes::kTribe ||
        game::stage_epoch(modes::kTribe) != g_food_vis_epoch)
        return;
    if (void* t = player_tribe())
        game::tribe_food_visuals(t, shown); // BUG-0585: not without the tribe's food mat
}

static void queue_food_visuals(float shown)
{
    if (std::fabs(shown) < 1.f)
        return;
    g_food_vis_delta += shown;
    g_food_vis_epoch = game::stage_epoch(modes::kTribe);
    if (!H) {
        food_visuals_task(nullptr);
        return;
    }
    if (!g_food_vis_queued) {
        g_food_vis_queued = true;
        H->run_outside_frame(food_visuals_task, nullptr);
    }
}

static ApplyFoodResult apply_food_impl(double v, bool outside_frame,
                                       FoodPendingKind defer_kind = FoodPendingKind::LocalTarget,
                                       double host_delta = 0.0, bool from_owed = false);
static void suspend_host_food_to_owed(double delta, uint32_t world, uint32_t epoch);
static bool apply_host_food_deferred(double delta, bool from_owed);
static bool apply_guest_food_deferred(double target);

static void food_add_task(void*)
{
    g_food_pending_queued = false;
    if (!g_food_pending.active())
        return;
    const FoodPending p = g_food_pending;
    g_food_pending.cancel();
    const uint32_t mode = game::mode_id();
    const uint32_t cur_epoch = game::stage_epoch(modes::kTribe);
    const uint32_t cur_world = modes::current_world();
    const bool same_epoch = (cur_epoch == p.epoch);
    const bool same_world = !(p.world && cur_world && p.world != cur_world);
    const bool in_editor = (mode == modes::kEditor || mode == modes::kEdit);
    if (p.kind == FoodPendingKind::HostDelta) {
        // BUG-2209: cancel deliberately on true world change; suspend back into owed accounting during an editor visit
        // or transient Tribe read failure in the same world/epoch.
        if (!same_epoch || !same_world)
            return;
        if (mode != modes::kTribe) {
            if (in_editor)
                suspend_host_food_to_owed(p.host_delta, p.world, p.epoch);
            return;
        }
        if (!apply_host_food_deferred(p.host_delta, p.from_owed))
            suspend_host_food_to_owed(p.host_delta, p.world, p.epoch);
        return;
    }
    if (p.kind == FoodPendingKind::GuestTarget) {
        // BUG-2208: keep pending guest target suspended across a same-world editor visit, cancel on world change, and
        // update physical r.synced once bundle creation actually materializes.
        if (!same_epoch || !same_world)
            return;
        if (mode != modes::kTribe) {
            if (in_editor)
                g_food_pending = p;
            return;
        }
        if (!apply_guest_food_deferred(p.target))
            g_food_pending = p;
        return;
    }
    if (mode != modes::kTribe || !same_epoch || !same_world)
        return;
    apply_food_impl(p.target, true, FoodPendingKind::LocalTarget);
}

static ApplyFoodResult apply_food_impl(double v, bool outside_frame, FoodPendingKind defer_kind, double host_delta,
                                       bool from_owed)
{
    g_food_last_deferred = false;
    void* t = player_tribe();
    float **b, **e;
    double cur;
    if (!t || !food_bundles(t, b, e) || (b == e && !g_food_add_fix) || !g_food(cur))
        return ApplyFoodResult::Failed;
    double d = v - cur;
    const float shown = (float)d; // UpdateFoodVisuals shows "+N/-N": it takes the change, not the total
    if (g_food_add_fix && d >= 0.5 && (b == e || !*b)) {
        // BUG-0572: no bundle to edit: the game's own AddFood makes them (whole food; the rest below)
        uintptr_t add = S("SporeCoop::cTribe_AddFood");
        if (!add)
            return ApplyFoodResult::Failed;
        if (!outside_frame && H) {
            g_food_pending.kind = defer_kind;
            g_food_pending.target = v < 0.0 ? 0.0 : v;
            g_food_pending.host_delta = defer_kind == FoodPendingKind::HostDelta ? host_delta : 0.0;
            g_food_pending.epoch = game::stage_epoch(modes::kTribe);
            g_food_pending.world = modes::current_world();
            g_food_pending.from_owed = from_owed;
            g_food_last_deferred = true;
            if (!g_food_pending_queued) {
                g_food_pending_queued = true;
                H->run_outside_frame(food_add_task, nullptr);
            }
            return ApplyFoodResult::Deferred;
        }
        int n = (int)std::floor(d);
        skg::thiscall<void>(add, t, n);
        g_food_created++;
        d -= n;
        if (!food_bundles(t, b, e))
            return ApplyFoodResult::Applied;
    } else if (!outside_frame && defer_kind == FoodPendingKind::GuestTarget &&
               g_food_pending.kind == FoodPendingKind::GuestTarget) {
        // BUG-2208: a superseded guest target (including zero or direct apply into existing bundles) cancels pending creation.
        g_food_pending.cancel();
    }
    for (float** it = b; it < e && std::fabs(d) > 1e-4; it++) { // spend from the bundles in order
        if (!*it || !skg::readable(*it, 0x138))
            continue;
        float& amt = *(float*)((uint8_t*)*it + 0x134);
        double n = amt + d;
        if (n < 0) {
            d = n;
            amt = 0;
        } else {
            amt = (float)n;
            d = 0;
        }
    }
    if (std::fabs(shown) >= 1.f) {
        if (outside_frame)
            game::tribe_food_visuals(t, shown); // BUG-0585: not without the tribe's food mat
        else
            queue_food_visuals(shown);
    }
    return ApplyFoodResult::Applied;
}

static void s_food(double v) { apply_food_impl(v, false, FoodPendingKind::LocalTarget); }

#ifndef SHARED_CORE_ONLY
// civilization: GetPlayerCivilization() -> cCivilization::mWealth (+0x98)
static float* civ_money()
{
    void* nm = noun_manager();
    uintptr_t f = S("Simulator::cGameNounManager::GetPlayerCivilization");
    void* civ = nm && f ? skg::thiscall<void*>(f, nm) : nullptr;
    return civ && skg::readable(civ, 0x9C) ? (float*)((uint8_t*)civ + 0x98) : nullptr;
}

// space: GetPlayerEmpire() -> cEmpire::mEmpireMoney (+0xD0, int)
static int* space_money()
{
    uintptr_t f = S("Simulator::GetPlayerEmpire");
    void* emp = f ? skg::cdecl_call<void*>(f) : nullptr;
    return emp && skg::readable(emp, 0xD4) ? (int*)((uint8_t*)emp + 0xD0) : nullptr;
}
#endif

struct Res {
    uint8_t id;
    const char* name;
    uint32_t mode;
    bool (*get)(double&);
    void (*set)(double);
    // state
    bool have = false;   // synced at least once in this session
    double synced = 0;   // value after the last sync (guest) / last broadcast (host)
    net::SharedLedger led; // guest: changes not sent yet / sent and not counted by the host yet
    double last_send = 0;
    double gained = 0, spent = 0; // host: sum of the guests' positive / negative changes
    std::map<uint8_t, uint32_t> acked; // host: last change counted per guest (echoed in MSG_RES)
    bool ack_dirty = false;            // host: a change was counted, send the total with its ack
    double owed = 0;                   // host (BUG-0691): guests' changes acked while the game could not hold them
    uint32_t owed_world = 0;           // host (BUG-1682 #2): world CRC that owns r.owed (never pay into another save)
    uint32_t owed_epoch = 0;           // host (BUG-2209): stage_epoch that owns r.owed when suspended in-stage/editor (0 = load)
    std::map<uint8_t, double> causes;  // host (BUG-0696): each player's change since the last total
    double applied = 0;                // host (BUG-0696): the guests' changes written into the game since then
    uint32_t epoch = 0;                // guest (BUG-0692): game::stage_epoch(mode) of the world the sync state is of
    double passive = 0;                // host (BUG-1236): the game's passive income (cities, spice, trade) since then
    double passive_total = 0;          // host (BUG-1236): tests, the passive income noted
    uint32_t passive_ticks = 0;        // host (BUG-1236): tests, how often
};

// Switches for tests (`coop.res fix <name> 0|1`); 0 = the code before the fix:
//  reset: the sync state ends with the session, a guest sends nothing before WELCOME (BUG-0049)
//  floor: the totals never go below 0, a guest keeps its in-flight changes (BUG-0106)
static bool g_reset_fix = true;
static bool g_floor_fix = true;
COOP_FIX("res.reset", "BUG-0049", g_reset_fix, "shared: the sync state ends with the session, a guest sends nothing before WELCOME");
COOP_FIX("res.floor", "BUG-0106", g_floor_fix, "shared: totals never go below 0, a guest keeps its in-flight changes");
// BUG-0220: a guest keeps its sync state when another player joins and folds an unsampled local
// change into its report before it takes a host total (a spend at a join came back, spent twice)
static bool g_join_keep_fix = true;
COOP_FIX("res.join_keep", "BUG-0220", g_join_keep_fix, "shared: a guest's spend at another player's join is not undone");
// BUG-0231: a guest that plays another world of the host's stage took the host's money / food
// total into its own world (and sent its own world's changes to the host). Held while elsewhere
// (SharedLedger::pause: the sync state waits, nothing is lost). Off: totals applied while elsewhere.
static bool g_elsewhere_fix = true;
COOP_FIX("res.elsewhere", "BUG-0231", g_elsewhere_fix, "shared: a guest in another world keeps its own money and food");
// BUG-1371: the hold was the last tick's: a guest that joined from its own world got WELCOME and the host's first total in
// one frame (the host sends it in the tick after the join; a slow or busy guest frame holds both) and took that total
// before any tick knew it was elsewhere (its own world's money became the host's, civ_other_world). On: a host total
// asks where this guest plays when it arrives. Off: the last tick's hold (0.7.15).
static bool g_join_hold_fix = true;
COOP_FIX("res.elsewhere_join", "BUG-1371", g_join_hold_fix,
         "shared: a guest that joins from a world of its own keeps its money also when the host's first total comes with the join");
static uint32_t g_join_held; // tests: totals held by the arrival check whose last tick had not held
// BUG-0691: the host returned before the ack when its game could not read the resource (a load, the galaxy menu, no
// player tribe / civilization): a guest's credit sent then was never counted and never acked (the guest showed it
// in flight for good, the host never had it). On: the host always acks and keeps the change as owed, paid into its
// game's value in the first tick the resource is readable again in its mode. Off: dropped (0.7.10).
static bool g_owed_fix = true;
COOP_FIX("res.owed", "BUG-0691", g_owed_fix,
         "shared: a guest's money / food credit reaching the host while it loads or is in a menu is counted when it is back");
// BUG-0692: a guest's tick dropped its sync state (have = false) in every frame out of the resource's mode, an editor
// visit included; back in the stage, a spend before the host's next total was not folded and that total undid it
// (the purchase made, the money back) and the host never counted it. On: out of the mode, the guest keeps the sync
// state while the stage's world stays the same (game::stage_epoch: an editor visit keeps it, a load or another
// world raises it). Off: dropped on every mode switch (0.7.10).
static bool g_mode_keep_fix = true;
COOP_FIX("res.mode_keep", "BUG-0692", g_mode_keep_fix,
         "shared: a guest's purchase right after an editor visit is not undone by the host's money / food total");
// tests (coop_res_away.py): `coop.res block <s>`: the resources read as unavailable for <s> s (the host in a load or
// the menu, BUG-0691); `coop.res away <s> <name> <change>`: the tick sees an editor's mode for <s> s, then the change
// is made in the first frame back, before the tick samples (a purchase right after an editor, BUG-0692)
static double g_block_until, g_away_until;
static std::string g_away_name;
static double g_away_change;
static bool g_away_due;
static uint32_t g_owed_paid; // tests: owed changes paid into the host's game
static bool get_now(Res& r, double& v, double now) { return now >= g_block_until && r.get(v); }
// a guest's own changes go to the host as MSG_RES_ADD; off: kept back (tests only, BUG-0199)
static bool g_guest_send = true;
COOP_FIX("res.guest_send", "BUG-0199", g_guest_send, "shared: a guest's own earnings and spendings go to the host");
// BUG-0696: the shared total (MSG_RES) carried no cause: a guest's money or food jumped and nobody said whose purchase
// or earning it was. On: the host appends each player's change since its last total (u8 n, {u8 player, f64 change},
// after the ack list; older guests stop reading before it) and every game shows a notice for another player's change
// of 25 or more; the host's own change is its game's change minus the guests'. Off: no cause (0.7.10).
static bool g_cause_fix = true;
COOP_FIX("res.cause", "BUG-0696", g_cause_fix, "shared: a notice says whose purchase or earning changed the shared money or food");
static std::function<void(const std::string&)> g_feed;
static uint32_t g_causes_shown;
static constexpr double kCauseMin = 25; // a change below it is not said (the cities' income, a single food)
static const char* label(const Res& r) { return r.id == 1 ? "food" : "money"; }
static void show_cause(const std::string& name, const char* what, double v)
{
    bool is_food = what && strcmp(what, "food") == 0;
    const char* fmt = is_food
        ? (v > 0 ? i18n::tr("%s earned %.0f food (shared)") : i18n::tr("%s spent %.0f food (shared)"))
        : (v > 0 ? i18n::tr("%s earned %.0f money (shared)") : i18n::tr("%s spent %.0f money (shared)"));
    char b[192];
    snprintf(b, sizeof b, fmt, name.c_str(), std::fabs(v));
    g_feed(b);
    g_causes_shown++;
}
// BUG-1885 (Pandize BUG-9217): rapid shared income/spending updates flooded the toast feed one per tick.
// Batch each player's earnings and spendings per resource and emit at most once per 10 seconds.
static bool g_cause_merge_fix = true;
COOP_FIX("shared.cause_merge", "BUG-1885", g_cause_merge_fix,
         "shared: batch a player's shared money/food changes into one notice every 10 s");
static constexpr double kCauseGap = 10.0;
struct CauseSum {
    std::string name;
    const char* what = "";
    double v = 0.0;
    double last = -1e9;
};
static std::map<uint32_t, CauseSum> g_cause_sums; // key: player << 16 | resource id << 1 | (spent ? 1 : 0)
SESSION_STATE("shared.cause_sums", &g_cause_merge_fix, [] { g_cause_sums.clear(); },
              []() -> size_t { return g_cause_sums.size(); });
static void say_cause(net::Session& s, const Res& r, uint8_t player, double v)
{
    if (!g_feed || std::fabs(v) < kCauseMin || player == s.my_id())
        return;
    if (!g_cause_merge_fix) {
        show_cause(s.name_of(player), label(r), v);
        return;
    }
    auto& c = g_cause_sums[(uint32_t)player << 16 | (uint32_t)r.id << 1 | (v < 0 ? 1u : 0u)];
    c.name = s.name_of(player);
    c.what = label(r);
    c.v += v;
}
static void flush_causes(double now)
{
    for (auto& [key, c] : g_cause_sums) {
        if (c.v != 0.0 && now - c.last >= kCauseGap) {
            if (g_feed)
                show_cause(c.name, c.what, c.v);
            c.v = 0.0;
            c.last = now;
        }
    }
}
// BUG-1009: a guest's change the floor (0) or the money cap cut was counted in full in `applied` and in the guest's
// cause: the next total's own part (v - synced - applied) then named the difference as the host's earning or spending
// ("<host> earned 300 (shared)" when only the pool ran dry). On: what the game really took is counted.
// `coop.fix shared.cause_clamped off`: the change as sent (0.7.13).
static bool g_cause_clamp_fix = true;
COOP_FIX("shared.cause_clamped", "BUG-1009", g_cause_clamp_fix,
         "shared: a guest's change cut at 0 by the shared money's floor is counted as cut in the notices' causes");
static double res_delta_cap(const Res& r)
{
    if (r.id == 1)
        return 1e4; // Tribe food per message
    if (r.id == 2)
        return 1e6; // Civ money per message
    return 1e7;     // Space money per message
}
static double res_owed_cap(const Res& r) { return res_delta_cap(r) * 10.0; }

static double add_host_owed(Res& r, double delta, uint32_t world, uint32_t epoch)
{
    const double ocap = res_owed_cap(r);
    if (r.owed == 0) {
        r.owed_world = world;
        r.owed_epoch = epoch;
    } else if ((r.owed_world && world && r.owed_world != world) ||
               (r.owed_epoch && epoch && r.owed_epoch != epoch)) {
        r.owed = 0;
        r.causes.clear();
        r.owed_world = world;
        r.owed_epoch = epoch;
    } else if (r.owed_epoch == 0 && epoch != 0) {
        r.owed_epoch = epoch;
    }
    double next_owed = std::clamp(r.owed + delta, -ocap, ocap);
    double applied_v = next_owed - r.owed;
    r.owed = next_owed;
    if (r.owed == 0) {
        r.owed_world = 0;
        r.owed_epoch = 0;
    }
    return applied_v;
}

// add `change` to the resource: the part the game really took (the floor at 0, money_clamp's cap), or the change
// itself with the fix off. For deferred Tribe food creation, returns 0 for `applied_out` (credited once when
// `food_add_task` runs) and reports the accepted delta in `cause_out`.
static ApplyFoodResult add_counted_host(Res& r, double cur, double change, double& applied_out, double& cause_out,
                                        bool from_owed = false)
{
    const double target = net::shared_add(cur, change, g_floor_fix);
    if (r.id == 1) {
        const double effective_delta = target - cur;
        ApplyFoodResult ar = apply_food_impl(target, false, FoodPendingKind::HostDelta, effective_delta, from_owed);
        if (ar == ApplyFoodResult::Deferred) {
            applied_out = 0.0; // BUG-2209: credited once when food_add_task materializes the bundles
            cause_out = g_cause_clamp_fix ? effective_delta : change;
            return ar;
        }
        if (ar == ApplyFoodResult::Failed) {
            applied_out = 0.0;
            cause_out = 0.0;
            return ar;
        }
    } else {
        r.set(target);
    }
    double after;
    double actual = (!g_cause_clamp_fix || !r.get(after) || !std::isfinite(after)) ? change : (after - cur);
    applied_out = actual;
    cause_out = actual;
    return ApplyFoodResult::Applied;
}
static bool g_hold;          // the last tick: the guest is elsewhere and the totals are held
static uint32_t g_held_totals; // tests: host totals ignored while held

// the game's AddMoney clamps to 0..99 999 999; raw writes of a total do the same (BUG-0106)
static double money_clamp(double v)
{
    if (!std::isfinite(v))
        return 0;
    if (!g_floor_fix)
        return v;
    return v < 0 ? 0 : v > 99999999.0 ? 99999999.0 : v;
}

static bool g_civ(double& v) { float* p = civ_money(); if (p) v = *p; return p; }
static void s_civ(double v) { if (float* p = civ_money()) *p = (float)money_clamp(v); }
static bool g_space(double& v) { int* p = space_money(); if (p) v = *p; return p; }
static void s_space(double v) { if (int* p = space_money()) *p = (int)std::lround(money_clamp(v)); }

static Res g_res[] = {
    {1, "food", 0x1654C02, g_food, s_food},
    {2, "money", 0x1654C04, g_civ, s_civ},
    {3, "money", 0x1654C05, g_space, s_space},
};

static void suspend_host_food_to_owed(double delta, uint32_t world, uint32_t epoch)
{
    if (!g_owed_fix || std::fabs(delta) < 1e-6)
        return;
    add_host_owed(g_res[0], delta, world, epoch);
}

static bool apply_host_food_deferred(double delta, bool from_owed)
{
    double before = 0.0;
    if (!g_food(before))
        return false;
    const double target = net::shared_add(before, delta, g_floor_fix);
    if (apply_food_impl(target, true, FoodPendingKind::HostDelta) != ApplyFoodResult::Applied)
        return false;
    double after = target;
    if (!g_cause_clamp_fix || !g_food(after) || !std::isfinite(after))
        g_res[0].applied += delta;
    else
        g_res[0].applied += (after - before);
    if (from_owed)
        g_owed_paid++;
    return true;
}

static bool apply_guest_food_deferred(double target)
{
    if (g_hold)
        return true; // BUG-0231: guest went elsewhere; drop pending host target without touching other world
    double before = 0.0;
    if (!g_food(before))
        return false;
    Res& r = g_res[0];
    double eff_target = target;
    if (r.have && g_join_keep_fix) {
        double local_d = before - r.synced;
        if (std::fabs(local_d) > 1e-3) {
            r.led.fold(before, r.synced);
            eff_target += local_d;
        }
    }
    if (apply_food_impl(eff_target, true, FoodPendingKind::GuestTarget) != ApplyFoodResult::Applied)
        return false;
    double after = eff_target;
    if (r.have)
        r.synced = g_food(after) ? after : eff_target;
    return true;
}

static uint32_t g_mode; // the game mode of the last tick: status / debug_add use its resources
static uint32_t g_last_stage_mode; // BUG-1750: last stage mode seen (for owed deltas during editor/load)

static bool is_stage_mode(uint32_t m)
{
    return m == modes::kCell || m == modes::kCreature || m == modes::kTribe || m == modes::kCiv || m == modes::kSpace;
}

// rivals mode (space_rivalry.cpp): every player has its own Space budget, nothing is shared
// BUG-1468: a guest with its own Civ wallet (civ.own_money, civ_wallet.cpp) neither takes the host's Civ money total nor
// sends its own changes (civ.wallet_row); the host keeps sharing its money with a guest without a wallet (an older peer)
static bool own_budget(const Res& r)
{
    // BUG-1680 (#7) / BUG-1681 (#1): check both Space Rivals flags and use rivals::active_in_mode() for
    // Tribe/Civ so own_budget does not flip false while Host is temporarily in an Editor.
    return (r.mode == modes::kSpace && (spaceext::rivals() || spacerivals::active())) ||
           (r.mode == modes::kCiv && (civ_wallet::guest_own_money() || rivals::active_in_mode(modes::kCiv))) ||
           (r.mode == modes::kTribe && rivals::active_in_mode(modes::kTribe));
}

void init(const SkHost* host, SkMod* mod)
{
    H = host;
    M = mod;
}

// lifecycle-exempt: internal helper called only by shared::on_player_join
void on_session_change()
{
    for (auto& r : g_res) {
        r.have = false;
        r.passive = 0;
    }
}

// lifecycle-exempt: takes net::Role (shared.cpp holds no Session*); also invoked by coop_cmds.cpp joinsim test
void on_player_join(net::Role role)
{
    if (net::reset_on_join(role == net::Role::Host, g_join_keep_fix))
        on_session_change(); // the host: the newcomer gets the totals at once
}

void on_session_end()
{
    if (!g_reset_fix)
        return;
    g_last_stage_mode = 0;
    g_cause_sums.clear();
    g_food_vis_delta = 0.f;
    g_food_pending.cancel();
    g_food_last_deferred = false;
    for (auto& r : g_res) {
        r.have = false;
        r.led.reset();
        r.acked.clear();
        r.ack_dirty = false;
        r.owed = 0;
        r.owed_world = 0;
        r.owed_epoch = 0;
        r.causes.clear();
        r.applied = 0;
        r.passive = 0;
    }
}
LIFECYCLE_HOOK("shared.session", lifecycle::kSessionEnd, -14, [](const lifecycle::Ctx&) { on_session_end(); }, false); // C2 (BUG-1141): end_session
// BUG-1682 (#2): reset unscoped owed deltas and guest ledgers on world change so resources never leak across saves.
WORLD_STATE("shared.world", &g_reset_fix,
            [] {
                g_last_stage_mode = 0;
                g_cause_sums.clear();
                g_food_vis_delta = 0.f;
                g_food_pending.cancel();
                g_food_last_deferred = false;
                for (auto& r : g_res) {
                    r.have = false;
                    r.led.reset();
                    r.owed = 0;
                    r.owed_world = 0;
                    r.owed_epoch = 0;
                    r.causes.clear();
                    r.applied = 0;
                    r.passive = 0;
                }
            },
            []() -> size_t {
                size_t n = g_food_pending.active() ? 1 : 0;
                for (auto& r : g_res)
                    n += (r.owed != 0 ? 1 : 0) + r.led.in_flight.size() + (r.led.pending != 0 ? 1 : 0);
                return n;
            });

// BUG-2201: retire display-only notice batches, throttle timestamps, and unsent wire causes for a departing or
// newly assigned player slot without touching the shared balance or ledger accounting.
static void retire_slot_causes(uint8_t id)
{
    for (auto it = g_cause_sums.begin(); it != g_cause_sums.end();) {
        if ((it->first >> 16) == id)
            it = g_cause_sums.erase(it);
        else
            ++it;
    }
    for (auto& r : g_res)
        r.causes.erase(id);
}

void on_player_leave(uint8_t id)
{
    retire_slot_causes(id);
    for (auto& r : g_res)
        r.acked.erase(id); // the id is given to the next newcomer, whose sequence starts at 1
}
LIFECYCLE_HOOK("shared.leave", lifecycle::kPlayerLeave, -50, [](const lifecycle::Ctx& c) { on_player_leave(c.player); }, false);
LIFECYCLE_HOOK(
    "shared.join_causes", lifecycle::kPlayerJoin, -50,
    [](const lifecycle::Ctx& c) {
        if (c.player != 0xFF)
            retire_slot_causes(c.player);
    },
    false);

void tick(net::Session& s, uint32_t mode, double now, bool elsewhere)
{
    const uint32_t real_mode = mode;
    if (now < g_away_until)
        mode = modes::kEditor; // tests: an editor visit as the tick sees it
    g_mode = mode;
    if (is_stage_mode(mode))
        g_last_stage_mode = mode;
    else if (mode == modes::kMenu)
        g_last_stage_mode = 0;
    g_hold = g_elsewhere_fix && elsewhere && s.role() == net::Role::Client;
    if (s.role() == net::Role::None) {
        g_cause_sums.clear();
        on_session_end(); // nothing changed offline is ever reported to a host (BUG-0049)
        return;
    }
    if (g_reset_fix && s.role() == net::Role::Client && !s.connected()) {
        g_cause_sums.clear();
        on_session_end(); // joining: wait for WELCOME and the host's first total
        return;
    }
    flush_causes(now);
    for (auto& r : g_res) {
        double v;
        if (g_away_due && now >= g_away_until && r.name == g_away_name && r.mode == real_mode && r.get(v)) {
            g_away_due = false; // tests: the purchase in the first frame back from the editor
            r.set(v + g_away_change);
            H->log(M, SK_INFO, "shared %s: the test's purchase %+.1f in the first frame back (synced=%d)", r.name, g_away_change,
                   (int)r.have);
        }
        if (own_budget(r)) { // paused: unsent changes stay with the player (space_rivalry.cpp splits)
            r.have = false;
            r.passive = 0;
            r.led.reset();
            continue;
        }
        if (r.mode != mode || !get_now(r, v, now)) {
            // BUG-0692: a guest out of the mode (an editor) keeps its sync state while the stage's world is the same
            if (!(g_mode_keep_fix && s.role() == net::Role::Client && r.have && r.mode != mode &&
                  game::stage_epoch(r.mode) == r.epoch)) {
                if (r.have && g_away_due)
                    H->log(M, SK_INFO, "shared %s: sync state dropped out of its mode (test)", r.name);
                r.have = false;
                r.passive = 0;
            }
            continue;
        }
        if (g_mode_keep_fix && s.role() == net::Role::Client && r.have && game::stage_epoch(r.mode) != r.epoch) {
            r.have = false; // another world of the stage: wait for the host's total
            r.led.reset();  // BUG-1682 (#2): drop pending/in-flight deltas from the previous world
        }
        if (net::should_defer_res_broadcast(r.id, g_food_pending.active())) {
            if (!g_food_pending_queued && H) {
                g_food_pending_queued = true;
                H->run_outside_frame(food_add_task, nullptr);
            }
            continue; // wait for deferred cTribe_AddFood outside Present() before sampling food delta
        }
        if (s.role() == net::Role::Host && r.owed != 0 && !g_hold) { // BUG-0691: pay what was acked while away
            uint32_t cur_w = modes::current_world();
            uint32_t cur_ep = game::stage_epoch(r.mode);
            if ((r.owed_world && cur_w && r.owed_world != cur_w) ||
                (r.owed_epoch && cur_ep && r.owed_epoch != cur_ep)) {
                H->log(M, SK_INFO, "shared %s %+.1f owed dropped (world %08X -> %08X, epoch %u -> %u, BUG-1682/BUG-2209)",
                       r.name, r.owed, r.owed_world, cur_w, r.owed_epoch, cur_ep);
                r.owed = 0;
                r.owed_world = 0;
                r.owed_epoch = 0;
                r.causes.clear();
            } else {
                const double to_pay = r.owed;
                double applied_now = 0.0, cause_unused = 0.0;
                ApplyFoodResult ar = add_counted_host(r, v, to_pay, applied_now, cause_unused, true);
                if (ar == ApplyFoodResult::Failed)
                    continue; // keep r.owed intact and hold broadcast until game can accept it
                r.applied += applied_now; // BUG-1009 / BUG-2209: what the game actually took
                H->log(M, SK_INFO, "shared %s %+.1f owed to the guests %s", r.name, to_pay,
                       ar == ApplyFoodResult::Deferred ? "deferred" : "paid");
                r.owed = 0;
                r.owed_world = 0;
                r.owed_epoch = 0;
                if (ar == ApplyFoodResult::Applied)
                    g_owed_paid++;
                if (net::should_defer_res_broadcast(r.id, g_food_pending.active()))
                    continue;
                if (!r.get(v))
                    continue;
            }
        }
        if (g_hold) { // BUG-0231: another world: its value is not the pack's; the ledger waits
            r.have = false;
            r.led.pause();
            continue;
        }
        if (s.role() == net::Role::Host) {
            // broadcast the total when it changed (and once per 2 s as a safety net)
            if (!r.have || r.ack_dirty || std::fabs(v - r.synced) > 1e-3 || now - r.last_send > 2.0) {
                net::Writer w;
                wire::shared_res::Res msg;
                msg.id = r.id;
                msg.v = v;
                if (g_floor_fix) { // older guests stop reading here
                    msg.has_acks = true;
                    for (auto& [id, seq] : r.acked)
                        msg.acks.push_back({id, seq});
                    if (g_cause_fix && r.have) { // BUG-0696: whose changes these are (older guests stop before)
                        double own = net::host_own_cause(v, r.synced, r.applied, r.passive); // BUG-1236
                        if (std::fabs(own) >= kCauseMin)
                            r.causes[0] += own;
                        msg.has_causes = true;
                        for (auto& [id, c] : r.causes) // (the struct sends the first 16)
                            msg.causes.push_back({id, c});
                    }
                }
                msg.write(w);
                r.causes.clear();
                r.applied = 0;
                r.passive = 0;
                r.ack_dirty = false;
                s.broadcast_reliable(net::MSG_RES, w);
                r.synced = v;
                r.have = true;
                r.last_send = now;
            }
            continue;
        }
        // guest: whatever changed locally since the last host total is our own earning/spending
        // (`coop.fix res.guest_send off`: nothing is sent, the host's next total undoes it: the twin of the
        // tests of a guest's earning in its own game, e.g. space_store, BUG-0199)
        if (!r.have || !g_guest_send)
            continue; // wait for the first total from the host
        double d = v - r.synced;
        if (std::fabs(d) > 1e-3) {
            r.led.pending += d;
            r.synced = v;
        }
        if (r.led.pending != 0 && now - r.last_send > 0.25) {
            net::Writer w;
            wire::shared_res::ResAdd msg;
            msg.id = r.id;
            msg.v = r.led.pending;
            uint32_t seq = r.led.send();
            if (g_floor_fix) { // older hosts stop reading before it
                msg.has_seq = true;
                msg.seq = seq;
            } else
                r.led.in_flight.clear();
            msg.write(w);
            s.send_reliable_to(0, net::MSG_RES_ADD, w);
            r.last_send = now;
        }
    }
}

void on_message(net::Session& s, uint8_t type, uint8_t from, net::Reader& rd)
{
    // decode first (wire/shared_res.h); the cut ack list of a MSG_RES is refused where it was before (below)
    wire::shared_res::Res res;
    wire::shared_res::ResAdd add;
    bool is_res = type == net::MSG_RES; // (else MSG_RES_ADD: the dispatch hands only these two here)
    bool full = is_res ? res.read(rd) : add.read(rd);
    if (is_res ? !res.head_ok : !full)
        return;
    uint8_t id = is_res ? res.id : add.id;
    double v = is_res ? res.v : add.v;
    // BUG-1750: reject NaN/Inf on both MSG_RES and MSG_RES_ADD before touching game state or r.spent/r.gained
    if (!std::isfinite(v))
        return;
    for (auto& r : g_res) {
        if (r.id != id)
            continue;
        if (own_budget(r))
            return; // a total or a change sent before the switch to rivals mode: not shared any more
        if (type == net::MSG_RES_ADD && s.role() == net::Role::Host) {
            // BUG-1750: require matching stage mode (or same-stage editor/load/Space GA for owed) and sender in host's world
            const bool mode_ok = is_stage_mode(g_mode)
                                     ? (r.mode == g_mode)
                                     : (((g_mode == modes::kEditor || g_mode == modes::kEdit || g_mode == modes::kLoad) &&
                                         r.mode == g_last_stage_mode) ||
                                        (g_mode == modes::kScenario && g_last_stage_mode == modes::kSpace &&
                                         r.mode == modes::kSpace));
            if (!mode_ok || own_world::peer_elsewhere(from))
                return;
            // BUG-2014: reject duplicate/replayed seq already acknowledged for this guest.
            if (add.has_seq) {
                if (auto it = r.acked.find(from); it != r.acked.end() && (int32_t)(add.seq - it->second) <= 0)
                    return;
            }
        }
        if (r.mode == modes::kSpace && type == net::MSG_RES && s.role() == net::Role::Client && rivalry::merge_pending())
            return; // BUG-1414: our own budget merges first (space_rivalry.cpp); the host sends its total again within 2 s
        double cur;
        const double t = H ? H->time_seconds() : 0;
        const uint32_t live_mode = game::mode_id();
        const bool host_away_mode = (type == net::MSG_RES_ADD && s.role() == net::Role::Host && live_mode != r.mode);
        if (host_away_mode || !get_now(r, cur, t)) {
            if (!(g_owed_fix && type == net::MSG_RES_ADD && s.role() == net::Role::Host))
                return;
            // BUG-0691 / BUG-2209: the host's game cannot hold the change now (editor, load, menu): account as owed BEFORE ack.
            const double dcap = res_delta_cap(r);
            if (std::isfinite(v) && std::fabs(v) <= dcap) {
                const bool in_editor = (live_mode == modes::kEditor || live_mode == modes::kEdit);
                const uint32_t owed_ep = (in_editor || live_mode == r.mode) ? game::stage_epoch(r.mode) : 0u;
                double applied_v = add_host_owed(r, v, modes::current_world(), owed_ep);
                r.causes[from] += applied_v;
                say_cause(s, r, from, applied_v);
                (applied_v > 0 ? r.gained : r.spent) += applied_v;
            }
            if (add.has_seq) {
                r.acked[from] = add.seq;
                r.ack_dirty = true;
            }
            H->log(M, SK_INFO, "shared %s %+.1f from player %u owed (the game cannot hold it now)", r.name, v, from);
            return;
        }
        if (type == net::MSG_RES && s.role() == net::Role::Client) {
            if (g_join_hold_fix && g_elsewhere_fix && !g_hold &&
                (coop_core::guest_elsewhere() || coop_core::guest_space_other())) { // BUG-1371: elsewhere already
                g_hold = true;
                if (g_join_held++ < 4)
                    H->log(M, SK_INFO, "shared %s: the host's total %.1f arrived before a tick knew this game plays another world: held (BUG-1371)",
                           r.name, v);
            }
            if (!r.led.take_total(g_hold)) {
                g_held_totals++;
                return; // BUG-0231: the guest plays another world
            }
            if (!g_floor_fix) { // before BUG-0106: only the unsent change is kept
                const double target = v + r.led.pending;
                if (r.id == 1)
                    apply_food_impl(target, false, FoodPendingKind::GuestTarget);
                else
                    r.set(target);
                r.synced = (r.id == 1 && g_food_last_deferred) ? cur : target;
                r.have = true;
                return;
            }
            if (g_join_keep_fix && r.have)
                r.led.fold(cur, r.synced); // a change since the last tick is ours, not undone
            // keep changes made since our last report and those the host has not counted yet
            bool has_ack = false;
            uint32_t ack = 0;
            if (res.has_acks) {
                for (auto& [pid, q] : res.acks)
                    if (pid == s.my_id()) {
                        has_ack = true;
                        ack = q;
                    }
                if (!full)
                    return; // a cut ack list
                if (g_cause_fix && res.has_causes) { // BUG-0696: whose changes moved the total
                    for (auto& [pid, c] : res.causes)
                        if (std::isfinite(c))
                            say_cause(s, r, pid, c);
                }
                if (!has_ack) { // the host counted nothing of ours in this session yet
                    has_ack = true;
                    ack = r.led.next_seq - 1 - (uint32_t)r.led.in_flight.size();
                }
            }
            double shown = r.led.shown(v, has_ack, ack);
            if (r.id == 1)
                apply_food_impl(shown, false, FoodPendingKind::GuestTarget);
            else
                r.set(shown);
            double got;
            // BUG-2208: keep r.synced at the physical game value while bundle creation is deferred so unrealized food
            // is never folded as a local spend by a subsequent MSG_RES before food_add_task runs.
            r.synced = (r.id == 1 && g_food_last_deferred) ? cur : (r.get(got) ? got : shown);
            r.have = true;
            r.epoch = game::stage_epoch(r.mode); // BUG-0692: the world this sync state is of
            if (g_away_due)
                H->log(M, SK_INFO, "shared %s: a host total %.1f taken (test)", r.name, v);
        } else if (type == net::MSG_RES_ADD && s.role() == net::Role::Host) {
            // BUG-2209: account accepted food once as applied or owed BEFORE acknowledging the guest sequence.
            bool accounted = true;
            if (std::isfinite(v) && std::fabs(v) <= res_delta_cap(r)) {
                const bool use_owed =
                    (net::host_food_add_mode(r.id, g_food_pending.active()) == net::HostFoodAddMode::AccumulateOwed) ||
                    (g_owed_fix && r.owed != 0.0);
                if (use_owed) {
                    double applied_v = add_host_owed(r, v, modes::current_world(), game::stage_epoch(r.mode));
                    r.causes[from] += applied_v;
                    say_cause(s, r, from, applied_v);
                    (applied_v > 0 ? r.gained : r.spent) += applied_v;
                } else {
                    double applied_now = 0.0, cause_v = 0.0;
                    ApplyFoodResult ar = add_counted_host(r, cur, v, applied_now, cause_v, false);
                    if (ar == ApplyFoodResult::Failed) {
                        if (g_owed_fix) {
                            double applied_v = add_host_owed(r, v, modes::current_world(), game::stage_epoch(r.mode));
                            r.causes[from] += applied_v;
                            say_cause(s, r, from, applied_v);
                            (applied_v > 0 ? r.gained : r.spent) += applied_v;
                        } else {
                            accounted = false;
                        }
                    } else {
                        r.applied += applied_now;
                        r.causes[from] += cause_v;
                        say_cause(s, r, from, cause_v); // BUG-0696: on the host at once
                        (v > 0 ? r.gained : r.spent) += v; // tests: what the guests changed
                    }
                }
            }
            if (accounted && add.has_seq) {
                r.acked[from] = add.seq;
                r.ack_dirty = true;
            }
            H->log(M, SK_INFO, "shared %s %+.1f from player %u", r.name, v, from);
        }
        return;
    }
}

std::string brief()
{
    std::string out;
    char b[64];
    for (auto& r : g_res) {
        double v;
        if (r.mode != g_mode || !r.get(v))
            continue;
        snprintf(b, sizeof b, "%s%s=%.0f%s", out.empty() ? "" : " ", r.name, v, r.have ? "" : "(unsynced)");
        out += b;
    }
    return out;
}

std::string status()
{
    std::string out;
    char b[256];
    for (auto& r : g_res) {
        double v;
        // only this mode's resources: in Space the player cCivilization still exists and its
        // money would show up as a second "money" line (and take debug_add's money)
        if (r.mode != g_mode || !r.get(v))
            continue;
        double fl = 0;
        for (auto& e : r.led.in_flight)
            fl += e.v;
        snprintf(b, sizeof b, "shared %s=%.1f synced=%d pending=%.1f in_flight=%.1f from_guests=+%.0f/%.0f held=%d/%u join_held=%u created=%u owed=%.1f/%u causes=%u passive=%.0f/%u\n",
                 r.name, v, r.have, r.led.pending, fl, r.gained, r.spent, (int)r.led.held, g_held_totals, g_join_held,
                 g_food_created, r.owed, g_owed_paid, g_causes_shown, r.passive_total, r.passive_ticks);
        out += b;
    }
    return out.empty() ? "no shared resources in this mode\n" : out;
}

std::string fix(const std::string& name, int on)
{
    bool* f = name == "reset" ? &g_reset_fix : name == "floor" ? &g_floor_fix : nullptr;
    if (!f)
        return "usage: coop.res fix reset|floor [0|1]\n";
    if (on >= 0)
        *f = on != 0;
    return "shared fix " + name + " " + (*f ? "on" : "off") + "\n";
}

void set_feed(std::function<void(const std::string&)> f) { g_feed = std::move(f); }

void note_passive(uint8_t res_id, double delta)
{
    if (!std::isfinite(delta) || delta == 0.0)
        return;
    for (auto& r : g_res) {
        if (r.id != res_id)
            continue;
        r.passive_total += delta;
        r.passive_ticks++;
        if (r.have) // unsynced: the next first total carries it without causes
            r.passive += delta;
        return;
    }
}

std::string test_knob(const std::string& what, double secs, const std::string& name, double change)
{
    double t = H ? H->time_seconds() : 0;
    if (what == "block") {
        g_block_until = t + secs;
        return "shared: resources unreadable for " + std::to_string(secs) + " s\n";
    }
    if (what == "away") {
        g_away_until = t + secs;
        g_away_name = name;
        g_away_change = change;
        g_away_due = !name.empty();
        return "shared: an editor's mode for " + std::to_string(secs) + " s, then " + name + " " + std::to_string(change) + "\n";
    }
    return "usage: coop.res block <s> | coop.res away <s> [<name> <change>]\n";
}

bool debug_add(const std::string& name, double v, std::string& err)
{
    for (auto& r : g_res) {
        double cur;
        if (name == r.name && r.mode == g_mode && r.get(cur)) {
            r.set(cur + v);
            return true;
        }
    }
    err = "no shared '" + name + "' here";
    return false;
}

} // namespace shared
