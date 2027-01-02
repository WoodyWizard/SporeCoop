// Space feature "trade" (MSG_SPACE kinds 70..79): tool gifts and spice trade between players
// (docs/09-coop-design.md "Space 0.7", features 3 and 5; game knowledge: docs/re/space.md 7.7, 12).
//
// Tool gifts: the F9 Space page lists the consumable tools of the cargo hold (bombs,
// terraforming charges, colony tools, monoliths...) with "Give N to <partner>". The charges leave
// the giver's tool at once (cPlayerInventory::TakeItem, the game's own split of a tool's ammo) and
// go to the partner, who gets them on the same tool (AddAmmo, clamped at the tool's maximum) or on
// a new one (AddItemByKey, the way mission rewards come). What does not fit comes back.
//
// Spice trade: at a star where a partner has a colony (the roster of space_map.h), the page offers
// to sell the spice of the cargo hold to that colony at twice its market value. Money is one
// shared budget by default, so the galaxy pays that price (an export bonus: the seller's game adds
// it, the shared budget carries it to everybody) and the partner's colony gets the spice: it lands
// in the partner's cargo hold, to resell or use. In rivals mode (own budgets) the seller offers the
// spice at 1.5x its value and the partner pays it from their own budget after accepting on their
// page. The receiver of a gift, a sale or an offer decides (adds it or not, pays or not) and
// answers; the sender keeps what is on its way and gives it back on a "no" or when the partner
// leaves before answering.
#include <windows.h>
#include <shlobj.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "game.h"
#include "gamefixes.h"
#include "lifecycle.h"
#include "modes.h"
#include "net/protocol.h"
#include "net/validate.h"
#include "own_world.h"
#include "player_life.h"
#include "space_ext.h"
#include "space_logic.h"
#include "space_map.h"
#include "space_rivals.h"
#include "space_trade.h"
#include "sporekit_game.hpp"
#include "space_kept.h"
#include "wire/space_trade.h"
#include "fixes.h"
#include "modsdk_hooks.h"


using skg::cdecl_call;
using skg::thiscall;
using skg::vcall;

