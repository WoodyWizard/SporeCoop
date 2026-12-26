// Shared diplomacy (Space 0.7 feature 8, docs/09-coop-design.md; game knowledge: docs/re/space.md 12).
//
// The players act as one people toward the NPC empires: every relationship event between the own
// empire and an NPC empire (a gift, a mission, a trade, an attack, a compliment...) and every change
// of the war / alliance state is replayed on the partners through the same game functions, and the
// host's whole relation table is sent from time to time (and when a guest asks) so that missed
// messages, rejoins and the game's own drift converge on the host's state.
//
// Where the state lives (both builds): cRelationshipManager (Get(), space mode) +0x24 is a
// map<pair<pol, pol>, cRelationshipData>; the pair is normalized so the player is second. Data:
// +0x00 cached value, +0x04 flags (bit 0 war, bit 1 alliance), +0x08 map<eventId, float> (the
// relation is the sum of the events, clamped by CalculateRelationship). The core of every event is
// the ApplyEvent hook (0xD05DD0); DeclareWar / DeclareAlliance / DeclarePeace / BreakAlliance set the
// flags and the cEmpire enemy/ally vectors.
//
// MSG_SPACE kinds 30..39:
//   30 EVENT  u32 npc pol, u8 player is the first pol, u32 event id, f32 scale
//   31 STATE  u32 npc pol, u8 what (1 war, 2 alliance, 3 peace, 4 alliance broken), u8 player first
//   32 SNAP   host -> all: u8 last chunk, u16 n, n x {u32 npc pol, u32 flags, u8 k, k x {u32 id, f32 v}}
//   33 ASK    guest -> host: send me the table
// In rivals mode (spaceext::rivals()) diplomacy is per player: nothing is sent or applied.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "modes.h"
#include "own_world.h"
#include "rivals.h"
#include "space_allies.h"
#include "space_ext.h"
#include "space_logic.h"
#include "space_rivals.h"
#include "spacecoop.h"
#include "call_guard.h"
#include "sporekit_game.hpp"
#include "fixes.h"
#include "wire/space_diplomacy.h"

using skg::cdecl_call;
using skg::thiscall;

namespace spacecoop {
void replay_star_species_to(uint8_t peer);
}