namespace spacetrade {

enum Kind : uint8_t {
    K_TOOL = 70,       // {to, id, key[3], n, name}: tool charges for `to`
    K_TOOL_ACK = 71,   // {to, id, accepted, back}: the receiver kept `accepted`, `back` returns
    K_SELL = 72,       // {to, id, planet, key[3], n, price, name}: spice sold to `to`'s colony (export bonus)
    K_SELL_ACK = 73,   // {to, id, accepted}: spice taken (the seller is paid for these), the rest returns
    K_OFFER = 74,      // rivals: {to, id, planet, key[3], n, price, name}: an offer `to` may accept
    K_OFFER_ACK = 75,  // rivals: {to, id, accepted, reason}: accepted = paid and taken, 0 = declined
    K_OFFER_CANCEL = 76, // rivals: {to, id}: the seller withdraws (the receiver answers with a decline)
    // BUG-0678: a guest's own inventory across a rejoin or a reload (see "own inventory" below)
    K_INV = 77,        // guest -> host {to 0, serial, fresh u8, inventory}: what my cargo hold has now
    K_INV_KEPT = 78,   // host -> guest {to, serial, inventory}: your own inventory, kept since you were here
    K_INV_DONE = 79,   // guest -> host {to 0, serial, restored u16, failed u16}: applied (or not needed)
};

constexpr uint32_t kToolType = 0x707459F0; // cSpaceToolData::TYPE (Cast)
constexpr uint32_t kTradingGroup = 0x034D97FA; // spacetrading~
constexpr uint32_t kPropCost = 0x034F1A4A;     // spacetrading~ value of a commodity (float)
constexpr uint32_t kTuneSpicePrice = 0x1C2E590D; // difficulty tuning: commodity price multiplier
constexpr uint32_t kMsgInventoryChanged = 0x057F3749; // posted by AddItem / TakeItem: the palettes refresh
constexpr double kSalePremium = 2.0, kOfferPremium = 1.5;
constexpr int kSaleStep = 10, kDemand = 30;   // a partner colony buys up to kDemand units ...
constexpr double kDemandWindow = 600.0;        // ... per 10 minutes
constexpr size_t kMaxOffers = 16;             // partners' offers waiting for an answer
constexpr double kOfferLife = 120.0;           // an unanswered offer is declined after 2 minutes

static const SkHost* H;
static SkMod* M;
static uintptr_t a_SpaceGame, a_AddItemByKey, a_AddAmmo, a_ConsumeAmmo, a_Trading, a_CreateTrading, a_AddMoney,
    a_PlayerEmpire, a_PropMgr, a_GetFloat, a_Tune, a_MessageMgr, a_BadgeRank, a_PlayerUFOGet, a_ToolMgr, a_LoadTool,
    a_GetTool, a_CalcMaxTravelDistance, a_GetUpgradeID, a_KeyVecPushBack;

// Verified EP1 VAs (SporebinEP1/SporeApp.exe dc04aee5, rebased via H->rebase in init()):
// - cSPSimulatorPlayerUFO::CalcMaxTravelDistance = 0x00FFC580 (thiscall void(cSPSimulatorPlayerUFO*), plain ret
//   at 0x00FFC688/0x00FFC690; prologue 56 57 8B F9 E8 E7 64 00 00 85 C0; scans all 11 Interstellar Drive keys
//   0x016DBB14..0x016DBA9C via inv vt+0x68 and refreshes raw cSpaceToolData* mHandler at [this+0x1C]; called
//   lazily by ScaledTravelTime 0x00FFC6A0 at 0x00FFC6AF only when [esi+0x1C] == 0).
// - cSpaceToolData::GetUpgradeID = 0x0104BE90 (thiscall uint32_t*(cSpaceToolData*, uint32_t out[3]), ret 4;
//   bytes 8B 91 90 01 00 00 8B 44 24 04 89 10 ...; copies prerequisite ResourceKey from [tool+0x190..+0x198];
//   called by cPlayerInventory::AddToInventory 0x00FF4780 at 0x00FF47B4 and 0x00FF47E0).
// - mUpgradedToolIds push_back = 0x004E1A10 (thiscall void(void* keyVec, const uint32_t key[3]), ret 4;
//   prologue 55 8B EC 83 EC 10 89 4D F4; called by cPlayerInventory::AddToInventory at 0x00FF48E2 on inv+0x74).
constexpr uintptr_t kEP1_PlayerUFO_CalcMaxTravelDistance = 0x00FFC580u;
constexpr uintptr_t kEP1_ToolData_GetUpgradeID = 0x0104BE90u;
constexpr uintptr_t kEP1_KeyVec_PushBack = 0x004E1A10u;

template <typename T>
static T& F(void* p, uintptr_t off) { return *(T*)((uint8_t*)p + off); }

using Key = wire::Key3; // the payloads: wire/space_trade.h (C6)
namespace tw = wire::space_trade;

// ---------------- state ----------------
struct Out {               // something of ours on its way to a partner
    uint32_t id;
    uint8_t kind;          // K_TOOL, K_SELL, K_OFFER
    uint8_t to;
    Key key;
    int n, price;
    uint32_t planet;
    std::string name;
    double t;
    bool cancel_sent = false;
    void* emp = nullptr;   // BUG-0058: the player's cEmpire it was taken from (a load makes a new one)
    uint32_t saves = 0;    // spaceext::saves() when it was taken
    spacelogic::WorldTag tag; // BUG-0225: the Space world and save file it was taken from
    // BUG-0542: the reliable message that carried it ([rel_lo, rel_hi) on the connection it went
    // out on) and whether the partner's side acknowledged it (then it arrived: the receiver adds a
    // gift or a sale at once, only an offer waits for a click)
    bool rel_marked = false, delivered = false;
    uint16_t rel_lo = 0, rel_hi = 0;
};
// BUG-0058: what comes back while we are not in Space (an editor, the menu, a load) waits here and
// is paid once we are back in Space. Before, the refund ran at once (outside Space: "no room, lost",
// or into an inventory the mod did not know to be valid) and a session end outside Space dropped
// everything on its way. `coop.space trade refundfix 0` restores that (tests).
struct Owed {
    Out o;
    int n;
    std::string why;
    bool check_rank = false;
    bool rivals = false;
};
static std::vector<Owed> g_owed;
static bool g_refund_fix = true;
COOP_FIX("trade.refund", "BUG-0058", g_refund_fix, "space: gifts that come back outside Space wait until Space");
static bool g_away;        // tests: the feature acts as outside Space (no inventory), BUG-0058
// BUG-1034: a gift (K_TOOL) or a sale (K_SELL) that reaches a rejoined guest while its kept hold is still to come
// (inv_restore_pending: up to 20 s after its fresh hold went) went into the host's copy of the hold, which the restore
// (apply_inv) then replaced: the item was lost in both games (the sender was told it was taken). Now such a message
// waits here and is handled (added and answered) once the restore is done; an offer is not accepted in that window.
// Off: added at once (0.7.13).
static bool g_own_hold_fix = true;
COOP_FIX("space.trade_own_hold", "BUG-1937", g_own_hold_fix, "space: never sell or give items from the temporary copy of another player's hold");
static bool g_wait_restore_fix = true;
COOP_FIX("space.trade_wait_restore", "BUG-1034", g_wait_restore_fix,
         "space: a gift or a sale reaching a rejoined guest before its own cargo hold is back waits for it");
static bool g_full_hold_fix = true;
COOP_FIX("space.trade_full_hold", "BUG-1938", g_full_hold_fix, "space: return gifts and sales that cannot wait for the cargo restore");
static spacekept::HeldQueue g_waiting; // the whole payloads (C5: space_kept.h)
// BUG-1415 (audit SPC-8): BUG-1034 held only this file's gifts and sales. Other grants into the hold in that window
// (a partner's gift spice K_GIFT, a mission's reward tools K_MISSION, a contract's reward tool, Steve's gift of the
// finale) went into the host's copy and apply_inv took them out again: lost, the Staff of Life for good (its flag
// stays set). Now they ask spaceext::hold_grants() and wait (owed, queued) until the restore is done.
// `coop.fix space.grant_wait_restore off`: given at once (0.7.16).
static bool g_grant_wait_fix = true;
COOP_FIX("space.grant_wait_restore", "BUG-1415", g_grant_wait_fix,
         "space: gift spice, mission and contract reward tools and Steve's gift reaching a rejoined guest wait for its own cargo hold");
static uint32_t g_grant_waits; // tests: frames a grant was told to wait
static uint32_t g_offer_waits;
static bool inv_restore_pending();
static bool g_restore_hold; // tests (BUG-1034): the guest's restore waits (no own record, K_INV_KEPT not taken)
static int g_hold;         // tests: 1 do not answer gifts (the answer is still on its way); 2 add
                           // gifts and sales but do not answer (BUG-0542), 3 hold the next gift before transport (BUG-1925)
// BUG-0542: the own session ends with a gift or a sale on its way: what the partner's side had
// acknowledged arrived (the receiver keeps it) and does not come back, which doubled it. Off: all
// of it comes back (before).
static bool g_delivered_fix = true;
COOP_FIX("trade.delivered", "BUG-0542", g_delivered_fix, "space: a gift the partner had received does not come back when the session ends");
// BUG-0832: such a delivered sale was paid (the export bonus) only when the seller was in Space at that moment: a
// seller in an editor or an adventure got nothing. The payment is owed now and paid in the first Space frame of the
// same game (the world tag of the sale, as refunds are). `coop.fix trade.sale_owed off`: not paid (0.7.12).
static bool g_sale_owed_fix = true;
COOP_FIX("trade.sale_owed", "BUG-0832", g_sale_owed_fix,
         "space: a spice sale that arrived is paid when the seller was out of Space at the session end");
struct OwedSale {
    int total, n;
    std::string name;
    spacelogic::WorldTag tag;
};
static std::vector<OwedSale> g_owed_sales;
static uint32_t g_sales_owed, g_sales_owed_paid, g_sales_owed_dropped;
// BUG-1485 (audit SPC-6): the payment of a sale (K_SELL_ACK) or of a Rivals offer (K_OFFER_ACK, up to 2 minutes after it
// went) went into the game at once (AddMoney on GetPlayerEmpire): lost while the seller was loading (no cEmpire), or
// put into another Space world (a load, a Space save of its own) since the spice was taken. Refunds of the same offer
// were owed already (refund(), BUG-0058 / BUG-0225). Now the payment is owed too unless the seller is in Space in the
// world the spice came from (spacelogic::sale_pays_now), and paid by the owed-sales path of BUG-0832 (by the world tag).
// `coop.fix trade.sale_pay_world off`: paid at once (0.7.16.1).
static bool g_sale_pay_world_fix = true;
COOP_FIX("trade.sale_pay_world", "BUG-1485", g_sale_pay_world_fix,
         "space: a sale's or an offer's payment reaching a seller outside Space or in another Space world waits for the world it came from");
static uint32_t g_pay_owed;
// BUG-1491 (audit SPC-17): a receiver with a full offer list (kMaxOffers) dropped a new offer without an answer, and a
// Withdraw of an offer it did not hold got none either: the seller's spice stayed held until the partner left or the
// session ended. Now the receiver declines both (K_OFFER_ACK got 0), and the seller takes back an offer that no answer
// came for within the receiver's own offer life plus a margin (a 0.7.16.1 receiver). `coop.fix trade.offer_answer off`:
// 0.7.16.1.
static bool g_offer_answer_fix = true;
COOP_FIX("trade.offer_answer", "BUG-1491", g_offer_answer_fix,
         "space rivals: an offer the partner can not hold is declined, and one never answered comes back");
static uint32_t g_offers_declined_full, g_cancel_unknown, g_offers_unanswered;
static size_t g_offer_limit = kMaxOffers; // tests (BUG-1491): `coop.space trade offerlimit <n>`
static double g_offer_life = kOfferLife;  // tests (BUG-1485): `coop.space trade offerlife <s>` (both games of a test)
static bool g_rank_refund_fix = true;
COOP_FIX("trade.rank_refund", "BUG-1930", g_rank_refund_fix, "space: return a declined tool to its original owner regardless of rank");
static bool g_offer_alliance_fix = true;
COOP_FIX("trade.offer_alliance", "BUG-1920", g_offer_alliance_fix, "space: end open spice offers when the alliance ends");
// BUG-1972: a settings change can overtake a sale or its reply. The disabled
// feature still has to refuse incoming orders and settle existing reservations.
static bool g_off_refund_fix = true;
COOP_FIX("trade.off_refund", "BUG-1972", g_off_refund_fix,
         "space: disabling trade declines open offers and preserves refunds for orders already sent");
static bool trade_disabled() { return g_off_refund_fix && !spaceext::feature_allowed("trade"); }

static uint32_t g_kept_at_end;
// BUG-2015: Bounded deduplication of recently applied K_TOOL / K_SELL ids so duplicate packets cannot
// double-grant tool charges or double-consume colony demand.
constexpr size_t kMaxAppliedTradeIds = 256;
static std::set<uint64_t> g_applied_trade_set;
static std::deque<uint64_t> g_applied_trade_ring;
static uint64_t applied_trade_key(uint8_t origin, uint8_t kind, uint32_t id)
{
    return ((uint64_t)origin << 40) | ((uint64_t)kind << 32) | (uint64_t)id;
}
static bool note_applied_trade(uint8_t origin, uint8_t kind, uint32_t id)
{
    uint64_t k = applied_trade_key(origin, kind, id);
    if (!g_applied_trade_set.insert(k).second)
        return false;
    g_applied_trade_ring.push_back(k);
    if (g_applied_trade_ring.size() > kMaxAppliedTradeIds) {
        g_applied_trade_set.erase(g_applied_trade_ring.front());
        g_applied_trade_ring.pop_front();
    }
    return true;
}
static SlotGenerations g_slot_gens; // BUG-2212: monotonic session and per-slot incarnations
static uint8_t g_sel_to = 0xFF;     // the partner gifts go to

static void on_slot_lifecycle(const lifecycle::Ctx& c)
{
    if (c.player < net::kMaxPlayers) {
        g_slot_gens.on_player_event(c.player);
        if (g_sel_to == c.player)
            g_sel_to = 0xFF;
    }
}
LIFECYCLE_HOOK("space_trade.slot_gen", lifecycle::kPlayerJoin | lifecycle::kPlayerLeave, -10, on_slot_lifecycle, false);

PLAYER_STATE(
    "space_trade_applied",
    [](uint8_t id) {
        g_slot_gens.on_player_event(id);
        if (g_sel_to == id)
            g_sel_to = 0xFF;
        for (auto it = g_applied_trade_set.begin(); it != g_applied_trade_set.end();)
            it = ((uint8_t)(*it >> 40) == id) ? g_applied_trade_set.erase(it) : std::next(it);
        g_applied_trade_ring.erase(
            std::remove_if(g_applied_trade_ring.begin(), g_applied_trade_ring.end(),
                           [id](uint64_t k) { return (uint8_t)(k >> 40) == id; }),
            g_applied_trade_ring.end());
    },
    [](uint8_t id) -> size_t {
        size_t n = 0;
        for (uint64_t k : g_applied_trade_set)
            if ((uint8_t)(k >> 40) == id)
                n++;
        return n;
    });
static uint32_t g_owed_paid, g_owed_dropped;
static uint32_t g_owed_kept;        // BUG-0225: owed items kept for another game (as last decided)
static uint32_t g_owed_seen_epoch;  // the world the kept items were last decided in
static double g_owed_seen_t;        // and when (decided again every 2 s or on a new world / item)
static bool g_owed_new;
struct Offer {             // rivals: a partner's offer to us
    uint32_t id;
    uint8_t from;
    Key key;
    int n, price;
    uint32_t planet;
    std::string name;
    double t;
};
static std::vector<Out> g_out;
static std::vector<Offer> g_offers;
static uint32_t g_next_id;
static uint32_t g_sel_tool;        // instance of the selected tool on the page
static spacelogic::ColonyDemandTracker g_demand; // colony PlanetID -> global per-planet demand window (GD-19)
static uint32_t g_gifts_sent, g_gifts_got, g_charges_sent, g_charges_got, g_charges_back, g_sales, g_sold,
    g_bought, g_offers_sent, g_offers_got, g_refunds;
static int64_t g_earned, g_paid;

// ---------------- the game ----------------
static void* inventory()
{
    if (g_away || spaceext::away() || !spaceext::in_space())
        return nullptr;
    void* sg = (a_SpaceGame && skg::readable((void*)a_SpaceGame, 4)) ? *(void**)a_SpaceGame : nullptr;
    if (!skg::readable(sg, 0x44))
        return nullptr;
    void* inv = F<void*>(sg, 0x40);
    return skg::readable(inv, 0x10) ? inv : nullptr;
}

static void* empire()
{
    if (!a_PlayerEmpire || !spaceext::in_space())
        return nullptr;
    void* e = cdecl_call<void*>(a_PlayerEmpire);
    return skg::readable(e, 0xD4) ? e : nullptr;
}
static int money()
{
    void* e = empire();
    return e ? F<int>(e, 0xD0) : 0;
}
struct MoneyTx {
    bool allowed = false;
    int delta = 0;
};

static MoneyTx prepare_money_tx(int n)
{
    void* e = empire();
    if (!e || !a_AddMoney)
        return {false, 0};
    if (n == 0)
        return {true, 0};
    if (modsdk_hooks::has_hooks(SC_HOOK_TRANSACTION)) {
        ScEvTransaction ev{};
        ev.struct_size = static_cast<uint32_t>(sizeof(ev));
        ev.stage = SC_STAGE_SPACE;
        ev.peer_id = static_cast<uint32_t>(spaceext::my_id());
        ev.currency_id = 2u; // sporebucks
        ev.delta = static_cast<int64_t>(n);
        ev.new_balance = static_cast<int64_t>(money()) + static_cast<int64_t>(n);
        ev.is_host = spaceext::is_host() ? 1u : 0u;
        const ScHookResult rc = modsdk_hooks::dispatch(SC_HOOK_TRANSACTION, &ev);
        if (rc == SC_HOOK_BLOCK)
            return {false, 0};
        if (rc == SC_HOOK_MODIFIED)
            n = static_cast<int>(std::clamp<int64_t>(ev.delta, -0x7FFFFFFFll, 0x7FFFFFFFll));
    }
    return {true, n};
}

static bool commit_money_tx(int delta)
{
    void* e = empire();
    if (!e || !a_AddMoney)
        return false;
    if (delta != 0)
        thiscall<void>(a_AddMoney, e, delta);
    return true;
}

static bool add_money(int n)
{
    if (n == 0)
        return true;
    const MoneyTx tx = prepare_money_tx(n);
    if (!tx.allowed)
        return false;
    return commit_money_tx(tx.delta);
}

static void refresh_palettes()
{
    void* mm = a_MessageMgr ? cdecl_call<void*>(a_MessageMgr) : nullptr;
    if (mm)
        vcall<void>(mm, 0x18 / 4, kMsgInventoryChanged, (void*)nullptr, (void*)nullptr, 0); // MessagePost
}

// P0-17: cSPSimulatorPlayerUFO::mHandler (+0x1C) caches a raw non-refcounted cSpaceToolData* to the
// highest owned Interstellar Drive, and kMsgInventoryChanged (0x57F3749) never updates it. Zero it
// before removing items and refresh via CalcMaxTravelDistance() after any drive/inventory change.
static void clear_ufo_drive_cache()
{
    void* ufo_mgr = a_PlayerUFOGet ? cdecl_call<void*>(a_PlayerUFOGet) : nullptr;
    if (ufo_mgr && skg::readable(ufo_mgr, 0x20))
        F<void*>(ufo_mgr, 0x1C) = nullptr;
}

static void refresh_ufo_drive()
{
    void* ufo_mgr = a_PlayerUFOGet ? cdecl_call<void*>(a_PlayerUFOGet) : nullptr;
    if (!ufo_mgr || !skg::readable(ufo_mgr, 0x20))
        return;
    F<void*>(ufo_mgr, 0x1C) = nullptr;
    if (a_CalcMaxTravelDistance)
        thiscall<void>(a_CalcMaxTravelDistance, ufo_mgr);
}

static std::string utf8(const char16_t* s, size_t max = 80)
{
    std::string o;
    for (size_t i = 0; s && s[i] && i < max; i++) {
        uint32_t c = s[i];
        if (c >= 0xD800 && c < 0xE000)
            c = '?';
        if (c < 0x80)
            o += (char)c;
        else if (c < 0x800) {
            o += (char)(0xC0 | c >> 6);
            o += (char)(0x80 | (c & 0x3F));
        } else {
            o += (char)(0xE0 | c >> 12);
            o += (char)(0x80 | ((c >> 6) & 0x3F));
            o += (char)(0x80 | (c & 0x3F));
        }
    }
    return o;
}

// cSpaceInventoryItem (docs/re/space.md 7.7): +0x10 count, +0x14 type, vt+0x18 key, vt+0x28 name
static std::string item_name(void* it)
{
    std::string s = utf8(vcall<const char16_t*>(it, 0x28 / 4));
    if (s.empty()) {
        char b[16];
        snprintf(b, sizeof b, "%08X", vcall<const uint32_t*>(it, 0x18 / 4)[0]);
        s = b;
    }
    return s;
}

static void* as_tool(void* it)
{
    if (!it || F<int>(it, 0x14) != 2)
        return nullptr;
    return vcall<void*>((uint8_t*)it + 0x0C, 0x0C / 4, kToolType); // ISimulatorSerializable Cast
}

// cSpaceToolData: +0x7C charges, +0x1A0 max charges, +0x174 flags (0x20 uses ammo), +0x18 price
constexpr uintptr_t kAmmo = 0x7C, kMaxAmmo = 0x1A0, kFlags = 0x174;

// Ammo tools that are not for giving (docs/re/space.md 14.1): Galactic Adventures captain tools and
// potions, NPC ship weapons, and the archetype / consequence abilities (they recharge on their own
// and belong to one empire's play style). Every other ammo tool (bombs, terraforming charges,
// colony and city tools, monoliths, fireworks, tools of mods) is giftable; tools without charges
// (weapons, drives, scan, abduct, ...) are permanent unlocks and never are.
// GD-62 (BUG-1814): Read local Empire Rank (0..10) from cBadgeManager for superweapon gifting gate.
static int my_empire_rank()
{
    if (!spaceext::in_space() || !a_SpaceGame || !a_BadgeRank)
        return -1;
    void* sg = skg::readable((void*)a_SpaceGame, 4) ? *(void**)a_SpaceGame : nullptr;
    void* bm = (sg && skg::readable(sg, 0x74)) ? F<void*>(sg, 0x70) : nullptr;
    if (!bm || !skg::readable(bm, 0xC0))
        return -1;
    return thiscall<int>(a_BadgeRank, bm);
}

static bool gift_denied_for(uint32_t inst, bool check_receiver_rank, bool riv)
{
    int rank = check_receiver_rank ? my_empire_rank() : spacelogic::kSuperweaponGiftMinRank;
    return spacelogic::is_gift_denied_tool(inst, riv, rank);
}

// Pass 3 (SGA-13): Unified Space Rivals gate across space_trade, space_planets, and space_badges.
static bool is_rivals_mode()
{
    return spaceext::rivals() || spacerivals::active() || spacerivals::stage_rivals_wanted();
}

static bool gift_denied(uint32_t inst, bool check_receiver_rank = false)
{
    return gift_denied_for(inst, check_receiver_rank, is_rivals_mode());
}

struct ToolInfo {
    int index;
    Key key;
    std::string name;
    int ammo, max;
    bool giftable;
};

static std::vector<ToolInfo> tools(bool all = false)
{
    std::vector<ToolInfo> v;
    if (!spaceext::is_host() && own_world::space_other())
        return v;
    void* inv = inventory();
    if (!inv)
        return v;
    int n = vcall<int>(inv, 0x5C / 4);
    for (int i = 0; i < n && i < 256; i++) {
        void* it = vcall<void*>(inv, 0x60 / 4, i);
        void* t = as_tool(it);
        if (!t)
            continue;
        ToolInfo ti;
        ti.index = i;
        memcpy(ti.key.v, vcall<const uint32_t*>(it, 0x18 / 4), 12);
        ti.ammo = F<int>(t, kAmmo);
        ti.max = F<int>(t, kMaxAmmo);
        ti.giftable = (F<uint32_t>(t, kFlags) & 0x20) && !gift_denied(ti.key.v[0]);
        if (!ti.giftable && !all)
            continue;
        if (!all && ti.ammo <= 0)
            continue;
        ti.name = item_name(it);
        v.push_back(std::move(ti));
    }
    return v;
}

static int gift_step(const ToolInfo& t) { return std::min(t.ammo, t.max >= 10 ? 5 : 1); }

// spice of the cargo hold: trading objects (type 4) whose key is one of cSpaceTrading::mSpices
// (+0x20..+0x24, ResourceKeys, filled by BuildSpiceCommodities 0x103C950)
struct SpiceInfo {
    int index;
    Key key;
    std::string name;
    int count;
};

static std::vector<Key> spice_keys()
{
    std::vector<Key> v;
    void* tr = a_Trading && spaceext::in_space() ? cdecl_call<void*>(a_Trading) : nullptr;
    if (!skg::readable(tr, 0x28))
        return v;
    uint8_t* b = F<uint8_t*>(tr, 0x20);
    uint8_t* e = F<uint8_t*>(tr, 0x24);
    size_t bytes = (uintptr_t)e - (uintptr_t)b;
    if (!bytes || bytes > 12 * 64 || bytes % 12 || !skg::readable(b, bytes))
        return v;
    for (uint8_t* p = b; p != e; p += 12) {
        Key k;
        memcpy(k.v, p, 12);
        v.push_back(k);
    }
    return v;
}

static std::vector<SpiceInfo> spices()
{
    std::vector<SpiceInfo> v;
    void* inv = inventory();
    if (!inv)
        return v;
    auto keys = spice_keys();
    int n = vcall<int>(inv, 0x5C / 4);
    for (int i = 0; i < n && i < 256; i++) {
        void* it = vcall<void*>(inv, 0x60 / 4, i);
        if (!it || F<int>(it, 0x14) != 4 || F<int>(it, 0x10) <= 0)
            continue;
        Key k;
        memcpy(k.v, vcall<const uint32_t*>(it, 0x18 / 4), 12);
        bool spice = false;
        for (auto& s : keys)
            spice |= s.v[0] == k.v[0];
        if (spice)
            v.push_back({i, k, item_name(it), F<int>(it, 0x10)});
    }
    return v;
}

// the market value of one unit: spacetrading~ value * the difficulty's price multiplier; NPC stores
// pay that times 0.6..3.0 for the three spices they want and 5% for the others (docs/re/space.md 14.2)
static float spice_value(const Key& k)
{
    void* pm = a_PropMgr ? cdecl_call<void*>(a_PropMgr) : nullptr;
    if (!pm || !a_GetFloat)
        return 0;
    void* pl = nullptr;
    if (!vcall<bool>(pm, 0x2C / 4, k.v[0], k.v[2] ? k.v[2] : kTradingGroup, &pl) || !pl) // GetPropertyList
        return 0;
    float base = 0;
    bool ok = cdecl_call<bool>(a_GetFloat, pl, kPropCost, &base);
    vcall<int>(pl, 0x04 / 4); // Release
    if (!ok || !(base > 0))
        return 0;
    float mult = 1.f;
    void* nm = game::noun_manager();
    void* tune = nm ? F<void*>(nm, 0x74) : nullptr;
    if (tune && a_Tune)
        mult = thiscall<float>(a_Tune, tune, kTuneSpicePrice);
    if (!(mult > 0) || mult > 100)
        mult = 1.f;
    return base * mult;
}

static int unit_price(const Key& k)
{
    int p = (int)std::lround(spice_value(k) * (is_rivals_mode() ? kOfferPremium : kSalePremium));
    if (modsdk_hooks::has_hooks(SC_HOOK_RESOURCE_REGISTER)) {
        ScEvResourceRegister ev{};
        ev.struct_size = static_cast<uint32_t>(sizeof(ev));
        ev.resource_id = k.v[0];
        ev.category = 0u; // spice
        ev.base_value = p;
        ev.max_stack = 99;
        ev.icon_key = {k.v[0], k.v[1], k.v[2]};
        if (modsdk_hooks::dispatch(SC_HOOK_RESOURCE_REGISTER, &ev) == SC_HOOK_MODIFIED && ev.base_value > 0)
            p = ev.base_value;
    }
    return p;
}

// Pass 2 (#302 #3): Check exact free capacity before calling cSpaceInventory::AddItem, which
// clamps overflow stacks to 99 while still returning true (silently discarding spice/cargo).
static bool inventory_can_fit_exact(void* inv, int type, const Key& key, int n)
{
    if (!inv || n <= 0)
        return false;
    int idx = vcall<int>(inv, 0x64 / 4, type, key.v); // IndexOf(type, key)
    int existing = 0;
    if (idx >= 0) {
        void* it = vcall<void*>(inv, 0x60 / 4, idx);
        existing = it ? F<int>(it, 0x10) : 0;
    }
    int free_slots = 0;
    int total = vcall<int>(inv, 0x5C / 4);
    for (int i = 0; i < total && i < 256; i++) {
        void* it = vcall<void*>(inv, 0x60 / 4, i);
        if (it && F<int>(it, 0x14) == 3 && vcall<bool>(inv, 0x98 / 4, it)) // IsSlotFree
            free_slots++;
    }
    return spacelogic::cargo_can_fit_exact(existing, free_slots, n);
}

// add n spice of `key` to the cargo hold (stacks on the same spice, else needs a free slot)
static bool add_spice(const Key& key, int n)
{
    void* inv = inventory();
    void* tr = inv && a_Trading ? cdecl_call<void*>(a_Trading) : nullptr;
    if (!inv || !tr || !a_CreateTrading || n <= 0)
        return false;
    if (!inventory_can_fit_exact(inv, 4, key, n))
        return false;
    void* item = nullptr;
    thiscall<void>(a_CreateTrading, tr, &item, key.v, n, 0.f);
    if (!item)
        return false;
    bool ok = vcall<bool>(inv, 0x80 / 4, item, (void*)nullptr, true);
    vcall<void>(item, 0x08 / 4); // Release
    return ok;
}

// take n spice of `key` out of the cargo hold, false if there is not that much
static bool take_spice(const Key& key, int n)
{
    void* inv = inventory();
    if (!inv || n <= 0)
        return false;
    int i = vcall<int>(inv, 0x64 / 4, 4, key.v); // IndexOf(type, key)
    if (i < 0)
        return false;
    void* it = vcall<void*>(inv, 0x60 / 4, i);
    int have = it ? F<int>(it, 0x10) : 0;
    if (have < n)
        return false;
    void* out = nullptr;
    if (!vcall<bool>(inv, 0x7C / 4, i, &out, n == have ? -1 : n)) // TakeItem
        return false;
    if (out)
        vcall<void>(out, 0x08 / 4);
    return true;
}

// take n charges of the tool `key` (the game's own split, TakeItem with a count: ConsumeAmmo)
static bool take_charges(const Key& key, int n)
{
    void* inv = inventory();
    if (!inv || n <= 0)
        return false;
    int i = vcall<int>(inv, 0x64 / 4, 2, key.v);
    void* t = i >= 0 ? as_tool(vcall<void*>(inv, 0x60 / 4, i)) : nullptr;
    if (!t || !(F<uint32_t>(t, kFlags) & 0x20) || F<int>(t, kAmmo) < n)
        return false;
    void* out = nullptr;
    if (!vcall<bool>(inv, 0x7C / 4, i, &out, n))
        return false;
    if (out)
        vcall<void>(out, 0x08 / 4);
    return true;
}

static void set_charges(void* t, int want)
{
    int cur = F<int>(t, kAmmo);
    if (cur > want && a_ConsumeAmmo)
        thiscall<void>(a_ConsumeAmmo, t, cur - want);
    else if (cur < want && a_AddAmmo)
        thiscall<void>(a_AddAmmo, t, want - cur);
}

// add n charges of the tool `key`: onto the same tool (clamped at its maximum) or a new tool
// (AddItemByKey: as a mission reward, with the "new tool" event; then exactly n charges). Returns
// how many were kept; a tool the game refuses (an upgrade of a tool we lack) keeps none.
// The caller checks eligibility for incoming gifts. A refund uses the original local Out record.
static int add_charges(const Key& key, int n)
{
    void* inv = inventory();
    if (!inv || n <= 0 || !a_AddAmmo)
        return 0;
    void* t = as_tool(vcall<void*>(inv, 0x68 / 4, key.v)); // GetTool
    if (t) {
        if (!(F<uint32_t>(t, kFlags) & 0x20))
            return 0;
        int before = F<int>(t, kAmmo);
        thiscall<void>(a_AddAmmo, t, n);
        refresh_palettes();
        return std::max(0, F<int>(t, kAmmo) - before);
    }
    if (!a_AddItemByKey)
        return 0;
    thiscall<void>(a_AddItemByKey, inv, key.v);
    void* item = vcall<void*>(inv, 0x68 / 4, key.v);
    t = as_tool(item);
    if (!t) {
        refresh_ufo_drive();
        return 0;
    }
    if (!(F<uint32_t>(t, kFlags) & 0x20)) {
        // BUG-1734: reject non-ammo permanent unlock tools arriving via K_TOOL AddItemByKey.
        clear_ufo_drive_cache();
        vcall<bool>(inv, 0x78 / 4, item); // RemoveItem
        refresh_ufo_drive();
        refresh_palettes();
        return 0;
    }
    set_charges(t, std::min(n, std::max(1, F<int>(t, kMaxAmmo))));
    refresh_ufo_drive();
    refresh_palettes();
    return F<int>(t, kAmmo);
}

static bool partner_here(uint8_t id)
{
    if (!spaceext::connected())
        return false;
    for (auto& p : spaceext::ctx().sess->players())
        if (p.id == id)
            return true;
    return false;
}

static uint32_t star_of(uint32_t place)
{
    if (place & 0x80000000u)
        return place & 0x7FFFFFFFu;
    if (place & 0x40000000u)
        return place & 0xFFFFFFu;
    return 0;
}

static uint32_t my_star()
{
    auto& c = spaceext::ctx();
    return star_of(c.my_place ? c.my_place() : 0);
}

// ---------------- partner colonies (the roster of space_map.h) ----------------
struct Col {
    uint8_t owner;
    uint32_t star, planet;
    std::string name;
    uint32_t spice; // instance of the colony's own spice, 0 = none
};

static std::vector<Col> colonies_at(uint32_t star)
{
    std::vector<Col> v;
    if (!star)
        return v;
    uint8_t me = spaceext::my_id();
    for (uint8_t id : spacemap::roster_ids()) {
        // BUG-1786 (SPACE-04): in Space Rivals only allied partner colonies can be traded with.
        if (id == me || !spacerivals::can_jump_to_partner(id))
            continue;
        const spacemap::Roster* r = spacemap::roster_of(id);
        if (!r)
            continue;
        for (auto& c : r->colonies)
            if (c.star == star)
                v.push_back({id, c.star, c.planet, c.name.empty() ? spacemap::star_name(c.star) : c.name, c.spice[0]});
    }
    return v;
}

static int demand_left(uint32_t planet, double now)
{
    return g_demand.left(planet, now, kDemand, kDemandWindow);
}

static void note_demand(uint32_t planet, int n, double now)
{
    g_demand.note(planet, n, now, kDemandWindow);
}

struct Deal {
    Col col;
    SpiceInfo spice;
    int price, n;
};

// the best sale here: the partner colony and the cargo spice with the highest price (a colony does
// not buy the spice it makes itself)
static bool best_deal(Deal& d, std::string* why = nullptr)
{
    if (!spaceext::in_space() || (!spaceext::is_host() && own_world::space_other()))
        return false;
    auto cols = colonies_at(my_star());
    if (cols.empty())
        return false;
    auto sp = spices();
    double now = H->time_seconds();
    bool found = false;
    for (auto& c : cols) {
        int left = is_rivals_mode() ? kSaleStep : demand_left(c.planet, now);
        if (left <= 0) {
            if (why)
                *why = spaceext::name_of(c.owner) + spaceext::tr("'s colony has all the spice it needs for now");
            continue;
        }
        for (auto& s : sp) {
            if (s.key.v[0] == c.spice)
                continue;
            int p = unit_price(s.key);
            if (p <= 0 || (found && p <= d.price))
                continue;
            d = {c, s, p, std::min({kSaleStep, s.count, left})};
            found = true;
        }
    }
    if (!found && why && why->empty() && !sp.empty())
        *why = spaceext::tr("the partner colonies here make the spice you carry");
    return found;
}

// ---------------- actions ----------------
// the connection a message of ours to `to` goes out on (a guest sends everything to the host)
static net::Connection* conn_for(uint8_t to)
{
    if (!spaceext::connected())
        return nullptr;
    return spaceext::ctx().sess->conn_to(spaceext::is_host() ? to : 0);
}

// send `o`'s message and mark it (BUG-0542), then keep it until the answer
static void send_out(Out& o, const net::Writer& w)
{
    // BUG-1925: a receiver-side hold still generates a transport ACK. Model loss before delivery.
    if (g_hold == 3 && o.kind == K_TOOL) {
        g_hold = 0;
        g_out.push_back(o);
        return;
    }
    // BUG-1648: only mark reliable transport delivery for direct 1-hop links (Host <-> Guest).
    // For 2-hop Guest 1 -> Host -> Guest 2 transfers, wait for Guest 2's end-to-end ACK instead of Host's hop-1 ACK.
    bool direct_hop = spaceext::is_host() || o.to == 0;
    net::Connection* c = direct_hop ? conn_for(o.to) : nullptr;
    uint16_t lo = c ? c->next_rel_id() : 0;
    spaceext::send(o.kind, w);
    if (c && c == conn_for(o.to) && c->next_rel_id() != lo) {
        o.rel_marked = true;
        o.rel_lo = lo;
        o.rel_hi = c->next_rel_id();
    }
    g_out.push_back(o);
}

static uint32_t new_id() { return (uint32_t)spaceext::my_id() << 24 | (++g_next_id & 0xFFFFFF); }

static std::string give_tool(const Key& key, int n, uint8_t to, const GiveButton* shown = nullptr)
{
    GiveCommitState st;
    st.trade_disabled = trade_disabled();
    st.in_space = spaceext::in_space();
    st.connected = spaceext::connected();
    st.solo_other_space = !spaceext::is_host() && own_world::space_other();
    st.hold_outgoing_cargo = spaceext::hold_outgoing_cargo();
    st.partner_here = partner_here(to);
    st.partner_allied = st.partner_here && spacerivals::can_jump_to_partner(to); // BUG-1786 (SPACE-04)
    st.session_gen = g_slot_gens.session_gen;
    st.world_epoch = spaceext::world_epoch();
    st.rivals = is_rivals_mode();
    st.slot_gen = g_slot_gens.current_slot_gen(to);
    st.partner_key = st.partner_here ? spaceext::kept_key(to) : std::string{};
    st.partner_name = st.partner_here ? spaceext::name_of(to) : std::string{};

    auto reject_text = [](GiveReject r) -> std::string {
        if (r == GiveReject::TradeDisabled)
            return spaceext::tr("trading is disabled");
        if (r == GiveReject::HoldRestoring)
            return spaceext::tr("your cargo hold is being restored");
        return give_reject_message(r);
    };

    if (GiveReject r = validate_give_target(key, n, to, st, shown); r != GiveReject::Ok)
        return reject_text(r);
    std::string nm;
    for (auto& t : tools())
        if (t.key == key) {
            nm = t.name;
            st.has_tool = true;
            st.tool_ammo = t.ammo;
            break;
        }
    if (GiveReject r = validate_give_commit(key, n, to, st, shown); r != GiveReject::Ok)
        return reject_text(r);
    if (!take_charges(key, n))
        return "not enough charges";
    Out o{new_id(), K_TOOL, to, key, n, 0, 0, nm, H->time_seconds()};
    o.emp = empire();
    o.saves = spaceext::saves();
    o.tag = spaceext::world_tag();
    tw::Tool m;
    m.to = to;
    m.id = o.id;
    m.key = key;
    m.n = n;
    m.name = nm;
    net::Writer w;
    m.write(w);
    send_out(o, w);
    g_gifts_sent++;
    g_charges_sent += n;
    spaceext::notice(std::to_string(n) + " x " + nm + spaceext::tr(" sent to ") + spaceext::name_of(to));
    return "";
}

static bool g_sale_button_fix = true;
COOP_FIX("space.sale_button", "BUG-1953", g_sale_button_fix, "space: confirm the exact sale or offer shown on the Space page");

struct SaleButton {
    uint32_t epoch;
    bool rivals;
    uint8_t owner;
    std::string partner;
    uint32_t planet;
    Key spice;
    int price, n;

    bool matches(const Deal& d) const
    {
        return epoch == spaceext::world_epoch() && rivals == is_rivals_mode() && owner == d.col.owner &&
               partner == spaceext::kept_key(owner) && planet == d.col.planet && spice == d.spice.key &&
               price == d.price && n == d.n;
    }
};

static std::string sell(int n_max, const SaleButton* shown = nullptr)
{
    if (trade_disabled())
        return spaceext::tr("trading is disabled");
    if (!spaceext::in_space() || !spaceext::connected())
        return "not in space";
    if (!spaceext::is_host() && own_world::space_other())
        return "in solo space save";
    if (spaceext::hold_outgoing_cargo())
        return spaceext::tr("your cargo hold is being restored");
    Deal d;
    std::string why;
    if (!best_deal(d, &why))
        return why.empty() ? "no partner colony here buys spice" : why;
    if (g_sale_button_fix && shown && !shown->matches(d))
        return spaceext::tr("the deal changed, try again");
    if (!spacerivals::can_jump_to_partner(d.col.owner)) // BUG-1786 (SPACE-04)
        return "not allied with that colony";
    int n = std::min(d.n, n_max);
    if (n <= 0)
        return "the spice is gone";
    // P0-8: Resolve authoritative unit price once before recording Out and sending K_OFFER / K_SELL,
    // so buyer debit and seller immediate/deferred settlement always use the exact same price.
    int price = d.price;
    if (modsdk_hooks::has_hooks(SC_HOOK_SPACE_TRADE)) {
        ScEvSpaceTrade tev{};
        tev.struct_size = static_cast<uint32_t>(sizeof(tev));
        tev.peer_id = static_cast<uint32_t>(d.col.owner);
        tev.empire_id = 0u;
        tev.resource_id = d.spice.key.v[0];
        tev.quantity = -n;
        tev.unit_price = price;
        tev.is_host = spaceext::is_host() ? 1u : 0u;
        const ScHookResult rc = modsdk_hooks::dispatch(SC_HOOK_SPACE_TRADE, &tev);
        if (rc == SC_HOOK_BLOCK)
            return spaceext::tr("trading is disabled");
        if (rc == SC_HOOK_MODIFIED && tev.unit_price >= 0) {
            int check_sum = 0;
            if (net::money_total(n, tev.unit_price, check_sum))
                price = tev.unit_price;
        }
    }
    int check_sum = 0;
    if (!net::money_total(n, price, check_sum))
        return spaceext::tr("the deal changed, try again");
    if (!take_spice(d.spice.key, n))
        return "the spice is gone";
    bool rivals = is_rivals_mode();
    Out o{new_id(), rivals ? K_OFFER : K_SELL, d.col.owner, d.spice.key, n, price, d.col.planet, d.spice.name,
          H->time_seconds()};
    o.emp = empire();
    o.saves = spaceext::saves();
    o.tag = spaceext::world_tag();
    if (!rivals)
        note_demand(d.col.planet, n, o.t);
    tw::Sell m; // K_SELL and K_OFFER: the same bytes
    m.to = o.to;
    m.id = o.id;
    m.planet = o.planet;
    m.key = o.key;
    m.n = n;
    m.price = o.price;
    m.name = o.name;
    net::Writer w;
    m.write(w);
    send_out(o, w);
    if (rivals) {
        g_offers_sent++;
        spaceext::notice(spaceext::tr("Offer sent to ") + spaceext::name_of(o.to) + ": " +
                         std::to_string(n) + " " + o.name + " x $" + std::to_string(o.price));
    }
    return "";
}

static bool here()
{
    return !g_away && spaceext::in_space() && inventory() && empire() &&
           (spaceext::is_host() || !own_world::space_other());
}

static void pay_now(const Out& o, int n, const std::string& why);
static void refund(const Out& o, int n, const std::string& why)
{
    if (n <= 0)
        return;
    if (g_refund_fix && !here()) { // not in Space now: owed until we are back
        g_owed.push_back({o, n, why});
        g_owed_new = true;
        return;
    }
    // BUG-0225: in Space, but maybe another Space world than the one it was taken from (a load came
    // between): pay_owed decides with the world tag
    if (g_refund_fix && spaceext::owed_id() && o.tag.epoch != spaceext::world_epoch()) {
        g_owed.push_back({o, n, why});
        g_owed_new = true;
        return;
    }
    pay_now(o, n, why);
}
static void pay_now(const Out& o, int n, const std::string& why)
{
    bool ok = o.kind == K_TOOL ? (g_rank_refund_fix || !gift_denied(o.key.v[0], true)) && add_charges(o.key, n) == n
                               : add_spice(o.key, n);
    g_refunds++;
    spaceext::notice(std::to_string(n) + " x " + o.name + spaceext::tr(" came back") +
                     (why.empty() ? "" : " (" + why + ")") +
                     (ok ? "" : spaceext::tr(": no room, lost")));
}

static bool offer_allowed(uint8_t from)
{
    return is_rivals_mode() && partner_here(from) && spacerivals::can_jump_to_partner(from);
}

static void answer_offer(uint32_t id, bool accept, int from = -1)
{
    for (size_t i = 0; i < g_offers.size(); i++) {
        if (g_offers[i].id != id || (from >= 0 && g_offers[i].from != from))
            continue;
        // BUG-1920: a war declaration can arrive between drawing the row and clicking it.
        if (accept && (trade_disabled() || (g_offer_alliance_fix && !offer_allowed(g_offers[i].from))))
            accept = false;
        if (accept && g_wait_restore_fix && inv_restore_pending()) { // BUG-1034: the hold is not ours yet
            g_offer_waits++;
            spaceext::notice(spaceext::tr("Your cargo hold is being restored: accept in a moment"));
            return; // the offer stays
        }
        Offer of = g_offers[i];
        g_offers.erase(g_offers.begin() + i);
        uint8_t reason = 0; // 0 declined, 1 no money, 2 no cargo room, 3 not in space
        int got = 0;
        int total = 0;
        if (!net::money_total(of.n, of.price, total))
            accept = false; // (K_OFFER keeps the sum in range)
        if (accept) {
            int paid = total;
            if (!spaceext::in_space() || !inventory() || !empire() || !a_AddMoney)
                reason = 3;
            else if (money() < total)
                reason = 1;
            else {
                // P0-9: Evaluate SC_HOOK_TRANSACTION before committing cargo; never grant unpaid cargo
                // or send a success K_OFFER_ACK if the debit is vetoed or cannot settle.
                const MoneyTx tx = prepare_money_tx(-total);
                if (!tx.allowed) {
                    reason = 0;
                } else if (tx.delta < 0 && static_cast<int64_t>(money()) + static_cast<int64_t>(tx.delta) < 0) {
                    reason = 1;
                } else if (!add_spice(of.key, of.n)) {
                    reason = 2;
                } else if (!commit_money_tx(tx.delta)) {
                    take_spice(of.key, of.n);
                    reason = 3;
                } else {
                    got = of.n;
                    paid = tx.delta < 0 ? -tx.delta : 0;
                    g_bought += got;
                    g_paid += paid;
                }
            }
            const char* en[] = {"declined", "not enough money", "no free cargo slot", "not in space"};
            const char* ru[] = {"отказ", "не хватает денег", "нет места в трюме", "вы не в космосе"};
            spaceext::notice(got ? spaceext::tr("Bought ") + std::to_string(got) + " " + of.name +
                                       spaceext::tr(" for $") + std::to_string(paid)
                                 : spaceext::tr("Can't buy: ") + std::string(spaceext::tr(en[reason], ru[reason])));
        }
        tw::OfferAck m;
        m.to = of.from;
        m.id = of.id;
        m.got = got;
        m.reason = reason;
        net::Writer w;
        m.write(w);
        spaceext::send(K_OFFER_ACK, w);
        return;
    }
}

// BUG-1485: a payment for `got` of `o` while the seller is not in Space in the world the spice came from: owed (paid by
// pay_owed_sales in that world). true: owed, not paid now
static bool owe_payment(const Out& o, int got)
{
    if (!g_sale_pay_world_fix || spacelogic::sale_pays_now(here(), spaceext::owed_id(), o.tag.epoch, spaceext::world_epoch()))
        return false;
    g_owed_sales.push_back({got * o.price, got, o.name, o.tag});
    g_sales_owed++;
    g_pay_owed++;
    H->log(M, SK_INFO, "trade: the payment for %d x %s (world %u, now %u, here %d) is owed", got, o.name.c_str(), o.tag.epoch,
           spaceext::world_epoch(), (int)here());
    return true;
}

// BUG-1491: a decline of offer `id` of player `to` (a full list, or a Withdraw of an offer we do not hold)
static void decline_offer(uint8_t to, uint32_t id)
{
    tw::OfferAck m;
    m.to = to;
    m.id = id;
    m.got = 0;
    m.reason = 0;
    net::Writer w;
    m.write(w);
    spaceext::send(K_OFFER_ACK, w);
}

// ---------------- messages ----------------
static Out* pending(uint32_t id, uint8_t kind, uint8_t to)
{
    for (auto& o : g_out)
        if (o.id == id && o.kind == kind && o.to == to)
            return &o;
    return nullptr;
}
static void drop(uint32_t id)
{
    g_out.erase(std::remove_if(g_out.begin(), g_out.end(), [id](const Out& o) { return o.id == id; }), g_out.end());
}

// back in Space: pay what is owed, once. Taken from this very game (the same cEmpire) or saved
// since it was taken: it comes back. Else a load brought back a game from before it was taken,
// which still has it: nothing to pay (it would be doubled).
static bool inv_restore_pending();
static void deliver_owed_tool(const Owed& w)
{
    if (gift_denied_for(w.o.key.v[0], true, w.rivals)) {
        g_owed_dropped++;
        return;
    }
    g_owed_paid++;
    int got = add_charges(w.o.key, w.n);
    g_gifts_got++;
    g_charges_got += got;
    if (got > 0) {
        spaceext::notice(w.why + spaceext::tr(" gave you ") + std::to_string(got) + " x " + w.o.name +
                         (got < w.n ? spaceext::tr(" (the rest did not fit)") : ""));
    }
}
static void pay_owed()
{
    if (g_owed.empty() || !here() || inv_restore_pending()) // BUG-0678: not into a hold about to be replaced
        return;
    if (spaceext::owed_id()) { // BUG-0225: kept items wait for their game; decide again only when needed
        double now = H->time_seconds();
        if (!g_owed_new && g_owed_seen_epoch == spaceext::world_epoch() && now - g_owed_seen_t < 2.0)
            return;
        g_owed_new = false;
        g_owed_seen_epoch = spaceext::world_epoch();
        g_owed_seen_t = now;
        g_owed_kept = 0;
    }
    auto owed = std::move(g_owed);
    g_owed.clear();
    void* emp = empire();
    for (auto& w : owed) {
        if (spaceext::owed_id()) { // BUG-0225: by the world and its save file
            switch (spaceext::owed_action(w.o.tag)) {
            case spacelogic::OwedAction::Pay:
                if (w.check_rank)
                    deliver_owed_tool(w);
                else {
                    g_owed_paid++;
                    pay_now(w.o, w.n, w.why);
                }
                break;
            case spacelogic::OwedAction::Drop:
                g_owed_dropped++;
                H->log(M, SK_INFO, "trade: %d x %s owed from world %u (%s) dropped: that game still has it or is gone",
                       w.n, w.o.name.c_str(), w.o.tag.epoch, w.o.tag.game.c_str());
                break;
            case spacelogic::OwedAction::Keep:
                g_owed_kept++;
                g_owed.push_back(std::move(w)); // another game: paid when that one is loaded again
                break;
            }
            continue;
        }
        if (w.o.emp == emp || spaceext::saves() != w.o.saves) {
            if (w.check_rank)
                deliver_owed_tool(w);
            else {
                g_owed_paid++;
                refund(w.o, w.n, w.why);
            }
        } else
            g_owed_dropped++;
    }
    while (g_owed.size() > spacelogic::kOwedKeepMax) {
        g_owed_dropped++;
        g_owed.erase(g_owed.begin());
    }
}

struct PendingTradeMsg {
    uint32_t epoch = 0;
    uint8_t kind = 0;
    uint8_t origin = 0;
    uint8_t my_id = 0;
    bool from_waiting = false;
    bool solo_guest = false;
    bool allowed = true;
    bool rivals = false;
    std::string from_name;
    std::vector<uint8_t> payload;
};
struct PendingEndOp {
    enum Kind : uint8_t { Refund, SalePay, ToolDeliver, SaleDemand } kind = Refund;
    Out o;
    int n = 0;
    std::string why;
    bool solo_guest = false;
    bool rivals = false;
};
struct PendingLocalInv {
    bool valid = false;
    uint32_t epoch = 0;
    std::string key;
    tw::Inv own;
};
static std::vector<PendingTradeMsg> g_pending_trade; // BUG-1785 (SPACE-03): defer inventory/money mutations out of Present
static std::vector<PendingEndOp> g_pending_end_ops;
static PendingLocalInv g_pending_local_inv;
static bool g_pending_trade_scheduled = false;

static bool is_trade_ack(uint8_t kind) { return kind == K_TOOL_ACK || kind == K_SELL_ACK || kind == K_OFFER_ACK; }

static void inv_message(uint8_t kind, uint8_t origin, net::Reader& r);
static void handle(uint8_t kind, uint8_t origin, net::Reader& r, bool reject_delivery = false);
static void trade_deferred_task(void*);

static void schedule_trade_deferred()
{
    if (!g_pending_trade_scheduled && H) {
        g_pending_trade_scheduled = true;
        H->run_outside_frame(trade_deferred_task, nullptr);
    }
}

// BUG-1909: an editor makes inv_restore_pending() false without completing the restore.
static bool suspended_hold() { return spaceext::space_open() && !spaceext::in_space(); }

static bool hold_incoming_trade()
{
    return g_wait_restore_fix && (inv_restore_pending() || spaceext::hold_grants());
}

static void flush_pending_trade_impl()
{
    auto q = std::move(g_pending_trade);
    g_pending_trade.clear();
    uint32_t cur_ep = spaceext::world_epoch();
    bool conn = spaceext::connected();
    const bool solo_guest = !spaceext::is_host() && own_world::space_other();
    for (auto& pm : q) {
        if (!conn && !pm.from_waiting)
            continue;
        if (pm.kind == K_INV_KEPT && pm.epoch != cur_ep)
            continue;
        // The editor can also open between handle_waiting() and this main-loop callback.
        const bool delivery = pm.kind == K_TOOL || pm.kind == K_SELL;
        const bool stale = delivery && pm.epoch != cur_ep;
        const bool must_wait = delivery && !stale && !solo_guest &&
                               (hold_incoming_trade() || (pm.from_waiting && suspended_hold()));
        if (must_wait && g_waiting.hold(pm.epoch, pm.kind, pm.origin, pm.payload.data(), pm.payload.size())) {
            H->log(M, SK_INFO, "trade: deferred %s from %s waits for the own hold's restore (BUG-1788)",
                   pm.kind == K_TOOL ? "gift" : "sale", spaceext::name_of(pm.origin).c_str());
            continue;
        }
        net::Reader r(pm.payload.data(), pm.payload.size());
        const bool reject_delivery = stale || (must_wait && g_full_hold_fix) ||
                                     (solo_guest && (delivery || pm.kind == K_OFFER));
        handle(pm.kind, pm.origin, r, reject_delivery);
    }
}

// Pure-state ACK settlement used by on_session_end() inside Present so queued ACKs update g_out
// before remaining outgoing orders are refunded or paid out, while deferring inventory/money writes.
static void defer_or_owe_refund(const Out& o, int n, const std::string& why)
{
    if (n <= 0)
        return;
    if (g_refund_fix && (!here() || (spaceext::owed_id() && o.tag.epoch != spaceext::world_epoch()))) {
        g_owed.push_back({o, n, why});
        g_owed_new = true;
        return;
    }
    g_pending_end_ops.push_back({PendingEndOp::Refund, o, n, why});
}

static void settle_ack_pure_state(uint8_t kind, uint8_t origin, net::Reader& r, const std::string& from_name = {})
{
    std::string from = from_name.empty() ? spaceext::name_of(origin) : from_name;
    if (kind == K_TOOL_ACK) {
        tw::ToolAck m;
        if (!m.read(r))
            return;
        Out* o = pending(m.id, K_TOOL, origin);
        if (!o)
            return;
        Out copy = *o;
        drop(m.id);
        if (m.back > 0) {
            g_charges_back += m.back;
            defer_or_owe_refund(copy, std::min<int>(m.back, copy.n), from + spaceext::tr(" had no room"));
        }
        if (m.got > 0)
            spaceext::notice(from + spaceext::tr(" got ") + std::to_string(m.got) + " x " + copy.name);
    } else if (kind == K_SELL_ACK) {
        tw::SellAck m;
        if (!m.read(r))
            return;
        Out* o = pending(m.id, K_SELL, origin);
        if (!o)
            return;
        Out copy = *o;
        drop(m.id);
        int got = std::clamp<int>(m.got, 0, copy.n);
        if (got > 0 && !owe_payment(copy, got)) {
            int total = got * copy.price;
            g_pending_end_ops.push_back({PendingEndOp::SalePay, copy, got,
                                         spaceext::tr("Sold ") + std::to_string(got) + " " + copy.name +
                                             spaceext::tr(" to ") + from + spaceext::tr("'s colony: +$") +
                                             std::to_string(total) +
                                             spaceext::tr(" (twice the market value)")});
        }
        if (got < copy.n) {
            g_demand.undo(copy.planet, copy.n - got, copy.t);
            defer_or_owe_refund(copy, copy.n - got, from + spaceext::tr("'s colony demand is full"));
        }
    } else if (kind == K_OFFER_ACK) {
        tw::OfferAck m;
        if (!m.read(r))
            return;
        Out* o = pending(m.id, K_OFFER, origin);
        if (!o)
            return;
        Out copy = *o;
        drop(m.id);
        int got = std::clamp<int>(m.got, 0, copy.n);
        if (got > 0 && !owe_payment(copy, got)) {
            int total = got * copy.price;
            g_pending_end_ops.push_back({PendingEndOp::SalePay, copy, got,
                                         from + spaceext::tr(" bought ") + std::to_string(got) + " " +
                                             copy.name + ": +$" + std::to_string(total)});
        }
        const char* en[] = {"declined", "not enough money", "no free cargo slot", "not in space"};
        const char* ru[] = {"отказ", "не хватает денег", "нет места в трюме", "не в космосе"};
        if (got < copy.n)
            defer_or_owe_refund(copy, copy.n - got,
                                from + ": " + spaceext::tr(en[std::min<int>(m.reason, 3)], ru[std::min<int>(m.reason, 3)]));
    }
}

static void defer_trade_msg(uint8_t kind, uint8_t origin, const uint8_t* data, size_t n, uint32_t held_epoch = 0)
{
    // Never silently drop ACK messages at the incoming request cap.
    if (!is_trade_ack(kind)) {
        size_t non_ack = 0;
        for (const auto& existing : g_pending_trade)
            if (!is_trade_ack(existing.kind))
                non_ack++;
        if (non_ack >= 128) {
            // A transport ACK is not a receipt. Refuse before touching either inventory.
            if (g_full_hold_fix && (kind == K_TOOL || kind == K_SELL)) {
                net::Reader r(data, n);
                handle(kind, origin, r, true);
            }
            return;
        }
    }
    PendingTradeMsg pm;
    pm.epoch = held_epoch ? held_epoch : spaceext::world_epoch();
    pm.kind = kind;
    pm.origin = origin;
    pm.my_id = spaceext::my_id();
    pm.from_waiting = held_epoch != 0;
    pm.solo_guest = !spaceext::is_host() && own_world::space_other();
    pm.allowed = !trade_disabled() && spacerivals::can_jump_to_partner(origin);
    pm.rivals = is_rivals_mode();
    pm.from_name = spaceext::name_of(origin);
    pm.payload.assign(data, data + n);
    g_pending_trade.push_back(std::move(pm));
    schedule_trade_deferred();
}

static void on_message(uint8_t kind, uint8_t origin, net::Reader& r)
{
    net::Reader peek = r; // the header first: the rest is read by the kind's struct (wire/space_trade.h)
    tw::Head h;
    if (!h.read(peek))
        return;
    // GD-19 (BUG-1814 / BUG-1869): Track per-colony K_SELL demand globally across all players so multiple
    // sellers cannot bypass kDemand, and reconcile K_SELL_ACK on third-party observers so failed/partial
    // sales undo the unfilled demand (n - got) rather than locking third parties out of selling spice.
    const bool solo_guest = !spaceext::is_host() && own_world::space_other();
    if (kind == K_SELL && h.to != spaceext::my_id() && !is_rivals_mode() && !solo_guest) {
        net::Reader sp = r;
        tw::Sell sm;
        if (sm.read(sp) && sm.n > 0 && H)
            g_demand.note_observed_sell(origin, sm.to, sm.id, sm.planet, sm.n, H->time_seconds(), kDemandWindow);
        return;
    }
    if (kind == K_SELL_ACK && h.to != spaceext::my_id() && !is_rivals_mode() && !solo_guest) {
        net::Reader sp = r;
        tw::SellAck sa;
        if (sa.read(sp))
            g_demand.reconcile_observed_ack(origin, sa.to, sa.id, sa.got);
        return;
    }
    if (h.to != spaceext::my_id())
        return;
    if (solo_guest) {
        if (kind == K_TOOL || kind == K_SELL || kind == K_OFFER) {
            handle(kind, origin, r, true);
            return;
        }
        if (kind == K_OFFER_CANCEL)
            return;
    }
    if (trade_disabled() && (kind == K_TOOL || kind == K_SELL || kind == K_OFFER)) {
        handle(kind, origin, r, true); // refusal only, no inventory or budget mutation in Present
        return;
    }
    // BUG-1034 / BUG-1788 (SPACE-12): not into the hold the restore is about to replace
    if ((kind == K_TOOL || kind == K_SELL) && hold_incoming_trade()) {
        if (g_waiting.hold(spaceext::world_epoch(), kind, origin, r.cur(), r.left())) {
            H->log(M, SK_INFO, "trade: %s from %s waits for the own hold's restore (BUG-1034)",
                   kind == K_TOOL ? "a gift" : "a sale", spaceext::name_of(origin).c_str());
            return;
        }
        if (g_full_hold_fix) {
            handle(kind, origin, r, true); // send only the refusal, including during Present
            return;
        }
    }
    // BUG-1785 (SPACE-03): defer heavy inventory/money mutations out of Present onto the main loop.
    if (kind == K_TOOL || kind == K_TOOL_ACK || kind == K_SELL || kind == K_SELL_ACK || kind == K_OFFER_ACK ||
        kind == K_INV_KEPT) {
        defer_trade_msg(kind, origin, r.cur(), r.left());
        return;
    }
    handle(kind, origin, r);
}

// BUG-1034 / BUG-1788 (SPACE-12): the gifts and sales that waited for the restore, once it is done (or the session ended)
static void handle_waiting()
{
    if (g_waiting.empty() || suspended_hold() || inv_restore_pending() || spaceext::hold_grants() ||
        (!spaceext::is_host() && own_world::space_other()))
        return;
    for (auto& w : g_waiting.take())
        defer_trade_msg(w.kind, w.origin, w.payload.data(), w.payload.size(), w.epoch);
}

// decode -> check -> apply: every kind's payload is its struct of wire/space_trade.h
static void handle(uint8_t kind, uint8_t origin, net::Reader& r, bool reject_delivery)
{
    std::string from = spaceext::name_of(origin);
    switch (kind) {
    case K_TOOL: {
        tw::Tool m;
        if (!m.read(r))
            return;
        const Key& k = m.key;
        int n = m.n;
        const std::string& nm = m.name;
        uint32_t id = m.id;
        if (g_hold == 1)
            return; // tests: the answer is still on its way
        if (reject_delivery || !spacerivals::can_jump_to_partner(origin)) { // BUG-1786 (SPACE-04): refund unauthorized rival tool gifts
            tw::ToolAck a;
            a.to = origin;
            a.id = id;
            a.got = 0;
            a.back = n;
            net::Writer w;
            a.write(w);
            spaceext::send(K_TOOL_ACK, w);
            break;
        }
        if (!note_applied_trade(origin, K_TOOL, id))
            break;
        bool denied_rank = gift_denied(k.v[0], true);
        int got = (!denied_rank && spaceext::in_space()) ? add_charges(k, n) : 0;
        g_gifts_got++;
        g_charges_got += got;
        if (g_hold == 2)
            return; // tests: kept, the answer is lost
        tw::ToolAck a;
        a.to = origin;
        a.id = id;
        a.got = got;
        a.back = n - got;
        net::Writer w;
        a.write(w);
        spaceext::send(K_TOOL_ACK, w);
        if (got)
            spaceext::notice(from + spaceext::tr(" gave you ") + std::to_string(got) + " x " + nm +
                             (got < n ? spaceext::tr(" (the rest did not fit)") : ""));
        else if (denied_rank)
            spaceext::notice(from + spaceext::tr("'s gift (") + nm +
                             spaceext::tr(") requires higher Empire Rank or is restricted: it goes back"));
        else
            spaceext::notice(from + spaceext::tr("'s gift (") + nm +
                             spaceext::tr(") did not fit: it goes back"));
        break;
    }
    case K_TOOL_ACK: {
        tw::ToolAck m;
        if (!m.read(r))
            return;
        int got = m.got, back = m.back;
        Out* o = pending(m.id, K_TOOL, origin);
        if (!o)
            return;
        uint32_t id = m.id;
        Out copy = *o;
        drop(id);
        if (back > 0) {
            g_charges_back += back;
            refund(copy, std::min(back, copy.n), from + spaceext::tr(" had no room"));
        }
        if (got > 0)
            spaceext::notice(from + spaceext::tr(" got ") + std::to_string(got) + " x " + copy.name);
        break;
    }
    case K_SELL: {
        tw::Sell m;
        if (!m.read(r))
            return;
        if (reject_delivery || is_rivals_mode() || !spacerivals::can_jump_to_partner(origin)) {
            // SP-17 / BUG-1786 (SPACE-04): in Space Rivals players have separate budgets and non-allies cannot trade.
            tw::SellAck a;
            a.to = origin;
            a.id = m.id;
            a.got = 0;
            net::Writer w;
            a.write(w);
            spaceext::send(K_SELL_ACK, w);
            break;
        }
        if (!note_applied_trade(origin, K_SELL, m.id))
            break;
        int n = m.n, price = m.price;
        if (modsdk_hooks::has_hooks(SC_HOOK_SPACE_TRADE)) {
            ScEvSpaceTrade tev{};
            tev.struct_size = static_cast<uint32_t>(sizeof(tev));
            tev.peer_id = static_cast<uint32_t>(origin);
            tev.empire_id = 0u;
            tev.resource_id = m.key.v[0];
            tev.quantity = -n;
            tev.unit_price = price;
            tev.is_host = spaceext::is_host() ? 1u : 0u;
            const ScHookResult rc = modsdk_hooks::dispatch(SC_HOOK_SPACE_TRADE, &tev);
            if (rc == SC_HOOK_BLOCK) {
                tw::SellAck a;
                a.to = origin;
                a.id = m.id;
                a.got = 0;
                net::Writer w;
                a.write(w);
                spaceext::send(K_SELL_ACK, w);
                break;
            }
            // P0-8: Keep authoritative seller-side price unchanged on receiver so notices match seller credit.
        }
        const std::string& nm = m.name;
        // GD-19 (BUG-1814): Export-bonus spice sales CONSUME the sold spice (do NOT duplicate into receiver's hold)
        // and enforce kDemand globally per colony planet on the colony owner.
        double now = H ? H->time_seconds() : 0.0;
        int got = spaceext::in_space() ? g_demand.take(m.planet, n, now, kDemand, kDemandWindow) : 0;
        g_bought += got;
        if (g_hold == 2)
            return; // tests: kept, the answer is lost
        tw::SellAck a;
        a.to = origin;
        a.id = m.id;
        a.got = got;
        net::Writer w;
        a.write(w);
        spaceext::send(K_SELL_ACK, w);
        spaceext::notice(got ? from + spaceext::tr(" sold ") + std::to_string(got) + " " + nm +
                                   spaceext::tr(" to your colony: the galaxy paid $") +
                                   std::to_string((long long)got * price)
                             : from + spaceext::tr(" wanted to sell spice to your colony: demand is full for now"));
        break;
    }
    case K_SELL_ACK: {
        tw::SellAck m;
        if (!m.read(r))
            return;
        int got = m.got;
        uint32_t id = m.id;
        Out* o = pending(id, K_SELL, origin);
        if (!o)
            return;
        Out copy = *o;
        drop(id);
        got = std::clamp(got, 0, copy.n);
        if (got > 0 && owe_payment(copy, got)) { // BUG-1485
        } else if (got > 0) {
            int total = got * copy.price;
            add_money(total); // the export bonus: shared money carries it to everybody
            g_sales++;
            g_sold += got;
            g_earned += total;
            spaceext::notice(spaceext::tr("Sold ") + std::to_string(got) + " " + copy.name + spaceext::tr(" to ") +
                             from + spaceext::tr("'s colony: +$") + std::to_string(total) +
                             spaceext::tr(" (twice the market value)"));
        }
        if (got < copy.n) {
            g_demand.undo(copy.planet, copy.n - got, copy.t);
            refund(copy, copy.n - got, from + spaceext::tr("'s colony demand is full"));
        }
        break;
    }
    case K_OFFER: {
        tw::Offer m;
        if (!m.read(r))
            return;
        uint32_t id = m.id, planet = m.planet;
        if (reject_delivery || (g_offer_alliance_fix ? !offer_allowed(origin) : !spacerivals::can_jump_to_partner(origin))) {
            decline_offer(origin, id);
            return;
        }
        const Key& k = m.key;
        int n = m.n, price = m.price;
        if (modsdk_hooks::has_hooks(SC_HOOK_SPACE_TRADE)) {
            ScEvSpaceTrade tev{};
            tev.struct_size = static_cast<uint32_t>(sizeof(tev));
            tev.peer_id = static_cast<uint32_t>(origin);
            tev.empire_id = 0u;
            tev.resource_id = k.v[0];
            tev.quantity = n;
            tev.unit_price = price;
            tev.is_host = spaceext::is_host() ? 1u : 0u;
            const ScHookResult rc = modsdk_hooks::dispatch(SC_HOOK_SPACE_TRADE, &tev);
            if (rc == SC_HOOK_BLOCK) {
                decline_offer(origin, id);
                return;
            }
            // P0-8: Keep authoritative seller-side offer price unchanged on receiver so buyer debit and
            // seller K_OFFER_ACK credit always match identically.
        }
        const std::string& nm = m.name;
        int sum = 0;
        net::money_total(n, price, sum); // (checked by read)
        for (auto& of : g_offers)
            if (of.id == id && of.from == origin)
                return; // this offer again
        if (g_offers.size() >= g_offer_limit) { // the page shows a few; an answer frees a place
            if (g_offer_answer_fix) { // BUG-1491: the seller's spice comes back
                g_offers_declined_full++;
                decline_offer(origin, id);
            }
            return;
        }
        g_offers.push_back({id, origin, k, n, price, planet, nm, H->time_seconds()});
        g_offers_got++;
        spaceext::notice(from + spaceext::tr(" offers ") + std::to_string(n) + " " + nm + spaceext::tr(" for $") +
                         std::to_string(sum) + spaceext::tr(": accept on the Space page (F9)"));
        break;
    }
    case K_OFFER_ACK: {
        tw::OfferAck m;
        if (!m.read(r))
            return;
        int got = m.got;
        uint8_t reason = m.reason;
        uint32_t id = m.id;
        Out* o = pending(id, K_OFFER, origin);
        if (!o)
            return;
        Out copy = *o;
        drop(id);
        got = std::clamp(got, 0, copy.n);
        if (got > 0 && owe_payment(copy, got)) { // BUG-1485
        } else if (got > 0) {
            int total = got * copy.price;
            add_money(total); // rivals: the partner paid this from its own budget
            g_sales++;
            g_sold += got;
            g_earned += total;
            spaceext::notice(from + spaceext::tr(" bought ") + std::to_string(got) + " " + copy.name + ": +$" +
                             std::to_string(total));
        }
        const char* en[] = {"declined", "not enough money", "no free cargo slot", "not in space"};
        const char* ru[] = {"отказ", "не хватает денег", "нет места в трюме", "не в космосе"};
        if (got < copy.n)
            refund(copy, copy.n - got, from + ": " + spaceext::tr(en[std::min<int>(reason, 3)], ru[std::min<int>(reason, 3)]));
        break;
    }
    case K_OFFER_CANCEL: {
        tw::OfferCancel m;
        if (!m.read(r))
            break;
        bool held = std::any_of(g_offers.begin(), g_offers.end(),
                                [&](const Offer& o) { return o.id == m.id && o.from == origin; });
        if (held)
            answer_offer(m.id, false, origin);
        else if (g_offer_answer_fix) { // BUG-1491: an offer we never held (or answered already: the seller ignores this)
            g_cancel_unknown++;
            decline_offer(origin, m.id);
        }
        break;
    }
    case K_INV:
    case K_INV_KEPT:
    case K_INV_DONE:
        inv_message(kind, origin, r);
        break;
    default:
        break;
    }
}

// ---------------- own inventory across a rejoin or a reload (BUG-0678) ----------------
// Every player flies in a copy of the host's save: the cargo hold (tools and their charges, spice,
// other cargo, the cargo slots) is the game's cPlayerInventory (cSimulatorSpaceGame +0x40,
// docs/re/space.md 7.7), saved with the world. A guest that leaves and joins again (or loads the
// host's world again in a session) loads the host's share save, so its own hold was replaced by the
// host's (Discord 2026-11-07: "their items disappear and the host's items appear").
// The guest sends its hold to the host whenever it changes (K_INV; the first one of every Space world
// it loaded from the host is marked fresh). The host keeps the last one per player key (space_kept.h) for the Space
// world it plays (world_epoch, memory only, like the kept colonies of space_map.cpp, BUG-0195); a fresh
// hold of a player it kept one for is the host's copy: the host sends the kept one back (K_INV_KEPT),
// takes no hold of that player until the answer (K_INV_DONE, resent after 10 s), and the guest makes its
// game's hold that one: the host's items it never had leave, its own come back (AddItemByKey for tools,
// the tool's charges, CreateTradingObject for spice, the stack count of other cargo, AddCargoSlots).
// A first join has nothing kept: the guest starts with the save's hold, as before.
// `coop.fix space.keep_items off`: nothing comes back, the rejoined guest has the host's hold (0.7.9).
static bool g_keep_items_fix = true;
COOP_FIX("space.keep_items", "BUG-0678", g_keep_items_fix, "space: a guest's own cargo hold comes back when it rejoins or reloads (the host keeps it)");
// BUG-0816: all of that only while the guest plays the host's Space save. A connected guest that loads a Space save of
// its own (own_world::space_other) sent that save's hold as a fresh one, the host answered with the co-op hold it kept
// (K_INV_KEPT) and the guest's game replaced its own save's tools, spice and cargo with it (and the host kept the
// own save's hold as the guest's co-op one). Off: as 0.7.12.
static bool g_inv_own_save_fix = true;
COOP_FIX("space.hold_own_save", "BUG-0816", g_inv_own_save_fix, "space: a guest's own Space save keeps its own cargo hold");
static uint32_t g_inv_own_held;
static bool inv_own_save() { return g_inv_own_save_fix && own_world::space_other(); }

using InvItem = tw::InvItem; // a cargo hold and its bytes: wire/space_trade.h (C6)
using Inv = tw::Inv;

static bool read_inv(Inv& out)
{
    void* inv = inventory();
    if (!inv)
        return false;
    out = Inv{};
    out.slots = vcall<int>(inv, 0x88 / 4);
    int n = vcall<int>(inv, 0x5C / 4);
    for (int i = 0; i < n && i < 256; i++) {
        void* it = vcall<void*>(inv, 0x60 / 4, i);
        if (!it || F<int>(it, 0x14) == 3)
            continue;
        InvItem x;
        x.type = (uint8_t)F<int>(it, 0x14);
        memcpy(x.key.v, vcall<const uint32_t*>(it, 0x18 / 4), 12);
        x.count = F<int>(it, 0x10);
        if (void* t = as_tool(it))
            x.ammo = (F<uint32_t>(t, kFlags) & 0x20) ? F<int>(t, kAmmo) : -1;
        out.items.push_back(x);
    }
    return true;
}

using tw::put_inv;
using tw::get_inv;

static std::vector<uint8_t> inv_bytes(const Inv& v)
{
    net::Writer w;
    put_inv(w, v);
    return w.data;
}

static const InvItem* find_item(const Inv& v, uint8_t type, const Key& k)
{
    for (auto& x : v.items)
        if (x.type == type && x.key == k)
            return &x;
    return nullptr;
}

// BUG-0679 (docs/re/space.md#space-kept-hold-limits): the limits of space.keep_items.
// * space.keep_items_slots: a hold with fewer cargo slots than the host's copy had kept the host's extra (empty) slots;
//   now the free ones beyond the own count go (the game's RemoveItem, vt+0x78: a free slot item points at nothing).
// * space.keep_items_cargo: plant, animal and artifact cargo (types 0, 1/6, 5) the host's copy lacked could not be made
//   again; now the game's own factories make it (the ones its mission rewards use, 0xC53500 GOG 2024): animals
//   0xAC0C00 (by species key, type 6 with the flag), plants the plant cargo cache 0xB90560 + the template's Clone (vt
//   +0x24), artifacts 0xC87A60 (by key), then AddItem like spice.
// * space.keep_items_local: the kept hold lived in the host's memory only (a host restart, or another world loaded,
//   lost it) and what changed in the guest's hold while it was away never reached it. Now the guest also keeps its
//   own hold on its disk per host world (host name + planet file: <AppData>\Spore\SporeCoop\holds\<crc>.txt), written
//   whenever it changes in a world whose hold is its own (also after the session ended, as long as that world is
//   open), and a world loaded from the host again gets that hold at once (the host's kept one is then not needed).
static bool g_keep_slots_fix = true, g_keep_cargo_fix = true, g_keep_local_fix = true;
COOP_FIX("space.keep_items_slots", "BUG-0679", g_keep_slots_fix,
         "space: a guest's kept hold has its own number of cargo slots again, not the host's extra ones");
COOP_FIX("space.keep_items_cargo", "BUG-0679", g_keep_cargo_fix,
         "space: a guest's kept plant, animal and artifact cargo comes back too (the game's own factories)");
COOP_FIX("space.keep_items_local", "BUG-0679", g_keep_local_fix,
         "space: a guest keeps its own hold on its disk per host world (host restarts, changes while away)");
static uintptr_t a_AnimalCargo, a_AnimalMgr, a_PlantMgr, a_PlantFind, a_ArtifactCargo;
static uint32_t g_inv_slots_removed, g_inv_cargo_made;

// a plant / animal / artifact cargo item made by the game's factory (nullptr: no factory, no such species)
static void* make_cargo(uint8_t type, const Key& k, int n)
{
    void* out = nullptr;
    if ((type == 1 || type == 6) && a_AnimalCargo && a_AnimalMgr) {
        void* mgr = cdecl_call<void*>(a_AnimalMgr);
        if (!mgr)
            return nullptr;
        thiscall<void>(a_AnimalCargo, mgr, &out, k.v, n, type == 6);
    } else if (type == 0 && a_PlantMgr && a_PlantFind) {
        void* mgr = cdecl_call<void*>(a_PlantMgr);
        gamefixes::PlantProbeGuard pg; // BUG-1820: kept-hold factory skips missing plants instead of cloning fallback
        void* tpl = mgr ? thiscall<void*>(a_PlantFind, mgr, k.v) : nullptr;
        if (tpl)
            vcall<void>(tpl, 0x24 / 4, &out); // Clone
    } else if (type == 5 && a_ArtifactCargo)
        cdecl_call<void>(a_ArtifactCargo, &out, k.v[0], k.v[1], k.v[2]);
    if (!out)
        return nullptr;
    // SP-11: validate pointer readability BEFORE dereferencing type or calling Release.
    if (!skg::readable(out, 0x7C)) {
        H->log(M, SK_WARN, "trade: own hold: factory returned unreadable pointer %p for type %d cargo", out, type);
        return nullptr;
    }
    if (F<int>(out, 0x14) != type) {
        H->log(M, SK_WARN, "trade: own hold: the factory made type %d for a type %d cargo", F<int>(out, 0x14), type);
        void* vt = F<void*>(out, 0);
        if (skg::readable(vt, 0x0C))
            vcall<void>(out, 0x08 / 4);
        return nullptr;
    }
    F<int>(out, 0x10) = n;
    return out;
}

static bool add_cargo(uint8_t type, const Key& k, int n)
{
    void* inv = inventory();
    if (!inv || n <= 0 || !inventory_can_fit_exact(inv, (int)type, k, n))
        return false;
    void* it = make_cargo(type, k, n);
    if (!it)
        return false;
    bool ok = vcall<bool>(inv, 0x80 / 4, it, (void*)nullptr, true); // AddItem
    vcall<void>(it, 0x08 / 4);                                       // Release
    g_inv_cargo_made += ok;
    return ok;
}

// BUG-0826: the items a restore could not make (a plant or animal the game's factory does not know here, spice
// without a free slot) were gone for good: the record on disk and the host's kept copy took the reduced hold right
// after. Now they are kept for the Space world of that restore (memory) and added to what this game records and
// sends as its hold, so the next restore (a rejoin, another load) tries them again. `coop.fix space.keep_items_missed
// off`: the reduced hold is recorded (0.7.12).
static bool g_keep_missed_fix = true;
COOP_FIX("space.keep_items_missed", "BUG-0826", g_keep_missed_fix,
         "space: cargo a rejoin could not put back stays in the guest's kept hold for the next try");
static std::vector<InvItem> g_inv_missed;
static uint32_t g_inv_missed_epoch, g_inv_missed_kept;

// P0-18: Query a tool's immediate prerequisite ResourceKey via cToolManager::LoadTool + GetUpgradeID (0x0104BE90).
// Also returns the loaded tool's canonical ResourceKey (item->vt[0x18/4]) when out_canon is non-null.
static bool tool_upgrade_prereq(void* tm, const Key& k, Key& out_prereq, Key* out_canon = nullptr)
{
    out_prereq = Key{};
    if (!tm || !a_LoadTool || !a_GetUpgradeID)
        return false;
    void* item = nullptr;
    thiscall<bool>(a_LoadTool, tm, k.v, &item);
    if (!item || !skg::readable(item, 0x20))
        return false;
    if (out_canon) {
        if (const uint32_t* ck = vcall<const uint32_t*>(item, 0x18 / 4))
            memcpy(out_canon->v, ck, 12);
    }
    bool has_prereq = false;
    if (void* t = as_tool(item)) {
        if (skg::readable(t, 0x19C)) {
            thiscall<uint32_t*>(a_GetUpgradeID, t, out_prereq.v);
            has_prereq = (out_prereq.v[0] != 0u || out_prereq.v[1] != 0u || out_prereq.v[2] != 0u);
        }
    }
    vcall<void>(item, 0x08 / 4); // Release
    return has_prereq;
}

// P0-18: Restore an upgraded tool by walking its prerequisite chain (GetUpgradeID) and adding each missing
// tier from base to target via LoadTool + AddToInventory(item, 0, true), avoiding both AddToInventory's
// prerequisite rejection and AddItemByKey's fake "New Tool Acquired" toast spam.
static bool add_tool_with_prereqs(void* inv, const Key& target_key)
{
    if (vcall<int>(inv, 0x64 / 4, 2, target_key.v) >= 0)
        return true;
    void* tm = a_ToolMgr ? cdecl_call<void*>(a_ToolMgr) : nullptr;
    if (tm && a_LoadTool && a_GetTool && a_GetUpgradeID) {
        std::vector<Key> chain;
        Key cur = target_key;
        for (int depth = 0; depth < 16; depth++) {
            bool seen = false;
            for (const auto& prev_k : chain)
                if (prev_k == cur) {
                    seen = true;
                    break;
                }
            if (seen)
                break;
            chain.push_back(cur);
            Key prereq{};
            if (!tool_upgrade_prereq(tm, cur, prereq))
                break;
            if (thiscall<void*>(a_GetTool, inv, prereq.v) != nullptr)
                break;
            cur = prereq;
        }
        std::reverse(chain.begin(), chain.end());
        for (const Key& ck : chain) {
            void* item = nullptr;
            thiscall<bool>(a_LoadTool, tm, ck.v, &item);
            if (!item || !skg::readable(item, 0x20))
                break;
            bool ok = vcall<bool>(inv, 0x80 / 4, item, (void*)nullptr, true); // AddToInventory(..., bDoAdd=true)
            vcall<void>(item, 0x08 / 4);                                       // Release
            if (!ok)
                break;
        }
        if (vcall<int>(inv, 0x64 / 4, 2, target_key.v) >= 0)
            return true;
    }
    if (a_AddItemByKey) {
        thiscall<void>(a_AddItemByKey, inv, target_key.v);
        return vcall<int>(inv, 0x64 / 4, 2, target_key.v) >= 0;
    }
    return false;
}

// P0-18: Rebuild cPlayerInventory::mUpgradedToolIds (+0x74, eastl::vector<ResourceKey>) strictly from the
// prerequisite chains of the tools now in mInventoryItems so neither stale Host upgrade history nor duplicate
// entries from chain restoration remain.
static void reconcile_upgraded_tool_ids(void* inv)
{
    void* tm = a_ToolMgr ? cdecl_call<void*>(a_ToolMgr) : nullptr;
    if (!inv || !tm || !a_LoadTool || !a_GetUpgradeID || !a_KeyVecPushBack || !skg::readable((uint8_t*)inv + 0x74, 12))
        return;
    uint8_t* begin = F<uint8_t*>(inv, 0x74);
    uint8_t* end = F<uint8_t*>(inv, 0x78);
    uint8_t* cap = F<uint8_t*>(inv, 0x7C);
    if (end < begin || cap < end || ((uintptr_t)(end - begin) % 12u) != 0u || (uintptr_t)(end - begin) > 12u * 1024u)
        return;
    std::vector<Key> upgraded;
    auto push_unique = [&](const Key& k) {
        if (k.v[0] == 0u && k.v[1] == 0u && k.v[2] == 0u)
            return;
        for (const auto& e : upgraded)
            if (e == k)
                return;
        upgraded.push_back(k);
    };
    int n = vcall<int>(inv, 0x5C / 4);
    for (int i = 0; i < n && i < 256; i++) {
        void* it = vcall<void*>(inv, 0x60 / 4, i);
        void* t = as_tool(it);
        if (!t || !skg::readable(t, 0x19C))
            continue;
        Key prereq{};
        thiscall<uint32_t*>(a_GetUpgradeID, t, prereq.v);
        for (int depth = 0; depth < 16 && (prereq.v[0] || prereq.v[1] || prereq.v[2]); depth++) {
            Key canon = prereq;
            Key next_prereq{};
            bool has_next = tool_upgrade_prereq(tm, prereq, next_prereq, &canon);
            push_unique(canon);
            if (!has_next || next_prereq == prereq)
                break;
            prereq = next_prereq;
        }
    }
    F<uint8_t*>(inv, 0x78) = begin; // ResourceKey is trivial POD (12 bytes); clear keeping capacity
    for (const Key& k : upgraded)
        thiscall<void>(a_KeyVecPushBack, (uint8_t*)inv + 0x74, k.v);
}

// make the game's hold `want`; returns how many items could not be made as they were (logged); `missed` gets them
static uint32_t g_inv_restored, g_inv_failed, g_inv_removed, g_inv_starters_kept;
static int apply_inv(const Inv& want, std::vector<InvItem>* missed = nullptr)
{
    void* inv = inventory();
    if (!inv)
        return -1;
    // P0-17: Clear cached raw Interstellar Drive pointer before removing any items.
    clear_ufo_drive_cache();
    std::vector<uint32_t> want_tools;
    for (auto& x : want.items)
        if (x.type == 2)
            want_tools.push_back(x.key.v[0]);
    std::set<uint32_t> starters_kept_now;
    int failed = 0, removed = 0;
    // 1. what is not mine leaves (the host's items), what is more than mine shrinks: the game's TakeItem
    for (int guard = 0; guard < 256; guard++) {
        int n = vcall<int>(inv, 0x5C / 4), hit = -1, take = -1;
        for (int i = 0; i < n && i < 256 && hit < 0; i++) {
            void* it = vcall<void*>(inv, 0x60 / 4, i);
            if (!it || F<int>(it, 0x14) == 3)
                continue;
            Key k;
            memcpy(k.v, vcall<const uint32_t*>(it, 0x18 / 4), 12);
            uint8_t type = (uint8_t)F<int>(it, 0x14);
            const InvItem* w = find_item(want, type, k);
            if (!w) {
                if (type == 2 &&
                    spacelogic::keep_starter_in_restore(spaceext::starter_tools_sync(), k.v[0], want_tools)) {
                    starters_kept_now.insert(k.v[0]); // BUG-1570: never strip Flight School starter tools / drives
                    continue;
                }
                hit = i, take = -1; // the whole item
            } else if (type != 2 && F<int>(it, 0x10) > w->count && w->count > 0)
                hit = i, take = F<int>(it, 0x10) - w->count;
        }
        if (hit < 0)
            break;
        void* out = nullptr;
        if (!vcall<bool>(inv, 0x7C / 4, hit, &out, take)) { // TakeItem
            failed++;
            H->log(M, SK_WARN, "trade: own hold: item %d not taken out", hit);
            break;
        }
        if (out)
            vcall<void>(out, 0x08 / 4); // Release
        removed++;
    }
    if (!starters_kept_now.empty()) {
        g_inv_starters_kept += (uint32_t)starters_kept_now.size();
        H->log(M, SK_INFO, "trade: own hold: preserved %u starter tools from host save (BUG-1570)",
               (unsigned)starters_kept_now.size());
    }
    // 2. P0-18: restore tools FIRST in prerequisite order so Tier 2-5 upgrades pass AddToInventory's
    // prerequisite check and any +5 cargo slots added by kCargoSlotsType (0xA8CFDBDA) are reconciled in step 3.
    int slots_before_tools = vcall<int>(inv, 0x88 / 4);
    std::vector<const InvItem*> todo_tools, todo_cargo;
    for (auto& x : want.items) {
        if (x.type == 2)
            todo_tools.push_back(&x);
        else
            todo_cargo.push_back(&x);
    }
    for (int pass = 0; pass < 4 && !todo_tools.empty(); pass++) {
        std::vector<const InvItem*> again;
        for (const InvItem* x : todo_tools) {
            int i = vcall<int>(inv, 0x64 / 4, 2, x->key.v); // FindItem
            void* it = i >= 0 ? vcall<void*>(inv, 0x60 / 4, i) : nullptr;
            if (!it) {
                add_tool_with_prereqs(inv, x->key);
                i = vcall<int>(inv, 0x64 / 4, 2, x->key.v);
                it = i >= 0 ? vcall<void*>(inv, 0x60 / 4, i) : nullptr;
            }
            void* t = as_tool(it);
            if (!t) {
                again.push_back(x);
                continue;
            }
            if (x->ammo >= 0 && (F<uint32_t>(t, kFlags) & 0x20))
                set_charges(t, x->ammo);
        }
        todo_tools = std::move(again);
    }
    reconcile_upgraded_tool_ids(inv);
    // 3. P0-18: adjust cargo slots AFTER tool restoration so kCargoSlotsType tools never compound +5 slots per rejoin.
    int slots_after_tools = vcall<int>(inv, 0x88 / 4);
    int target_slots = spacelogic::restore_target_cargo_slots(want.slots, slots_before_tools, g_keep_slots_fix);
    if (target_slots > slots_after_tools && target_slots - slots_after_tools <= 64)
        vcall<void>(inv, 0x94 / 4, target_slots - slots_after_tools); // AddCargoSlots
    for (int guard = 0; target_slots >= 0 && guard < 128 && vcall<int>(inv, 0x88 / 4) > target_slots; guard++) {
        void* free_slot = nullptr;
        int n = vcall<int>(inv, 0x5C / 4);
        for (int i = n - 1; i >= 0 && !free_slot; i--) {
            void* it = vcall<void*>(inv, 0x60 / 4, i);
            if (it && F<int>(it, 0x14) == 3 && vcall<bool>(inv, 0x98 / 4, it)) // IsSlotFree
                free_slot = it;
        }
        if (!free_slot || !vcall<bool>(inv, 0x78 / 4, free_slot)) // RemoveItem
            break;
        g_inv_slots_removed++;
    }
    // 4. restore cargo (spice, plants, animals, artifacts) into the exact cargo slot count
    for (int pass = 0; pass < 4 && !todo_cargo.empty(); pass++) {
        std::vector<const InvItem*> again;
        for (const InvItem* x : todo_cargo) {
            int i = vcall<int>(inv, 0x64 / 4, (int)x->type, x->key.v); // FindItem
            void* it = i >= 0 ? vcall<void*>(inv, 0x60 / 4, i) : nullptr;
            int have = it ? F<int>(it, 0x10) : 0;
            if (have >= x->count)
                continue;
            if (it && x->type != 4) {
                F<int>(it, 0x10) = x->count; // a stack of mine: its count (no new slot needed)
                continue;
            }
            if (x->type == 4 && add_spice(x->key, x->count - have))
                continue;
            if (x->type != 4 && g_keep_cargo_fix && add_cargo(x->type, x->key, x->count - have)) // BUG-0679
                continue;
            again.push_back(x);
        }
        todo_cargo = std::move(again);
    }
    for (const InvItem* x : todo_tools) {
        failed++;
        if (missed)
            missed->push_back(*x);
        H->log(M, SK_WARN, "trade: own hold: %08X (type %d x%d) could not come back", x->key.v[0], x->type, x->count);
    }
    for (const InvItem* x : todo_cargo) {
        failed++;
        if (missed)
            missed->push_back(*x);
        H->log(M, SK_WARN, "trade: own hold: %08X (type %d x%d) could not come back", x->key.v[0], x->type, x->count);
    }
    // P0-17: Refresh cSPSimulatorPlayerUFO::mHandler (+0x1C) via CalcMaxTravelDistance() after drive changes.
    refresh_ufo_drive();
    refresh_palettes();
    g_inv_removed += removed;
    H->log(M, SK_INFO, "trade: own hold back: %u items, %d of the host's out, %d not restored (BUG-0678)",
           (unsigned)want.items.size(), removed, failed);
    return failed;
}

static uint32_t g_inv_holds, g_inv_sent_back, g_inv_done;
static spacekept::KeptStore<Inv> g_store; // host: player key (spaceext::kept_key, BUG-1107) -> its own hold (C5)
// BUG-1833: a leave and a new join can reuse the same id before tick() sees it missing.
// Cancel retries to that slot immediately, keeping the original player's saved state.
PLAYER_STATE("space_inventory_kept",
             [](uint8_t id) { g_store.leave(id); },
             [](uint8_t id) -> size_t { return g_store.bound(id); });

// guest: the Space world of its join, the fresh / restored / "nothing kept" worlds (C5: space_kept.h)
static spacekept::RestoreWindow g_win;
static uint32_t g_inv_sent;
static std::vector<uint8_t> g_inv_last;
static double g_inv_next;

// ---- BUG-0679: the guest's own record of its hold, per host world, on its disk ----
static std::string g_rec_key;        // the host world (host name + planet file) of the record below
static uint32_t g_rec_epoch;         // the Space world whose hold is this player's own (written to the record)
static std::vector<uint8_t> g_rec_last;
static double g_rec_next, g_inv_epoch_t;
static uint32_t g_inv_epoch_seen, g_rec_written, g_rec_used;

static std::wstring rec_dir()
{
    wchar_t p[MAX_PATH];
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, p))) // profile-aware (hooked)
        return L"";
    std::wstring d = std::wstring(p) + L"\\Spore\\SporeCoop";
    CreateDirectoryW(d.c_str(), nullptr);
    d += L"\\holds";
    CreateDirectoryW(d.c_str(), nullptr);
    return d;
}