namespace diplo {

static const SkHost* H;
static SkMod* M;

enum Kind : uint8_t {
    K_EVENT = 30,
    K_STATE = 31,
    K_SNAP = 32,
    K_ASK = 33,
    K_CONTACT = 34,
    K_TRIBUTE = 35,
    K_STAR_OWNER = 36,
    K_TRADE_ROUTE = 37,
    K_HIRED_RAID = 38,
};
// Rec::flags besides war / alliance: the two levels of a first contact (cPlayer flags, see contact_flags)
constexpr uint32_t kMet = 0x10;       // cPlayer 0x20: met (cEmpire_MakeContact, arriving at its star)
constexpr uint32_t kContacted = 0x20; // cPlayer 0x02: contacted (cEmpire_SetContactedByPlayer, the first-contact talk)
enum What : uint8_t { W_WAR = 1, W_ALLY = 2, W_PEACE = 3, W_BREAK = 4, W_RESET = 5, W_RESET_RECONTACT = 6 };
// Verified EP1 VA (SporebinEP1/SporeApp.exe dc04aee5, rebased via H->rebase in init):
// cPlayer::SetWarFlag20(int empireId, char value) = 0x00C7BDC0 (thiscall void(void*, uint32_t, uint8_t), ret 8;
// clears/sets bit 0x20 in cPlayer+0x11D8 mPlayerSpecificEmpireData; called at 0x0102D041 in TryPeaceOffer).
constexpr uintptr_t kEP1_Player_SetWarFlag20 = 0x00C7BDC0u;
// cSpaceTradeRouteManager::GetTradeRouteProgress(star_id, npc_pol) = 0x01037DE0 (thiscall float, ret 8)
constexpr uintptr_t kEP1_TradeRoute_GetProgress = 0x01037DE0u;
// ClearStarCityCaptureProgress(cStarRecord* star) = 0x00C8CB60 (cdecl void(void*), plain ret)
constexpr uintptr_t kEP1_ClearStarCityCapture = 0x00C8CB60u;
// cPlanetRecord::ClearCivData() = 0x00B8DFB0 (thiscall void(void* rec), plain ret)
constexpr uintptr_t kEP1_PlanetRecord_ClearCivData = 0x00B8DFB0u;
// SpacePlayerData::RemoveColony(cPlanetRecord* rec) = 0x010219A0 (thiscall void(void* spd, void* rec), ret 4)
constexpr uintptr_t kEP1_SpacePlayerData_RemoveColony = 0x010219A0u;
constexpr uint32_t kMsgColonyRemovedDip = 0x055BD8F7u;

template <typename T>
static T& F(void* p, uintptr_t off) { return *(T*)((uint8_t*)p + off); }

static uintptr_t a_RelGet, a_Apply, a_ApplyEv, a_War, a_Ally, a_Peace, a_Break, a_Reset, a_Calc, a_EvIndex,
    a_StarMgr, a_GetEmpire, a_StarRec, a_GetPlanetRec, a_GetPlanets, a_ActivePlanet, a_SpaceContext, a_PlanetTech,
    a_Contact, a_Spoken, a_NounMgr, a_PlayerEmpire, a_PlayerPol,
    a_PlayerSetFlag20, a_TrGetProgress, a_ClearStarCapture, a_PlanetClearCiv,
    a_SpacePlayerData, a_SpdRemoveColony,
    a_StartTribute, a_ClearTribute, a_ClearTributePayRet, a_ExpireTribute, a_GetHomeStar, a_RequireHomePlanet, a_GetPlanetID,
    a_CommGet, a_CommRemove, a_CommCreate8, a_CommAction, a_CommClose, a_MsgMgrGet,
    a_TransferStar, a_BuyStar, a_TrEstablish, a_TrCancel, a_TrSetProgress, a_HireAttack;

using CommAction_t = void(__cdecl*)(const uint32_t*, uint32_t, void*);
static CommAction_t o_CommAction;
using BuyStar_t = void(__cdecl*)(uint32_t, void*, int);
using TrEstablish_t = void(SK_THISCALL*)(void*, void*, uint32_t, void*, uint32_t);
using TrCancel_t = int(SK_THISCALL*)(void*, void*);
using TrSetProgress_t = void(SK_THISCALL*)(void*, uint32_t, uint32_t, float);
using HireAttack_t = void(__cdecl*)(uint32_t, void*);
static BuyStar_t o_BuyStar;
static TrEstablish_t o_TrEstablish;
static TrCancel_t o_TrCancel;
static TrSetProgress_t o_TrSetProgress;
static HireAttack_t o_HireAttack;
static bool g_mirror_comm_guard_fix = true;
COOP_FIX("diplomacy.mirror_comm_guard", "BUG-1646", g_mirror_comm_guard_fix,
         "space: block native Space comm-screen actions (gifts, trade, buy star, war/ally, missions) on partner mirror empires");
static bool g_npc_actions_sync_fix = true;
COOP_FIX("diplomacy.npc_actions_sync", "BUG-1667", g_npc_actions_sync_fix,
         "space: sync NPC star capture/purchase/frenzy, NPC trade routes & Cash Infusion, Raider Rally, and Hire NPC Attack");
[[maybe_unused]] static uint32_t g_mirror_comm_blocked;
[[maybe_unused]] static uint32_t g_star_owner_tx, g_star_owner_rx, g_tr_tx, g_tr_rx, g_raid_tx, g_raid_rx;
static int g_star_internal_depth;
CALL_GUARD_DEPTH("space_diplomacy.star_internal", g_star_internal_depth);
static bool g_applying_star;
CALL_GUARD("space_diplomacy.applying_star", g_applying_star);
static spacelogic::PendingStarPurchase g_pending_buy_star; // P0-20: deferred TryPurchaseOffer -> OnShutdown0()
// Pass 3 (SGA-16): Non-surviving colonies whose planet was actively landed on during K_STAR_OWNER
// mode == 1 capture wait until liftoff before calling ClearCivData + RemoveColony + mWeaponryLevel=-1 + 0x055BD8F7.
struct PendingLiftoffDowngrade {
    uint32_t pid = 0;
    uint8_t tech = 0;
    uint32_t epoch = 0;
};
static std::vector<PendingLiftoffDowngrade> g_pending_liftoff_downgrades;
static bool g_liftoff_downgrade_queued = false;
static bool g_applying_tr;
CALL_GUARD("space_diplomacy.applying_tr", g_applying_tr);
static bool g_applying_raid;
CALL_GUARD("space_diplomacy.applying_raid", g_applying_raid);

using ApplyEv_t = float(SK_THISCALL*)(void*, void*, uint32_t, uint32_t, uint32_t, float);
using State_t = void(SK_THISCALL*)(void*, void*, void*);
using Reset_t = void(SK_THISCALL*)(void*, uint32_t, uint32_t);
static ApplyEv_t o_ApplyEv;
static State_t o_War, o_Ally, o_Peace, o_Break;
static Reset_t o_Reset;
using Contact_t = void(SK_THISCALL*)(void*, int);
static Contact_t o_Contact;
using Spoken_t = void(SK_THISCALL*)(void*);
static Spoken_t o_Spoken;
using TributeFn_t = void(SK_THISCALL*)(void*);
static TributeFn_t o_StartTribute, o_ClearTribute, o_ExpireTribute;

static int g_depth;     // inside a hooked relationship call (its inner events are part of it)
CALL_GUARD_DEPTH("space_diplomacy.depth", g_depth); // BUG-1047
static bool g_applying; // replaying a partner's change: nothing is sent
CALL_GUARD("space_diplomacy.applying", g_applying); // BUG-1047
static bool g_applying_tribute;
CALL_GUARD("space_diplomacy.applying_tribute", g_applying_tribute);

static bool g_tribute_fix = true;
COOP_FIX("diplomacy.tribute_sync", "BUG-1627", g_tribute_fix,
         "space: sync tribute demands and payments between host and guests so paid ransoms never expire with -25");
constexpr uint32_t kTributeFileID = 0x95BBBBFCu;
constexpr uint32_t kTributeDialogID = 0x7FC02FBCu;
constexpr uint32_t kTributeRefusedEv = 0x0594AFFFU;
constexpr double kTributePaidGuardSec = 30.0;
constexpr double kTributeRaceUndoSec = 10.0;
static std::unordered_map<uint32_t, double> g_tribute_paid_until;
static std::unordered_map<uint32_t, double> g_tribute_refused_at;
static std::unordered_set<uint32_t> g_tribute_active_npcs; // BUG-1825: NPCs with an active tribute demand
static constexpr uintptr_t kEmpireTributeTimerRunningOff = 0x140; // cEmpire +0x128 timer +0x18 running byte (objdump 0xBC32A0/0xBC32E0)
static bool g_tribute_clear_gate_fix = true;
COOP_FIX("space.tribute_clear_gate", "BUG-1825", g_tribute_clear_gate_fix,
         "space diplomacy: only emit K_TRIBUTE clear when an active tribute demand was actually cleared");
static uint32_t g_tribute_noop_clears = 0;
static uint32_t g_tribute_tx, g_tribute_rx, g_tribute_suppressed, g_tribute_undone;

struct Out {
    uint8_t kind;
    uint32_t npc;
    uint8_t first;
    uint32_t ev; // event id, or What for K_STATE
    float scale;
    std::string name; // the empire's name in the sender's copy (names and species are chosen per copy)
};
static std::vector<Out> g_out;            // collected by the hooks, sent by the tick
static std::vector<std::pair<uint8_t, Out>> g_in; // (origin, message) to replay outside the frame
static spacelogic::EpochQueue<std::function<void()>> g_ops_in; // BUG-1667 / BUG-1699: epoch-tagged bounded star owner / trade route / hired raid ops
constexpr size_t kOpsMax = 128;
static bool g_in_task;
static std::unordered_map<uint32_t, double> g_recent; // npc pol -> time of the last own change
static std::map<std::pair<uint32_t, uint32_t>, double> g_told; // (npc, event) -> last notice
static double g_last_snap;
// wall clock (the feature tick does not run while the game is paused, e.g. with the co-op window open)
static double now_s() { return H->time_seconds(); }
static bool g_was_space, g_ask_pending;
static uint32_t g_sent_contact, g_got_contact, g_sent_reset, g_got_reset;
static uint32_t g_sent_ev, g_sent_state, g_got_ev, g_got_state, g_snaps_sent, g_snaps_got, g_fixed, g_unknown,
    g_skipped_rivals;
// BUG-0544: a partner's changes that arrive while this game is out of Space (an editor, an adventure
// entered from Space: the same Space world lives on) were dropped. On a guest the next table brings
// them back; on the host they were lost for good, and the host's next table took them away from the
// partner who made them too (a gift paid, its relation gone). Now they wait (in the Space world they
// came in) and are replayed once the game is back in Space. Off: dropped (before).
static bool g_keep_fix = true;
COOP_FIX("diplomacy.keep_away", "BUG-0544", g_keep_fix, "space: a partner's diplomacy changes made while I am out of Space are kept for me");
static uint32_t g_in_epoch;              // spaceext::world_epoch() the messages of g_in came in
static uint32_t g_kept_away, g_dropped_away;
constexpr size_t kKeepMax = 512;
static std::string g_last_notice;
static std::vector<std::string> g_log; // last messages (coop.space diplomacy log)

static void log_line(const std::string& s)
{
    g_log.push_back(s);
    if (g_log.size() > 40)
        g_log.erase(g_log.begin());
    H->log(M, SK_INFO, "diplomacy: %s", s.c_str());
}

// ---------------- game state ----------------
static bool is_empire(uint32_t pol) { return (pol & 0x80000000u) && pol != 0xFFFFFFFFu; }
// BUG-0071: the allies mirror empire (a partner's colonies) is local to each copy: its id means
// another empire, or a real NPC, in the partner's galaxy. Its record and events were shared by pol
// and the partner was allied with / contacted an NPC it never met. Now it is neither sent nor
// applied onto. `coop.space diplomacy mirrorfix 0` restores that (tests).
static bool g_mirror_fix = true;
COOP_FIX("diplomacy.mirror", "BUG-0071", g_mirror_fix, "space: the allies mirror empire's record is neither sent nor applied");
static uint32_t g_mirror_skipped;
static bool local_mirror(uint32_t pol)
{
    if (!g_mirror_fix || !spaceext::allies_mirror_pol(pol))
        return false;
    g_mirror_skipped++;
    return true;
}
static uint32_t my_pol() { return a_PlayerPol ? cdecl_call<uint32_t>(a_PlayerPol) : 0xFFFFFFFFu; }
static void* my_empire() { return a_PlayerEmpire ? cdecl_call<void*>(a_PlayerEmpire) : nullptr; }
static void* rel_mgr() { return a_RelGet ? cdecl_call<void*>(a_RelGet) : nullptr; }
static bool active() { return spaceext::in_space() && rel_mgr() && is_empire(my_pol()); }

static void* empire_of(uint32_t pol)
{
    void* sm = a_StarMgr ? cdecl_call<void*>(a_StarMgr) : nullptr;
    return sm && a_GetEmpire ? thiscall<void*>(a_GetEmpire, sm, pol) : nullptr;
}
static uint32_t pol_of(void* empire) { return empire ? F<uint32_t>(empire, 0x84) : 0xFFFFFFFFu; }

static std::string empire_name(void* e)
{
    if (!e)
        return "?";
    const uint16_t* b = F<const uint16_t*>(e, 0x3C);
    const uint16_t* en = F<const uint16_t*>(e, 0x40);
    std::string s;
    if (!b || en < b || en - b > 200 || !skg::readable(b, (size_t)(en - b) * 2 + 2))
        return "?";
    for (const uint16_t* p = b; p < en; p++) { // UTF-16 (BMP) -> UTF-8
        uint16_t c = *p;
        if (c < 0x80)
            s += (char)c;
        else if (c < 0x800) {
            s += (char)(0xC0 | (c >> 6));
            s += (char)(0x80 | (c & 0x3F));
        } else {
            s += (char)(0xE0 | (c >> 12));
            s += (char)(0x80 | ((c >> 6) & 0x3F));
            s += (char)(0x80 | (c & 0x3F));
        }
    }
    return s.empty() ? "?" : s;
}
static std::string name_of_pol(uint32_t pol) { return empire_name(empire_of(pol)); }
// the name for a notice about a partner's action: ours, and theirs when their copy calls it otherwise
static std::string shown_name(uint32_t pol, const std::string& who, const std::string& theirs)
{
    auto is_unknown = [](const std::string& s) { return s.empty() || s == "?" || s == "unknown"; };
    std::string mine = name_of_pol(pol);
    if (is_unknown(mine) && is_unknown(theirs))
        return spaceext::russian() ? "незнакомую империю" : "an unknown empire";
    if (is_unknown(theirs) || theirs == mine)
        return mine;
    if (is_unknown(mine))
        return theirs;
    return mine + " (" + who + ": " + theirs + ")";
}

// in-order walk of an EASTL map: root at map+0xC, node: right +0, left +4, value +0x10
template <typename Fn>
static void walk(void* map, Fn fn)
{
    if (!map || !skg::readable(map, 0x18))
        return;
    void* root = F<void*>(map, 0xC);
    std::vector<void*> st;
    void* n = root;
    int guard = 0;
    while ((n || !st.empty()) && guard++ < 20000) {
        while (n) {
            if (!skg::readable(n, 0x40) || st.size() > 64)
                return;
            st.push_back(n);
            n = F<void*>(n, 4);
        }
        n = st.back();
        st.pop_back();
        fn(n);
        n = F<void*>(n, 0);
    }
}

// the record of (npc, player): relationship map node + 0x18, or null (no contact yet)
static void* record(uint32_t npc, uint32_t me)
{
    void* mgr = rel_mgr();
    if (!mgr)
        return nullptr;
    void* found = nullptr;
    walk((uint8_t*)mgr + 0x24, [&](void* node) {
        uint32_t a = F<uint32_t>(node, 0x10), b = F<uint32_t>(node, 0x14);
        if ((a == npc && b == me) || (a == me && b == npc))
            found = (uint8_t*)node + 0x18;
    });
    return found;
}

// cPlayer (cGameNounManager +0x74) +0x11D8..+0x11DC: sorted vector of {u32 pol, u32 flags} per empire
// (docs/re/space.md 9.6, 10.1): 0x20 = met (IsContacted 0xC7AA10, set by cEmpire_MakeContact 0xC32430),
// 0x02 = contacted (PlayerContactedEmpire 0xC7A890, set with 0x04 by cEmpire_SetContactedByPlayer 0xC30A70)
static std::map<uint32_t, uint32_t> contact_flags()
{
    std::map<uint32_t, uint32_t> v;
    void* nm = a_NounMgr ? cdecl_call<void*>(a_NounMgr) : nullptr;
    void* pl = nm ? F<void*>(nm, 0x74) : nullptr;
    if (!pl || !skg::readable((uint8_t*)pl + 0x11D8, 8))
        return v;
    uint32_t* b = F<uint32_t*>(pl, 0x11D8);
    uint32_t* e = F<uint32_t*>(pl, 0x11DC);
    if (!b || e < b || e - b > 2 * 20000 || !skg::readable(b, (size_t)(e - b) * 4))
        return v;
    for (uint32_t* q = b; q + 1 < e; q += 2) {
        uint32_t f = (q[1] & 0x20 ? kMet : 0) | (q[1] & 0x02 ? kContacted : 0);
        if (f)
            v[q[0]] = f;
    }
    return v;
}
static uint32_t contact_of(uint32_t pol)
{
    auto v = contact_flags();
    auto it = v.find(pol);
    return it == v.end() ? 0 : it->second;
}
static bool contacted(uint32_t pol) { return contact_of(pol) & kMet; }

struct Rec {
    uint32_t npc;
    uint32_t flags; // bit 0 war, bit 1 alliance, kMet, kContacted
    std::vector<std::pair<uint32_t, float>> ev; // sorted by id
};

static std::vector<Rec> my_table()
{
    std::vector<Rec> v;
    void* mgr = rel_mgr();
    uint32_t me = my_pol();
    if (!mgr || !is_empire(me))
        return v;
    auto met = contact_flags();
    walk((uint8_t*)mgr + 0x24, [&](void* node) {
        uint32_t a = F<uint32_t>(node, 0x10), b = F<uint32_t>(node, 0x14);
        uint32_t npc = a == me ? b : b == me ? a : 0;
        if (!npc || !is_empire(npc) || npc == me || local_mirror(npc))
            return;
        auto mf = met.find(npc);
        Rec r{npc, (F<uint32_t>(node, 0x1C) & 3) | (mf == met.end() ? 0 : mf->second), {}};
        walk((uint8_t*)node + 0x20, [&](void* en) { r.ev.push_back({F<uint32_t>(en, 0x10), F<float>(en, 0x14)}); });
        v.push_back(std::move(r));
    });
    return v;
}

static float relation(uint32_t npc)
{
    void* mgr = rel_mgr();
    return mgr && a_Calc ? thiscall<float>(a_Calc, mgr, npc, my_pol(), 0) : 0.f;
}

// ---------------- what to share ----------------
// events the game computes on every copy by itself (archetype and personality of the empire, its
// own AI moods, embassies): replaying them would count them twice
static bool own_event(uint32_t ev)
{
    switch (ev) {
    case 0x05B6FCC9: case 0x05B6FCD4:                   // personality nice / mean
    case 0x05FF85B2: case 0x05FF85B3: case 0x05FF85B4: // archetype nice / mean / mods
    case 0x0601DF2A:                                    // super power
    case 0x068B2938:                                    // allied with the Grox
    case 0x0580E23B:                                    // embassy bonus
    case 0x0577909A: case 0x0577909B:                   // the empire AI is nice / nasty
    case 0x05B942D0:                                    // avoided contact (a timer of the game)
    case 0x0526E5F4:                                    // new empire and CTMG owner
        return true;
    }
    return false;
}

static const char* event_text(uint32_t ev, bool ru)
{
    switch (ev) {
    case 0x0526E51F: case 0x0526E4F2: return ru ? "сделал(а) подарок" : "gave a gift to";
    case 0x0526E519: return ru ? "выполнил(а) задание для" : "completed a mission for";
    case 0x0526E51C: return ru ? "провалил(а) задание для" : "failed a mission for";
    case 0x0526E527: case 0x0667AF08: case 0x0526E4EE: return ru ? "торгует с" : "traded with";
    case 0x0591F833: case 0x0526E53C: case 0x0526E542: case 0x0526E5CF: case 0x0526E5D4: case 0x0526E5D8:
    case 0x05776D99: case 0x068B2971: case 0x057B9100:
        return ru ? "напал(а) на" : "attacked";
    case 0x0526E4E5: case 0x05B6CF09: return ru ? "сделал(а) комплимент" : "complimented";
    case 0x0526E4FE: case 0x05F62736: return ru ? "оскорбил(а)" : "insulted";
    case 0x0526E50E: case 0x0594AFFF: return ru ? "отказал(а) в требовании" : "refused a demand of";
    }
    return nullptr;
}

static void tell(const std::string& who, uint32_t npc, uint32_t ev, const std::string& theirs)
{
    const char* t = event_text(ev, spaceext::russian());
    if (!t)
        return;
    auto key = std::make_pair(npc, ev);
    auto it = g_told.find(key);
    if (it != g_told.end() && now_s() - it->second < 20)
        return;
    g_told[key] = now_s();
    g_last_notice = who + " " + t + " " + shown_name(npc, who, theirs);
    spaceext::notice(g_last_notice);
}

static void tell_state(const std::string& who, uint32_t npc, uint8_t what, bool player_first, const std::string& theirs)
{
    std::string e = shown_name(npc, who, theirs);
    bool ru = spaceext::russian();
    std::string s;
    switch (what) {
    case W_WAR:
        s = player_first ? who + (ru ? " объявил(а) войну: " : " declared war on ") + e
                         : e + (ru ? " объявили войну: " : " declared war on ") + who;
        break;
    case W_ALLY: s = who + (ru ? " заключил(а) союз: " : " formed an alliance with ") + e; break;
    case W_PEACE: s = who + (ru ? " заключил(а) мир: " : " made peace with ") + e; break;
    case W_BREAK: s = who + (ru ? " разорвал(а) союз: " : " ended the alliance with ") + e; break;
    default: return;
    }
    g_last_notice = s;
    spaceext::notice(s);
}

static bool sharing()
{
    return spaceext::connected() && !spaceext::rivals() && !spacerivals::active() &&
           (spaceext::is_host() || !own_world::space_other()) && spaceext::feature_allowed("diplomacy");
}

static bool tribute_active()
{
    return g_tribute_fix && sharing() && spaceext::in_space();
}

static void remove_tribute_comm(void* emp)
{
    if (!emp || !a_CommGet || !a_CommRemove || !a_RequireHomePlanet)
        return;
    void* comm = cdecl_call<void*>(a_CommGet);
    void* homePlanet = thiscall<void*>(a_RequireHomePlanet, emp);
    if (!comm || !homePlanet)
        return;
    uint32_t pid = a_GetPlanetID ? thiscall<uint32_t>(a_GetPlanetID, homePlanet) : F<uint32_t>(homePlanet, 0x184);
    thiscall<void>(a_CommRemove, comm, pol_of(emp), pid, kTributeFileID, kTributeDialogID);
}

static void* resolve_empire_with_name(uint32_t npc, const std::string& name)
{
    if (void* e = empire_of(npc))
        return e;
    if (name.empty() || name == "?" || name == "unknown" || !a_StarMgr)
        return nullptr;
    void* sm = cdecl_call<void*>(a_StarMgr);
    if (!sm)
        return nullptr;
    uint32_t me = my_pol();
    void* found = nullptr;
    walk((uint8_t*)sm + 0x150, [&](void* node) {
        if (found)
            return;
        uint32_t pol = F<uint32_t>(node, 0x10);
        void* e = F<void*>(node, 0x14);
        if (e && pol != me && !local_mirror(pol) && empire_name(e) == name)
            found = e;
    });
    return found;
}

static void undo_racing_tribute_refusal(uint32_t npc)
{
    auto it = g_tribute_refused_at.find(npc);
    if (it == g_tribute_refused_at.end())
        return;
    double age = now_s() - it->second;
    g_tribute_refused_at.erase(it);
    if (age < 0.0 || age > kTributeRaceUndoSec || !a_Reset || !a_EvIndex)
        return;
    void* mgr = rel_mgr();
    uint32_t mp = my_pol();
    void* r = mgr ? record(npc, mp) : nullptr;
    if (!r)
        return;
    uint32_t flags = F<uint32_t>(r, 4);
    std::vector<std::pair<uint32_t, float>> kept;
    bool removed = false;
    walk((uint8_t*)r + 8, [&](void* en) {
        uint32_t id = F<uint32_t>(en, 0x10);
        float val = F<float>(en, 0x14);
        if (id == kTributeRefusedEv)
            removed = true;
        else
            kept.push_back({id, val});
    });
    if (!removed)
        return;
    if (o_Reset)
        o_Reset(mgr, npc, mp);
    else
        thiscall<void>(a_Reset, mgr, npc, mp);
    r = record(npc, mp);
    if (r) {
        for (const auto& p : kept) {
            uint32_t id = p.first;
            float* v = thiscall<float*>(a_EvIndex, (uint8_t*)r + 8, &id);
            if (v)
                *v = p.second;
        }
        F<uint32_t>(r, 4) = flags;
        if (a_Calc)
            thiscall<float>(a_Calc, mgr, npc, mp, 0);
    }
    g_last_snap = -1e9;
    g_tribute_undone++;
    char buf[128];
    snprintf(buf, sizeof buf, "tribute: undid racing refused-tribute event %08X for %08X (%.1f s old)",
             kTributeRefusedEv, npc, age);
    log_line(buf);
}

static void SK_THISCALL h_StartTributeTimer(void* emp)
{
    if (g_applying_tribute || !tribute_active()) {
        o_StartTribute(emp);
        return;
    }
    uint32_t npc = pol_of(emp);
    if (!is_empire(npc) || npc == my_pol() || local_mirror(npc)) {
        o_StartTribute(emp);
        return;
    }
    if (!spaceext::is_host()) {
        // Guest: suppress unprompted local AI tribute demands; only Host starts tribute demands.
        remove_tribute_comm(emp);
        g_tribute_suppressed++;
        return;
    }
    o_StartTribute(emp);
    g_tribute_active_npcs.insert(npc);
    g_out.push_back({K_TRIBUTE, npc, 0, wire::space_diplomacy::Tribute::kStart, 0, {}});
}

static void SK_THISCALL h_ClearTributeDemand(void* emp)
{
    uintptr_t ret_addr = (uintptr_t)__builtin_return_address(0);
    // BUG-1825: inspect the timer running flag [emp + 0x140] BEFORE o_ClearTribute clears it.
    bool timer_was_running =
        emp && skg::readable((const uint8_t*)emp + kEmpireTributeTimerRunningOff, 1) &&
        F<uint8_t>(emp, kEmpireTributeTimerRunningOff) != 0;
    o_ClearTribute(emp);
    if (g_applying_tribute || !tribute_active())
        return;
    uint32_t npc = pol_of(emp);
    if (!is_empire(npc) || npc == my_pol() || local_mirror(npc))
        return;
    bool is_paid = (a_ClearTributePayRet && ret_addr == a_ClearTributePayRet);
    bool tracked_active = g_tribute_active_npcs.erase(npc) > 0;
    if (g_tribute_clear_gate_fix && !spacelogic::should_send_tribute_clear(is_paid, timer_was_running, tracked_active)) {
        g_tribute_noop_clears++;
        return;
    }
    uint8_t act = is_paid ? wire::space_diplomacy::Tribute::kPaid : wire::space_diplomacy::Tribute::kCleared;
    if (spaceext::is_host() && act == wire::space_diplomacy::Tribute::kPaid)
        g_tribute_paid_until[npc] = now_s() + kTributePaidGuardSec;
    g_out.push_back({K_TRIBUTE, npc, 0, act, 0, {}});
}

static void SK_THISCALL h_OnTributeExpired(void* emp)
{
    if (g_applying_tribute || !tribute_active()) {
        o_ExpireTribute(emp);
        return;
    }
    uint32_t npc = pol_of(emp);
    if (!is_empire(npc) || npc == my_pol() || local_mirror(npc)) {
        o_ExpireTribute(emp);
        return;
    }
    if (!spaceext::is_host()) {
        // Guest: Host is authoritative for tribute expiration.
        callguard::Hold ht(g_applying_tribute);
        if (o_ClearTribute)
            o_ClearTribute(emp);
        remove_tribute_comm(emp);
        g_tribute_suppressed++;
        return;
    }
    auto it = g_tribute_paid_until.find(npc);
    if (it != g_tribute_paid_until.end() && now_s() < it->second) {
        callguard::Hold ht(g_applying_tribute);
        if (o_ClearTribute)
            o_ClearTribute(emp);
        remove_tribute_comm(emp);
        g_tribute_suppressed++;
        char buf[120];
        snprintf(buf, sizeof buf, "tribute: suppressed expiration for %08X (paid guard active)", npc);
        log_line(buf);
        return;
    }
    g_tribute_refused_at[npc] = now_s();
    g_tribute_active_npcs.erase(npc);
    o_ExpireTribute(emp);
}

// ---------------- hooks ----------------
static float SK_THISCALL h_ApplyEv(void* mgr, void* map, uint32_t a, uint32_t b, uint32_t ev, float scale)
{
    bool riv_earn = !g_applying && g_depth == 0 && spaceext::in_space() && spacerivals::active();
    if (g_applying || g_depth > 0 || (!sharing() && !riv_earn) || !spaceext::in_space())
        return o_ApplyEv(mgr, map, a, b, ev, scale);
    float r;
    {
        callguard::Depth d(g_depth);
        r = o_ApplyEv(mgr, map, a, b, ev, scale);
    }
    uint32_t me = my_pol();
    if (map == (uint8_t*)mgr + 0x24 && mgr == rel_mgr() && is_empire(a) && is_empire(b) && a != b &&
        (a == me || b == me) && !own_event(ev) && scale != 0.f) {
        // Pass 2 (#302 #2, #302 #5): Suppress duplicate N-times NPC terraforming diplomacy (0x0526E531 /
        // 0x0526E535) triggered locally when a partner's remote terraforming or Genesis wave finishes on-planet.
        if (spacelogic::is_terra_diplo_event(ev) && spacecoop::suppress_remote_terra_diplo(ev))
            return r;
        uint32_t npc = a == me ? b : a;
        if (!local_mirror(npc)) {
            if (riv_earn)
                spacerivals::on_npc_diplomacy_event(npc, ev, scale);
            if (sharing())
                g_out.push_back({K_EVENT, npc, (uint8_t)(a == me), ev, scale, {}});
        }
    }
    return r;
}

static uint32_t flags_with(void* e1, void* e2)
{
    void* r = record(pol_of(e1), pol_of(e2));
    return r ? F<uint32_t>(r, 4) & 3 : 0;
}

// BUG-2074: Mirror SporeApp 0x00AEA190 when blocking a Space comm action on a partner mirror empire
// so cCommManager's click handler (0x00AEBD49 -> 0x00AEA7D0) does not clear [cm+0x20] with the UI stuck open.
static void close_comm_screen_ui()
{
    if (a_CommGet && a_CommClose) {
        if (void* cm = cdecl_call<void*>(a_CommGet))
            thiscall<void>(a_CommClose, cm);
    }
    if (a_MsgMgrGet) {
        if (void* mm = cdecl_call<void*>(a_MsgMgrGet))
            skg::vcall<void>(mm, 0x18 / 4, 0x0490D429u, (void*)nullptr, (void*)nullptr, (void*)nullptr);
    }
}

static bool block_guest_together_diplo();

static void __cdecl h_CommAction(const uint32_t* action_key, uint32_t npc_pol, void* mission_obj)
{
    uint32_t act = (action_key && skg::readable(action_key, 4)) ? *action_key : 0u;
    // BUG-1646: partner colonies are represented locally by synthetic mirror cEmpire objects.
    // Intercept all native comm-screen actions targeting a mirror empire (Give Gift, Trade/Store,
    // Buy Star, Trade Route, Declare War/Ally/Peace, Missions, Hire Attack) except dialog close/cancel.
    if (g_mirror_comm_guard_fix && spaceext::connected() && spaceext::in_space() && local_mirror(npc_pol)) {
        bool is_close = (act == 0x39A2E1BCu || act == 0xC049E8B5u);
        if (!is_close) {
            g_mirror_comm_blocked++;
            static double last_notice = -100.0;
            double now = now_s();
            if (now - last_notice > 2.0) {
                last_notice = now;
                spaceext::notice(spaceext::tr(
                    "Use the Co-op window (F9 -> Space) to gift, trade, or change diplomacy with a partner",
                    "Используйте окно Co-op (F9 -> Космос) для подарков, торговли и дипломатии с напарником"));
            }
            close_comm_screen_ui();
            return;
        }
    }
    // Pass 2 (#278 #23): Enforce GD-47 comm-action restrictions BEFORE o_CommAction so Hire Attack
    // cannot drain shared Sporebucks and Break Alliance cannot broadcast -50 (0x526E521) before blocking.
    if (!g_applying && g_depth == 0 && spacelogic::is_gd47_restricted_comm_action(act) &&
        block_guest_together_diplo()) {
        close_comm_screen_ui();
        return;
    }
    o_CommAction(action_key, npc_pol, mission_obj);
}

// ---------------- BUG-1667 / BUG-1646: star ownership, NPC trade routes, hired raids ----------------
static void* star_of(uint32_t star_id)
{
    void* s = spacecoop::star_record(star_id & 0xFFFFFFu);
    return (s && skg::readable(s, 0xB0)) ? s : nullptr;
}

static void* planet_of_safe(uint32_t planet_id)
{
    void* sm = a_StarMgr ? cdecl_call<void*>(a_StarMgr) : nullptr;
    if (!sm || !a_GetPlanetRec || !planet_id)
        return nullptr;
    void* star = star_of(planet_id & 0xFFFFFFu);
    uint32_t idx = (planet_id >> 24) & 0x3Fu;
    if (!star || idx >= F<uint8_t>(star, 0xAC))
        return nullptr;
    void* p = thiscall<void*>(a_GetPlanetRec, sm, planet_id & 0x3FFFFFFFu);
    return (p && skg::readable(p, 0x188)) ? p : nullptr;
}

static void* trade_route_mgr()
{
    void* sm = a_StarMgr ? cdecl_call<void*>(a_StarMgr) : nullptr;
    return (sm && skg::readable(sm, 0x200)) ? (uint8_t*)sm + 0x1E0 : nullptr;
}

static std::vector<void*> star_planets(void* star)
{
    std::vector<void*> out;
    if (!star || !a_GetPlanets)
        return out;
    void* vec = thiscall<void*>(a_GetPlanets, star);
    if (!vec || !skg::readable(vec, 8))
        return out;
    void** b = F<void**>(vec, 0);
    void** e = F<void**>(vec, 4);
    if (!b || e < b || e - b > 32 || !skg::readable(b, (size_t)(e - b) * 4))
        return out;
    for (void** p = b; p < e; ++p)
        if (*p && skg::readable(*p, 0x1A0))
            out.push_back(*p);
    return out;
}

static void drain_star_stored_spice(void* star)
{
    for (void* rec : star_planets(star)) {
        void** cb = F<void**>(rec, 0x15C);
        void** ce = F<void**>(rec, 0x160);
        if (!cb || ce < cb || ce - cb > 64 || !skg::readable(cb, (size_t)(ce - cb) * 4))
            continue;
        for (void** civ = cb; civ < ce; ++civ) {
            if (!*civ || !skg::readable(*civ, 0x48))
                continue;
            void** yb = F<void**>(*civ, 0x3C);
            void** ye = F<void**>(*civ, 0x40);
            if (!yb || ye < yb || ye - yb > 64 || !skg::readable(yb, (size_t)(ye - yb) * 4))
                continue;
            for (void** y = yb; y < ye; ++y)
                if (*y && skg::readable(*y, 0x20))
                    F<float>(*y, 0x1C) = 0.0f;
        }
    }
}

static void broadcast_star_owner(uint32_t star_id, uint32_t new_pol, uint8_t mode)
{
    if (!g_npc_actions_sync_fix || !sharing() || !spaceext::in_space() || !star_id)
        return;
    uint32_t me = my_pol();
    uint8_t is_player = (is_empire(me) && new_pol == me) ? 1u : 0u;
    if (!is_player && local_mirror(new_pol))
        return;
    net::Writer w;
    w.u32(star_id);
    w.u32(new_pol);
    w.u8(is_player);
    w.u8(mode);
    // Pass 2 (#278 #24 + Guardrail #5): For military capture (mode == 1), attach the capturer's
    // surviving planet tech levels so receivers replicate exact surviving colonies instead of
    // invoking CaptureSystem (0x00C8D190), which spares each peer's own GetActivePlanetRecord().
    if (mode == 1) {
        if (void* star = star_of(star_id)) {
            auto recs = star_planets(star);
            uint8_t cnt = (uint8_t)std::min<size_t>(recs.size(), 16u);
            w.u8(cnt);
            for (uint8_t i = 0; i < cnt; i++) {
                uint32_t pid = F<uint32_t>(recs[i], 0x184);
                uint32_t tech = F<uint32_t>(recs[i], 0x194);
                w.u32(pid);
                w.u8((uint8_t)std::min<uint32_t>(tech, 255u));
                if (is_player && tech == 5)
                    spacemap::sync_colony_cities_now(pid);
            }
        }
    }
    spaceext::send(K_STAR_OWNER, w);
    g_star_owner_tx++;
}

static void __cdecl h_BuyStar(uint32_t seller_pol, void* star, int price)
{
    if (g_mirror_comm_guard_fix && spaceext::connected() && spaceext::in_space() && local_mirror(seller_pol)) {
        g_mirror_comm_blocked++;
        return;
    }
    uint32_t old_owner = (star && skg::readable(star, 0x74)) ? F<uint32_t>(star, 0x54) : 0u;
    uint32_t star_id = (star && skg::readable(star, 0x74)) ? F<uint32_t>(star, 0x70) : 0u;
    void* tm = trade_route_mgr();
    float prog_before = (tm && a_TrGetProgress && star_id)
                            ? thiscall<float>(a_TrGetProgress, tm, star_id, seller_pol)
                            : -1.0f;
    {
        callguard::Depth d(g_star_internal_depth);
        o_BuyStar(seller_pol, star, price);
    }
    if (!g_applying_star && star && skg::readable(star, 0x74)) {
        uint32_t new_owner = F<uint32_t>(star, 0x54);
        if (new_owner != old_owner && new_owner != 0u) {
            broadcast_star_owner(star_id, new_owner, 2);
        } else if (star_id) {
            bool deferred = false;
            if (a_CommGet) {
                // P0-20: TryPurchaseOffer (EP1 0x0102D1C0) defers TransferStarOwnership until CommManager::OnShutdown0
                // (EP1 0x00AE9ED0 at 0x00AEA070) by storing star->mID at commMgr+0x74 via 0x00AE90C0. Record star_id
                // so star_transfer_post promotes that deferred mode=0 transfer to mode=2 (accepted by Host and
                // cancelling trade routes on Guests).
                void* cm = cdecl_call<void*>(a_CommGet);
                if (cm && skg::readable(cm, 0x78) && F<uint32_t>(cm, 0x74) == star_id) {
                    g_pending_buy_star.record(star_id, spaceext::world_epoch());
                    deferred = true;
                }
            }
            // Pass 2 (#278 #22): When an NPC rejects a star purchase offer, TryPurchaseOffer calls
            // ResetTradeRouteProgress (EP1 0x01037E50 -> 0.0f) directly without going through
            // SetTradeRouteProgress. Broadcast sub=2 prog=0.0f so partners reset progress too.
            if (!deferred && g_npc_actions_sync_fix && sharing() && spaceext::in_space() &&
                tm && a_TrGetProgress && prog_before > 0.0f) {
                float prog_after = thiscall<float>(a_TrGetProgress, tm, star_id, seller_pol);
                if (prog_after >= 0.0f && prog_after <= 0.0f) {
                    net::Writer w;
                    w.u8(2);
                    w.u32(star_id);
                    w.u32(0);
                    w.u32(seller_pol);
                    w.u32(0);
                    w.u8(0);
                    w.u8(0);
                    w.f32(0.0f);
                    spaceext::send(K_TRADE_ROUTE, w);
                    g_tr_tx++;
                }
            }
        }
    }
}

static void SK_THISCALL h_TrEstablish(void* tr_mgr, void* s1, uint32_t pol1, void* s2, uint32_t pol2)
{
    if (g_mirror_comm_guard_fix && !g_applying_tr && spaceext::connected() && spaceext::in_space() &&
        (local_mirror(pol1) || local_mirror(pol2))) {
        g_mirror_comm_blocked++;
        return;
    }
    o_TrEstablish(tr_mgr, s1, pol1, s2, pol2);
    if (!g_applying_tr && g_npc_actions_sync_fix && sharing() && spaceext::in_space() && s1 && s2 &&
        skg::readable(s1, 0x74) && skg::readable(s2, 0x74)) {
        uint32_t me = my_pol();
        net::Writer w;
        w.u8(0); // establish
        w.u32(F<uint32_t>(s1, 0x70));
        w.u32(F<uint32_t>(s2, 0x70));
        w.u32(pol1);
        w.u32(pol2);
        w.u8((is_empire(me) && pol1 == me) ? 1u : 0u);
        w.u8((is_empire(me) && pol2 == me) ? 1u : 0u);
        w.f32(0.0f);
        spaceext::send(K_TRADE_ROUTE, w);
        g_tr_tx++;
    }
}

// GD-47 (BUG-1814): In Space Together, only the Host may declare war, break alliances, or cancel trade routes.
static bool block_guest_together_diplo()
{
    bool riv = spaceext::rivals() || spacerivals::active() || spacerivals::stage_rivals_wanted();
    if (!spacelogic::guest_together_diplo_blocked(spaceext::in_space(), spaceext::connected(),
                                                  spaceext::is_host(), riv, own_world::space_other()))
        return false;
    static double last_notice = -100.0;
    double now = now_s();
    if (now - last_notice > 2.0) {
        last_notice = now;
        spaceext::notice(spaceext::tr(
            "Only the host can declare war, break alliances, or use Galactic Code superweapons in Together mode",
            "Только хозяин может объявлять войну, разрывать союзы и применять супероружие Галактического кодекса в режиме «Вместе»"));
    }
    return true;
}

static int SK_THISCALL h_TrCancel(void* tr_mgr, void* star)
{
    if (!g_applying_tr && g_depth == 0 && block_guest_together_diplo())
        return 0;
    int removed = o_TrCancel(tr_mgr, star);
    if (removed > 0 && !g_applying_tr && g_npc_actions_sync_fix && sharing() && spaceext::in_space() && star &&
        skg::readable(star, 0x74)) {
        net::Writer w;
        w.u8(1); // cancel
        w.u32(F<uint32_t>(star, 0x70));
        w.u32(0);
        w.u32(0);
        w.u32(0);
        w.u8(0);
        w.u8(0);
        w.f32(0.0f);
        spaceext::send(K_TRADE_ROUTE, w);
        g_tr_tx++;
    }
    return removed;
}

static void SK_THISCALL h_TrSetProgress(void* tr_mgr, uint32_t star_id, uint32_t npc_pol, float progress)
{
    if (g_mirror_comm_guard_fix && !g_applying_tr && spaceext::connected() && spaceext::in_space() &&
        local_mirror(npc_pol)) {
        g_mirror_comm_blocked++;
        return;
    }
    o_TrSetProgress(tr_mgr, star_id, npc_pol, progress);
    if (!g_applying_tr && g_npc_actions_sync_fix && sharing() && spaceext::in_space() && std::isfinite(progress)) {
        net::Writer w;
        w.u8(2); // progress / Cash Infusion
        w.u32(star_id);
        w.u32(0);
        w.u32(npc_pol);
        w.u32(0);
        w.u8(0);
        w.u8(0);
        w.f32(progress);
        spaceext::send(K_TRADE_ROUTE, w);
        g_tr_tx++;
    }
}

static void __cdecl h_HireAttack(uint32_t attacker_pol, void* target_planet)
{
    if (!g_applying_raid && g_depth == 0 && block_guest_together_diplo())
        return;
    uint32_t pid = (target_planet && skg::readable(target_planet, 0x188)) ? F<uint32_t>(target_planet, 0x184) : 0u;
    void* target_star = pid ? star_of(pid & 0xFFFFFFu) : nullptr;
    uint32_t target_pol = target_star ? F<uint32_t>(target_star, 0x54) : 0u;
    if (g_mirror_comm_guard_fix && !g_applying_raid && spaceext::connected() && spaceext::in_space() &&
        (local_mirror(attacker_pol) || local_mirror(target_pol))) {
        g_mirror_comm_blocked++;
        return;
    }
    o_HireAttack(attacker_pol, target_planet);
    if (!g_applying_raid && g_npc_actions_sync_fix && sharing() && spaceext::in_space() && pid &&
        is_empire(attacker_pol)) {
        net::Writer w;
        w.u8(0); // hire attack (0xBBAE6B99)
        w.u32(attacker_pol);
        w.u32(pid);
        w.f32(0.0f); w.f32(0.0f); w.f32(0.0f);
        spaceext::send(K_HIRED_RAID, w);
        g_raid_tx++;
    }
}

static void state_hook(State_t orig, uint8_t what, void* mgr, void* e1, void* e2)
{
    void* me = my_empire();
    void* other = e2 ? e2 : me;
    // BUG-1646: block native DeclareWar/DeclareAlliance/DeclarePeace/BreakAlliance on synthetic partner mirrors
    // (space_allies updates mirror relations via rel_flags/AllyAdd/EnemyAdd directly, never via these hooks).
    if (g_mirror_comm_guard_fix && !g_applying && spaceext::connected() && spaceext::in_space() && me &&
        mgr == rel_mgr() && (e1 == me) != (other == me)) {
        uint32_t npc = pol_of(e1 == me ? other : e1);
        if (local_mirror(npc)) {
            g_mirror_comm_blocked++;
            return;
        }
    }
    // GD-47 (BUG-1814) + Pass 3 (SGA-17): Block Guest BreakAlliance locally; Insult/Refuse Tribute
    // are blocked pre-call in h_CommAction via is_gd47_restricted_comm_action.
    if (!g_applying && g_depth == 0 && me && mgr == rel_mgr() && (e1 == me) != (other == me)) {
        if (what == W_BREAK) {
            if (block_guest_together_diplo())
                return;
        }
    }
    bool watch = !g_applying && g_depth == 0 && sharing() && spaceext::in_space() && me && mgr == rel_mgr() &&
                 (e1 == me) != (other == me) && is_empire(pol_of(e1)) && is_empire(pol_of(other));
    uint32_t before = watch ? flags_with(e1, other) : 0;
    {
        callguard::Depth d(g_depth);
        orig(mgr, e1, e2);
    }
    if (!watch)
        return;
    if (flags_with(e1, other) == before)
        return; // nothing changed (war again, peace without a war, ...)
    // Pass 3 (SGA-17): In Space Together, Guests never unilaterally push K_STATE(W_WAR); Host applies
    // legitimate Guest combat K_EVENTs and declares war authoritatively via UpdateEmpireAlliancesAndWars.
    if (what == W_WAR && !spaceext::is_host())
        return;
    uint32_t npc = pol_of(e1 == me ? other : e1);
    if (!local_mirror(npc))
        g_out.push_back({K_STATE, npc, (uint8_t)(e1 == me), what, 0, {}});
}
static void SK_THISCALL h_War(void* m, void* a, void* b) { state_hook(o_War, W_WAR, m, a, b); }
static void SK_THISCALL h_Ally(void* m, void* a, void* b) { state_hook(o_Ally, W_ALLY, m, a, b); }
static void SK_THISCALL h_Peace(void* m, void* a, void* b) { state_hook(o_Peace, W_PEACE, m, a, b); }

// BUG-1881: prevent the game's periodic Empire_AttitudeCheck (0x01013370) and native BreakAlliance from eroding
// or severing the alliance with a partner mirror empire (event 0x4CA76FBD) while allied in non-Rivals Space.
static bool g_mirror_attitude_fix = true;
COOP_FIX("space.mirror_attitude", "BUG-1881", g_mirror_attitude_fix,
         "space: prevent native attitude erosion and BreakAlliance from severing partner mirror alliances");
static uint32_t g_mirror_attitude_skipped, g_mirror_breaks_blocked;
using Attitude_t = void(SK_THISCALL*)(void*, void*, float);
static Attitude_t o_Attitude;
static void SK_THISCALL h_Attitude(void* self, void* npc, float dt)
{
    // Pass 2 (#278 #25): Skip partner mirrors unconditionally across ALL Space modes (including Space
    // Rivals) so UpdateEmpireAlliancesAndWars never spams Peace/War/BreakAlliance comm dialogs.
    if (g_mirror_attitude_fix && npc &&
        skg::readable((const uint8_t*)npc + 0x84, 4) && spaceext::allies_mirror_pol(F<uint32_t>(npc, 0x84))) {
        g_mirror_attitude_skipped++;
        return;
    }
    o_Attitude(self, npc, dt);
}
static void SK_THISCALL h_Break(void* m, void* a, void* b)
{
    if (g_mirror_attitude_fix) {
        auto is_mirror = [](void* e) {
            return e && skg::readable((const uint8_t*)e + 0x84, 4) &&
                   spaceext::allies_mirror_pol(F<uint32_t>(e, 0x84));
        };
        if (is_mirror(a) || is_mirror(b)) {
            const uint32_t pol = is_mirror(a) ? F<uint32_t>(a, 0x84) : F<uint32_t>(b, 0x84);
            if (++g_mirror_breaks_blocked <= 3 || g_mirror_breaks_blocked % 100 == 0)
                H->log(M, SK_INFO,
                       "diplomacy: blocked BreakAlliance on partner mirror %08X (%u so far, BUG-1881)",
                       pol, g_mirror_breaks_blocked);
            return;
        }
    }
    state_hook(o_Break, W_BREAK, m, a, b);
}

// P1-40: Hook cRelationshipManager::ResetRelationship (ClearEvents, EP1 0x00D05870, called by
// TryPeaceOffer 0x0102D02B and surrender truce 0x0102EE69) so Guest-bought peace clears war hatred
// events on Host instead of reverting on Host's next K_SNAP.
static void SK_THISCALL h_Reset(void* mgr, uint32_t a, uint32_t b)
{
    uint32_t me = my_pol();
    bool watch = !g_applying && g_depth == 0 && sharing() && spaceext::in_space() && mgr == rel_mgr() &&
                 is_empire(me) && ((a == me) != (b == me));
    {
        callguard::Depth d(g_depth);
        o_Reset(mgr, a, b);
    }
    if (!watch)
        return;
    uint32_t npc = (a == me) ? b : a;
    if (is_empire(npc) && !local_mirror(npc))
        g_out.push_back({K_STATE, npc, (uint8_t)(a == me), W_RESET, 0, {}});
}

// first contact with an empire (arriving at its star, landing on its planet, ...)
static void SK_THISCALL h_Contact(void* empire, int arg)
{
    uint32_t pol = pol_of(empire);
    bool watch = !g_applying && g_depth == 0 && sharing() && spaceext::in_space() && is_empire(pol) &&
                 pol != my_pol() && !contacted(pol);
    {
        callguard::Depth d(g_depth);
        o_Contact(empire, arg);
    }
    if (watch && contacted(pol) && !local_mirror(pol)) {
        // P1-40: TryPeaceOffer clears cPlayer flag 0x20 and calls MakeContact(1) right after ClearEvents.
        // Fold recontact into the preceding W_RESET instead of emitting a spurious first-contact K_CONTACT.
        if (!g_out.empty() && spacelogic::should_merge_peace_recontact(g_out.back().kind, g_out.back().ev,
                                                                       g_out.back().npc, K_STATE, W_RESET, pol, arg))
            g_out.back().ev = W_RESET_RECONTACT;
        else
            g_out.push_back({K_CONTACT, pol, 0, kMet, 0, {}});
    }
}

// the first-contact talk (message 0x3AC86B5, handler 0xFE3233; also coop.space empire contact)
static void SK_THISCALL h_Spoken(void* empire)
{
    uint32_t pol = pol_of(empire);
    bool watch = !g_applying && g_depth == 0 && sharing() && spaceext::in_space() && is_empire(pol) &&
                 pol != my_pol() && !(contact_of(pol) & kContacted);
    {
        callguard::Depth d(g_depth);
        o_Spoken(empire);
    }
    if (watch && (contact_of(pol) & kContacted) && !local_mirror(pol))
        g_out.push_back({K_CONTACT, pol, 0, kContacted, 0, {}});
}
static bool busy(const Rec& r) { return r.flags || !r.ev.empty(); }

// ---------------- applying a partner's change (outside the frame, g_applying) ----------------
static bool set_state(uint8_t what, void* npc_e, bool player_first)
{
    void* mgr = rel_mgr();
    void* me = my_empire();
    if (!mgr || !me || !npc_e)
        return false;
    void* e1 = player_first ? me : npc_e;
    void* e2 = player_first ? npc_e : me;
    State_t f = what == W_WAR ? o_War : what == W_ALLY ? o_Ally : what == W_PEACE ? o_Peace : o_Break;
    if (!f)
        return false;
    f(mgr, e1, e2);
    return true;
}

static void apply_event(uint8_t from, const Out& m)
{
    void* mgr = rel_mgr();
    uint32_t me = my_pol();
    if (!mgr || !a_Apply || !empire_of(m.npc)) {
        g_unknown++;
        log_line("event " + std::to_string(m.ev) + " for an unknown empire");
        return;
    }
    if (local_mirror(m.npc))
        return; // our own mirror: the partner meant another empire
    uint32_t a = m.first ? me : m.npc, b = m.first ? m.npc : me;
    thiscall<float>(a_Apply, mgr, a, b, m.ev, m.scale);
    g_got_ev++;
    char buf[160];
    snprintf(buf, sizeof buf, "got event %08X x%.2f from %s for %08X '%s' -> %.2f", m.ev, m.scale,
             spaceext::name_of(from).c_str(), m.npc, name_of_pol(m.npc).c_str(), relation(m.npc));
    log_line(buf);
    // BUG-1625: negative scale is Spore's automatic time-decay of an existing modifier (e.g. 0x05B6CF09 x-0.50),
    // not a new player compliment/action; only announce positive player diplomatic actions.
    if (m.scale > 0.f)
        tell(spaceext::name_of(from), m.npc, m.ev, m.name);
}

static void apply_reset(uint8_t from, const Out& m, bool recontact)
{
    void* mgr = rel_mgr();
    uint32_t me = my_pol();
    void* e = empire_of(m.npc);
    if (local_mirror(m.npc))
        return;
    if (!mgr || !e || (!o_Reset && !a_Reset)) {
        g_unknown++;
        log_line("reset for an unknown empire");
        return;
    }
    uint32_t a = m.first ? me : m.npc, b = m.first ? m.npc : me;
    if (o_Reset)
        o_Reset(mgr, a, b);
    else
        thiscall<void>(a_Reset, mgr, a, b);
    if (recontact) {
        void* nm = a_NounMgr ? cdecl_call<void*>(a_NounMgr) : nullptr;
        void* pl = nm && skg::readable(nm, 0x78) ? F<void*>(nm, 0x74) : nullptr;
        if (pl && a_PlayerSetFlag20)
            thiscall<void>(a_PlayerSetFlag20, pl, m.npc, (uint8_t)0);
        if (o_Contact)
            o_Contact(e, 1); // re-sets cPlayer bit 0x20 and restores baseline personality modifiers
    }
    if (a_Calc)
        thiscall<float>(a_Calc, mgr, m.npc, me, 0);
    g_got_reset++;
    char buf[160];
    snprintf(buf, sizeof buf, "got reset%s from %s for %08X '%s' -> rel=%.2f", recontact ? "+recontact" : "",
             spaceext::name_of(from).c_str(), m.npc, empire_name(e).c_str(), relation(m.npc));
    log_line(buf);
}

static void apply_state(uint8_t from, const Out& m)
{
    if (m.ev == W_RESET || m.ev == W_RESET_RECONTACT) {
        apply_reset(from, m, m.ev == W_RESET_RECONTACT);
        return;
    }
    void* e = empire_of(m.npc);
    if (local_mirror(m.npc))
        return;
    if (!e || !set_state((uint8_t)m.ev, e, m.first)) {
        g_unknown++;
        log_line("state change for an unknown empire");
        return;
    }
    g_got_state++;
    char buf[160];
    snprintf(buf, sizeof buf, "got state %u from %s for %08X '%s' -> flags %u", m.ev, spaceext::name_of(from).c_str(),
             m.npc, empire_name(e).c_str(), flags_with(e, my_empire()));
    log_line(buf);
    tell_state(spaceext::name_of(from), m.npc, (uint8_t)m.ev, m.first, m.name);
}

static void apply_contact(uint8_t from, const Out& m)
{
    void* e = empire_of(m.npc);
    if (local_mirror(m.npc))
        return;
    if (!e) {
        g_unknown++;
        log_line("contact with an unknown empire");
        return;
    }
    bool had = contact_of(m.npc) & m.ev;
    if (!had && m.ev == kMet && o_Contact)
        o_Contact(e, 0);
    else if (!had && m.ev == kContacted && o_Spoken)
        o_Spoken(e);
    g_got_contact++;
    char buf[160];
    snprintf(buf, sizeof buf, "got contact %s from %s with %08X '%s'%s", m.ev == kMet ? "met" : "talk",
             spaceext::name_of(from).c_str(), m.npc, empire_name(e).c_str(), had ? " (known already)" : "");
    log_line(buf);
    if (!had) {
        g_last_notice = spaceext::name_of(from) + spaceext::tr(" made contact with ", " вступил(а) в контакт: ") +
                        shown_name(m.npc, spaceext::name_of(from), m.name);
        spaceext::notice(g_last_notice);
    }
}

static void apply_tribute(uint8_t from, const Out& m)
{
    if (!g_tribute_fix)
        return;
    void* e = resolve_empire_with_name(m.npc, m.name);
    if (!e) {
        g_unknown++;
        log_line("tribute action for an unknown empire");
        return;
    }
    uint32_t emp_pol = pol_of(e);
    if (local_mirror(emp_pol))
        return;
    using Tr = wire::space_diplomacy::Tribute;
    g_tribute_rx++;
    if (m.ev == Tr::kStart) {
        if (from == 0 && !spaceext::is_host() && a_CommGet && a_CommCreate8 && a_GetHomeStar && a_RequireHomePlanet &&
            o_StartTribute) {
            callguard::Hold ht(g_applying_tribute);
            void* comm = cdecl_call<void*>(a_CommGet);
            void* homeStar = thiscall<void*>(a_GetHomeStar, e);
            void* homePlanet = thiscall<void*>(a_RequireHomePlanet, e);
            if (comm && homeStar && homePlanet) {
                uint32_t pid = a_GetPlanetID ? thiscall<uint32_t>(a_GetPlanetID, homePlanet) : F<uint32_t>(homePlanet, 0x184);
                thiscall<void*>(a_CommCreate8, comm, emp_pol, homeStar, pid, kTributeFileID, kTributeDialogID, 2, 0u, 0u);
                o_StartTribute(e);
                g_tribute_active_npcs.insert(emp_pol);
            }
        }
    } else if (m.ev == Tr::kPaid || m.ev == Tr::kCleared) {
        g_tribute_active_npcs.erase(emp_pol);
        {
            callguard::Hold ht(g_applying_tribute);
            if (o_ClearTribute)
                o_ClearTribute(e);
            remove_tribute_comm(e);
        }
        if (spaceext::is_host() && m.ev == Tr::kPaid) {
            g_tribute_paid_until[emp_pol] = now_s() + kTributePaidGuardSec;
            undo_racing_tribute_refusal(emp_pol);
        }
    }
    char buf[160];
    snprintf(buf, sizeof buf, "got tribute %s from %s for %08X '%s'",
             m.ev == Tr::kStart ? "START" : m.ev == Tr::kPaid ? "PAID" : "CLEARED",
             spaceext::name_of(from).c_str(), emp_pol, empire_name(e).c_str());
    log_line(buf);
}

// make the own record of (npc, player) equal to the host's: war / alliance through the game's
// functions, the events by value. Returns true when something had to change.
static bool reconcile(const Rec& h, bool asked)
{
    void* mgr = rel_mgr();
    void* me = my_empire();
    uint32_t mp = my_pol();
    void* e = empire_of(h.npc);
    if (local_mirror(h.npc))
        return false;
    if (!mgr || !me || !e) {
        g_unknown++;
        return false;
    }
    auto it = g_recent.find(h.npc);
    if (!asked && it != g_recent.end() && now_s() - it->second < 8) {
        char buf[96];
        snprintf(buf, sizeof buf, "%08X: own change %.1f s ago, kept", h.npc, now_s() - it->second);
        log_line(buf);
        return false; // our own change is on its way to the host
    }
    bool changed = false;
    uint32_t cf = contact_of(h.npc);
    if ((h.flags & kMet) && o_Contact && !(cf & kMet)) {
        o_Contact(e, 0); // the game's first contact: personality events, the empire on the map
        changed = true;
    }
    if ((h.flags & kContacted) && o_Spoken && !(cf & kContacted)) {
        o_Spoken(e);
        changed = true;
    }
    void* r = record(h.npc, mp);
    uint32_t lf = r ? F<uint32_t>(r, 4) & 3 : 0;
    uint32_t hf = h.flags & 3;
    if ((lf & 2) && !(hf & 2)) { o_Break(mgr, e, me); changed = true; }
    if ((lf & 1) && !(hf & 1)) { o_Peace(mgr, e, me); changed = true; }
    if ((hf & 1) && !(lf & 1)) { o_War(mgr, e, me); changed = true; }
    if ((hf & 2) && !(lf & 2)) { o_Ally(mgr, e, me); changed = true; }
    // events: compare after the state calls (they add events of their own)
    r = record(h.npc, mp);
    std::vector<std::pair<uint32_t, float>> mine;
    if (r)
        walk((uint8_t*)r + 8, [&](void* en) { mine.push_back({F<uint32_t>(en, 0x10), F<float>(en, 0x14)}); });
    bool same = r && mine.size() == h.ev.size();
    for (size_t i = 0; same && i < mine.size(); i++)
        same = mine[i].first == h.ev[i].first && std::fabs(mine[i].second - h.ev[i].second) < 1e-3f;
    if (!same && (r || !h.ev.empty()) && (o_Reset || a_Reset) && a_EvIndex) {
        if (o_Reset)
            o_Reset(mgr, h.npc, mp); // creates the record if needed, clears its events
        else
            thiscall<void>(a_Reset, mgr, h.npc, mp);
        r = record(h.npc, mp);
        if (r) {
            for (auto& p : h.ev) {
                uint32_t id = p.first;
                float* v = thiscall<float*>(a_EvIndex, (uint8_t*)r + 8, &id);
                if (v)
                    *v = p.second;
            }
            if (a_Calc)
                thiscall<float>(a_Calc, mgr, h.npc, mp, 0);
        }
        changed = true;
        char buf[96];
        snprintf(buf, sizeof buf, "%08X: events set as the host has them (%u -> %u)", h.npc, (unsigned)mine.size(),
                 (unsigned)h.ev.size());
        log_line(buf);
    }
    if (r && (F<uint32_t>(r, 4) & 3) != hf) // the state calls need a record; set the bits as the host has them
        F<uint32_t>(r, 4) = (F<uint32_t>(r, 4) & ~3u) | hf;
    return changed;
}

static std::vector<Rec> g_snap_in; // chunks of the host's table until the last one
static bool g_snap_asked;         // it answers our Resync: the host had our messages before it
static void apply_snapshot()
{
    uint32_t n = 0;
    std::vector<uint32_t> hostset;
    for (auto& h : g_snap_in) {
        hostset.push_back(h.npc);
        if (reconcile(h, g_snap_asked))
            n++;
    }
    std::sort(hostset.begin(), hostset.end());
    for (auto& mine : my_table()) // ours only: events or a state the host's copy does not have
        if (!(mine.flags & (kMet | kContacted)) && busy(mine) && !std::binary_search(hostset.begin(), hostset.end(), mine.npc) &&
            reconcile(Rec{mine.npc, 0, {}}, g_snap_asked))
            n++;
    g_fixed += n;
    g_snaps_got++;
    char buf[96];
    snprintf(buf, sizeof buf, "host table: %u empires, %u fixed", (unsigned)g_snap_in.size(), n);
    log_line(buf);
    g_snap_in.clear();
}

static bool g_snap_ready;
static void send_snapshot(uint8_t reply_to);
static void inbox_task(void*)
{
    g_in_task = false;
    if (!active() || !sharing()) { // not in Space (loading, another stage): entering Space asks again
        uint32_t ep = spaceext::world_epoch();
        if (g_ops_in.epoch != ep || !g_keep_fix || !sharing())
            g_ops_in.clear();
        if (g_keep_fix && sharing() && ((!g_in.empty() && g_in_epoch == ep) || (!g_ops_in.empty() && g_ops_in.epoch == ep))) {
            if (g_in_epoch != ep) {
                g_dropped_away += (uint32_t)g_in.size();
                g_in.clear();
            }
            g_kept_away = (uint32_t)(g_in.size() + g_ops_in.size()); // the same Space world: replayed when we are back (tick)
            g_snap_in.clear();
            g_snap_ready = false;
            return;
        }
        g_dropped_away += (uint32_t)g_in.size();
        g_in.clear();
        g_snap_in.clear();
        g_snap_ready = false;
        return;
    }
    if (g_in_epoch != spaceext::world_epoch()) { // kept for a world that is gone
        g_dropped_away += (uint32_t)g_in.size();
        g_in.clear();
    }
    if (g_kept_away && !g_in.empty())
        log_line(std::to_string(g_in.size()) + " partner changes made while out of Space replayed");
    g_kept_away = 0;
    auto in = std::move(g_in);
    g_in.clear();
    callguard::Depth ra(spaceext::remote_action_depth());
    callguard::Hold applying(g_applying);
    for (auto& [from, m] : in) {
        if (m.kind == K_EVENT)
            apply_event(from, m);
        else if (m.kind == K_STATE)
            apply_state(from, m);
        else if (m.kind == K_CONTACT)
            apply_contact(from, m);
        else if (m.kind == K_TRIBUTE)
            apply_tribute(from, m);
        else if (m.kind == K_ASK) {
            log_line(spaceext::name_of(from) + " asks for the table");
            g_applying = false;
            send_snapshot(from);
            spacecoop::replay_star_species_to(from);
            g_applying = true;
        }
    }
    if (g_snap_ready) {
        g_snap_ready = false;
        apply_snapshot();
    }
    if (!g_ops_in.empty()) {
        auto ops = g_ops_in.take_if_epoch(spaceext::world_epoch());
        for (auto& fn : ops)
            fn();
    }
}
static void schedule();
static void queue_op(std::function<void()> fn)
{
    g_ops_in.push(spaceext::world_epoch(), std::move(fn), kOpsMax);
    schedule();
}
// a partner's message to replay (outside the frame)
static void queue_in(uint8_t origin, const Out& m)
{
    if (g_in.empty() || g_in_epoch != spaceext::world_epoch()) {
        g_dropped_away += (uint32_t)g_in.size(); // (another Space world: they meant the old one)
        g_in.clear();
        g_in_epoch = spaceext::world_epoch();
    }
    if (g_in.size() >= kKeepMax) {
        g_in.erase(g_in.begin());
        g_dropped_away++;
    }
    g_in.push_back({origin, m});
    schedule();
}

static void schedule()
{
    if (!g_in_task) {
        g_in_task = true;
        H->run_outside_frame(inbox_task, nullptr);
    }
}

// ---------------- network ----------------
static void send_snapshot(uint8_t reply_to)
{
    if (!spaceext::is_host() || !active())
        return;
    auto t = my_table();
    net::Writer w;
    std::vector<const Rec*> chunk;
    size_t bytes = 0;
    auto flush = [&](bool last) {
        net::Writer b;
        wire::space_diplomacy::Snap m;
        m.last = last;
        m.reply_to = reply_to; // 0xFF: the periodic table
        for (auto* r : chunk) {
            wire::space_diplomacy::SnapRec h;
            h.npc = r->npc;
            h.flags = r->flags;
            size_t k = std::min<size_t>(r->ev.size(), wire::space_diplomacy::kMaxEvents);
            for (size_t i = 0; i < k; i++)
                h.ev.push_back({r->ev[i].first, r->ev[i].second});
            m.recs.push_back(std::move(h));
        }
        m.write(b);
        spaceext::send(K_SNAP, b);
        chunk.clear();
        bytes = 0;
    };
    for (auto& r : t) {
        if (!busy(r))
            continue; // most empires of the galaxy: never met, no events
        size_t sz = 9 + 8 * std::min<size_t>(r.ev.size(), 100);
        if (bytes + sz > 900 && !chunk.empty())
            flush(false);
        chunk.push_back(&r);
        bytes += sz;
    }
    flush(true);
    g_snaps_sent++;
    g_last_snap = now_s();
}

static bool guest_at_star(uint8_t origin, uint32_t star_id)
{
    if (!star_id || !spaceext::connected() || !spaceext::ctx().partners)
        return false;
    for (const auto& p : spaceext::ctx().partners()) {
        if (p.id != origin)
            continue;
        uint32_t s = (p.place & 0x80000000u) ? (p.place & 0x7FFFFFFFu)
                                             : ((p.place & 0x40000000u) ? (p.place & 0xFFFFFFu) : 0u);
        if (s == star_id)
            return true;
    }
    return false;
}

static void on_message(uint8_t kind, uint8_t origin, net::Reader& r)
{
    if (spaceext::rivals() || spacerivals::active()) { // BUG-1786 (SPACE-20)
        g_skipped_rivals++;
        return;
    }
    if (!spaceext::is_host() && own_world::space_other())
        return;
    if (spaceext::is_host() && origin != 0 && own_world::peer_elsewhere(origin))
        return;
    if (kind == K_CONTACT) {
        wire::space_diplomacy::Contact c;
        if (!c.read(r))
            return;
        Out m{kind, c.npc, 0, c.level == 2 ? kContacted : kMet, 0, std::move(c.name)};
        queue_in(origin, m);
    } else if (kind == K_EVENT || kind == K_STATE) {
        Out m{kind, 0, 0, 0, 0, {}};
        if (kind == K_EVENT) {
            wire::space_diplomacy::Event e;
            if (!e.read(r) || !spacelogic::is_valid_dip_event_scale(e.scale))
                return;
            // Pass 3 (SGA-17): Reject Guest Insult (0x05F62736) and Refuse Tribute (0x0594AFFF) in Space Together
            // while keeping legitimate Guest combat K_EVENTs so Host declares war authoritatively.
            if (origin != 0 && spacelogic::is_gd47_restricted_diplo_event(e.ev))
                return;
            m = Out{kind, e.npc, e.first, e.ev, e.scale, std::move(e.name)};
        } else {
            wire::space_diplomacy::State st;
            if (!st.read(r) || st.what < W_WAR || st.what > W_RESET_RECONTACT)
                return;
            // GD-47 (BUG-1814) + Pass 3 (SGA-17): Enforce Host-only War declarations (regardless of st.first,
            // since retail EP1 DeclareWar 0x00D065E0 always passes (npcEmpire, playerEmpire)) and Alliance breaks.
            if (origin != 0 && (st.what == W_WAR || st.what == W_BREAK))
                return;
            m = Out{kind, st.npc, st.first, st.what, 0, std::move(st.name)};
        }
        queue_in(origin, m);
    } else if (kind == K_SNAP) {
        if (spaceext::is_host())
            return;
        wire::space_diplomacy::Snap msg;
        if (!msg.read(r) || !spacelogic::is_valid_dip_snap_counts(msg.recs.size())) { // a cut or oversized chunk
            if (!g_snap_ready)
                g_snap_in.clear();
            return;
        }
        bool last = msg.last != 0;
        uint8_t reply_to = msg.reply_to;
        std::vector<Rec> part;
        for (auto& m : msg.recs) {
            if (m.ev.size() > wire::space_diplomacy::kMaxEvents)
                continue;
            Rec h{m.npc, m.flags & (3 | kMet | kContacted), {}};
            bool bad_float = false;
            for (auto& e : m.ev) {
                if (!std::isfinite(e.second)) {
                    bad_float = true;
                    break;
                }
                h.ev.push_back({e.first, e.second});
            }
            if (bad_float)
                continue;
            std::sort(h.ev.begin(), h.ev.end());
            part.push_back(std::move(h));
        }
        constexpr size_t kMaxSnapIn = 512;
        for (auto& h : part) {
            if (g_snap_in.size() >= kMaxSnapIn)
                break;
            g_snap_in.push_back(std::move(h));
        }
        if (last) {
            g_snap_ready = true;
            g_snap_asked = reply_to == spaceext::my_id();
            schedule();
        }
    } else if (kind == K_ASK) {
        if (spaceext::is_host()) { // after the messages that came before it (same queue)
            queue_in(origin, Out{K_ASK, 0, origin, 0, 0, {}});
        }
    } else if (kind == K_TRIBUTE) {
        wire::space_diplomacy::Tribute tr;
        if (!tr.read(r))
            return;
        if (tr.action == wire::space_diplomacy::Tribute::kStart && origin != 0)
            return; // Only Host can start a tribute dialog on guests.
        if (spaceext::is_host() && tr.action == wire::space_diplomacy::Tribute::kPaid && g_tribute_fix)
            g_tribute_paid_until[tr.npc] = now_s() + kTributePaidGuardSec;
        queue_in(origin, Out{K_TRIBUTE, tr.npc, 0, tr.action, 0, std::move(tr.name)});
    } else if (kind == K_STAR_OWNER) {
        uint32_t star_id = r.u32(), new_pol = r.u32();
        uint8_t is_player = r.u8(), mode = r.u8();
        if (!r.ok() || !g_npc_actions_sync_fix || !sharing() || mode > 2)
            return;
        // Optional trailing surviving-planet tech list sent on mode == 1 (Guardrail #5).
        std::vector<std::pair<uint32_t, uint8_t>> planet_techs;
        if (mode == 1 && r.left() > 0) {
            uint8_t cnt = r.u8();
            if (cnt > 16)
                cnt = 16;
            for (uint8_t i = 0; i < cnt && r.left() >= 5; i++) {
                uint32_t pid = r.u32();
                uint8_t tech = r.u8();
                if (r.ok())
                    planet_techs.push_back({pid, tech});
            }
            if (!r.ok())
                return;
        }
        if (origin != 0) {
            if (spaceext::is_host() && spaceext::ctx().peer_mode && spaceext::ctx().peer_mode(origin) != modes::kSpace)
                return;
            // Guests cannot hand colonies to NPCs, reassign NPC stars, or trigger generic TransferStar (mode 0).
            if (!is_player || mode == 0)
                return;
        }
        g_star_owner_rx++;
        queue_op([origin, star_id, new_pol, is_player, mode, planet_techs = std::move(planet_techs)] {
            if (!sharing() || !spaceext::in_space() || !a_TransferStar)
                return;
            uint32_t me = my_pol();
            uint32_t target_pol = is_player ? me : new_pol;
            if (!is_empire(target_pol) || local_mirror(target_pol))
                return;
            void* star = star_of(star_id);
            if (!star)
                return;
            uint32_t old_owner = F<uint32_t>(star, 0x54);
            if (old_owner == target_pol || !is_empire(old_owner) || local_mirror(old_owner))
                return;
            void* old_emp = empire_of(old_owner);
            if (!old_emp || !empire_of(target_pol))
                return;
            if (origin != 0) {
                if (old_owner == me)
                    return;
                void* my_emp = my_empire();
                if (!my_emp)
                    return;
                bool at_war = (flags_with(old_emp, my_emp) & 1u) != 0;
                if (mode == 1) {
                    if (!at_war || !guest_at_star(origin, star_id))
                        return;
                } else if (mode == 2) {
                    if (at_war || !(contact_of(old_owner) & kContacted))
                        return;
                } else {
                    return;
                }
            }
            // Pass 3 (SGA-16): Match vanilla EP1 CaptureSystem (0x00C8D1D9 -> 0x00C8D1E3): clear cCivData
            // and downgrade non-surviving off-planet colonies BEFORE TransferStarOwnership so AddStar never
            // registers destroyed colonies into SpacePlayerData+0x20. Queue ap_rec for liftoff cleanup.
            if (mode == 1) {
                void* ap = (a_SpaceContext && a_ActivePlanet && cdecl_call<int>(a_SpaceContext) == 0)
                               ? cdecl_call<void*>(a_ActivePlanet)
                               : nullptr;
                void* ap_rec = (ap && skg::readable(ap, 0x140)) ? F<void*>(ap, 0x13C) : nullptr;
                uint32_t cur_ep = spaceext::world_epoch();
                for (const auto& [pid, capt_tech] : planet_techs) {
                    if (capt_tech >= 5)
                        continue;
                    void* rec = planet_of_safe(pid);
                    if (!rec || F<uint32_t>(rec, 0x194) < 5)
                        continue;
                    if (rec == ap_rec) {
                        bool dup = false;
                        for (const auto& q : g_pending_liftoff_downgrades)
                            if (q.pid == pid) {
                                dup = true;
                                break;
                            }
                        if (!dup && g_pending_liftoff_downgrades.size() < 32)
                            g_pending_liftoff_downgrades.push_back({pid, capt_tech, cur_ep});
                        continue;
                    }
                    if (a_PlanetClearCiv)
                        thiscall<void>(a_PlanetClearCiv, rec);
                    if (a_PlanetTech)
                        cdecl_call<void>(a_PlanetTech, rec, (uint32_t)capt_tech);
                    else
                        F<uint32_t>(rec, 0x194) = capt_tech;
                }
            }
            {
                callguard::Hold gs(g_applying_star);
                callguard::Depth gd(g_star_internal_depth);
                cdecl_call<void>(a_TransferStar, star, target_pol);
            }
            // Pass 2 (#278 #24 + Guardrail #5): NEVER call CaptureSystem (0x00C8D190) blindly.
            // Drain stored spice on mode=1 and mode=2, remove ALL trade routes for this star,
            // and clear city capture progress via EP1 0x00C8CB60.
            if (mode == 1 || mode == 2) {
                drain_star_stored_spice(star);
                if (o_TrCancel) {
                    if (void* tm = trade_route_mgr()) {
                        callguard::Hold gt(g_applying_tr);
                        for (int guard = 0; guard < 16 && o_TrCancel(tm, star) > 0; guard++) {}
                    }
                }
            }
            if (mode == 1 && a_ClearStarCapture)
                cdecl_call<void>(a_ClearStarCapture, star);
            log_line("synced star " + std::to_string(star_id) + " ownership transfer");
        });
    } else if (kind == K_TRADE_ROUTE) {
        uint8_t sub = r.u8();
        uint32_t s1_id = r.u32(), s2_id = r.u32(), pol1 = r.u32(), pol2 = r.u32();
        uint8_t p1_pl = r.u8(), p2_pl = r.u8();
        float prog = r.f32();
        if (!r.ok() || !g_npc_actions_sync_fix || !sharing() || !std::isfinite(prog) || sub > 2)
            return;
        // Pass 2 (#278 #22): Spore's mfProgress runs in [0.0f, 100.0f], not [0.0f, 1.0f].
        // Reject out-of-range progress from all peers and reject Guest trade route cancels (GD-47).
        if (sub == 2 && !spacelogic::valid_trade_route_progress(prog))
            return;
        if (origin != 0 && sub == 1)
            return;
        g_tr_rx++;
        queue_op([sub, s1_id, s2_id, pol1, pol2, p1_pl, p2_pl, prog] {
            if (!sharing() || !spaceext::in_space())
                return;
            void* tm = trade_route_mgr();
            if (!tm)
                return;
            callguard::Hold gt(g_applying_tr);
            if (sub == 0 && o_TrEstablish) {
                uint32_t me = my_pol();
                uint32_t e1 = p1_pl ? me : pol1;
                uint32_t e2 = p2_pl ? me : pol2;
                void* s1 = star_of(s1_id);
                void* s2 = star_of(s2_id);
                if (s1 && s2 && is_empire(e1) && is_empire(e2) && !local_mirror(e1) && !local_mirror(e2))
                    o_TrEstablish(tm, s1, e1, s2, e2);
            } else if (sub == 1 && o_TrCancel) {
                if (void* s1 = star_of(s1_id))
                    o_TrCancel(tm, s1);
            } else if (sub == 2 && o_TrSetProgress) {
                if (is_empire(pol1) && !local_mirror(pol1))
                    o_TrSetProgress(tm, s1_id, pol1, spacelogic::clamp_trade_route_progress(prog));
            }
        });
    } else if (kind == K_HIRED_RAID) {
        uint8_t sub = r.u8();
        uint32_t attacker_pol = r.u32(), planet_id = r.u32();
        float pos[3] = {r.f32(), r.f32(), r.f32()};
        if (!r.ok() || !g_npc_actions_sync_fix || !sharing() || !wire::finite3(pos) || sub > 1)
            return;
        // GD-47 (BUG-1814): only Host can hire NPC attacks in Space Together.
        if (origin != 0 && sub == 0)
            return;
        g_raid_rx++;
        queue_op([sub, attacker_pol, planet_id, p0 = pos[0], p1 = pos[1], p2 = pos[2]] {
            if (!sharing() || !spaceext::in_space())
                return;
            callguard::Hold gr(g_applying_raid);
            if (sub == 0 && o_HireAttack) {
                if (!is_empire(attacker_pol) || local_mirror(attacker_pol) || !empire_of(attacker_pol))
                    return;
                void* p = planet_of_safe(planet_id);
                if (p)
                    o_HireAttack(attacker_pol, p);
            } else if (sub == 1) {
                float p3[3] = {p0, p1, p2};
                spaceext::replay_raider_rally(planet_id, p3);
            }
        });
    }
}

static void tick(double now)
{
    bool sp = spaceext::in_space();
    if (!spaceext::connected()) {
        g_out.clear();
        g_was_space = false;
        return;
    }
    if (sp && !g_was_space && !spaceext::is_host())
        g_ask_pending = true; // entered space (joined, loaded): ask for the host's table
    g_was_space = sp;
    if (!sp) {
        g_out.clear();
        return;
    }
    if (g_kept_away && (!g_in.empty() || !g_ops_in.empty()) && !g_in_task)
        schedule(); // back in Space: the partners' changes kept meanwhile (BUG-0544 / BUG-1733)
    // Pass 3 (SGA-16): Once lifted off a non-surviving captured planet, downgrade it off-planet and
    // invoke SpacePlayerData::RemoveColony (0x010219A0) + emp+0xD8 = -1 + 0x055BD8F7.
    if (!g_pending_liftoff_downgrades.empty() && !g_liftoff_downgrade_queued) {
        void* ap = (a_SpaceContext && a_ActivePlanet && cdecl_call<int>(a_SpaceContext) == 0)
                       ? cdecl_call<void*>(a_ActivePlanet)
                       : nullptr;
        void* ap_rec = (ap && skg::readable(ap, 0x140)) ? F<void*>(ap, 0x13C) : nullptr;
        uint32_t ap_pid = (ap_rec && skg::readable(ap_rec, 0x188)) ? F<uint32_t>(ap_rec, 0x184) : 0u;
        bool ready = false;
        for (const auto& q : g_pending_liftoff_downgrades) {
            if (!ap_pid || q.pid != ap_pid) {
                ready = true;
                break;
            }
        }
        if (ready) {
            g_liftoff_downgrade_queued = true;
            queue_op([] {
                g_liftoff_downgrade_queued = false;
                if (!spaceext::in_space() || g_pending_liftoff_downgrades.empty())
                    return;
                uint32_t cur_ep = spaceext::world_epoch();
                void* ap2 = (a_SpaceContext && a_ActivePlanet && cdecl_call<int>(a_SpaceContext) == 0)
                                ? cdecl_call<void*>(a_ActivePlanet)
                                : nullptr;
                void* ap_rec2 = (ap2 && skg::readable(ap2, 0x140)) ? F<void*>(ap2, 0x13C) : nullptr;
                void* spd = a_SpacePlayerData ? *(void**)a_SpacePlayerData : nullptr;
                void* emp = my_empire();
                bool removed_any = false;
                std::vector<PendingLiftoffDowngrade> keep;
                for (const auto& q : g_pending_liftoff_downgrades) {
                    if (q.epoch && cur_ep && q.epoch != cur_ep)
                        continue;
                    void* rec = planet_of_safe(q.pid);
                    if (!rec || F<uint32_t>(rec, 0x194) < 5)
                        continue;
                    if (rec == ap_rec2) {
                        keep.push_back(q);
                        continue;
                    }
                    if (spd && a_SpdRemoveColony && skg::readable(spd, 0x2C))
                        thiscall<void>(a_SpdRemoveColony, spd, rec);
                    if (a_PlanetClearCiv)
                        thiscall<void>(a_PlanetClearCiv, rec);
                    if (a_PlanetTech)
                        cdecl_call<void>(a_PlanetTech, rec, (uint32_t)q.tech);
                    else
                        F<uint32_t>(rec, 0x194) = q.tech;
                    removed_any = true;
                }
                g_pending_liftoff_downgrades = std::move(keep);
                if (removed_any) {
                    if (emp && skg::readable(emp, 0xDC))
                        F<int32_t>(emp, 0xD8) = -1;
                    if (a_MsgMgrGet) {
                        if (void* mm = cdecl_call<void*>(a_MsgMgrGet))
                            skg::vcall<void>(mm, 0x14 / 4, kMsgColonyRemovedDip, (void*)nullptr, (void*)nullptr);
                    }
                }
            });
        }
    }
    if (spaceext::rivals() || spacerivals::active()) { // BUG-1786 (SPACE-20)
        g_out.clear();
        return;
    }
    if (g_ask_pending && active()) {
        g_ask_pending = false;
        spaceext::send(K_ASK, net::Writer());
    }
    for (auto& m : g_out) {
        net::Writer w;
        if (m.kind == K_CONTACT) {
            wire::space_diplomacy::Contact{m.npc, (uint8_t)(m.ev == kContacted ? 2 : 1), name_of_pol(m.npc)}.write(w);
            g_sent_contact++;
        } else if (m.kind == K_EVENT) {
            wire::space_diplomacy::Event{m.npc, m.first, m.ev, m.scale, name_of_pol(m.npc)}.write(w);
            g_sent_ev++;
        } else if (m.kind == K_TRIBUTE) {
            wire::space_diplomacy::Tribute{m.npc, (uint8_t)m.ev, name_of_pol(m.npc)}.write(w);
            g_tribute_tx++;
        } else {
            wire::space_diplomacy::State{m.npc, m.first, (uint8_t)m.ev, name_of_pol(m.npc)}.write(w);
            if (m.ev == W_RESET || m.ev == W_RESET_RECONTACT)
                g_sent_reset++;
            else
                g_sent_state++;
        }
        spaceext::send(m.kind, w);
        g_recent[m.npc] = now_s(); // a host table sent before this arrives there must not undo it
        char buf[120];
        snprintf(buf, sizeof buf, "sent %s %08X for %08X '%s'",
                 m.kind == K_EVENT ? "event" : m.kind == K_STATE ? "state" : m.kind == K_TRIBUTE ? "tribute" : "contact",
                 m.ev, m.npc, name_of_pol(m.npc).c_str());
        log_line(buf);
    }
    g_out.clear();
    // (not while partners' changes wait to be replayed: the table would not have them yet)
    if (spaceext::is_host() && active() && now - g_last_snap > 20 && (g_in.empty() || !g_keep_fix))
        send_snapshot(0xFF);
}

// lifecycle-exempt: a Space feature (space_ext.h), run by spaceext::session_end_all from the spacecoop.session hook
static void on_session_end()
{
    g_out.clear();
    g_in.clear();
    g_ops_in.clear();
    g_snap_in.clear();
    g_snap_ready = false;
    g_recent.clear();
    g_tribute_paid_until.clear();
    g_tribute_refused_at.clear();
    g_tribute_active_npcs.clear();
    g_tribute_noop_clears = 0;
    g_pending_buy_star.clear();
    g_pending_liftoff_downgrades.clear();
    g_liftoff_downgrade_queued = false;
    g_was_space = false;
}

// ---------------- the Space page and debug ----------------
static std::vector<spaceext::Row> rows()
{
    std::vector<spaceext::Row> v;
    if (!spaceext::in_space() || !spaceext::connected() || (!spaceext::is_host() && own_world::space_other()))
        return v;
    bool ru = spaceext::russian();
    spaceext::Row r;
    if (spaceext::rivals() || spacerivals::active()) { // BUG-1786 (SPACE-20)
        r.text = ru ? "Дипломатия: у каждого своя (режим соперников)" : "Diplomacy: your own (rivals mode)";
        v.push_back(r);
        return v;
    }
    auto t = my_table();
    int allies = 0, wars = 0, met = 0;
    for (auto& x : t) {
        met += (x.flags & (kMet | kContacted)) != 0;
        allies += (x.flags & 2) != 0;
        wars += (x.flags & 1) != 0;
    }
    char buf[160];
    snprintf(buf, sizeof buf, ru ? "Общая дипломатия: %d империй, союзы %d, войны %d"
                                 : "Shared diplomacy: %d empires, %d allies, %d wars",
             met, allies, wars);
    r.text = buf;
    if (!spaceext::is_host()) {
        r.button = ru ? "Сверить" : "Resync";
        r.on_click = [] {
            spaceext::send(K_ASK, net::Writer());
            log_line("asked the host for its table (Resync)");
        };
    }
    v.push_back(r);
    if (!g_last_notice.empty()) {
        spaceext::Row n;
        n.text = g_last_notice;
        n.color = 0xFFB0D0FF;
        v.push_back(n);
    }
    return v;
}

static std::string status()
{
    char b[560];
    snprintf(b, sizeof b,
             "diplomacy: %s sent ev=%u state=%u reset=%u contact=%u got ev=%u state=%u reset=%u contact=%u snaps sent=%u got=%u fixed=%u"
             " unknown=%u rivals_skipped=%u kept_away=%u dropped_away=%u tribute tx=%u rx=%u supp=%u undone=%u noop_clr=%u"
             " mirror_breaks_blocked=%u attitude_skipped=%u",
             a_ApplyEv && o_ApplyEv ? "on" : "no hooks", g_sent_ev, g_sent_state, g_sent_reset, g_sent_contact, g_got_ev,
             g_got_state, g_got_reset, g_got_contact, g_snaps_sent,
             g_snaps_got, g_fixed, g_unknown, g_skipped_rivals, (unsigned)(g_kept_away ? g_in.size() : 0), g_dropped_away,
             g_tribute_tx, g_tribute_rx, g_tribute_suppressed, g_tribute_undone, g_tribute_noop_clears,
             g_mirror_breaks_blocked, g_mirror_attitude_skipped);
    return b;
}

static uint32_t parse_pol(const std::string& s) { return (uint32_t)strtoul(s.c_str(), nullptr, 16); }

static std::string debug(const std::vector<std::string>& a)
{
    char b[400];
    std::string out;
    if (a.empty() || a[0] == "status")
        return status() + "\n";
    if (!active())
        return "not in space\n";
    void* mgr = rel_mgr();
    uint32_t me = my_pol();
    if (a[0] == "list") { // the empires of the galaxy: those with a name, events or a state (list all: every one)
        bool all = a.size() > 1 && a[1] == "all";
        void* sm = cdecl_call<void*>(a_StarMgr);
        auto t = my_table();
        std::map<uint32_t, const Rec*> by;
        for (auto& r : t)
            by[r.npc] = &r;
        int n = 0, shown = 0, named = 0;
        walk((uint8_t*)sm + 0x150, [&](void* node) {
            uint32_t pol = F<uint32_t>(node, 0x10);
            void* e = F<void*>(node, 0x14);
            if (pol == me || !e)
                return;
            n++;
            auto it = by.find(pol);
            std::string nm = empire_name(e);
            bool has = it != by.end() && (it->second->flags || !it->second->ev.empty());
            named += nm != "unknown";
            if (!all && !has && nm == "unknown")
                return;
            if (shown++ >= 60)
                return;
            snprintf(b, sizeof b, "empire %08X '%s' home=%u rel=%.2f flags=%u events=%u\n", pol, nm.c_str(),
                     F<uint32_t>(e, 0xB0), relation(pol), it != by.end() ? it->second->flags : 0u,
                     it != by.end() ? (unsigned)it->second->ev.size() : 0);
            out += b;
        });
        int busy = 0;
        for (auto& r : t)
            busy += r.flags || !r.ev.empty();
        snprintf(b, sizeof b, "player %08X '%s' empires %d named %d records %d with events or state %d\n", me,
                 empire_name(my_empire()).c_str(), n, named, (int)t.size(), busy);
        return b + out;
    }
    if (a[0] == "near" && a_StarRec) { // the empires nearest to our home star (tests: where to make contact)
        void* sm = cdecl_call<void*>(a_StarMgr);
        void* hs = thiscall<void*>(a_StarRec, sm, F<uint32_t>(my_empire(), 0xB0));
        if (!hs)
            return "no home star\n";
        float* hp = (float*)((uint8_t*)hs + 0x3C);
        std::vector<std::pair<float, uint32_t>> d;
        walk((uint8_t*)sm + 0x150, [&](void* node) {
            void* e = F<void*>(node, 0x14);
            uint32_t pol = F<uint32_t>(node, 0x10);
            if (!e || pol == me)
                return;
            void* st = thiscall<void*>(a_StarRec, sm, F<uint32_t>(e, 0xB0));
            if (!st)
                return;
            float* p = (float*)((uint8_t*)st + 0x3C);
            float dx = p[0] - hp[0], dy = p[1] - hp[1], dz = p[2] - hp[2];
            d.push_back({std::sqrt(dx * dx + dy * dy + dz * dz), pol});
        });
        std::sort(d.begin(), d.end());
        size_t n = a.size() > 1 ? (size_t)atoi(a[1].c_str()) : 8;
        for (size_t i = 0; i < d.size() && i < n; i++) {
            void* e = empire_of(d[i].second);
            if (!e)
                continue;
            snprintf(b, sizeof b, "near %08X '%s' home=%u (%08X) dist=%.2f rel=%.2f contact=%u\n", d[i].second,
                     empire_name(e).c_str(), F<uint32_t>(e, 0xB0), F<uint32_t>(e, 0xB0), d[i].first,
                     relation(d[i].second), contact_of(d[i].second));
            out += b;
        }
        return out;
    }
    if (a[0] == "table") { // only the contacts, with their events (compare two games)
        for (auto& r : my_table()) {
            if (!busy(r))
                continue;
            snprintf(b, sizeof b, "rec %08X flags=%u rel=%.2f", r.npc, r.flags, relation(r.npc));
            out += b;
            for (auto& e : r.ev) {
                snprintf(b, sizeof b, " %08X=%.3f", e.first, e.second);
                out += b;
            }
            out += "\n";
        }
        return out.empty() ? "no contacts\n" : out;
    }
    if (a[0] == "log") {
        for (auto& l : g_log)
            out += l + "\n";
        return out.empty() ? "empty\n" : out;
    }
    if (a[0] == "mirrorfix" && a.size() > 1) { // BUG-0071: 0 = share the allies mirror's record (tests)
        g_mirror_fix = a[1] != "0";
        snprintf(b, sizeof b, "mirrorfix %d skipped=%u\n", (int)g_mirror_fix, g_mirror_skipped);
        return b;
    }
    if (a[0] == "sync") {
        if (spaceext::is_host())
            g_last_snap = -1e9;
        else
            spaceext::send(K_ASK, net::Writer());
        return "asked\n";
    }
    // the game's own functions, as the player's actions would call them (shared through the hooks);
    // "local" before the verb: not shared (tests: make the copies differ)
    bool local = a[0] == "local";
    std::vector<std::string> v(a.begin() + (local ? 1 : 0), a.end());
    if (v.size() >= 2 && (v[0] == "apply" || v[0] == "war" || v[0] == "ally" || v[0] == "peace" || v[0] == "break" ||
                          v[0] == "contact")) {
        uint32_t npc = parse_pol(v[1]);
        void* e = empire_of(npc);
        if (!e || npc == me)
            return "no such empire\n";
        callguard::Hold applying(g_applying, local);
        if (v[0] == "contact") {
            if (a_Contact)
                thiscall<void>(a_Contact, e, 0); // through the hook, as arriving at the empire's star does
            if (a_Spoken && v.size() > 2 && v[2] == "talk")
                thiscall<void>(a_Spoken, e); // and the first-contact talk
        } else if (v[0] == "apply") {
            uint32_t ev = v.size() > 2 ? parse_pol(v[2]) : 0x0526E51F; // default: a gift
            float sc = v.size() > 3 ? (float)atof(v[3].c_str()) : 1.f;
            thiscall<float>(a_Apply, mgr, npc, me, ev, sc);
        } else {
            void* f = (void*)(v[0] == "war" ? a_War : v[0] == "ally" ? a_Ally : v[0] == "peace" ? a_Peace : a_Break);
            thiscall<void>((uintptr_t)f, mgr, e, my_empire()); // through the hook like the game's own call
        }
        snprintf(b, sizeof b, "%s %08X '%s': rel=%.2f flags=%u\n", v[0].c_str(), npc, empire_name(e).c_str(),
                 relation(npc), flags_with(e, my_empire()));
        return b;
    }
    return "usage: coop.space diplomacy [status | list | table | log | sync | [local] apply <pol> [event] [scale] |"
           " [local] war|ally|peace|break|contact <pol> | near [n]]\n";
}

static bool init(const SkHost* h, SkMod* m)
{
    H = h;
    M = m;
    auto S = [](const char* n) { return H->sym(n); };
    a_RelGet = S("Simulator::cRelationshipManager::Get");
    a_Apply = S("Simulator::cRelationshipManager::ApplyRelationship");
    a_ApplyEv = S("SporeCoop::cRelationshipManager_ApplyEvent");
    a_War = S("Simulator::cRelationshipManager::DeclareWar");
    a_Ally = S("Simulator::cRelationshipManager::DeclareAlliance");
    a_Peace = S("Simulator::cRelationshipManager::DeclarePeace");
    a_Break = S("Simulator::cRelationshipManager::BreakAlliance");
    a_Reset = S("Simulator::cRelationshipManager::ResetRelationship");
    a_Calc = S("Simulator::cRelationshipManager::CalculateRelationship");
    a_EvIndex = S("SporeCoop::RelEventMap_Index");
    a_StarMgr = S("Simulator::cStarManager::Get");
    a_GetEmpire = S("Simulator::cStarManager::GetEmpire");
    a_StarRec = S("Simulator::cStarManager::GetStarRecord");
    a_GetPlanetRec = S("Simulator::cStarManager::GetPlanetRecord");
    a_GetPlanets = S("Simulator::cStarRecord::GetPlanetRecords");
    a_ActivePlanet = S("SporeCoop::Space_GetActivePlanet");
    a_SpaceContext = S("SporeCoop::Space_GetCurrentContext");
    a_PlanetTech = S("SporeCoop::cPlanetRecord_SetTechLevel");
    a_PlayerEmpire = S("Simulator::GetPlayerEmpire");
    a_PlayerPol = S("Simulator::GetPlayerEmpireID");
    a_Contact = S("SporeCoop::cEmpire_MakeContact");
    a_Spoken = S("SporeCoop::cEmpire_SetContactedByPlayer");
    a_NounMgr = S("Simulator::cGameNounManager::Get");
    a_PlayerSetFlag20 = H->rebase(kEP1_Player_SetWarFlag20);
    a_TrGetProgress = H->rebase(kEP1_TradeRoute_GetProgress);
    a_ClearStarCapture = H->rebase(kEP1_ClearStarCityCapture);
    a_PlanetClearCiv = H->rebase(kEP1_PlanetRecord_ClearCivData);
    a_SpacePlayerData = S("Simulator::SpacePlayerData::ptr");
    a_SpdRemoveColony = H->rebase(kEP1_SpacePlayerData_RemoveColony);
    a_StartTribute = S("SporeCoop::cEmpire_StartTributeTimer");
    a_ClearTribute = S("SporeCoop::cEmpire_ClearTributeDemand");
    a_ClearTributePayRet = S("SporeCoop::cEmpire_ClearTributeDemand_PayRet");
    a_ExpireTribute = S("SporeCoop::cEmpire_OnTributeExpired");
    a_GetHomeStar = S("SporeCoop::cEmpire_GetHomeStarRecord");
    a_RequireHomePlanet = S("cEmpire_RequireHomePlanet");
    a_GetPlanetID = S("cPlanetRecord_GetPlanetID");
    a_CommGet = S("Simulator::cCommManager::Get");
    a_CommRemove = S("SporeCoop::cCommManager_RemoveCommEvent");
    a_CommCreate8 = S("SporeCoop::cCommManager_CreateSpaceCommEvent8");
    a_CommAction = S("SporeCoop::SpaceComm_HandleAction");
    a_CommClose = S("SporeCoop::cCommManager_CloseCommScreen");
    a_MsgMgrGet = S("App::IMessageManager::Get");
    a_TransferStar = S("SporeCoop::TransferStarOwnership");
    a_BuyStar = S("SporeCoop::Space_BuyStar");
    a_TrEstablish = S("SporeCoop::SpaceTradeRoute_Establish");
    a_TrCancel = S("SporeCoop::SpaceTradeRoute_Cancel");
    a_TrSetProgress = S("SporeCoop::SpaceTradeRoute_SetProgress");
    a_HireAttack = S("SporeCoop::Space_HireAttack");
    if (!(a_RelGet && a_Apply && a_ApplyEv && a_War && a_Ally && a_Peace && a_Break && a_StarMgr && a_GetEmpire &&
          a_PlayerEmpire && a_PlayerPol))
        return false;
    bool ok = H->hook_create(M, (void*)a_ApplyEv, (void*)h_ApplyEv, (void**)&o_ApplyEv) == 0;
    ok = H->hook_create(M, (void*)a_War, (void*)h_War, (void**)&o_War) == 0 && ok;
    ok = H->hook_create(M, (void*)a_Ally, (void*)h_Ally, (void**)&o_Ally) == 0 && ok;
    ok = H->hook_create(M, (void*)a_Peace, (void*)h_Peace, (void**)&o_Peace) == 0 && ok;
    ok = H->hook_create(M, (void*)a_Break, (void*)h_Break, (void**)&o_Break) == 0 && ok;
    if (a_Reset)
        ok = H->hook_create(M, (void*)a_Reset, (void*)h_Reset, (void**)&o_Reset) == 0 && ok;
    if (a_Contact && a_NounMgr) // optional: without it first contacts arrive with the host's table only
        ok = H->hook_create(M, (void*)a_Contact, (void*)h_Contact, (void**)&o_Contact) == 0 && ok;
    if (a_Spoken && a_NounMgr)
        ok = H->hook_create(M, (void*)a_Spoken, (void*)h_Spoken, (void**)&o_Spoken) == 0 && ok;
    if (a_StartTribute)
        ok = H->hook_create(M, (void*)a_StartTribute, (void*)h_StartTributeTimer, (void**)&o_StartTribute) == 0 && ok;
    if (a_ClearTribute)
        ok = H->hook_create(M, (void*)a_ClearTribute, (void*)h_ClearTributeDemand, (void**)&o_ClearTribute) == 0 && ok;
    if (a_ExpireTribute)
        ok = H->hook_create(M, (void*)a_ExpireTribute, (void*)h_OnTributeExpired, (void**)&o_ExpireTribute) == 0 && ok;
    if (a_CommAction)
        ok = H->hook_create(M, (void*)a_CommAction, (void*)h_CommAction, (void**)&o_CommAction) == 0 && ok;
    if (a_BuyStar)
        ok = H->hook_create(M, (void*)a_BuyStar, (void*)h_BuyStar, (void**)&o_BuyStar) == 0 && ok;
    if (a_TrEstablish)
        ok = H->hook_create(M, (void*)a_TrEstablish, (void*)h_TrEstablish, (void**)&o_TrEstablish) == 0 && ok;
    if (a_TrCancel)
        ok = H->hook_create(M, (void*)a_TrCancel, (void*)h_TrCancel, (void**)&o_TrCancel) == 0 && ok;
    if (a_TrSetProgress)
        ok = H->hook_create(M, (void*)a_TrSetProgress, (void*)h_TrSetProgress, (void**)&o_TrSetProgress) == 0 && ok;
    if (a_HireAttack)
        ok = H->hook_create(M, (void*)a_HireAttack, (void*)h_HireAttack, (void**)&o_HireAttack) == 0 && ok;
    if (uintptr_t a_Attitude = S("SporeCoop::Empire_AttitudeCheck")) // BUG-1881 (optional: BreakAlliance guard stays active)
        ok = H->hook_create(M, (void*)a_Attitude, (void*)h_Attitude, (void**)&o_Attitude) == 0 && ok;
    return ok && o_ApplyEv && o_War && o_Ally && o_Peace && o_Break;
}

// coop.wstate (census.h, the divergence detector): every NPC empire with a relation record, as the game
// computes the relation (CalculateRelationship) and its war / alliance / contact flags
std::string wstate()
{
    std::string out;
    char b[96];
    if (!rel_mgr() || !is_empire(my_pol()))
        return out;
    for (auto& r : my_table()) {
        snprintf(b, sizeof b, "emp pol=%08X rel=%.2f flags=%u\n", r.npc, relation(r.npc), r.flags);
        out += b;
        if (out.size() > 6000)
            break;
    }
    return out;
}

static bool reg = spaceext::add({.name = "diplomacy",
                                 .kind_lo = 30,
                                 .kind_hi = 39,
                                 .init = init,
                                 .tick = tick,
                                 .on_message = on_message,
                                 .on_session_end = on_session_end,
                                 .rows = rows,
                                 .status = status,
                                 .debug = debug});

} // namespace diplo