static uint32_t campaign_home_star()
{
    if (const spacemap::Roster* r = spacemap::roster_of(0); r && r->home_star && r->home_star != 0xFFFFFFFFu)
        return r->home_star;
    if (uint32_t hs = spacerivals::host_home_star())
        return hs;
    if (!spacerivals::active()) {
        void* e = empire();
        if (skg::readable(e, 0xB4)) {
            uint32_t hs = F<uint32_t>(e, 0xB0);
            if (hs && hs != 0xFFFFFFFFu)
                return hs;
        }
    }
    return 0;
}

// the host world this guest plays now: the host's name, planet file, and campaign home star ID
// (prevents a new campaign in the same slot from loading an old endgame hold, SP-15); "" when unknown
static std::string rec_key_now()
{
    std::string host = spaceext::name_of(0), planet = modes::current_world_name();
    if (host.empty() || host == "?" || planet.size() < 5 || planet.compare(planet.size() - 4, 4, ".spo") != 0)
        return "";
    uint32_t hs = campaign_home_star();
    if (!hs)
        return "";
    for (auto& c : planet)
        c = (char)tolower((unsigned char)c);
    char tail[24];
    snprintf(tail, sizeof tail, "|%08X", hs);
    return host + "|" + planet + tail;
}

static std::wstring rec_file(const std::string& key)
{
    std::wstring d = rec_dir();
    if (d.empty() || key.empty())
        return L"";
    char n[16];
    snprintf(n, sizeof n, "%08X", net::crc32_update(0, (const uint8_t*)key.data(), key.size()));
    return d + L"\\" + std::wstring(n, n + strlen(n)) + L".txt";
}

static void rec_write(const std::string& key, const Inv& v)
{
    std::wstring f = rec_file(key);
    FILE* fp = f.empty() ? nullptr : _wfopen(f.c_str(), L"w");
    if (!fp)
        return;
    fprintf(fp, "world %s\nslots %d\n", key.c_str(), v.slots);
    for (auto& x : v.items)
        fprintf(fp, "item %d %08X %08X %08X %d %d\n", x.type, x.key.v[0], x.key.v[1], x.key.v[2], x.count, x.ammo);
    fclose(fp);
    g_rec_written++;
}

static bool rec_read(const std::string& key, Inv& v)
{
    std::wstring f = rec_file(key);
    FILE* fp = f.empty() ? nullptr : _wfopen(f.c_str(), L"r");
    if (!fp)
        return false;
    v = Inv{};
    v.slots = -1;
    bool same = false;
    char line[512];
    while (fgets(line, sizeof line, fp)) {
        std::string l(line);
        while (!l.empty() && (l.back() == '\n' || l.back() == '\r'))
            l.pop_back();
        InvItem x;
        int type = 0;
        if (l.rfind("world ", 0) == 0)
            same = l.substr(6) == key; // (a crc collision of two worlds is no record)
        else if (sscanf(l.c_str(), "slots %d", &v.slots) == 1) {
        } else if (sscanf(l.c_str(), "item %d %x %x %x %d %d", &type, &x.key.v[0], &x.key.v[1], &x.key.v[2], &x.count,
                          &x.ammo) == 6 && type >= 0 && type < 16 && x.count >= 0 && x.count <= 100000 && v.items.size() < 250) {
            x.type = (uint8_t)type;
            v.items.push_back(x);
        }
    }
    fclose(fp);
    return same && v.slots >= 0;
}