namespace spaceext {

void star_transfer_internal_push(bool on)
{
    if (on)
        diplo::g_star_internal_depth++;
    else if (diplo::g_star_internal_depth > 0)
        diplo::g_star_internal_depth--;
}

bool star_transfer_pre(void* star, uint32_t new_pol)
{
    if (diplo::g_star_internal_depth > 0 || diplo::g_applying_star)
        return true;
    if (!diplo::g_mirror_comm_guard_fix || !connected() || !in_space() || !star || !skg::readable(star, 0x74))
        return true;
    uint32_t cur_owner = diplo::F<uint32_t>(star, 0x54);
    if (!(spacerivals::active() || spaceext::rivals())) {
        if (diplo::local_mirror(cur_owner) || diplo::local_mirror(new_pol)) {
            diplo::g_mirror_comm_blocked++;
            return false;
        }
    } else {
        // GD-22 (BUG-1815): In Space Rivals (unified or legacy F9), capturing a rival's mirror star strictly requires War.
        auto mirror_owner = [](uint32_t pol) -> uint8_t {
            for (uint8_t pid = 0; pid < rivals::kMaxPlayers; pid++)
                if (spaceallies::mirror_pol_of(pid) == pol)
                    return pid;
            return 0xFF;
        };
        uint8_t me = my_id();
        uint32_t myp = diplo::my_pol();
        auto at_war_with = [&](uint8_t other) -> bool {
            return spacerivals::active()
                       ? rivals::at_war(me, other)
                       : (spaceext::relation(me, other) == spaceext::Relation::War);
        };
        if (diplo::local_mirror(cur_owner)) {
            uint8_t owner = mirror_owner(cur_owner);
            if (new_pol == myp && (owner == 0xFF || !at_war_with(owner))) {
                diplo::g_mirror_comm_blocked++;
                return false;
            }
        }
        if (diplo::local_mirror(new_pol)) {
            uint8_t attacker = mirror_owner(new_pol);
            if (cur_owner == myp && (attacker == 0xFF || !at_war_with(attacker))) {
                diplo::g_mirror_comm_blocked++;
                return false;
            }
        }
    }
    return true;
}

void star_transfer_post(void* star, uint32_t old_owner, uint32_t new_pol, uint8_t mode)
{
    if (diplo::g_star_internal_depth > 0 || diplo::g_applying_star)
        return;
    if (!star || !skg::readable(star, 0x74))
        return;
    uint32_t star_id = diplo::F<uint32_t>(star, 0x70);
    uint32_t after = diplo::F<uint32_t>(star, 0x54);
    if (after != old_owner && after != 0u) {
        // P0-20: Promote deferred BuyStar (CommManager::OnShutdown0 -> TransferStarOwnership) from mode=0 to mode=2.
        uint8_t eff_mode =
            diplo::g_pending_buy_star.promote_transfer_mode(mode, star_id, spaceext::world_epoch(), after, diplo::my_pol());
        diplo::broadcast_star_owner(star_id, after, eff_mode);
    }
    (void)new_pol;
}

void notify_raider_rally(uint32_t planet_id, const float pos[3])
{
    if (diplo::g_applying_raid || !diplo::g_npc_actions_sync_fix || !diplo::sharing() || !in_space() || !planet_id ||
        !pos || !wire::finite3(pos))
        return;
    net::Writer w;
    w.u8(1); // raider rally (0xBE436935)
    w.u32(0);
    w.u32(planet_id);
    w.f32(pos[0]); w.f32(pos[1]); w.f32(pos[2]);
    send(diplo::K_HIRED_RAID, w);
    diplo::g_raid_tx++;
}

} // namespace spaceext