static void merge_missed(Inv& v); // BUG-0826
// the hold of a world whose hold is this player's own goes to the record when it changes (at most once a second;
// also while not connected, as long as that world is open: a refund paid at the session end, items picked up after)
static void rec_tick(double now)
{
    if (!g_keep_local_fix || !g_keep_items_fix || g_rec_key.empty() || !spaceext::in_space() ||
        spaceext::world_epoch() != g_rec_epoch || now < g_rec_next)
        return;
    g_rec_next = now + 1.0;
    Inv v;
    if (!read_inv(v))
        return;
    merge_missed(v); // BUG-0826
    std::vector<uint8_t> b = inv_bytes(v);
    if (b == g_rec_last)
        return;
    g_rec_last = std::move(b);
    rec_write(g_rec_key, v);
}

// BUG-0826: a restore of world `e` that left items out: they stay in what this game records and sends as its hold
static void note_missed(uint32_t e, std::vector<InvItem>&& missed)
{
    if (!g_keep_missed_fix)
        return;
    g_inv_missed = std::move(missed);
    g_inv_missed_epoch = e;
    if (!g_inv_missed.empty())
        H->log(M, SK_INFO, "trade: %u items of the own hold could not come back: kept in the record for the next try (BUG-0826)",
               (unsigned)g_inv_missed.size());
}

static void merge_missed(Inv& v)
{
    if (!g_keep_missed_fix || g_inv_missed.empty() || g_inv_missed_epoch != spaceext::world_epoch())
        return;
    for (auto& x : g_inv_missed) {
        bool found = false;
        for (auto& y : v.items)
            if (y.type == x.type && y.key == x.key) {
                found = true;
                if (y.count < x.count)
                    y.count = x.count;
                if (y.ammo < x.ammo)
                    y.ammo = x.ammo;
            }
        if (!found && v.items.size() < 250)
            v.items.push_back(x);
    }
    g_inv_missed_kept++;
}

// this world's hold is mine from now on (restored, or nothing was kept: the save's)
static void rec_own(uint32_t e)
{
    std::string k = rec_key_now();
    if (k.empty())
        return;
    g_rec_key = k;
    g_rec_epoch = e;
    g_rec_last.clear();
    g_rec_next = 0;
}

// Guest: the kept hold can replace this one for 20 s after a fresh report or a retry (BUG-1836).
// In a guest's own Space save (BUG-0816 / BUG-1415) inv_tick never sends a fresh hold and K_INV_KEPT is never applied, so no
// restore is pending (without this check g_win.pending saw world != fresh forever and hold_grants blocked every grant).
static bool inv_restore_pending()
{
    if (!g_keep_items_fix || !spaceext::connected() || spaceext::is_host() || !spaceext::in_space() || inv_own_save())
        return false;
    uint32_t e = spaceext::world_epoch();
    if (!g_win.open(e))
        return false;
    if (g_restore_hold)
        return true; // tests (BUG-1034): a slow restore
    return g_win.pending(e, H->time_seconds(), 20.0);
}

// the host's side: space_kept.h (C5)
static void send_kept_inv(spacekept::Entry<Inv>& k)
{
    tw::InvKept m;
    m.to = k.id;
    m.id = g_store.begin(k, H->time_seconds());
    m.have = true;
    m.inv = k.value;
    net::Writer w;
    m.write(w);
    spaceext::send(K_INV_KEPT, w);
    g_inv_sent_back++;
    H->log(M, SK_INFO, "trade: the own hold of %s (%u items) sent back to it (BUG-0678)", spaceext::name_of(k.id).c_str(),
           (unsigned)k.value.items.size());
}

static void inv_tick(double now)
{
    if (!spaceext::connected()) {
        rec_tick(now); // BUG-0679: the own hold while away
        return;
    }
    if (spaceext::is_host()) {
        g_store.world(spaceext::world_epoch()); // another Space world: the holds kept were of the old one
        g_store.tick(now, partner_here, [](spacekept::Entry<Inv>& k) { send_kept_inv(k); }); // left; no answer: again
        return;
    }
    g_win.joined(spaceext::in_space(), spaceext::world_epoch());
    if (inv_own_save()) { // BUG-0816: a Space save of the guest's own: its hold is nobody else's business
        g_inv_own_held++;
        return;
    }
    if (g_inv_own_save_fix && spaceext::in_space() && !modes::current_world())
        return; // BUG-0816: which save this is is not known yet (its hold goes once it is)
    // only the hold of a world loaded from the host since the join (the first one may be the guest's own world)
    uint32_t e = spaceext::world_epoch();
    if (!spaceext::in_space() || !e || e == g_win.join || now < g_inv_next)
        return;
    g_inv_next = now + 1.0;
    Inv v;
    if (!read_inv(v))
        return;
    bool fresh = g_win.is_fresh(e);
    if (e != g_inv_epoch_seen)
        g_inv_epoch_seen = e, g_inv_epoch_t = now;
    if (fresh && g_keep_local_fix && g_keep_items_fix && e != g_win.applied && !g_restore_hold) {
        // BUG-0679 + Pass 3 (SGA-29): Always wait 2.0 s for the loaded world to settle before sending
        // fresh K_INV (and up to 5.0 s in Space Rivals while campaign_home_star() == 0 waiting on
        // K_ROSTER / K_HOMES) so Guest never overwrites its local disk hold with Host's save.
        if (spacelogic::should_wait_trade_inv_settle(fresh, now - g_inv_epoch_t, is_rivals_mode(),
                                                     campaign_home_star() != 0))
            return;
        std::string key = rec_key_now();
        Inv own;
        if (!key.empty() && rec_read(key, own)) {
            // Defer apply_inv out of Present onto the main loop.
            if (!g_pending_local_inv.valid || g_pending_local_inv.epoch != e) {
                g_pending_local_inv = {true, e, std::move(key), std::move(own)};
                schedule_trade_deferred();
            }
            return;
        }
    }
    rec_tick(now);
    if (!fresh)
        merge_missed(v); // BUG-0826 (a fresh hold is the host's copy: as it is)
    std::vector<uint8_t> b = inv_bytes(v);
    if (!fresh && b == g_inv_last)
        return;
    g_inv_last = std::move(b);
    g_win.sent(e, fresh, now);
    tw::InvMsg m;
    m.to = 0;
    m.id = ++g_inv_sent;
    m.fresh = fresh;
    m.inv = std::move(v);
    net::Writer w;
    m.write(w);
    spaceext::send(K_INV, w);
}

// the host's side of K_INV / K_INV_DONE
static void inv_host(uint8_t kind, uint8_t origin, net::Reader& r)
{
    std::string key = spaceext::kept_key(origin);
    if (key.empty() || key == "?")
        return;
    if (kind == K_INV_DONE) {
        tw::InvDone d;
        if (d.read(r) && g_store.done(origin, d.id, true))
            g_inv_done++;
        return;
    }
    tw::InvMsg m;
    if (!m.read(r))
        return;
    auto& k = g_store.bind(key, origin, spaceext::name_of(origin), true); // its first hold since it joined: bound
    if (m.fresh && k.have && g_keep_items_fix) { // the host's copy: its own goes back
        send_kept_inv(k);
        return;
    }
    if (m.fresh) { // nothing kept (a first join): the guest keeps the save's hold, no restore to wait for
        tw::InvKept none;
        none.to = origin;
        none.id = 0;
        none.have = false;
        net::Writer w;
        none.write(w);
        spaceext::send(K_INV_KEPT, w);
    }
    if (g_store.keep(k, std::move(m.inv))) // not while restoring: the old copy, sent before it got its own back
        g_inv_holds++;
}

static void inv_message(uint8_t kind, uint8_t origin, net::Reader& r)
{
    if (kind == K_INV || kind == K_INV_DONE) {
        if (spaceext::is_host())
            inv_host(kind, origin, r);
        return;
    }
    // K_INV_KEPT, for me
    tw::InvKept m;
    if (spaceext::is_host() || !m.read(r))
        return;
    uint32_t id = m.id;
    uint32_t e = spaceext::world_epoch();
    if (!m.have) { // nothing kept for me: the hold of this world is mine
        if (e == g_win.fresh) {
            g_win.none = e;
            if (e != g_win.applied)
                rec_own(e); // BUG-0679
        }
        return;
    }
    g_win.received(e, H->time_seconds());
    if (g_restore_hold)
        return; // tests (BUG-1034): not taken now, the host sends it again after 10 s
    const Inv& v = m.inv;
    int failed = 0;
    if (inv_own_save()) // BUG-0816: not applied to a Space save of our own (answered as done: the host stops resending)
        g_inv_own_held++;
    else if (g_keep_items_fix && spaceext::in_space() && inventory() && g_win.may_apply(e)) {
        std::vector<InvItem> missed;
        failed = apply_inv(v, &missed);
        if (failed < 0)
            return; // no hold now: the host sends it again
        note_missed(e, std::move(missed)); // BUG-0826
        g_win.applied = e;
        g_inv_restored++;
        g_inv_failed += (uint32_t)failed;
        rec_own(e); // BUG-0679
        g_inv_last.clear(); // the hold now, at once
        g_inv_next = 0;
        spaceext::notice(spaceext::tr("Your cargo hold is back."));
    } else if (e != g_win.applied && g_keep_items_fix)
        return; // not in this world yet: the host sends it again
    tw::InvDone d;
    d.to = 0;
    d.id = id;
    d.restored = 0;
    d.failed = (uint16_t)failed;
    net::Writer w;
    d.write(w);
    spaceext::send(K_INV_DONE, w);
    (void)origin;
}

static void inv_session_end()
{
    g_win.session_end();
    g_inv_last.clear();
    g_inv_next = 0;
    g_pending_local_inv = {};
    g_store.session_end();
}

static std::string inv_text(const Inv& v)
{
    std::string s;
    char b[160];
    snprintf(b, sizeof b, "slots %d items %u\n", v.slots, (unsigned)v.items.size());
    s += b;
    for (auto& x : v.items) {
        snprintf(b, sizeof b, "item type=%d key=%08X %08X %08X count=%d ammo=%d\n", x.type, x.key.v[0], x.key.v[1],
                 x.key.v[2], x.count, x.ammo);
        s += b;
    }
    return s;
}

static std::string inv_status()
{
    std::string s;
    char b[480];
    snprintf(b, sizeof b,
             "keep_items: fix=%d kept=%u holds=%u sent_back=%u done=%u restored=%u failed=%u removed=%u join_epoch=%u "
             "applied_epoch=%u world=%u slots_removed=%u cargo_made=%u record_written=%u record_used=%u record_world=%u own_save_held=%u starters_kept=%u\n",
             (int)g_keep_items_fix, (unsigned)g_store.size(), g_inv_holds, g_inv_sent_back, g_inv_done, g_inv_restored,
             g_inv_failed, g_inv_removed, g_win.join, g_win.applied, spaceext::world_epoch(), g_inv_slots_removed,
             g_inv_cargo_made, g_rec_written, g_rec_used, g_rec_epoch, g_inv_own_held, g_inv_starters_kept);
    s += b;
    for (auto& [n, k] : g_store.entries()) {
        snprintf(b, sizeof b, "  kept '%s' id=%d have=%d restoring=%d items=%u slots=%d\n", k.name.c_str(),
                 k.id == spacekept::kNoId ? -1 : k.id, (int)k.have, (int)k.restoring, (unsigned)k.value.items.size(), k.value.slots);
        s += b;
    }
    return s;
}

// ---------------- frame ----------------
// BUG-0832: owed sale payments, in the first Space frame of the game they were made in (also after the session ended)
static void pay_owed_sales()
{
    if (g_owed_sales.empty() || !here() || inv_restore_pending())
        return;
    auto v = std::move(g_owed_sales);
    g_owed_sales.clear();
    for (auto& o : v) {
        spacelogic::OwedAction a = spaceext::owed_id() ? spaceext::owed_action(o.tag)
                                   : o.tag.epoch == spaceext::world_epoch() ? spacelogic::OwedAction::Pay
                                                                             : spacelogic::OwedAction::Drop;
        if (a == spacelogic::OwedAction::Keep) {
            g_owed_sales.push_back(o); // another game: paid when that one is loaded again
            continue;
        }
        if (a == spacelogic::OwedAction::Drop) {
            g_sales_owed_dropped++;
            H->log(M, SK_INFO, "trade: the payment for %d x %s owed from world %u dropped", o.n, o.name.c_str(), o.tag.epoch);
            continue;
        }
        add_money(o.total);
        g_sales++;
        g_sold += o.n;
        g_earned += o.total;
        g_sales_owed_paid++;
        spaceext::notice(spaceext::tr("Sold ") + std::to_string(o.n) + " " + o.name + ": +$" + std::to_string(o.total));
    }
    while (g_owed_sales.size() > spacelogic::kOwedKeepMax) {
        g_sales_owed_dropped++;
        g_owed_sales.erase(g_owed_sales.begin());
    }
}

static void mark_out_delivered()
{
    if (!spaceext::connected())
        return;
    for (auto& o : g_out) // BUG-0542 / BUG-1648: only trust direct 1-hop transport ACK
        if (o.rel_marked && !o.delivered && (spaceext::is_host() || o.to == 0)) {
            net::Connection* c = conn_for(o.to);
            o.delivered = c && c->rel_acked(o.rel_lo, o.rel_hi);
        }
}

static void apply_pending_local_inv()
{
    if (!g_pending_local_inv.valid)
        return;
    PendingLocalInv p = std::move(g_pending_local_inv);
    g_pending_local_inv = {};
    uint32_t e = spaceext::world_epoch();
    if (!spaceext::connected() || spaceext::is_host() || !spaceext::in_space() || inv_own_save() || !g_keep_local_fix ||
        !g_keep_items_fix || g_restore_hold || e == 0 || e != p.epoch || e == g_win.applied)
        return;
    std::vector<InvItem> missed;
    int failed = apply_inv(p.own, &missed);
    if (failed >= 0) {
        note_missed(e, std::move(missed)); // BUG-0826
        g_win.applied = e;
        g_inv_restored++;
        g_rec_used++;
        g_inv_failed += (uint32_t)failed;
        g_win.fresh = e;
        rec_own(e);
        g_inv_last.clear();
        g_inv_next = 0;
        spaceext::notice(spaceext::tr("Your cargo hold is back."));
        H->log(M, SK_INFO, "trade: own hold from this game's record of %s (BUG-0679)", p.key.c_str());
    }
}

static void flush_pending_end_ops()
{
    if (g_pending_end_ops.empty())
        return;
    auto ops = std::move(g_pending_end_ops);
    g_pending_end_ops.clear();
    for (auto& op : ops) {
        if (op.kind == PendingEndOp::Refund) {
            refund(op.o, op.n, op.why);
        } else if (op.kind == PendingEndOp::SalePay) {
            bool other_world = g_sale_pay_world_fix && spaceext::owed_id() && op.o.tag.epoch != spaceext::world_epoch();
            if (here() && !other_world) {
                int total = op.n * op.o.price;
                add_money(total);
                g_sales++;
                g_sold += op.n;
                g_earned += total;
                if (!op.why.empty())
                    spaceext::notice(op.why);
            } else if (g_sale_owed_fix) {
                g_owed_sales.push_back({op.n * op.o.price, op.n, op.o.name, op.o.tag});
                g_sales_owed++;
            }
        } else if (op.kind == PendingEndOp::ToolDeliver) {
            const bool in_sp = spaceext::in_space() && inventory() != nullptr;
            const bool rank_denied = in_sp && gift_denied_for(op.o.key.v[0], true, op.rivals);
            auto act = spacelogic::classify_end_tool_deliver(op.o.tag.epoch == spaceext::world_epoch(), op.solo_guest,
                                                             inv_own_save(), spaceext::in_space(),
                                                             inventory() != nullptr, g_refund_fix, rank_denied);
            if (act == spacelogic::EndToolDeliverAction::Drop)
                continue;
            if (act == spacelogic::EndToolDeliverAction::ApplyNow) {
                int got = add_charges(op.o.key, op.n);
                g_gifts_got++;
                g_charges_got += got;
                if (got > 0) {
                    spaceext::notice(op.why + spaceext::tr(" gave you ") + std::to_string(got) + " x " +
                                     op.o.name +
                                     (got < op.n ? spaceext::tr(" (the rest did not fit)")
                                                 : ""));
                }
            } else {
                g_owed.push_back({op.o, op.n, op.why, true, op.rivals});
                g_owed_new = true;
            }
        } else if (op.kind == PendingEndOp::SaleDemand) {
            if (op.o.tag.epoch != spaceext::world_epoch() || op.solo_guest || inv_own_save() || op.rivals)
                continue;
            double now = H ? H->time_seconds() : 0.0;
            int got = spaceext::in_space() ? g_demand.take(op.o.planet, op.n, now, kDemand, kDemandWindow) : 0;
            g_bought += got;
            if (got > 0) {
                spaceext::notice(op.why + spaceext::tr(" sold ") + std::to_string(got) +
                                 " " + op.o.name +
                                 spaceext::tr(" to your colony: the galaxy paid $") +
                                 std::to_string((long long)got * op.o.price));
            }
        }
    }
}

static void tick_pending_outside_frame(double now)
{
    if (g_refund_fix)
        pay_owed(); // also after the session ended
    pay_owed_sales(); // BUG-0832
    handle_waiting(); // BUG-1034 (also after the session ended: the sender counts them as delivered)
    if (!spaceext::connected())
        return;
    mark_out_delivered();
    // a partner who left before answering: what was on its way comes back
    for (size_t i = 0; i < g_out.size();) {
        if (g_offer_answer_fix && g_out[i].kind == K_OFFER && spacelogic::offer_unanswered(g_out[i].t, now, g_offer_life)) {
            Out o = g_out[i]; // BUG-1491: the partner never took it (its own list declines an offer after kOfferLife)
            g_out.erase(g_out.begin() + i);
            g_offers_unanswered++;
            refund(o, o.n, spaceext::name_of(o.to) + spaceext::tr(" did not answer"));
            continue;
        }
        if (partner_here(g_out[i].to)) {
            i++;
            continue;
        }
        Out o = g_out[i];
        g_out.erase(g_out.begin() + i);
        // BUG-1733: match on_session_end() BUG-0542 rule; never refund already-delivered K_TOOL/K_SELL
        // when the receiver disconnects before K_ACK (prevents deterministic item/spice duplication).
        if (!spacelogic::should_refund_on_peer_leave(g_delivered_fix, o.delivered, o.kind == K_OFFER)) {
            g_kept_at_end++;
            H->log(M, SK_INFO, "trade: %d x %s reached %s before they left: not given back", o.n, o.name.c_str(),
                   spaceext::name_of(o.to).c_str());
            bool other_world = g_sale_pay_world_fix && spaceext::owed_id() && o.tag.epoch != spaceext::world_epoch();
            if (o.kind == K_SELL && here() && !other_world) {
                int total = o.n * o.price;
                add_money(total);
                g_sales++;
                g_sold += o.n;
                g_earned += total;
            } else if (o.kind == K_SELL && g_sale_owed_fix) {
                g_owed_sales.push_back({o.n * o.price, o.n, o.name, o.tag});
                g_sales_owed++;
            }
            continue;
        }
        if (o.kind == K_SELL)
            g_demand.undo(o.planet, o.n, o.t);
        refund(o, o.n, spaceext::name_of(o.to) + spaceext::tr(" left"));
    }
}

static void trade_deferred_task(void*)
{
    g_pending_trade_scheduled = false;
    // Restore kept local cargo hold FIRST so any session-end ToolDeliver charges apply on top of it,
    // then drain queued ACKs/trade messages and deferred session-end operations.
    apply_pending_local_inv();
    flush_pending_trade_impl();
    flush_pending_end_ops();
    tick_pending_outside_frame(H ? H->time_seconds() : 0.0);
}

static void tick_pending(double /*now*/)
{
    mark_out_delivered();
    if (!g_pending_trade.empty() || !g_pending_end_ops.empty() || g_pending_local_inv.valid || !g_owed.empty() ||
        !g_owed_sales.empty() || !g_waiting.empty() || !g_out.empty())
        schedule_trade_deferred();
}

static void tick(double now)
{
    inv_tick(now);
    tick_pending(now);
    if (!spaceext::connected())
        return;
    for (size_t i = 0; i < g_offers.size();) {
        if (!partner_here(g_offers[i].from)) {
            g_offers.erase(g_offers.begin() + i);
            continue;
        }
        // unanswered for too long, or the host ended rivals mode (one budget again: nothing to pay)
        if (now - g_offers[i].t > g_offer_life || !is_rivals_mode() ||
            (g_offer_alliance_fix && !spacerivals::can_jump_to_partner(g_offers[i].from))) {
            answer_offer(g_offers[i].id, false, g_offers[i].from); // erases it
            continue;
        }
        i++;
    }
}

// SP-09: when space.trade is toggled off in F3, keep draining owed refunds, owed sale payments,
// waiting gift deliveries, and outgoing trade timeouts (mirrors space_contracts.cpp BUG-1037).
static void tick_off(double now)
{
    inv_tick(now); // BUG-1838: a guest still gets its own hold when player trading is disabled
    tick_pending(now);
    for (size_t i = 0; i < g_offers.size();) {
        if (g_off_refund_fix && partner_here(g_offers[i].from)) {
            answer_offer(g_offers[i].id, false, g_offers[i].from);
            continue;
        }
        if (!spaceext::connected() || !partner_here(g_offers[i].from) || now - g_offers[i].t > g_offer_life ||
            !is_rivals_mode()) {
            g_offers.erase(g_offers.begin() + i);
            continue;
        }
        i++;
    }
}

// lifecycle-exempt: a Space feature (space_ext.h), run by spaceext::session_end_all from the spacecoop.session hook
static void on_session_end()
{
    // Reconcile queued ACKs and already-delivered K_TOOL / K_SELL payloads BEFORE tearing down g_out / g_applied_trade_set.
    if (!g_pending_trade.empty()) {
        auto pending_msgs = std::move(g_pending_trade);
        g_pending_trade.clear();
        const uint32_t cur_ep = spaceext::world_epoch();
        const spacelogic::WorldTag cur_tag = spaceext::world_tag();
        void* cur_emp = empire();
        const uint32_t cur_saves = spaceext::saves();
        for (const auto& pm : pending_msgs) {
            net::Reader r(pm.payload.data(), pm.payload.size());
            auto act = spacelogic::session_end_pending_action(
                is_trade_ack(pm.kind), pm.kind, cur_ep != 0 && pm.epoch == cur_ep, pm.solo_guest, pm.allowed);
            if (act == spacelogic::SessionEndPendingAction::SettleAck) {
                settle_ack_pure_state(pm.kind, pm.origin, r, pm.from_name);
            } else if (act == spacelogic::SessionEndPendingAction::ToolDeliver) {
                tw::Tool m;
                if (m.read(r) && m.to == pm.my_id && note_applied_trade(pm.origin, K_TOOL, m.id)) {
                    Out o;
                    o.id = m.id;
                    o.kind = K_TOOL;
                    o.to = pm.origin;
                    o.key = m.key;
                    o.n = m.n;
                    o.name = m.name;
                    o.emp = cur_emp;
                    o.saves = cur_saves;
                    o.tag = cur_tag;
                    o.tag.epoch = pm.epoch;
                    g_pending_end_ops.push_back(
                        {PendingEndOp::ToolDeliver, o, m.n, pm.from_name, pm.solo_guest, pm.rivals});
                }
            } else if (act == spacelogic::SessionEndPendingAction::SaleDemand && !pm.rivals) {
                tw::Sell m;
                if (m.read(r) && m.to == pm.my_id && note_applied_trade(pm.origin, K_SELL, m.id)) {
                    Out o;
                    o.id = m.id;
                    o.kind = K_SELL;
                    o.to = pm.origin;
                    o.planet = m.planet;
                    o.n = m.n;
                    o.price = m.price;
                    o.name = m.name;
                    o.emp = cur_emp;
                    o.saves = cur_saves;
                    o.tag = cur_tag;
                    o.tag.epoch = pm.epoch;
                    g_pending_end_ops.push_back(
                        {PendingEndOp::SaleDemand, o, m.n, pm.from_name, pm.solo_guest, pm.rivals});
                }
            }
        }
    }
    // nobody can answer any more: what was on its way comes back (it may have arrived: we can't know)
    auto out = g_out;
    g_out.clear();
    for (auto& o : out) {
        // BUG-0542: the partner's side had it: a gift or a sale was kept there at once (what did not
        // fit would have come back with the answer that is now lost); only an offer waits for a click
        if (g_delivered_fix && o.delivered && o.kind != K_OFFER) {
            g_kept_at_end++;
            H->log(M, SK_INFO, "trade: %d x %s reached %s before the session ended: not given back", o.n, o.name.c_str(),
                   spaceext::name_of(o.to).c_str());
            bool other_world = g_sale_pay_world_fix && spaceext::owed_id() && o.tag.epoch != spaceext::world_epoch(); // BUG-1485
            if (o.kind == K_SELL && here() && !other_world) { // the sale went through: defer AddMoney out of Present
                g_pending_end_ops.push_back({PendingEndOp::SalePay, o, o.n, ""});
            } else if (o.kind == K_SELL && g_sale_owed_fix) { // BUG-0832: paid back in Space
                g_owed_sales.push_back({o.n * o.price, o.n, o.name, o.tag});
                g_sales_owed++;
            }
            continue;
        }
        if (o.kind == K_SELL)
            g_demand.undo(o.planet, o.n, o.t);
        if (g_refund_fix || spaceext::in_space())
            defer_or_owe_refund(o, o.n, ""); // outside Space: owed until we are back; in Space: deferred out of Present
    }
    g_offers.clear();
    g_pending_trade.clear();
    g_applied_trade_set.clear();
    g_applied_trade_ring.clear();
    g_demand.clear_observed();
    g_sel_to = 0xFF;
    g_slot_gens.on_session_end();
    if (g_hold == 3)
        g_hold = 0;
    inv_session_end();
    if (!g_pending_end_ops.empty() || !g_owed.empty() || !g_owed_sales.empty())
        schedule_trade_deferred();
}

// ---------------- the Space page ----------------
static std::vector<spacecoop::Partner> gift_partners()
{
    auto& c = spaceext::ctx();
    std::vector<spacecoop::Partner> out;
    if (!c.partners)
        return out;
    for (auto& p : c.partners())
        if (spacerivals::can_jump_to_partner(p.id)) // BUG-1786 (SPACE-04)
            out.push_back(p);
    return out;
}

static std::vector<spaceext::Row> rows()
{
    std::vector<spaceext::Row> v;
    using spaceext::tr;
    if (!spaceext::in_space() || !spaceext::connected() || !inventory() ||
        (!spaceext::is_host() && own_world::space_other()))
        return v;
    // rivals: offers to us first (they wait for an answer)
    for (auto& of : g_offers) {
        spaceext::Row r;
        r.text = spaceext::name_of(of.from) + tr(" offers ") + std::to_string(of.n) + " " + of.name + " $" +
                 std::to_string(of.n * of.price);
        r.color = 0xFFFFD040;
        r.button = tr("Accept");
        uint32_t id = of.id;
        r.on_click = [id] { answer_offer(id, true); };
        v.push_back(std::move(r));
        spaceext::Row d;
        d.text = tr("  (declined by itself after 2 minutes)");
        d.button = tr("Decline");
        d.on_click = [id] { answer_offer(id, false); };
        v.push_back(std::move(d));
        break; // one at a time
    }
    // our offers waiting for an answer
    for (auto& o : g_out)
        if (o.kind == K_OFFER) {
            spaceext::Row r;
            r.text = tr("Offer to ") + spaceext::name_of(o.to) + ": " + std::to_string(o.n) + " " + o.name +
                     tr(", waiting");
            if (!o.cancel_sent) {
                r.button = tr("Withdraw");
                uint32_t id = o.id;
                uint8_t to = o.to;
                r.on_click = [id, to] {
                    for (auto& x : g_out)
                        if (x.id == id)
                            x.cancel_sent = true;
                    tw::OfferCancel m;
                    m.to = to;
                    m.id = id;
                    net::Writer w;
                    m.write(w);
                    spaceext::send(K_OFFER_CANCEL, w);
                };
            }
            v.push_back(std::move(r));
            break;
        }
    if (spaceext::hold_outgoing_cargo()) {
        spaceext::Row r;
        r.text = tr("Restoring your cargo hold");
        v.push_back(std::move(r));
        return v;
    }
    // tool gifts
    auto ps = gift_partners();
    if (!ps.empty()) {
        auto ts = tools();
        size_t pi = 0;
        for (size_t i = 0; i < ps.size(); i++)
            if (ps[i].id == g_sel_to)
                pi = i;
        auto& to = ps[pi];
        if (!ts.empty()) {
            size_t ti = 0;
            for (size_t i = 0; i < ts.size(); i++)
                if (ts[i].key.v[0] == g_sel_tool)
                    ti = i;
            auto& t = ts[ti];
            int n = gift_step(t);
            spaceext::Row r;
            // (the button is narrow: the partner's name goes into the text)
            r.text = t.name + " x" + std::to_string(t.ammo) +
                     (ts.size() > 1 ? " (" + std::to_string(ti + 1) + "/" + std::to_string(ts.size()) + ")" : "") +
                     tr(", for ") + to.name;
            r.button = tr("Give ") + std::to_string(n);
            Key k = t.key;
            uint8_t id = to.id;
            GiveButton shown{g_slot_gens.session_gen, spaceext::world_epoch(), is_rivals_mode(),
                             id, g_slot_gens.current_slot_gen(id), spaceext::kept_key(id), to.name, k, n};
            r.on_click = [shown] {
                std::string e = give_tool(shown.tool_key, shown.n, shown.to, &shown);
                if (!e.empty())
                    spaceext::notice(spaceext::tr("Can't give: ") + e);
            };
            v.push_back(std::move(r));
            if (ts.size() > 1) {
                spaceext::Row nx;
                nx.text = tr("  more tools to give");
                nx.button = tr("Next tool");
                uint32_t next = ts[(ti + 1) % ts.size()].key.v[0];
                nx.on_click = [next] { g_sel_tool = next; };
                v.push_back(std::move(nx));
            }
        }
        if (ps.size() > 1) {
            spaceext::Row r;
            r.text = tr("Gifts go to ") + to.name;
            r.button = tr("Other partner");
            uint8_t next = ps[(pi + 1) % ps.size()].id;
            r.on_click = [next] { g_sel_to = next; };
            v.push_back(std::move(r));
        }
    }
    // spice trade with a partner colony here
    Deal d;
    std::string why;
    if (best_deal(d, &why)) {
        spaceext::Row r;
        bool rivals = is_rivals_mode();
        r.text = spaceext::name_of(d.col.owner) + tr("'s ") + (d.col.name.empty() ? tr("colony") : d.col.name) +
                 tr(" buys ") + d.spice.name + " $" + std::to_string(d.price) +
                 (rivals ? tr(" (1.5x market)") : tr(" (2x market)"));
        r.color = 0xFF80FF80;
        r.button = (rivals ? tr("Offer ") : tr("Sell ")) + std::to_string(d.n);
        SaleButton shown{spaceext::world_epoch(), rivals, d.col.owner, spaceext::kept_key(d.col.owner),
                         d.col.planet, d.spice.key, d.price, d.n};
        r.on_click = [shown] {
            std::string e = sell(kSaleStep, &shown);
            if (!e.empty())
                spaceext::notice(spaceext::tr("Can't sell: ") + e);
        };
        v.push_back(std::move(r));
    } else if (!why.empty()) {
        spaceext::Row r;
        r.text = why;
        v.push_back(std::move(r));
    }
    return v;
}

static std::string status()
{
    char b[900];
    snprintf(b, sizeof b,
             "trade: gifts_sent=%u gifts_got=%u charges_sent=%u charges_got=%u charges_back=%u sales=%u sold=%u "
             "bought=%u earned=%lld paid=%lld offers_sent=%u offers_got=%u refunds=%u pending=%u offers=%u owed=%u "
             "owed_paid=%u owed_dropped=%u owed_kept=%u world=%u delivered=%u kept_at_end=%u sales_owed=%u/%u/%u/%u "
             "waiting=%u waited=%u offer_waits=%u restore_pending=%d grant_waits=%u pay_owed=%u declined_full=%u "
             "cancel_unknown=%u unanswered=%u offer_limit=%u\n",
             g_gifts_sent, g_gifts_got, g_charges_sent, g_charges_got, g_charges_back, g_sales, g_sold, g_bought,
             (long long)g_earned, (long long)g_paid, g_offers_sent, g_offers_got, g_refunds, (unsigned)g_out.size(),
             (unsigned)g_offers.size(), (unsigned)g_owed.size(), g_owed_paid, g_owed_dropped, g_owed_kept, spaceext::world_epoch(),
             (unsigned)std::count_if(g_out.begin(), g_out.end(), [](const Out& o) { return o.delivered; }), g_kept_at_end,
             (unsigned)g_owed_sales.size(), g_sales_owed, g_sales_owed_paid, g_sales_owed_dropped, (unsigned)g_waiting.size(),
             g_waiting.held(), g_offer_waits, (int)inv_restore_pending(), g_grant_waits, g_pay_owed, g_offers_declined_full,
             g_cancel_unknown, g_offers_unanswered, (unsigned)g_offer_limit);
    return b;
}

static Key tool_key(const std::string& s)
{
    Key k;
    k.v[0] = (uint32_t)strtoul(s.c_str(), nullptr, 16);
    return k;
}

// coop.space trade [tools | all | give <inst> <n> [to] | ammo <inst> <n> | spices | spice <i> <n> |
//                   take <inst> <n> | sell [n] | deal | offers | accept <id> | decline <id> | money]
static std::string debug(const std::vector<std::string>& a)
{
    if (a.empty())
        return status();
    // BUG-1932: an open Space save may be suspended by an editor or adventure.
    if ((a[0] == "money" || a[0] == "spices" || a[0] == "spice" || a[0] == "deal" || a[0] == "give") &&
        !spaceext::in_space())
        return "not in Space\n";
    char b[300];
    std::string s;
    if (a[0] == "tools" || a[0] == "all") {
        for (auto& t : tools(a[0] == "all")) {
            snprintf(b, sizeof b, "tool %08X %08X %08X '%s' ammo=%d max=%d giftable=%d\n", t.key.v[0], t.key.v[1], t.key.v[2],
                     t.name.c_str(), t.ammo, t.max, (int)t.giftable);
            s += b;
        }
        return s.empty() ? "no tools\n" : s;
    }
    if (a[0] == "give" && a.size() > 2) {
        uint8_t to = a.size() > 3 ? (uint8_t)atoi(a[3].c_str()) : 0xFF;
        if (to == 0xFF)
            for (auto& p : gift_partners())
                to = p.id;
        std::string e = give_tool(tool_key(a[1]), atoi(a[2].c_str()), to);
        return e.empty() ? "given\n" : e + "\n";
    }
    if (a[0] == "ammo" && a.size() > 2) { // tests: set the charges of an own tool
        void* inv = inventory();
        Key k = tool_key(a[1]);
        void* t = inv ? as_tool(vcall<void*>(inv, 0x68 / 4, k.v)) : nullptr;
        if (!t)
            return "no such tool\n";
        set_charges(t, atoi(a[2].c_str()));
        refresh_palettes();
        snprintf(b, sizeof b, "ammo %d max %d\n", F<int>(t, kAmmo), F<int>(t, kMaxAmmo));
        return b;
    }
    if (a[0] == "spices") {
        auto keys = spice_keys();
        for (size_t i = 0; i < keys.size(); i++) {
            snprintf(b, sizeof b, "spice %zu %08X %08X %08X value=%.1f price=%d\n", i, keys[i].v[0], keys[i].v[1], keys[i].v[2],
                     spice_value(keys[i]), unit_price(keys[i]));
            s += b;
        }
        for (auto& c : spices()) {
            snprintf(b, sizeof b, "cargo %08X '%s' x%d\n", c.key.v[0], c.name.c_str(), c.count);
            s += b;
        }
        snprintf(b, sizeof b, "free cargo slots %d\n", inventory() ? vcall<int>(inventory(), 0x8C / 4) : -1);
        return s + b;
    }
    if (a[0] == "spice" && a.size() > 2) { // tests: n spice of the i-th spice commodity into the cargo
        auto keys = spice_keys();
        size_t i = (size_t)atoi(a[1].c_str());
        if (i >= keys.size())
            return "no such spice\n";
        return add_spice(keys[i], atoi(a[2].c_str())) ? "added\n" : "not added (no free cargo slot?)\n";
    }
    if (a[0] == "take" && a.size() > 2) { // tests: remove n spice of instance <hex>
        Key k;
        for (auto& c : spices())
            if (c.key.v[0] == tool_key(a[1]).v[0])
                k = c.key;
        return take_spice(k, atoi(a[2].c_str())) ? "taken\n" : "not taken\n";
    }
    if (a[0] == "deal") {
        Deal d;
        std::string why;
        if (!best_deal(d, &why))
            return "no deal: " + why + "\n";
        snprintf(b, sizeof b, "deal %s planet %08X spice %08X '%s' x%d price %d\n", spaceext::name_of(d.col.owner).c_str(),
                 d.col.planet, d.spice.key.v[0], d.spice.name.c_str(), d.n, d.price);
        return b;
    }
    if (a[0] == "sell") {
        std::string e = sell(a.size() > 1 ? atoi(a[1].c_str()) : kSaleStep);
        return e.empty() ? "sent\n" : e + "\n";
    }
    if (a[0] == "offers") {
        for (auto& o : g_offers) {
            snprintf(b, sizeof b, "offer %08X from %u %s x%d price %d\n", o.id, o.from, o.name.c_str(), o.n, o.price);
            s += b;
        }
        return s.empty() ? "no offers\n" : s;
    }
    if ((a[0] == "accept" || a[0] == "decline") && a.size() > 1) {
        answer_offer((uint32_t)strtoul(a[1].c_str(), nullptr, 16), a[0] == "accept");
        return "answered\n";
    }
    if ((a[0] == "refundfix" || a[0] == "away" || a[0] == "hold") && a.size() > 1) {
        // refundfix 0: refunds at once, wherever we are (before BUG-0058); away 1: act as outside
        // Space (no inventory); hold 1: leave gifts unanswered (tests)
        bool on = a[1] != "0";
        if (a[0] == "hold") { // 2: add, but do not answer (BUG-0542)
            g_hold = std::clamp(atoi(a[1].c_str()), 0, 3);
            return "hold " + std::to_string(g_hold) + "\n";
        }
        (a[0] == "refundfix" ? g_refund_fix : g_away) = on;
        return a[0] + (on ? " 1\n" : " 0\n");
    }
    if (a[0] == "restorehold" && a.size() > 1) { // tests (BUG-1034): 1 the guest's restore waits until 0
        g_restore_hold = a[1] != "0";
        return std::string("restorehold ") + (g_restore_hold ? "1" : "0") + "\n";
    }
    if (a[0] == "inv") { // BUG-0678: the game's hold as the game holds it
        Inv v;
        return read_inv(v) ? inv_text(v) : "no inventory\n";
    }
    if (a[0] == "kept") { // BUG-0678: the host's kept holds, the guest's restore
        snprintf(b, sizeof b, "missed: fix=%d items=%u world=%u merged=%u\n", (int)g_keep_missed_fix,
                 (unsigned)g_inv_missed.size(), g_inv_missed_epoch, g_inv_missed_kept); // BUG-0826
        return inv_status() + b;
    }
    if (a[0] == "cargo" && a.size() >= 3) { // tests (BUG-0679): cargo <type 0|1|5|6> <hex instance>[:type:group] [n]: the game's factory
        Key k;
        k.v[0] = (uint32_t)strtoul(a[2].c_str(), nullptr, 16);
        sscanf(a[2].c_str(), "%x:%x:%x", &k.v[0], &k.v[1], &k.v[2]); // BUG-1148: a species key as a planet record holds it
        int n = a.size() > 3 ? atoi(a[3].c_str()) : 1;
        bool ok = add_cargo((uint8_t)atoi(a[1].c_str()), k, n);
        snprintf(b, sizeof b, "cargo %s %08X x%d: %s\n", a[1].c_str(), k.v[0], n, ok ? "added" : "not made");
        return b;
    }
    if (a[0] == "forget") { // tests (BUG-0679): this game's hold records go (memory and disk)
        g_rec_key.clear();
        g_rec_epoch = 0;
        g_rec_last.clear();
        std::wstring d = rec_dir();
        WIN32_FIND_DATAW fd;
        int n = 0;
        HANDLE h = d.empty() ? INVALID_HANDLE_VALUE : FindFirstFileW((d + L"\\*.txt").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do
                n += DeleteFileW((d + L"\\" + fd.cFileName).c_str()) ? 1 : 0;
            while (FindNextFileW(h, &fd));
            FindClose(h);
        }
        snprintf(b, sizeof b, "forgot %d hold records\n", n);
        return b;
    }
    if (a[0] == "slots" && a.size() >= 2) { // tests (BUG-0679): slots <n>: AddCargoSlots(n)
        void* inv = inventory();
        int n = atoi(a[1].c_str());
        if (!inv || n <= 0 || n > 64)
            return "no inventory or bad n\n";
        vcall<void>(inv, 0x94 / 4, n);
        snprintf(b, sizeof b, "slots %d\n", vcall<int>(inv, 0x88 / 4));
        return b;
    }
    if (a[0] == "money") {
        snprintf(b, sizeof b, "money %d\n", money());
        return b;
    }
    if (a[0] == "offerlife" && a.size() > 1) { // tests (BUG-1485): an offer waits this long (kOfferLife), on both games
        g_offer_life = std::clamp(atof(a[1].c_str()), 10.0, 3600.0);
        snprintf(b, sizeof b, "offer life %.0f s\n", g_offer_life);
        return b;
    }
    if (a[0] == "offerlimit" && a.size() > 1) { // tests (BUG-1491): the partners' offers this game holds at most
        g_offer_limit = (size_t)std::clamp(atoi(a[1].c_str()), 0, (int)kMaxOffers);
        snprintf(b, sizeof b, "offer limit %u\n", (unsigned)g_offer_limit);
        return b;
    }
    return "usage: coop.space trade [tools | all | give <inst> <n> [to] | ammo <inst> <n> | spices | spice <i> <n> | "
           "take <inst> <n> | deal | sell [n] | offers | accept <id> | decline <id> | money | refundfix 0|1 | "
           "away 0|1 | hold 0|1|2|3 | restorehold 0|1 | kept | cargo <type> <inst> [n] | slots <n>]\n";
}

static bool init(const SkHost* h, SkMod* m)
{
    H = h;
    M = m;
    auto S = [](const char* n) { return H->sym(n); };
    a_SpaceGame = S("Simulator::cSimulatorSpaceGame::ptr");
    a_AddItemByKey = S("Simulator::cPlayerInventory::AddItemByKey");
    a_AddAmmo = S("Simulator::cSpaceToolData::AddAmmo");
    a_ConsumeAmmo = S("Simulator::cSpaceToolData::ConsumeAmmo");
    a_Trading = S("Simulator::cSpaceTrading::Get");
    a_CreateTrading = S("Simulator::cSpaceTrading::CreateTradingObject");
    a_AddMoney = S("Simulator::cEmpire::AddMoney");
    a_PlayerEmpire = S("Simulator::GetPlayerEmpire");
    a_PropMgr = S("App::IPropManager::Get");
    a_GetFloat = S("App::Property::GetFloat");
    a_Tune = S("SporeCoop::DifficultyTuning_GetFloat");
    a_MessageMgr = S("App::IMessageManager::Get");
    a_BadgeRank = S("SporeCoop::BadgeManager_GetRank");     // GD-62
    a_PlayerUFOGet = S("Simulator::cSimulatorPlayerUFO::Get"); // P0-17
    a_ToolMgr = S("Simulator::cToolManager::Get");             // P0-18
    a_LoadTool = S("Simulator::cToolManager::LoadTool");       // P0-18
    a_GetTool = S("Simulator::cPlayerInventory::GetTool");     // P0-18
    a_CalcMaxTravelDistance = H->rebase(kEP1_PlayerUFO_CalcMaxTravelDistance);
    a_GetUpgradeID = H->rebase(kEP1_ToolData_GetUpgradeID);
    a_KeyVecPushBack = H->rebase(kEP1_KeyVec_PushBack);
    a_AnimalCargo = S("SporeCoop::AnimalCargo_Create");        // BUG-0679
    a_AnimalMgr = S("SporeCoop::AnimalCargo_Manager");
    a_PlantMgr = S("SporeCoop::PlantCargo_Manager");
    a_PlantFind = S("SporeCoop::PlantCargo_Template");
    a_ArtifactCargo = S("SporeCoop::ArtifactCargo_Create");
    bool ok = a_SpaceGame && a_AddItemByKey && a_AddAmmo && a_ConsumeAmmo && a_Trading && a_CreateTrading && a_AddMoney &&
              a_PlayerEmpire;
    H->log(M, ok ? SK_INFO : SK_WARN, "space trade: gifts %s, spice prices %s", ok ? "on" : "off",
           a_PropMgr && a_GetFloat ? (a_Tune ? "on" : "on (no difficulty multiplier)") : "off");
    return ok;
}

static bool reg = spaceext::add({.name = "trade",
                                 .kind_lo = 70,
                                 .kind_hi = 79,
                                 .init = init,
                                 .tick = tick,
                                 .tick_off = tick_off,
                                 .on_message = on_message,
                                 .on_message_off = [](uint8_t kind, uint8_t origin, net::Reader& r) {
                                     if (g_off_refund_fix || kind == K_INV || kind == K_INV_KEPT || kind == K_INV_DONE)
                                         on_message(kind, origin, r);
                                 },
                                 .on_session_end = on_session_end,
                                 .rows = rows,
                                 .status = status,
                                 .debug = debug});

} // namespace spacetrade

namespace spaceext {
bool hold_outgoing_cargo()
{
    return spacetrade::g_own_hold_fix && spacetrade::inv_restore_pending();
}

// BUG-1415: see space_ext.h
bool hold_grants()
{
    if (!spacetrade::g_grant_wait_fix || !spacetrade::inv_restore_pending())
        return false;
    spacetrade::g_grant_waits++;
    return true;
}
} // namespace spaceext
