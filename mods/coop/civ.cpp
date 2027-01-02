#include <cstdio>

#include "civ.h"
#include "civ_editors.h"
#include "civ_internal.h"
#include "civ_rivals.h"
#include "designs.h"
#include "i18n.h"

namespace civ_rivals {
bool my_air_unlocked();
void notify_buy_city_blocked(void* city);
} // namespace civ_rivals
#include "party_difficulty.h"
#include "civ_wallet.h"
#include "own_world.h"
#include "host_busy.h"
#include "pause_guard_rt.h"
#include "space_allies.h"
#include "space_ext.h"
#include "space_rivals.h"
#include "species_line.h"
#include "wire/civ.h"
#include "modsdk_hooks.h"

namespace civ {

const SkHost* H;
SkMod* M;
Ctx C;
bool g_ok;

// ---- layout (docs/re/civ.md) ----
// game addresses that are not functions (vtable, return addresses): resolved by name in init()
static uintptr_t a_VehicleVt, a_PlannerAddBuildingRet, a_GrowthRetBudget, a_GrowthRetNew;

uintptr_t a_GetAllCivs, a_GetAllCities, a_GetAllVehicles, a_CivByPol, a_PlayerCiv, a_GetMoney, a_SpendMoney,
    a_CreateVehicle, a_SlotsLeft, a_VehicleCost, a_DesignKey, a_DesignId, a_SpawnVehicle, a_AddBuilding,
    a_SetBuildingModel, a_SnapToSlot, a_LayoutClearObject, a_CitySetPartsOwner, a_PlaceTurretSlot, a_VehicleSellRet,
    a_ClearOrders, a_CityAddOrnament, a_CityPlaceInLayout, a_OrnamentSetModel, a_CityRebuildWalls,
    a_ChangeOwner, a_Capture, a_SetOrder, a_SetMoveOrder, a_OrderStamp, a_Die,
    a_SetSelected, a_PushEvent, a_BTTick, a_CreateInstance, a_UIMessage, a_CreateBuilding,
    a_NodeClaim, a_NodeUnclaim, a_SetCapture, a_SpawnNextCity, a_ExpansionGet, a_CinematicMgr, a_DestroyBuilding,
    a_CombatantDamage, a_AddMoney, a_CanBuyCity, a_GetBuyPrice,
    a_NodeStartClaiming, a_NodeCancelClaiming, a_CivUIAddVehicle, a_CivUIUpdateOrderIcon,
    a_CombatantShowRollover, a_ShowRolloverForDuration,
    a_GameCivGet, a_GameCivShowPlanetWon, a_GameCivIsPlanetOwned;
uint8_t g_roster_spawning_owner = 0xFF;
bool g_fix_geyser_capture_ui = true;
COOP_FIX("civ.geyser_capture_ui", "BUG-2043", g_fix_geyser_capture_ui,
         "civ: sync spice geyser 5s capture bar, beam VFX, and hostile derrick takeover bars to guests");
static bool g_fix_roster_owner_filter = true;
COOP_FIX("civ.roster_owner_filter", "BUG-2044", g_fix_roster_owner_filter,
         "civ: filter unclickable teammate tiles from Civ Together roster and rebuild Civ Rivals guest roster after swap");
bool g_fix_roster_order_badges = true;
COOP_FIX("civ.roster_order_badges", "BUG-2044", g_fix_roster_order_badges,
         "civ: sync vehicle roster order status badges and under-attack amber pulse to guests");
static uintptr_t a_CityMusicLoadState, a_GetPlayerEmpire, a_StrAssign; // BUG-1672
static uintptr_t a_SellRefundMult, a_PlayerDiff;                       // P1-31: EP1 0x00CF7BB0 & cPlayer_DifficultyLevel

// P1-31: Query Spore's live difficulty-scaled building/turret sell refund multiplier
// (EP1 0x00CF7BB0: 1.0f Easy / 0.75f Normal / 0.5f Hard), with cPlayer+0x1248 fallback.
static float current_sell_refund_ratio()
{
    void* n = nm();
    void* pl = (n && skg::readable((const uint8_t*)n + 0x74, 4)) ? F<void*>(n, 0x74) : nullptr;
    if (pl && skg::readable(pl, 0x124C)) {
        if (a_SellRefundMult) {
            float r = skg::cdecl_call<float>(a_SellRefundMult);
            if (std::isfinite(r) && r > 0.0f && r <= 1.0f)
                return r;
        }
        int diff = a_PlayerDiff ? thiscall<int>(a_PlayerDiff, pl) : F<int>(pl, 0x1248);
        return civ_rivals_logic::difficulty_sell_refund_ratio(diff);
    }
    return civ_rivals_logic::difficulty_sell_refund_ratio(1);
}
static bool g_fix_name_anthem_sync = true;
COOP_FIX("civ.name_anthem_sync", "BUG-1672", g_fix_name_anthem_sync,
         "civ/space: sync live city/colony renames, civ/empire names, and anthem edits");
constexpr uint8_t kNameAnthemChunk = 0xF5; // MSG_CIV_STATE chunk (chunks=0): city/civ name + anthem
constexpr uint8_t kCmdNameAnthem = 24;     // MSG_CIV_CMD: sub 0=civ city/civ/anthem, 1=space colony name, 2=space empire name

static std::string u16_to_utf8(const char16_t* s)
{
    if (!s || !*s)
        return {};
    size_t len = 0;
    while (len < 64 && s[len])
        len++;
    int need = WideCharToMultiByte(CP_UTF8, 0, (const wchar_t*)s, (int)len, nullptr, 0, nullptr, nullptr);
    if (need <= 0)
        return {};
    std::string out((size_t)need, '\0');
    WideCharToMultiByte(CP_UTF8, 0, (const wchar_t*)s, (int)len, out.data(), need, nullptr, nullptr);
    return out;
}
static std::u16string utf8_to_u16(const std::string& s)
{
    if (s.empty())
        return {};
    int need = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    if (need <= 0)
        return {};
    std::u16string out((size_t)need, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), (wchar_t*)out.data(), need);
    return out;
}
static std::string read_entity_name(void* obj)
{
    if (!obj || !skg::readable((uint8_t*)obj + 0x34, 4))
        return {};
    void* ent = (uint8_t*)obj + 0x34;
    void* vt = *(void**)ent;
    if (!vt || !skg::readable(vt, 8))
        return {};
    const char16_t* p = vcall<const char16_t*>(ent, 1); // INameableEntity::GetName (vt+0x04, verified 0x005C0701)
    if (!p || !skg::readable(p, 2))
        return {};
    return u16_to_utf8(p);
}
static void write_entity_name(void* obj, const std::string& name)
{
    if (!obj || name.empty() || !skg::readable((uint8_t*)obj + 0x34, 4))
        return;
    if (read_entity_name(obj) == name)
        return;
    void* ent = (uint8_t*)obj + 0x34;
    void* vt = *(void**)ent;
    if (!vt || !skg::readable(vt, 8))
        return;
    std::u16string u16 = utf8_to_u16(name);
    if (u16.empty())
        return;
    vcall<void>(ent, 0, u16.c_str()); // INameableEntity::SetName (vt+0x00, verified 0x005C071D)
}
using AnthemBlob = wire::civ::AnthemBlob;
static uint32_t anthem_hash(const AnthemBlob& a)
{
    uint32_t h = 2166136261u;
    auto mix = [&](uint32_t v) { h = (h ^ v) * 16777619u; };
    mix(a.drums);
    mix(a.bass);
    mix((uint32_t)a.pitches.size());
    for (int32_t v : a.pitches) mix((uint32_t)v);
    for (float f : a.durs) { uint32_t u = 0; memcpy(&u, &f, 4); mix(u); }
    mix((uint32_t)a.insts.size());
    for (int32_t v : a.insts) mix((uint32_t)v);
    mix((uint32_t)a.extra.size());
    for (uint32_t v : a.extra) mix(v);
    return h;
}
static bool read_civ_anthem(void* civ, AnthemBlob& out)
{
    out = AnthemBlob{};
    if (!civ || !skg::readable(civ, 0x278))
        return false;
    void* raw = F<void*>(civ, 0x274);
    void* ant = raw ? game::cast(raw, 0x4223298u) : nullptr;
    if (!ant || !skg::readable(ant, 0x1EC))
        return false;
    out.drums = F<uint32_t>(ant, 0x1C4);
    out.bass = F<uint32_t>(ant, 0x1C8);
    auto* pb = F<int32_t*>(ant, 0x1CC);
    auto* pe = F<int32_t*>(ant, 0x1D0);
    auto* db = F<float*>(ant, 0x1E0);
    auto* de = F<float*>(ant, 0x1E4);
    size_t pn = (pb && pe > pb && (size_t)(pe - pb) <= 64) ? (size_t)(pe - pb) : 0;
    size_t dn = (db && de > db && (size_t)(de - db) <= 64) ? (size_t)(de - db) : 0;
    if (!pn || pn != dn || !skg::readable(pb, pn * 4) || !skg::readable(db, dn * 4))
        return false;
    out.pitches.assign(pb, pe);
    out.durs.assign(db, de);
    uint8_t* sent = (uint8_t*)ant + 0x1B8;
    void* node = F<void*>(ant, 0x1B8);
    for (int guard = 0; node && node != sent && guard < 16; guard++) {
        if (!skg::readable(node, 12))
            break;
        out.insts.push_back(F<int32_t>(node, 8));
        node = F<void*>(node, 0);
    }
    auto* xb = F<uint32_t*>(ant, 0x198);
    auto* xe = F<uint32_t*>(ant, 0x19C);
    size_t xn = (xb && xe > xb && (size_t)(xe - xb) <= 32) ? (size_t)(xe - xb) : 0;
    if (xn && skg::readable(xb, xn * 4))
        out.extra.assign(xb, xe);
    return true;
}
static bool apply_civ_anthem(void* civ, const AnthemBlob& in)
{
    if (!a_CityMusicLoadState || !civ || in.pitches.empty() || in.pitches.size() != in.durs.size() ||
        !skg::readable(civ, 0x278))
        return false;
    void* raw = F<void*>(civ, 0x274);
    void* ant = raw ? game::cast(raw, 0x4223298u) : nullptr;
    if (!ant || !skg::readable(ant, 0x1EC))
        return false;
    AnthemBlob cur;
    if (read_civ_anthem(civ, cur) && anthem_hash(cur) == anthem_hash(in))
        return true;
    uint8_t st[0x6C] = {};
    *(uint32_t*)(st + 0x14) = in.drums;
    *(uint32_t*)(st + 0x18) = in.bass;
    *(const int32_t**)(st + 0x1C) = in.pitches.data();
    *(const int32_t**)(st + 0x20) = in.pitches.data() + in.pitches.size();
    *(const float**)(st + 0x30) = in.durs.data();
    *(const float**)(st + 0x34) = in.durs.data() + in.durs.size();
    static const int32_t kEmptyI = 0;
    const int32_t* ib = in.insts.empty() ? &kEmptyI : in.insts.data();
    *(const int32_t**)(st + 0x44) = ib;
    *(const int32_t**)(st + 0x48) = ib + in.insts.size();
    static const uint32_t kEmptyU = 0;
    const uint32_t* xb = in.extra.empty() ? &kEmptyU : in.extra.data();
    *(const uint32_t**)(st + 0x58) = xb;
    *(const uint32_t**)(st + 0x5C) = xb + in.extra.size();
    return thiscall<uint8_t>(a_CityMusicLoadState, ant, (const void*)st) != 0;
}
static void write_anthem_blob(net::Writer& w, const AnthemBlob& a) { a.write(w); }
static bool read_anthem_blob(net::Reader& r, AnthemBlob& a) { return a.read(r); }
// BUG-1699: Key city metadata caches by stable uint32_t object serial (not raw void* city) with sane cap
// so Space planet transitions / freed-address reuse never cause ABA collisions or unbounded growth.
constexpr size_t kMaxCityMetaCache = 256;
template <class Map>
static void cap_city_meta_map(Map& m, uint32_t key)
{
    if (!m.count(key) && m.size() >= kMaxCityMetaCache)
        m.clear();
}
static std::unordered_map<uint32_t, std::pair<uint32_t, double>> g_name_anthem_sent;
struct HeldSpaceRename {
    uint32_t world = 0;
    uint32_t place = 0;
    net::Vec3 city_pos{};
    std::string name;
};
static std::vector<HeldSpaceRename> g_space_rename_held;
static std::string g_empire_name_sent;
static double g_empire_name_at = -10.0;


Counters g_n;

bool is_host() { return C.sess && C.sess->role() == net::Role::Host && C.sess->connected(); }
bool is_guest() { return C.sess && C.sess->role() == net::Role::Client && C.sess->connected(); }
// BUG-0151: while the host is away (main menu) the guest's vehicles run their own AI and the guest's
// orders go to its own game (the host sends no states and drops orders outside Civ).
// `coop.civ fix away 0`: the old frozen vehicles (tests).
bool g_fix_away = true;
COOP_FIX("civ.away", "BUG-0151", g_fix_away, "civ: while the host is away the guest's vehicles run their own AI");
bool local_play() { return civlogic::local_play(g_fix_away, is_guest(), C.host_away && C.host_away()); }
bool active() { return g_ok && C.sess && C.sess->connected() && game::mode_id() == modes::kCiv; }
bool planner_open() { return g_ok && planner_city() != nullptr; }
// BUG-1478 (CIV-5): the guest plays the host's Civ world here; its hooks that hand the player civilization's income, the
// NPC growth and founding, the AI's vehicles, captures, city purchases and superweapons to the host hold only then
// (civlogic::guest_holds). A guest in another Civ world of its own plays it with its own game. Off: they hold in every
// Civ world, the host takes those commands from a guest elsewhere too (0.7.16.1).
bool g_local_play_gate_fix = true;
COOP_FIX("civ.local_play_gate", "BUG-1478", g_local_play_gate_fix,
         "civ: a guest playing another Civ world of its own keeps its own income, growth, captures and superweapons");
bool guest_holds()
{
    return civlogic::guest_holds_civ_action(g_local_play_gate_fix, is_guest(), game::mode_id() == modes::kCiv,
                                            own_world::elsewhere(), local_play());
}

void* nm() { return game::noun_manager(); }
std::vector<void*> vec_of(void* v)
{
    std::vector<void*> r;
    if (!v || !skg::readable(v, 8))
        return r;
    void** b = F<void**>(v, 0);
    void** e = F<void**>(v, 4);
    if (!b || !e || e <= b)
        return r;
    const size_t cap = std::min<size_t>((size_t)(e - b), 512u);
    if (!skg::readable(b, cap * sizeof(void*)))
        return r;
    for (size_t i = 0; i < cap; ++i)
        if (b[i])
            r.push_back(b[i]);
    return r;
}
std::vector<void*> all_cities()
{
    void* n = nm();
    if (!g_ok || !n || !a_GetAllCities)
        return {};
    return vec_of(thiscall<void*>(a_GetAllCities, n));
}
std::vector<void*> all_vehicles()
{
    std::vector<void*> r;
    const uint32_t m = game::mode_id();
    void* n = nm();
    // BUG-1882: guard init, null noun manager/symbol, and non-vehicle stages (Civ + Space planets only)
    if (!g_ok || !n || !a_GetAllVehicles || (m != modes::kCiv && m != modes::kSpace))
        return r;
    for (void* v : vec_of(thiscall<void*>(a_GetAllVehicles, n)))
        if (game::object_alive(v) && skg::readable((const uint8_t*)v + kVDead, 1) && !F<uint8_t>(v, kVDead))
            r.push_back(v);
    return r;
}
// The vehicles the game has right now (its own list, nothing filtered), once per frame. A vehicle
// the game destroyed and freed was still driven by guest_tick through our map (AV in civ::tick on a
// freed object, then the guest froze: coop_chaos civ_npc, 2026-10-23); object_alive() reads the
// freed memory and cannot tell.
static std::unordered_set<void*> g_exist;
uint64_t g_exist_frame = ~0ull;
bool exists(void* v)
{
    const uint32_t m = game::mode_id();
    if (!g_ok || !a_GetAllVehicles || (m != modes::kCiv && m != modes::kSpace))
        return false;
    uint64_t f = H->frame_index();
    if (f != g_exist_frame) {
        g_exist.clear();
        if (void* n = nm())
            for (void* x : vec_of(thiscall<void*>(a_GetAllVehicles, n)))
                g_exist.insert(x);
        g_exist_frame = f;
    }
    return v && g_exist.count(v);
}
// BUG-2005 follow-up: save_end() can run after mode_id() leaves kCiv (Editor-exit or Save & Quit);
// validate live vehicle membership via a_GetAllVehicles without BUG-1882's per-frame stage gate.
bool exists_for_save(void* v)
{
    if (!v || !g_ok || !a_GetAllVehicles)
        return false;
    void* n = nm();
    if (!n || !skg::readable(n, 4))
        return false;
    void* vec = thiscall<void*>(a_GetAllVehicles, n);
    if (!vec || !skg::readable(vec, 8))
        return false;
    for (void* x : vec_of(vec))
        if (x == v)
            return skg::readable(v, 0x28);
    return false;
}
void* player_civ()
{
    void* n = nm();
    return g_ok && n && a_PlayerCiv ? thiscall<void*>(a_PlayerCiv, n) : nullptr;
}

// ---------------- the local city planner (BUG-0491, BUG-0493) ----------------
// The city planner (cCommunityEditor, docs/re/civ.md#civ-planner-lifetime) pauses this game and keeps
// raw pointers into the city it edits: the building in the hand (+0xC0), the city's layout slots
// (+0xF4) and a map of objects it moves out of the way (+0x118, vehicles too) that its update
// (0xD124E0) reads every frame. The game itself changes nothing while it is open; the mod did (the
// host's buildings, ruins, captures and mirror removals arrived): a guest crashed in the planner at
// cLayoutSlot::RemoveObject on a garbage slot and on a freed object of that map (0.7.3.6).
constexpr uintptr_t kEdCity = 0x40, kEdMoved = 0x118, kEdMovedSize = 0x128;
constexpr uint32_t kCityType = 0xEE9B2232;
uintptr_t a_EditorUpdate, a_EditorPickUp, a_DestroyInstance, a_VehicleRemove;
void* g_editor;                  // the editor whose update ran last
static uint64_t g_editor_frame = ~0ull; // the frame of that update
// BUG-0682: the editor of the last update is freed with the city input strategy by the stage teardown (the quit to
// the galaxy menu, a load): its memory stays readable, +0x40 garbage, and the next planner_city() within 3 frames
// cast it (a guest's caught fault in game::cast from wsync's city row, campaign_space). Now the editor is trusted
// only in the mode of its update and not while the stage is leaving, and +0x40 must be an object of the game's.
bool g_fix_planner_stale = true;
COOP_FIX("civ.planner_stale", "BUG-0682", g_fix_planner_stale,
         "civ: the city planner's editor is forgotten at the quit / a mode change; its city must have a game vtable");
static uint32_t g_editor_mode;     // the mode of the last update
static bool g_planner_read;        // planner_city() read the editor's +0x40 (BUG-0682 probe)
bool vtable_in_game(const void* obj);

// the city the local planner edits now, or null (the update runs every frame while it is open)
void* planner_city()
{
    if (!g_editor || H->frame_index() - g_editor_frame > 3 || !skg::readable(g_editor, kEdMovedSize + 4))
        return nullptr;
    if (g_fix_planner_stale && (game::leaving_stage() || game::mode_id() != g_editor_mode)) {
        g_editor = nullptr; // (the update sets it again while the planner lives)
        g_n.planner_stale_refused++;
        return nullptr;
    }
    g_planner_read = true;
    void* o = F<void*>(g_editor, kEdCity);
    if (g_fix_planner_stale && o && (!skg::readable(o, 0x10) || !vtable_in_game(o))) {
        g_n.planner_stale_refused++;
        return nullptr;
    }
    return o ? game::cast(o, kCityType) : nullptr;
}
bool planner_holds(void* city) { return city && city == planner_city(); }
bool planner_holds_city(void* city) { return planner_holds(city); }

// BUG-0682 test probe (`coop.civ planner_probe on|off`): planner_city() once a frame in every mode, as wsync's city rows
// and the guest's messages call it; counts the frames in which it read the editor of an update of another mode or
// while the stage was leaving (the freed editor of the teardown) and the cities it returned then
bool g_planner_probe;
void planner_probe_tick()
{
    if (!g_planner_probe || !g_ok)
        return;
    g_n.probe_frames++;
    bool stale = g_editor && (game::leaving_stage() || game::mode_id() != g_editor_mode);
    if (g_editor)
        g_n.probe_seen++;
    g_planner_read = false;
    void* c = planner_city();
    if (stale && g_planner_read) {
        g_n.probe_stale_reads++;
        if (c)
            g_n.probe_stale_cities++;
    }
}
// the spatial objects in the planner's moved-objects map (an eastl rbtree: anchor right +0, left +4,
// root +8; node value at +0x10 = the object's spatial interface, then its target position)
void planner_moved(std::vector<void*>& out)
{
    if (!planner_city())
        return;
    uint8_t* anchor = (uint8_t*)g_editor + kEdMoved;
    size_t n = F<uint32_t>(g_editor, kEdMovedSize);
    std::vector<uint8_t*> st;
    if (uint8_t* root = F<uint8_t*>(anchor, 8))
        st.push_back(root);
    while (!st.empty() && out.size() < std::min<size_t>(n, 256)) {
        uint8_t* nd = st.back();
        st.pop_back();
        if (!nd || nd == anchor || !skg::readable(nd, 0x20))
            continue;
        out.push_back(F<void*>(nd, 0x10));
        st.push_back(F<uint8_t*>(nd, 0));
        st.push_back(F<uint8_t*>(nd, 4));
    }
}
bool planner_moves(void* v)
{
    if (!v)
        return false;
    std::vector<void*> m;
    planner_moved(m);
    return std::find(m.begin(), m.end(), (uint8_t*)v + kVSpatial) != m.end();
}
// BUG-0491: the planner's pick-up (0xD0FCC0, thiscall(editor, spatial) ret 4; 0 picked, 2 not) looks
// for the layout slot nearest to the building and, when that slot holds another object, goes on with
// slot index -1: cLayoutSlot::RemoveObject and SetObject on the 0x18 bytes before the slot vector
// (heap memory). A building in no slot of its own (or in a slot of another) is refused like a click on
// nothing. `coop.fix civ.planner_pick off`: the game's own code.
static bool g_fix_planner_pick = true;
COOP_FIX("civ.planner_pick", "BUG-0491", g_fix_planner_pick,
         "civ: the city planner does not pick up a building that is not in its layout slot (the game wrote before the slot list)");
bool planner_pick_ok(void* ed, void* sp)
{
    void* city = F<void*>(ed, kEdCity) ? game::cast(F<void*>(ed, kEdCity), kCityType) : nullptr;
    if (!city || !sp || !vcall<void*>(sp, 0xB8 / 4, kBuildingType))
        return true; // not a building of a city: the game's own checks
    void* occupant = vcall<void*>(sp, 0xB8 / 4, (uint32_t)0x17F243B); // what the game compares
    const float* p = vcall<const float*>(sp, 0x2C / 4);
    uint8_t* b = F<uint8_t*>(city, kCitySlots);
    uint8_t* e = F<uint8_t*>(city, kCitySlots + 4);
    if (!p || !b || e <= b)
        return false;
    int best = -1;
    float bd = 3.4e38f;
    for (int k = 0; b + (k + 1) * 0x18 <= e && k < 64; k++) {
        float* s = (float*)(b + k * 0x18 + 0xC);
        float d = (p[0] - s[0]) * (p[0] - s[0]) + (p[1] - s[1]) * (p[1] - s[1]) + (p[2] - s[2]) * (p[2] - s[2]);
        if (d < bd) {
            bd = d;
            best = k;
        }
    }
    return best >= 0 && F<void*>(b + best * 0x18, 4) == occupant;
}
using EditorPickUp_t = int(SK_THISCALL*)(void*, void*);
static EditorPickUp_t o_EditorPickUp;
static int SK_THISCALL h_EditorPickUp(void* ed, void* sp)
{
    pause_guard::ScopedPlannerOp op;
    if (g_fix_planner_pick && g_ok && game::mode_id() == modes::kCiv && !planner_pick_ok(ed, sp)) {
        if (g_n.planner_picks_refused++ < 10)
            H->log(M, SK_INFO, "civ: the city planner picked up a building that is in no slot of its own: refused (BUG-0491)");
        return 2;
    }
    return o_EditorPickUp(ed, sp);
}
// BUG-0492: the "new discovery" card (cUIAssetDiscoveryManager, 0xE30CF0 thiscall(mgr, data) ret 4)
// reads data+0xC at once; the civilization's card data (0xBA5B60) is null when the political id has
// no civilization in this game (GetCivilizationByPoliticalID null): a guest clicked a city whose owner
// its game does not know (0.7.3.6 crash at SetImageForWindow+0x21F). No data: no card.
int g_met = -1; // tests: the last `coop.civ discover`
using DiscoveryCard_t = void(SK_THISCALL*)(void*, void*);
static DiscoveryCard_t o_DiscoveryCard;
static void SK_THISCALL h_DiscoveryCard(void* mgr, void* data)
{
    if (!data) {
        if (g_n.cards_skipped++ < 10)
            H->log(M, SK_INFO, "civ: a discovery card without data (a civilization this game does not have): skipped (BUG-0492)");
        return;
    }
    o_DiscoveryCard(mgr, data);
}
using EditorUpdate_t = int(SK_THISCALL*)(void*, int);
static EditorUpdate_t o_EditorUpdate;
static int SK_THISCALL h_EditorUpdate(void* ed, int x)
{
    g_editor = ed;
    g_editor_frame = H->frame_index();
    g_editor_mode = game::mode_id();
    return o_EditorUpdate(ed, x);
}
uint32_t pol_of(void* o) { return F<uint32_t>(o, kPol); }
net::Vec3 city_pos(void* c)
{
    auto& p = F<float[3]>(c, kCityPos);
    return {p[0], p[1], p[2]};
}
net::Vec3 veh_pos(void* v)
{
    auto& p = F<float[3]>(v, kVPos);
    return {p[0], p[1], p[2]};
}
net::Quat veh_rot(void* v)
{
    auto& q = F<float[4]>(v, kVRot);
    return {q[0], q[1], q[2], q[3]};
}

// ---------------- ownership ----------------
std::unordered_map<void*, uint8_t> g_city_owner; // both: player city -> player id
std::vector<void*> g_host_cities;                // host: snapshot order; guest: host index -> local
std::unordered_set<void*> g_city_gifted;         // host: cities given away keep their owner
// BUG-0875: a city a player captured keeps its captor when the cities are dealt out again (the shared capital's
// threshold, a join or a leave). `coop.fix civ.capture_keeps off`: every city but the gifts dealt in turns (0.7.12).
bool g_fix_capture_keeps = true;
COOP_FIX("civ.capture_keeps", "BUG-0875", g_fix_capture_keeps,
         "civ: a city a player captured stays that player's when the cities are dealt out again");
std::unordered_set<void*> g_city_captured; // host: cities a player captured
// host: the captor of a capture whose ChangeOwner waits for its cinematic (Capture plays CVG_Capture and the game
// changes the owner at its end, docs/re/civ.md#civ-capture-keeps): the city is not the player civilization's yet
// when h_Capture names the captor, so the drop loop of host_assign_cities forgot it and dealt the city out anew
std::unordered_map<void*, PendingCapture> g_capture_by;
// C4: deduplicate "<player> captured a city" feed toasts per (city, owner) for 15 s
static std::map<std::pair<void*, uint8_t>, double> g_capture_toast_at;
// BUG-0950: the owner tables live only in the host's memory and are cleared by every world change, so a host that
// loaded its Civ world again (the same save after the menu, a load while connected) dealt every city out anew: a
// city a guest captured, bought or was given became another player's. The host keeps the owners of the players'
// cities per world (world::current_game_key) by position and owner name, written every 2 s while it plays, and
// gives them back to the cities of that world after its load (the owner must be in the session).
// `coop.fix civ.owners_kept off`: dealt anew (0.7.12).
bool g_fix_owners_kept = true;
COOP_FIX("civ.owners_kept", "BUG-0950", g_fix_owners_kept,
         "civ: the players' city owners (captured, bought and given cities too) are kept when the host loads the same world again");
std::map<std::string, std::vector<KeptCity>> g_kept_cities; // host: world key -> its players' cities
std::string g_kept_key;                                     // host: the key of the world played now
double g_kept_at = -1;
bool g_kept_tried;   // host: the restore after this world change was tried
static bool g_was_rivals_active = false; // B7.1: track Civ Rivals mode transitions to clear g_kept_cities
static void* g_ui_city;                               // the city whose menu was opened last

// ---------------- host ----------------
// E1 (BUG-1153): the owners of the players' cities and vehicles across sessions. They lived only in the host's memory
// (BUG-0950 kept them for a reload in the same session, by the owner's name): every new session dealt the cities anew
// in turns, a guest's army went to the owner of the nearest city, and a guest that left lost its captured and given
// cities for good. Now every player city and vehicle has a claim: its owner's stable key (store.h key_of; the host is
// "host"). A claim's object goes to that player whenever it is here; while it is away the host holds it for it (never
// another guest), and its join gives it back. The claims go into the per-player store on the host's disk with every
// save (owner_claims.h: by position: world record civ.owners) and come back to the same cities and vehicles after the
// world's load. `coop.fix store.civ_owners off`: dealt as before (0.7.14).
bool g_store_fix = true;
COOP_FIX("store.civ_owners", "BUG-1153", g_store_fix,
         "civ: the players' cities and vehicles keep their owners across sessions (kept on the host's disk) and wait for an absent owner");
std::unordered_map<void*, std::string> g_city_claim, g_veh_claim; // host: object -> its owner's stable key
std::vector<claims::Spot> g_city_spots, g_veh_spots; // host: read from the store, not matched yet
uint32_t g_claims_serial;                             // host: the store read (0: read again)
bool g_cities_matched, g_vehs_matched;
std::map<std::string, uint8_t> g_present;             // host: stable key -> session id, this tick
int present_id(const std::string& key)
{
    auto it = g_present.find(key);
    return it == g_present.end() ? -1 : it->second;
}
// BUG-0040: boosts only on listed vehicles, cleared with the session; BUG-0059: every pointer table cleared when the
// world changes
// BUG-0186 (b): the guest moves a mirror at most 0.15 s ahead of its last state (was 0.4 s)
bool g_extrap_fix = true;
COOP_FIX("civ.extrap", "BUG-0186", g_extrap_fix,
         "civ: a mirrored vehicle is moved on at most 0.15 s past its last state (a host hitch no longer throws it ahead)");
// BUG-0438 (K3): a mirrored vehicle is placed where its target is when the frame is drawn. guest_tick moved it half
// way from where it stood to the target every frame (StopMovement + Teleport: the game does not move it), so a vehicle
// at 15-20 m/s was drawn a frame's glide plus the frame the placing shows up in behind its own target: 0.4-1.8 m (p50)
// between the drawn vehicle and the target, more than the target's own error (coop.bodyrec diag rows, body_trail_civ_loss,
// lab 20261107-074040). With the fix the vehicle goes on with the target's velocity and only the rest (a new state's
// correction, a push) is glided half per frame, aimed one frame ahead (the last frame's time, at most 0.1 s). Off: 0.7.9.
bool g_place_now_fix = true;
COOP_FIX("civ.place_now", "BUG-0438", g_place_now_fix,
         "civ: a mirrored vehicle is drawn on its target, not half a step and a frame behind it");
// BUG-0438: under a loss burst (SPORE_NET=burst: 30 % loss) 10 Hz Civ snapshots fell 0.3-0.6 s apart and fall_time
// choked extrapolation at ~0.28 s while EMA chord velocity lagged turns and stops (sync_civ_loss p90 3.21-7.32 m).
// On: moving vehicles stream at 20 Hz with host velocity (kVehKinChunk 0xF8 to civ 1.3+ peers), full snapshots are
// phase-locked at 0.10 s, and a seq/cycle gap arms a 4 s burst window with kVehBurstLead 0.55 s (host hitches keep
// kVehLead 0.30 s). Off: 10 Hz position-only snapshots and 0.30 s cap (0.7.17).
bool g_veh_burst_fix = true;
COOP_FIX("civ.veh_burst", "BUG-0438", g_veh_burst_fix,
         "civ: moving vehicles stream at 20 Hz with host velocity and a burst-loss lead window");
bool g_vel_cap_fix = true;
COOP_FIX("civ.vel_cap", "BUG-0186", g_vel_cap_fix,
         "civ: a vehicle step faster than twice its top speed is taken as a jump, not a speed to extrapolate");
// BUG-0787: the jump limit came from the guest mirror's own top speed (+0x218), which the host's alarm boost (or a
// faster host design) does not change: a host vehicle over twice as fast had every step taken as a jump, the mirror
// stood and jumped. The host now sends each vehicle's top speed after the snapshot time (a tail an older guest
// ignores) and the guest takes the larger of the two.
bool g_vel_cap_host_fix = true;
COOP_FIX("civ.vel_cap_host", "BUG-0787", g_vel_cap_host_fix,
         "civ: a guest's jump limit for a host vehicle uses the host vehicle's top speed (a boosted vehicle glides, it does not stand and jump)");
// BUG-1053 (class BUG-0426, the live pointer package L2 of 0.7.14): the host's tables (vehicles: g_hvr) and g_host_cities
// are rebuilt from the game's lists every kHostInterval; a guest's command (and the held commands drained before
// host_tick) ran SetOrder / SetMoveOrder on a vehicle or a target the host's game removed since (disbanded, destroyed
// by a superweapon: still in the table, destroyed and freed a few frames later), and the game's hooks inside its update
// (h_Capture, h_Convert) and the mod's walks (for_each_owned, for_each_target, own_selection) read such an entry's
// memory. Now an entry is used only while it is the same object in the game's list (game::alive with the serial the
// table kept; a city: game::listed), inside a game::LiveScope (one walk). `coop.fix civ.cmd_listed off`: as 0.7.13.
static bool g_cmd_listed_fix = true;
COOP_FIX("civ.cmd_listed", "BUG-1053", g_cmd_listed_fix,
         "civ: the host never runs a guest's order on a vehicle, target or city its game removed since the last table cycle");
// host: the vehicle of an entry is the one it was made for and in the game's list now
bool hv_live(const HvRef& x)
{
    if (!g_cmd_listed_fix || game::alive(game::LiveRef{x.v, x.serial, kVehicleNoun}))
        return true;
    g_n.cmd_gone++;
    return false;
}
// BUG-1581: quiet liveness check for per-frame UI/marker walks (for_each_owned, for_each_target, etc.) so
// stale vehicles during stage transitions/Draft do not falsely inflate cmd_gone.
static bool hv_alive_quiet(const HvRef& x)
{
    return !g_cmd_listed_fix || game::alive(game::LiveRef{x.v, x.serial, kVehicleNoun});
}
// host: city i of g_host_cities while the game's list has it (null otherwise or out of range)
void* host_city(size_t i)
{
    void* c = i < g_host_cities.size() ? g_host_cities[i] : nullptr;
    if (c && g_cmd_listed_fix && !game::listed(c)) {
        g_n.cmd_gone++;
        return nullptr;
    }
    return c;
}
uint16_t g_next_id = 1;
double g_last_send;
uint16_t g_cycle;
int g_build_from = -1; // guest whose build is being executed (not echoed back to it)
int g_pending_owner = -1; // owner of the vehicle the host is about to spawn for a guest
std::vector<uint8_t> g_split_for;
// BUG-0031: vehicles of a player who left get a present owner; a capture never names an absent
// player

// ---------------- guest ----------------
// BUG-0951 (class BUG-0426, as BUG-0844 for the Tribe mirrors): a mirror's vehicle is kept across frames and was checked
// by its own memory (object_alive). The game frees a removed vehicle later and gives the block to the next vehicle it
// makes (2 tries in the lab, civ_mirror_lifetime). prune_gone (every Civ frame: the game's vehicle list) drops a mirror
// whose vehicle left the list before it is freed, so the old check was not reached (the test passes with the switch
// off too: lab 20261112-050242); outside the Civ mode prune_gone does not run. Now a mirror's vehicle is used only
// while it is the object bound (the object list and its serial), and the host's table gives a new vehicle at a known
// address of the same nation a new id. Old (`coop.fix civ.mirror_lifetime off`): object_alive.
bool g_veh_lifetime_fix = true;
COOP_FIX("civ.mirror_lifetime", "BUG-0951", g_veh_lifetime_fix, "civ: a guest never drives or removes a vehicle of its own game that the game built where a removed copy of a host's vehicle was");
bool g_veh_hold; // tests (BUG-0951): the guest ignores the host's vehicle states (as during the host's editor)


// BUG-1051 (the Civ part): civ::on_world_change resets the tracker, the session end did not: a guest that joined
// another (or a restarted) host without a world change in between dropped its Civ snapshots as older. Off: 0.7.13.
static bool g_cycle_reset_fix = true;
COOP_FIX("civ.cycle_reset", "BUG-1051", g_cycle_reset_fix, "civ: a guest's Civ snapshot cycle starts over with every session");
SESSION_STATE("civ.cycle", &g_cycle_reset_fix, [] { g_rx.reset(); /* (its counters stay) */ }, []() -> size_t { return g_rx.held(); });
size_t g_chunk_budget = net::kMaxPacket - 48; // host: bytes per chunk (coop.civ chunk <bytes>, tests)
bool& g_cycle_order_fix = tribe::g_cycle_order_fix; // tribe.cpp (net.cycle_order, BUG-0612)
bool g_applying; // executing a host message: the hooks let the game act
CALL_GUARD("civ.applying", g_applying); // BUG-1047

// BUG-0186: Vehicle_KeepOnValidGround (0xCA7430, thiscall(v), from the vehicle's movement updates)
// checks the planet cell under a vehicle against its locomotion (land / sea / air flags) and, when the
// cell is not valid, puts it on the nearest valid spot (SetPosition). The host's NPC vehicle stood
// on a spice node the guest's planet flags as invalid ground: the guest's game threw the mirror 13 m
// away every frame and guest_tick put it back (13-15 m off in every play_civ seed 9 / 11 run).
// A mirror stands where the host's vehicle stands: the check is skipped for mirrors on a guest.
using KeepGround_t = void(SK_THISCALL*)(void*);
static KeepGround_t o_KeepGround;
// BUG-1056: while the host is away (local_play, BUG-0151) the guest's own game drives its mirrors and nothing puts
// them back where the host's vehicle is: the game's own ground check runs for them again (a mirror driven onto ground
// its locomotion does not allow is moved off it, as in the host's game). `coop.fix civ.away_ground off`: skipped
// also while the host is away (BUG-1056).
static void SK_THISCALL h_KeepGround(void* v)
{
    if (local_play() && gv_bound(v)) {
        g_n.away_ground_checks++;
        o_KeepGround(v);
        return;
    }
    if (!g_applying && is_guest() && game::mode_id() == modes::kCiv && gv_bound(v)) {
        g_n.mirror_place_skipped++;
        return;
    }
    o_KeepGround(v);
}
uint8_t owner_of_vehicle(void* v)
{
    if (C.sess && C.sess->role() == net::Role::Host) {
        HvRef it = hv_find(v);
        return it ? it.h->owner : 0xFF;
    }
    GvRef it = gv_of(v);
    return it ? it.g->owner : 0xFF;
}

uint8_t owner_of_city(void* c)
{
    auto it = g_city_owner.find(c);
    return it == g_city_owner.end() ? 0xFF : it->second;
}

bool player_owns_any_city(uint8_t pid)
{
    for (const auto& [c, o] : g_city_owner)
        if (c && o == pid)
            return true;
    return false;
}

int host_index_of_city(void* c)
{
    for (size_t i = 0; i < g_host_cities.size(); i++)
        if (g_host_cities[i] == c)
            return (int)i;
    return -1;
}

void* nearest_player_city(const net::Vec3& p, uint8_t* owner)
{
    void* best = nullptr;
    float bd = 1e18f;
    for (auto& [c, o] : g_city_owner) {
        float d = net::dist(city_pos(c), p);
        if (d < bd) {
            bd = d;
            best = c;
            if (owner)
                *owner = o;
        }
    }
    return best;
}

// ---------------- hooks ----------------
// behaviour tree tick shared by every agent: skipped for vehicle mirrors on guests
using BT_t = int(SK_CDECL*)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
static BT_t o_BT;
static int SK_CDECL h_BT(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t agent, uint32_t a5, uint32_t a6,
                         uint32_t a7, uint32_t a8)
{
    if (agent && is_guest() && game::mode_id() == modes::kCiv && !local_play() && !IsBadReadPtr((void*)agent, 4) &&
        *(uintptr_t*)agent == a_VehicleVt)
        return 0;
    return o_BT(a0, a1, a2, a3, agent, a5, a6, a7, a8);
}

using SetSelected_t = int(SK_THISCALL*)(void*, int);
static SetSelected_t o_SetSelected;
static int SK_THISCALL h_SetSelected(void* spatial, int sel)
{
    if ((sel & 0xFF) && active()) {
        uint8_t o = owner_of_vehicle((uint8_t*)spatial - kVSpatial);
        if (o != 0xFF && o != C.sess->my_id())
            sel = 0;
    }
    return o_SetSelected(spatial, sel);
}

// BUG-2044: cCivUI right-rail vehicle roster owner filter & Civ Rivals guest perspective swap rebuild.
using CivUIAddVehicle_t = void(SK_THISCALL*)(void*, void*);
static CivUIAddVehicle_t o_CivUIAddVehicle;

static void skip_roster_tile_keep_radar(void* civUI, void* veh)
{
    if (!o_CivUIAddVehicle || !civUI || !veh)
        return;
    int purpose = skg::readable(veh, kVPurpose + 4) ? F<int>(veh, kVPurpose) : -1;
    // cCivUI_AddVehicleToRoster (0x00CEB5D4) remaps purpose == 4 to slot 0, then checks [civUI+0x6C+slot*4]:
    // when null it skips the right-rail tile and jumps directly to 0x00CEB722 to register the minimap radar blip.
    int slot_idx = (purpose == 4) ? 0 : purpose;
    if (slot_idx >= 0 && slot_idx < 4 && skg::readable(civUI, 0x6C + (size_t)slot_idx * 4 + 4)) {
        void** slot = (void**)((uint8_t*)civUI + 0x6C + (size_t)slot_idx * 4);
        void* saved = *slot;
        if (saved != nullptr) {
            size_t mark = game::swap_open(game::swap_undo_u32, slot, (uint32_t)(uintptr_t)saved, "civ.roster_skip");
            *slot = nullptr;
            o_CivUIAddVehicle(civUI, veh);
            *slot = saved;
            game::swap_close(mark);
        } else {
            o_CivUIAddVehicle(civUI, veh);
        }
    }
}

static void SK_THISCALL h_CivUIAddVehicle(void* civUI, void* veh)
{
    if (g_fix_roster_owner_filter && civUI && veh && active() && C.sess) {
        if (civ_rivals::active()) {
            if (is_guest()) {
                if (!civ_rivals::guest_swap_applied()) {
                    skip_roster_tile_keep_radar(civUI, veh);
                    return;
                }
                uint32_t mpol = civ_rivals::guest_my_pol();
                if (mpol != 0 && pol_of(veh) != mpol) {
                    skip_roster_tile_keep_radar(civUI, veh);
                    return;
                }
            }
        } else {
            uint8_t owner = 0xFF;
            if (g_roster_spawning_owner != 0xFF)
                owner = g_roster_spawning_owner;
            else if (is_host() && g_pending_owner >= 0 && g_pending_owner < (int)net::kMaxPlayers)
                owner = (uint8_t)g_pending_owner;
            else
                owner = owner_of_vehicle(veh);
            if (civlogic::roster_should_skip_tile(is_guest(), owner, C.sess->my_id())) {
                skip_roster_tile_keep_radar(civUI, veh);
                return;
            }
        }
    }
    o_CivUIAddVehicle(civUI, veh);
}

static uintptr_t a_CivUIRemoveVehicle = 0;

void add_vehicle_to_civ_ui_roster(void* veh)
{
    if (!g_fix_roster_owner_filter || !o_CivUIAddVehicle || !a_GameCivGet || !veh || !exists(veh))
        return;
    void* gc = skg::cdecl_call<void*>(a_GameCivGet);
    if (!gc || !skg::readable(gc, 0xF0))
        return;
    void* civUI = F<void*>(gc, 0xEC);
    if (!civUI || !skg::readable(civUI, 0xF4))
        return;
    o_CivUIAddVehicle(civUI, veh);
}

// Pass 2 (#280 VA-P1-07): Remove a vehicle's right-rail roster tile via cCityDisplayStrategy::RemoveVehicle
// (EP1 0x00CEAFF0, ret 4) while temporarily nulling civUI+0xF0 (mpMiniMapWin) so the minimap radar blip stays.
void remove_vehicle_from_civ_ui_roster(void* veh)
{
    if (!g_fix_roster_owner_filter || !a_CivUIRemoveVehicle || !a_GameCivGet || !veh || !exists(veh))
        return;
    if (!skg::readable(veh, kVPurpose + 4))
        return;
    int purpose = F<int>(veh, kVPurpose);
    if (purpose < 0 || purpose >= 4)
        return;
    void* gc = skg::cdecl_call<void*>(a_GameCivGet);
    if (!gc || !skg::readable(gc, 0xF0))
        return;
    void* civUI = F<void*>(gc, 0xEC);
    if (!civUI || !skg::readable(civUI, 0xF4))
        return;
    void** minimap = (void**)((uint8_t*)civUI + 0xF0);
    void* saved = *minimap;
    size_t mark = game::swap_open(game::swap_undo_u32, minimap, (uint32_t)(uintptr_t)saved,
                                  "civ.roster_remove_minimap");
    *minimap = nullptr;
    thiscall<void>(a_CivUIRemoveVehicle, civUI, veh);
    *minimap = saved;
    game::swap_close(mark);
}

void sync_vehicle_roster_owner_change(void* veh, uint8_t old_owner, uint8_t new_owner)
{
    if (!g_fix_roster_owner_filter || !veh || !C.sess || !active())
        return;
    auto act = civlogic::roster_owner_change_action(civ_rivals::active(), old_owner, new_owner, C.sess->my_id());
    if (act == civlogic::RosterTileAction::None)
        return;
    game::LiveRef vref = game::live_ref(veh, kVehicleNoun);
    if (!vref)
        return;
    uint32_t epoch = game::stage_epoch(modes::kCiv);
    auto do_sync = [vref, epoch, act]() {
        if (!g_fix_roster_owner_filter || !active() || civ_rivals::active())
            return;
        if (game::mode_id() != modes::kCiv || game::stage_epoch(modes::kCiv) != epoch)
            return;
        void* v = game::live(vref);
        if (!v || !exists(v) || !skg::readable(v, kVDead + 1) || F<uint8_t>(v, kVDead))
            return;
        if (act == civlogic::RosterTileAction::Add)
            add_vehicle_to_civ_ui_roster(v);
        else
            remove_vehicle_from_civ_ui_roster(v);
    };
    if (sk_can_run_outside_frame(H))
        sk_post_outside_frame(H, std::move(do_sync));
    else
        do_sync();
}

void rivals_rebuild_guest_roster(uint32_t my_pol)
{
    if (!g_fix_roster_owner_filter || !o_CivUIAddVehicle || !a_GameCivGet || !my_pol)
        return;
    uint32_t epoch = game::stage_epoch(modes::kCiv);
    auto do_rebuild = [epoch, my_pol]() {
        if (!g_fix_roster_owner_filter || !o_CivUIAddVehicle || !a_GameCivGet)
            return;
        if (!is_guest() || !active() || !civ_rivals::active() || !civ_rivals::guest_swap_applied())
            return;
        if (game::mode_id() != modes::kCiv || game::stage_epoch(modes::kCiv) != epoch)
            return;
        void* gc = skg::cdecl_call<void*>(a_GameCivGet);
        if (!gc || !skg::readable(gc, 0xF0))
            return;
        void* civUI = F<void*>(gc, 0xEC);
        if (!civUI || !skg::readable(civUI, 0xF4))
            return;
        int added = 0;
        for (void* v : all_vehicles()) {
            if (!v || !exists(v) || !skg::readable(v, kVDead + 1) || F<uint8_t>(v, kVDead))
                continue;
            if (pol_of(v) == my_pol) {
                o_CivUIAddVehicle(civUI, v);
                added++;
            }
        }
        if (H && M)
            H->log(M, SK_INFO, "civ: rebuilt Civ Rivals guest vehicle roster for pol=0x%08X (%d vehicles, BUG-2044)",
                   (unsigned)my_pol, added);
    };
    if (!sk_post_outside_frame(H, std::move(do_rebuild)))
        do_rebuild();
}

// BUG-2044: Drive synced Host order status icons onto Guest vehicle roster tiles.
using CivUIUpdateOrderIcon_t = void(SK_THISCALL*)(void*, void*, void*);
static CivUIUpdateOrderIcon_t o_CivUIUpdateOrderIcon;

static void SK_THISCALL h_CivUIUpdateOrderIcon(void* civUI, void* tile, void* veh)
{
    if (g_fix_roster_order_badges && is_guest() && !local_play() && active() && civUI && tile && veh) {
        GvRef gx = gv_of(veh);
        if (gx) {
            bool found = false;
            uint8_t packed = guest_veh_roster_packed(gx.id, &found);
            if (found) {
                int order_type = civlogic::unpack_veh_roster_order(packed);
                int purpose = skg::readable(veh, kVPurpose + 4) ? F<int>(veh, kVPurpose) : 0;
                uint32_t icon_id = civlogic::veh_order_icon_id(order_type, purpose);
                if (skg::readable(tile, 4)) {
                    if (icon_id != 0 && skg::readable(civUI, 0xF0)) {
                        uint32_t group_id = F<uint32_t>(civUI, 0xEC);
                        vcall<void>(tile, 0x9C / 4, icon_id, group_id, 0u);
                    } else {
                        vcall<void>(tile, 0xA4 / 4, 0u);
                    }
                }
                return;
            }
        }
    }
    o_CivUIUpdateOrderIcon(civUI, tile, veh);
}


static Target encode_target(void* t)
{
    Target r;
    if (!t)
        return r;
    if (GvRef it = gv_of(t)) {
        r.kind = 1;
        r.id = it.id;
        return r;
    }
    int ci = host_index_of_city(t);
    if (ci >= 0) {
        r.kind = 2;
        r.id = (uint16_t)ci;
        return r;
    }
    r.kind = 3;
    r.noun = game::noun_id(t);
    game::object_position(t, r.pos);
    return r;
}

void write_target(net::Writer& w, const Target& t)
{
    wire::civ::Target{t.kind, t.id, t.noun, t.pos}.write(w);
}

Target read_target(net::Reader& r)
{
    wire::civ::Target wt;
    wt.read(r);
    return {wt.kind, wt.id, wt.noun, wt.pos};
}


static void say_host_away(const char* what); // BUG-0693
bool local_play();
static bool host_holding_cmds() { return local_play() || host_busy::waiting(); }
void send_cmd(net::Writer& w)
{
    if (host_holding_cmds())
        say_host_away("your command");
    C.sess->send_reliable_to(0, net::MSG_CIV_CMD, w);
    g_n.cmds_sent++;
}

SetOrder_t o_SetOrder;
LastOrder g_last_order;
static int SK_THISCALL h_SetOrder(void* v, void* target, int type, int flag)
{
    if (local_play() && !g_applying)
        g_n.away_orders++;
    else if (!g_applying && is_guest() && game::mode_id() == modes::kCiv) {
        if (GvRef it = gv_of(v)) {
            // a mirror of another player's or nation's vehicle: the guest's own civ AI orders the
            // other nations' vehicles every few frames (hundreds of rejected commands a minute)
            if (!civlogic::owns(it.g->owner, C.sess->my_id())) {
                g_n.orders_dropped++;
                return 0;
            }
            if (civ_rivals::active() && civ_rivals_logic::is_hostile_vehicle_order(type) &&
                civ_rivals::block_attack_order(C.sess->my_id(), target)) {
                civ_rivals::notify_attack_blocked(C.sess->my_id(), target);
                return 0;
            }
            Target et = encode_target(target);
            g_last_order = {type, et.kind, et.id, et.noun}; // BUG-0648: what the guest's game ordered
            net::Writer w;
            wire::civ::CmdOrder{it.id, type, flag, {et.kind, et.id, et.noun, et.pos}}.write(w);
            send_cmd(w);
            return 0;
        }
    } else if (!g_applying && is_host() && game::mode_id() == modes::kCiv) {
        if (HvRef it = hv_find(v)) {
            if (civ_rivals::active() && civ_rivals_logic::is_hostile_vehicle_order(type) &&
                civ_rivals::block_attack_order(it.h->owner, target)) {
                civ_rivals::notify_attack_blocked(it.h->owner, target);
                return 0;
            }
            if (!civ_rivals::active() && ff_try_order(it.id, v, it.h->owner, target, type))
                return 0;
        }
    }
    return o_SetOrder(v, target, type, flag);
}

// BUG-0899: find another player's live vehicle within `max_d` metres of `(x,y,z)` (for right-click move -> FF attack).
static void* ff_vehicle_near(uint8_t my_owner, float x, float y, float z, float max_d = 5.0f)
{
    net::Vec3 p{x, y, z};
    void* best = nullptr;
    float bd = max_d;
    for (void* cand : all_vehicles()) {
        if (!cand || F<uint8_t>(cand, kVDead) || F<float>(cand, kVHp) <= 0)
            continue;
        uint8_t co = owner_of_vehicle(cand);
        if (co >= net::kMaxPlayers || co == my_owner)
            continue;
        net::Vec3 cp{};
        if (!game::object_position(cand, cp))
            continue;
        float d = net::dist(cp, p);
        if (d < bd) {
            bd = d;
            best = cand;
        }
    }
    return best;
}

SetMoveOrder_t o_SetMoveOrder;
static int SK_THISCALL h_SetMoveOrder(void* v, float x, float y, float z, int flag)
{
    if (local_play() && !g_applying)
        g_n.away_orders++;
    else if (!g_applying && is_guest() && game::mode_id() == modes::kCiv) {
        if (GvRef it = gv_of(v)) {
            if (!civlogic::owns(it.g->owner, C.sess->my_id())) {
                g_n.orders_dropped++;
                return 0;
            }
            if (ff_on() && F<int>(v, kVPurpose) == 0) {
                if (void* partner_v = ff_vehicle_near(it.g->owner, x, y, z))
                    return h_SetOrder(v, partner_v, 1, flag);
            }
            net::Writer w;
            wire::civ::CmdMove{it.id, {x, y, z}, flag}.write(w);
            send_cmd(w);
            return 0;
        }
    } else if (!g_applying && is_host() && game::mode_id() == modes::kCiv) {
        if (HvRef it = hv_find(v)) {
            if (ff_on() && F<int>(v, kVPurpose) == 0) {
                if (void* partner_v = ff_vehicle_near(it.h->owner, x, y, z))
                    return h_SetOrder(v, partner_v, 1, flag);
            }
            ff_cancel_vehicle(it.id);
        }
    }
    return o_SetMoveOrder(v, x, y, z, flag);
}

// BUG-0693: a guest's command that reaches a host whose Civ is not running (an editor, a menu, a load) is held and run
// when the host is back in the same Civ world (net/held_cmds.h); the guest is told that it waits. Off: dropped (0.7.10).
static bool g_fix_cmd_hold = true;
COOP_FIX("civ.cmd_hold", "BUG-0693", g_fix_cmd_hold,
         "civ: a guest's purchase, planner building, gift or superweapon request made while the host is away runs when it is back");
// C3 (BUG-1142): the one held-command pump of busy_model.h (Civ's row: held, run after kSettle s back in the stage,
// the guest told at most every 5 s that its command waits)
static busy_model::HeldPump g_held;
static const busy_model::Row& held_row() { return *busy_model::row_of(stage_epoch::index_of(modes::kCiv)); }
PLAYER_STATE("civ.held_cmds", [](uint8_t id) { std::erase_if(g_held.q.q, civlogic::held_for_player(id)); },
             [](uint8_t id) -> size_t {
                 return std::count_if(g_held.q.q.begin(), g_held.q.q.end(), civlogic::held_for_player(id));
             });
static uint32_t g_cmd_world; // BUG-0693: the save this game last played the stage in (modes::current_world)

void queue_spec_pick(uint8_t from)
{
    if (active() && !game::leaving_stage() && !planner_open() && !civlogic::city_order_waiting(g_held.q))
        return post_spec_pick(from);
    if (!civlogic::hold_spec_pick(g_held.q, from, g_cmd_world, H->time_seconds()))
        civ_rivals::host_resolve_spec_pick(from, false);
}

void restore_spec_pick(uint8_t from)
{
    if (!civlogic::hold_spec_pick(g_held.q, from, g_cmd_world, H->time_seconds(), true))
        civ_rivals::host_resolve_spec_pick(from, false);
}

void clear_spec_picks()
{
    std::erase_if(g_held.q.q, [](const auto& c) { return c.bytes.empty(); });
}

static void hold_command(uint8_t from, const net::Reader& r)
{
    const auto& q = g_held.q.q;
    if (q.size() >= net::HeldCommands::kMax && q.front().bytes.empty())
        civ_rivals::host_resolve_spec_pick(q.front().from, false); // oldest entry will be evicted
    g_held.hold(held_row(), from, r.cur(), r.left(), g_cmd_world, H->time_seconds());
}

static void say_host_away(const char* what)
{
    double t = H ? H->time_seconds() : 0;
    if (!g_fix_cmd_hold || !C.feed || !g_held.say_due(held_row(), t))
        return;
    if (!local_play() && host_busy::waiting())
        C.feed(std::string(i18n::tr(what)) + i18n::tr(" waits: ") + C.sess->name_of(0) +
               i18n::tr(" (host) is in City Planner, it is done when the host closes it"));
    else {
        char b[256];
        snprintf(b, sizeof b, i18n::tr("%s waits: %s (host) is away, it is done when the host is back"),
                 i18n::tr(what), C.sess->name_of(0).c_str());
        C.feed(b);
    }
}

void request_buy(void* city, int loco)
{
    if (host_holding_cmds())
        say_host_away("your purchase");
    net::Writer w;
    wire::civ::CmdBuy{(uint8_t)host_index_of_city(city), (uint8_t)loco}.write(w);
    send_cmd(w);
}

static civlogic::LocalCityGifts g_local_gifts;
LIFECYCLE_STATE("civ.local_gifts", lifecycle::kSession | lifecycle::kWorld, nullptr,
                [] { g_local_gifts = {}; }, [] { return g_local_gifts.pending.size(); });

static bool guest_planner_allowed(void* city)
{
    return civ_rivals::active() ||
           civlogic::guest_planner_edit_allowed(owner_of_city(city), C.sess->my_id(), g_local_gifts.blocks(city));
}

// RolloverCivCity window (city menu): vehicle purchase and city planner buttons
using UIMessage_t = int(SK_THISCALL*)(void*, void*, const uint8_t*);
static UIMessage_t o_UIMessage;
static int SK_THISCALL h_UIMessage(void* self, void* win, const uint8_t* msg)
{
    if (active() && msg && F<uint32_t>((void*)msg, 8) == kMsgActivated) {
        uint32_t id = F<uint32_t>((void*)msg, 0xC);
        int loco = id == kBtnLand ? 0 : id == kBtnWater ? 1 : id == kBtnAir ? 2 : -1;
        if (void* c0 = F<void*>(self, 0xA8))
            g_ui_city = c0;
        if (loco >= 0 || id == kBtnPlanner) {
            void* city = F<void*>(self, 0xA8);
            if (id == kBtnPlanner && g_local_gifts.blocks(city))
                return 1;
            uint8_t owner = owner_of_city(city);
            if (owner != 0xFF && owner != kShared && owner != C.sess->my_id()) {
                static void* s_last_city = nullptr;
                static double s_last_at = -100.0;
                double now = H ? H->time_seconds() : 0.0;
                if (C.feed && (city != s_last_city || now - s_last_at > 3.0)) {
                    s_last_city = city;
                    s_last_at = now;
                    C.feed(i18n::tr("This city belongs to ") + C.sess->name_of(owner) +
                           i18n::tr(" (owner can transfer it in F9)"));
                }
                return 1;
            }
            // BUG-2032: Locally gate Air vehicle purchases in Civ Rivals before 4 cities.
            if (loco == 2 && civ_rivals::active() && !civ_rivals::my_air_unlocked()) {
                if (C.feed)
                    C.feed(i18n::tr("Air vehicles unlock at 4 cities"));
                return 1;
            }
            if (loco >= 0 && is_guest() && host_index_of_city(city) >= 0) {
                request_buy(city, loco); // the host builds it and pays (held via g_held while host is away, BUG-0693)
                return 1;
            }
        }
    }
    return o_UIMessage(self, win, msg);
}

uint32_t type_for_noun(uint32_t noun)
{
    switch (noun) {
    case 0x18EB106: return 0xFF10521; // house
    case 0x18EA2CC: return 0xECADE42; // factory
    case 0x1A56ABA: return 0x1A55E4D; // entertainment
    }
    return 0;
}

// BUG-0469: the design id cCity::SetBuildingModel (0xBDB940, switch at 0xBDB944) asks the city's
// civilization for, per building type: house 0xFF10521 -> 0x4E3F7777, entertainment 0x1A55E4D ->
// 0x72C49181, factory 0xECADE42 -> 0x47C10953 (every other type: 0x4E3F7777); 0: not a design we know
uint32_t building_design_id(uint32_t type)
{
    switch (type) {
    case 0xFF10521: return 0x4E3F7777; // house
    case 0xECADE42: return 0x47C10953; // factory
    case 0x1A55E4D: return 0x72C49181; // entertainment
    }
    return 0;
}

// BUG-0469: a building's model is the design of its city's civilization, and SetBuildingModel reads
// that key itself (a substituted key cannot be passed to it): on a guest, a design whose model names
// parts or paints this game does not have is not built here (the host's building stays missing on that
// guest: logged once per design, see docs/re/civ.md#civ-content-all-kinds). The host builds from its
// own designs, which are its own game's content (the game has them, it bakes them itself).
static std::unordered_set<uint32_t> g_build_skipped_logged;
bool building_model_ok(void* city, uint32_t type, uint32_t noun, uint32_t out_key[3], uint32_t out_orig[3])
{
    if (out_key)
        out_key[0] = out_key[1] = out_key[2] = 0;
    if (out_orig)
        out_orig[0] = out_orig[1] = out_orig[2] = 0;
    if (!is_guest())
        return true;
    void* civ = city ? F<void*>(city, kCityCiv) : nullptr;
    uint32_t did = building_design_id(type);
    if (!civ || !did)
        return true;
    uint32_t* k = thiscall<uint32_t*>(a_DesignKey, civ, (int)did);
    if (!k || !k[0])
        return true; // the game generates the design itself (FUN_00bf98c0)
    // BUG-1622: resolve a host's own building design (registered locally as 0x7D...... via BUG-0670) before
    // checking ensure_model, so the guest builds the host's remapped building instead of skipping it as missing.
    bool wait = false;
    creations::Key hk = creations::host_design({k[0], k[1], k[2]}, creations::kMkBuilding, &wait);
    if (wait)
        return true; // design is still on its way from the host: do not poison ensure_model; host_buildings_tick will rekey it
    creations::Model m = creations::ensure_model(hk, creations::kMkBuilding, false);
    if (m.key.instance) {
        if (hk.instance != k[0] && out_key && out_orig) {
            out_key[0] = m.key.instance, out_key[1] = m.key.type, out_key[2] = m.key.group;
            out_orig[0] = k[0], out_orig[1] = k[1], out_orig[2] = k[2];
        }
        return true;
    }
    g_n.build_skipped++;
    if (g_build_skipped_logged.insert(k[0]).second)
        H->log(M, SK_INFO, "civ: the model of the building design %08X (noun %08X) cannot be built here: the building "
               "is left out on this guest (BUG-0469)", k[0], noun);
    return false;
}

static void broadcast_building(void* city, uint32_t noun, const net::Vec3& pos)
{
    int ci = host_index_of_city(city);
    if (ci < 0) { // a city founded this frame (its first buildings come at once): the list is 0.1 s old
        g_host_cities = all_cities();
        ci = host_index_of_city(city);
    }
    if (ci < 0 || !type_for_noun(noun))
        return;
    net::Writer w;
    wire::civ::Build{(uint8_t)ci, noun, pos}.write(w);
    C.sess->broadcast_reliable(net::MSG_CIV_BUILD, w, g_build_from);
    g_n.builds_sent++;
}

// BUG-0189: `coop.fix civ.planner_send off` keeps a guest's planner placement in the guest's own game (the twin
// of civ_planner_build: the host never gets the building)
static bool g_fix_planner_send = true;
COOP_FIX("civ.planner_send", "BUG-0189", g_fix_planner_send,
         "civ: a building a guest places in its city planner is built in the host's game too");

// BUG-0751: in Space a colony's city planner is the same cCommunityEditor, but the civ module is off there (active()
// is Civ only, Space cities have no host index), so a building a guest bought in its colony's planner stayed in the
// guest's game. The guest now sends it with its planet (CMD_SPACE_BUILD); the host builds it in its city next to that
// spot when its own ship is on the same planet (the cities of a planet exist only while it is the active planet).
// BUG-0751: send a building a guest buys in a Space colony's city planner to the host.
static void send_space_build(void* city, void* b);
// BUG-0766: a guest's colony building for a planet the host's ship is not on was dropped by the host ("not built:
// this game is at ..."): the guest had it and had paid, the host's world (and every later share) never did. The
// host now keeps it and builds it when its ship is on that planet (its cities exist only while it is the active
// planet), 5 s after it came there (BUG-0766).
// BUG-0884: in Space the host's own colony planner building, and the one it builds for a guest, went to nobody
// (h_AddBuilding's relay is Civ only): the other guests' colony cities never had it. The host now sends it to every
// guest but the one it came from (CMD_SPACE_BUILD, host -> guest); a guest builds it in its city there (not paid)
// when its ship is on that planet, or keeps it until it is. Off: the host's (and the buyer's) game only (0.7.11).
static bool g_fix_space_planner_relay = true;
COOP_FIX("civ.space_planner_relay", "BUG-0884", g_fix_space_planner_relay,
         "civ: a Space colony building the host gets is built in the other guests' games too");
// BUG-0902: the guest's BUG-0751 send went at the planner's AddBuilding; a drop that does not end on a free plot adds
// the building and takes it away again, so the host built (unpaid) a house the guest's planner never kept. The guest
// now sends it as the host relays its own (BUG-0884): once the planner closed with the building still in the city.
// Off: sent at AddBuilding (0.7.11).
static bool g_fix_space_planner_closed = true;
COOP_FIX("civ.space_planner_closed", "BUG-0902", g_fix_space_planner_closed,
         "civ: a guest's Space colony planner building goes to the host only when the planner closed with it");
// BUG-0901: a colony city is made again from its cCityData (city +0x2F0; buildings +0x7C, 0x38 bytes each) when its
// planet becomes active (0xFF6900); the game writes the live city into it through City_WriteCityData (0xBD9FA0: the
// planner's exit 0xD100B0, a building's damage, turrets), cCity::AddBuilding does not. A colony building the mod built
// (build_in_city: BUG-0751 / 0766 / 0884) was gone after that game's ship left the planet and landed again (lab
// 20261110-201410). Now the city is written after it. Off: not written (0.7.11).
static bool g_fix_space_city_data = true;
COOP_FIX("civ.space_city_data", "BUG-0901", g_fix_space_city_data,
         "civ: a Space colony building the mod builds is written into the city's data (kept when the planet is left)");
// BUG-1627: bidirectional atomic Space colony planner diff (building adds with model keys, moves, sells, and
// turret adds/removes) on MSG_CIV_CMD kCmdSpacePlannerSync = 12, with 5 s land guard and off-planet persistence.
static bool g_fix_space_planner_sync = true;
COOP_FIX("civ.space_planner_sync", "BUG-1627", g_fix_space_planner_sync,
         "space: sync colony city planner building additions/sales/moves, turrets, and Sporepedia models atomically");
static uintptr_t a_WriteCityData;
void host_buildings_tick(double now);
void host_buildings_strip_city(void* city, std::vector<std::pair<void*, uint32_t>>& saved);
void host_buildings_unstrip_city(const std::vector<std::pair<void*, uint32_t>>& saved);
void own_designs_strip_city(void* city, std::vector<std::pair<void*, std::array<uint32_t, 3>>>& saved);
void own_designs_unstrip_city(const std::vector<std::pair<void*, std::array<uint32_t, 3>>>& saved);
using WriteCityData_t = void(SK_THISCALL*)(void*);
static WriteCityData_t o_WriteCityData;
static void SK_THISCALL h_WriteCityData(void* city)
{
    std::vector<std::pair<void*, uint32_t>> hb_saved;
    std::vector<std::pair<void*, std::array<uint32_t, 3>>> od_saved;
    host_buildings_strip_city(city, hb_saved);
    own_designs_strip_city(city, od_saved);
    o_WriteCityData(city);
    own_designs_unstrip_city(od_saved);
    host_buildings_unstrip_city(hb_saved);
}
void space_write_city(void* city)
{
    if (!g_fix_space_city_data || !a_WriteCityData || !city || !F<void*>(city, 0x2F0))
        return;
    if (o_WriteCityData) {
        h_WriteCityData(city);
    } else {
        std::vector<std::pair<void*, uint32_t>> hb_saved;
        std::vector<std::pair<void*, std::array<uint32_t, 3>>> od_saved;
        host_buildings_strip_city(city, hb_saved);
        own_designs_strip_city(city, od_saved);
        thiscall<void>(a_WriteCityData, city); // fastcall(ecx = city), plain ret: as thiscall with no stack arguments
        own_designs_unstrip_city(od_saved);
        host_buildings_unstrip_city(hb_saved);
    }
    g_n.space_city_written++;
}
static void space_note_host_build(void* city, void* b, int except, bool planner = false);
static void space_tick(double now);

// BUG-1417 (audit CIV-7, the Civ half of BUG-0902): the guest's CMD_BUILD (BUG-0189) went at the planner's
// AddBuilding; a drop that does not end on a free plot adds the building and takes it away again, so the host built
// (unpaid) a building the guest's planner never kept, or refunded its claimed price when it could not. The guest now
// sends it once the planner closed with the building still in the city (or after 10 min), with its placed position;
// one taken away again is not sent. Off: sent at AddBuilding (0.7.16).
static bool g_fix_planner_closed = true;
COOP_FIX("civ.planner_closed", "BUG-1417", g_fix_planner_closed,
         "civ: a guest's city planner building goes to the host only when the planner closed with it");
// BUG-1581: atomic guest city planner sync (buildings added/sold/moved + turrets added/sold) and turret hold.
static bool g_fix_planner_sync = true;
COOP_FIX("civ.planner_sync", "BUG-1581", g_fix_planner_sync,
         "civ: sync guest city planner building additions/sales/moves and turret purchases atomically to host");
struct PlannerOut {
    void* city;
    void* b;
    uint32_t noun;
    float price; // GetCost when the planner added it (BUG-0807)
    double t;
    bool refunded; // BUG-1532: the planner sold it back and its refund went through
};
struct PlannerSnap {
    void* city = nullptr;
    double opened_at = 0.0;
    float start_wealth = 0.0f;
    struct B {
        void* ptr = nullptr;
        uint32_t noun = 0;
        net::Vec3 pos{};
        float price = 0.0f;
        civ_rivals_logic::Quat4 rot{};
        bool has_rot = false;
    };
    struct T {
        void* ptr = nullptr;
        net::Vec3 pos{};
    };
    struct O {
        void* ptr = nullptr;
        uint32_t prop_id = 0;
        net::Vec3 pos{};
    };
    std::vector<B> buildings;
    std::vector<T> turrets;
    std::vector<O> ornaments;
    uint32_t wall_style = 0;
    std::string start_city_name;
    std::string start_civ_name;
    uint32_t start_anthem_hash = 0;
};
static PlannerSnap g_planner_snap;
static std::unordered_map<uint32_t, uint32_t> g_wall_style_by_city; // BUG-1664 / BUG-1699: city serial -> last chosen wall style
static std::unordered_map<uint32_t, std::pair<uint32_t, double>> g_orn_sent;
static bool g_in_planner_vehicle_drop = false;
CALL_GUARD("civ.planner_veh_drop", g_in_planner_vehicle_drop);

void note_planner_wall_style(uint32_t style_id)
{
    if (!style_id)
        return;
    void* city = planner_city();
    if (!city)
        return;
    uint32_t cid = game::object_serial(city);
    if (cid) {
        cap_city_meta_map(g_wall_style_by_city, cid);
        g_wall_style_by_city[cid] = style_id;
        g_orn_sent.erase(cid);
    }
    if (g_planner_snap.city == city)
        g_planner_snap.wall_style = style_id;
}

static bool ornament_pos(void* orn, net::Vec3& out)
{
    if (!orn || !skg::readable(orn, 0x230))
        return false;
    void* sp = (uint8_t*)orn + 0x70; // cOrnament cSpatialObject at +0x70 (0x00BD97B0)
    if (!skg::readable(sp, 4))
        return false;
    const float* p = vcall<const float*>(sp, 0x2C / 4);
    if (!p || !skg::readable(p, 12) || !std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(p[2]))
        return false;
    out = {p[0], p[1], p[2]};
    return true;
}

static bool read_bld_rot(void* b, civ_rivals_logic::Quat4& out)
{
    if (!b || !skg::readable(b, kVRot + 16))
        return false;
    auto& q = F<float[4]>(b, kVRot);
    out = {q[0], q[1], q[2], q[3]};
    return civ_rivals_logic::finite_quat(out);
}

static void apply_bld_rot(void* b, const civ_rivals_logic::Quat4& rot)
{
    if (!b || !civ_rivals_logic::finite_quat(rot) || !skg::readable((uint8_t*)b + kVSpatial, 4))
        return;
    float q[4] = {rot.x, rot.y, rot.z, rot.w};
    vcall<void>((uint8_t*)b + kVSpatial, 0x3C / 4, (const float*)q);
}

static bool prop_list_exists(uint32_t instance, uint32_t group)
{
    static uintptr_t a_pm = H ? H->sym("App::IPropManager::Get") : 0;
    static uintptr_t a_get = H ? H->sym("App::cPropManager::GetPropertyList") : 0;
    if (!a_pm || !a_get || !instance || instance == 0xFFFFFFFFu)
        return false;
    void* pm = skg::cdecl_call<void*>(a_pm);
    void* pl = nullptr;
    if (!pm || !thiscall<bool>(a_get, pm, instance, group, &pl) || !pl)
        return false;
    if (skg::readable(pl, 4))
        vcall<int>(pl, 1); // Release AddRef'd PropertyList
    return true;
}

static bool valid_ornament_prop_id(uint32_t prop_id)
{
    if (!prop_id || prop_id == 0xFFFFFFFFu)
        return false;
    // BUG-1728: validate ornament prop_id against Spore's resource/prop databases before cOrnament_SetModel.
    return creations::key_known({prop_id, 0x00B1B104u, 0x9430ADD7u}) ||
           creations::key_known({prop_id, 0x2F4E681Bu, 0x9430ADD7u}) ||
           creations::key_known({prop_id, 0x00B1B104u, 0x02AE5BA7u}) ||
           creations::key_known({prop_id, 0x00B1B104u, 0x4D863C8Bu}) ||
           prop_list_exists(prop_id, 0x9430ADD7u) || prop_list_exists(prop_id, 0x02AE5BA7u) ||
           prop_list_exists(prop_id, 0x4D863C8Bu);
}

static bool valid_wall_style_id(uint32_t style_id)
{
    if (!style_id || style_id == 0xFFFFFFFFu)
        return false;
    // BUG-1728: reject arbitrary forged 32-bit wall style IDs before walls->vt[0x60/4].
    return prop_list_exists(style_id, 0x2B885DF4u) || prop_list_exists(style_id, 0x02AE5BA7u) ||
           prop_list_exists(style_id, 0x9430ADD7u) || prop_list_exists(style_id, 0x00000000u) ||
           creations::key_known({style_id, 0x00B1B104u, 0x2B885DF4u}) ||
           creations::key_known({style_id, 0x00B1B104u, 0x02AE5BA7u}) ||
           creations::key_known({style_id, 0x00B1B104u, 0x9430ADD7u}) ||
           creations::key_known({style_id, 0x00B1B104u, 0x00000000u});
}

static void apply_wall_style_on_city(void* city, uint32_t style_id)
{
    if (!city || !valid_wall_style_id(style_id) || !skg::readable(city, 4))
        return;
    void* walls = vcall<void*>(city, 0x6C / 4);
    if (!walls || !skg::readable(walls, 4))
        return;
    vcall<void>(walls, 0x60 / 4, style_id);
    if (a_CityRebuildWalls)
        thiscall<void>(a_CityRebuildWalls, city);
    if (uint32_t cid = game::object_serial(city)) {
        cap_city_meta_map(g_wall_style_by_city, cid);
        g_wall_style_by_city[cid] = style_id;
    }
}

static void* add_ornament_in_city(void* city, uint32_t prop_id, const net::Vec3& pos)
{
    if (!city || !valid_ornament_prop_id(prop_id) || !a_CreateInstance || !a_OrnamentSetModel || !a_CityAddOrnament ||
        !a_CityPlaceInLayout)
        return nullptr;
    void* orn = thiscall<void*>(a_CreateInstance, nm(), 0x018C88E4u); // cOrnament
    if (!orn || !skg::readable(orn, 0x230))
        return nullptr;
    uint32_t pol = pol_of(city);
    thiscall<void>(a_OrnamentSetModel, orn, 0x02AE5BA7u, pol, prop_id);
    F<uint8_t>(orn, 0xDE) = 1;
    float p[3] = {pos.x, pos.y, pos.z};
    vcall<void>((uint8_t*)orn + 0x70, 0x38 / 4, (const float*)p);
    thiscall<void>(a_CityAddOrnament, city, orn);
    thiscall<uint32_t>(a_CityPlaceInLayout, city, orn);
    return orn;
}

static bool remove_ornament_near(void* city, const net::Vec3& want)
{
    if (!city || !skg::readable((uint8_t*)city + 0x308, 12))
        return false;
    void** b = F<void**>(city, 0x308);
    void** e = F<void**>(city, 0x30C);
    if (!b || e <= b || (size_t)(e - b) > 128)
        return false;
    size_t best_i = (size_t)-1;
    float bd = 12.0f;
    for (size_t i = 0; i < (size_t)(e - b); i++) {
        net::Vec3 op{};
        if (b[i] && ornament_pos(b[i], op)) {
            float d = net::dist(op, want);
            if (d < bd) {
                bd = d;
                best_i = i;
            }
        }
    }
    if (best_i == (size_t)-1)
        return false;
    void* orn = b[best_i];
    // BUG-1698: Pass city+0x450 (ornaments layout, NOT city+0x3EC buildings layout!) to Layout_ClearObject,
    // and release the vector's intrusive_ptr ref BEFORE DestroyInstance (never touch `orn` after DestroyInstance).
    if (a_LayoutClearObject && skg::readable((uint8_t*)city + 0x450, 4))
        thiscall<void>(a_LayoutClearObject, (uint8_t*)city + 0x450, orn);
    size_t count = (size_t)(e - b);
    for (size_t i = best_i + 1; i < count; i++)
        b[i - 1] = b[i];
    F<void**>(city, 0x30C) = e - 1;
    bool in_nm = game::listed(orn);
    if (skg::readable(orn, 4))
        vcall<void>(orn, 4 / 4); // Release vector ref while mNouns still holds its ref (if listed)
    if (in_nm && a_DestroyInstance)
        thiscall<void>(a_DestroyInstance, nm(), orn);
    return true;
}
static std::vector<PlannerOut> g_planner_out;
static std::unordered_map<void*, double> g_planner_sent_at; // city -> when its planner changes went to the host
static std::unordered_map<void*, double> g_turret_sent_at;  // city -> when its turret changes went to the host
uint32_t g_planner_adds, g_planner_queued, g_planner_sent, g_planner_dropped, g_planner_refunds;
static uintptr_t a_PlannerMoneyAddRet; // SporeCoop::CommunityEditor_Money_AddRet (optional)
// BUG-1532: the planner sells a dropped object back off the offered plots (CommunityEditor_Sell + a refund through
// CommunityEditor_Money -> AddMoney); a guest's Civ income block dropped that refund, so a palette building taken away
// again cost its price (0.7.16 hid it: the host built the house sent at AddBuilding). With civ.planner_closed the refund
// of a building this planner added and has not sent goes through (the shared money brings it to the host); the sale of
// a building the host has stays blocked. True for that AddMoney (and marks the building refunded).
static bool planner_refund_ours()
{
    void* hand = F<void*>(g_editor, kEdHand);
    for (PlannerOut& o : g_planner_out)
        if (hand && (uint8_t*)o.b + kVSpatial == hand && !o.refunded) {
            o.refunded = true;
            return true;
        }
    return false;
}
static void send_build_cmd(void* city, uint32_t noun, const net::Vec3& pos, float price)
{
    int ci = host_index_of_city(city);
    if (ci < 0)
        return;
    net::Writer w;
    wire::civ::CmdBuild{(uint8_t)ci, noun, pos, true, price}.write(w); // BUG-0807: its price (GetCost), paid in this planner
    send_cmd(w);
}
// a city whose planner building was sent a moment ago: the guest's reconciliation waits for the host's echo (the host's
// snapshot of before the send does not have it yet)
bool planner_send_holds(void* city)
{
    auto it = g_planner_sent_at.find(city);
    return it != g_planner_sent_at.end() && H->time_seconds() - it->second < 6.0;
}
bool planner_snap_pending()
{
    return g_planner_snap.city != nullptr;
}
static bool turret_send_holds(void* city)
{
    auto it = g_turret_sent_at.find(city);
    return (it != g_turret_sent_at.end() && H->time_seconds() - it->second < 6.0) || planner_send_holds(city);
}
static void planner_capture_snap(void* city, double now)
{
    g_planner_snap = PlannerSnap{};
    if (!city || host_index_of_city(city) < 0)
        return;
    g_planner_snap.city = city;
    g_planner_snap.opened_at = now;
    void* pc = player_civ();
    g_planner_snap.start_wealth = (pc && skg::readable(pc, 0x98 + 4)) ? F<float>(pc, 0x98) : 0.0f;
    for (void* bl : vec_of((uint8_t*)city + kCityBuildings)) {
        uint32_t noun = bl ? game::noun_id(bl) : 0;
        net::Vec3 p{};
        if (bl && type_for_noun(noun) && game::object_position(bl, p)) {
            float pr = vcall<float>(bl, 0x5C / 4);
            if (!std::isfinite(pr) || pr < 0.0f)
                pr = 0.0f;
            civ_rivals_logic::Quat4 rot{};
            bool has_rot = read_bld_rot(bl, rot);
            g_planner_snap.buildings.push_back({bl, noun, p, pr, rot, has_rot});
        }
    }
    for (auto& [t, p] : turrets_of(city))
        g_planner_snap.turrets.push_back({t, p});
    for (void* orn : vec_of((uint8_t*)city + 0x308)) {
        net::Vec3 op{};
        if (orn && ornament_pos(orn, op))
            g_planner_snap.ornaments.push_back({orn, F<uint32_t>(orn, 0x22C), op});
    }
    g_planner_snap.wall_style = 0;
    g_planner_snap.start_city_name = read_entity_name(city);
    void* cciv = skg::readable(city, kCityCiv + 4) ? F<void*>(city, kCityCiv) : nullptr;
    g_planner_snap.start_civ_name = cciv ? read_entity_name(cciv) : std::string{};
    AnthemBlob ab;
    g_planner_snap.start_anthem_hash = (cciv && read_civ_anthem(cciv, ab)) ? anthem_hash(ab) : 0u;
}
static void planner_out_tick(double now)
{
    void* open = planner_city();
    auto cities = (open || g_planner_snap.city || !g_planner_out.empty()) ? all_cities() : std::vector<void*>{};

    // BUG-1581: capture initial city state when the guest opens the city planner on one of its cities
    if (g_fix_planner_sync && open && g_planner_snap.city != open &&
        std::find(cities.begin(), cities.end(), open) != cities.end()) {
        planner_capture_snap(open, now);
    }

    // BUG-1581: when the planner closes, diff buildings & turrets against open-time snapshot
    if (g_fix_planner_sync && g_planner_snap.city && open != g_planner_snap.city) {
        PlannerSnap snap = std::move(g_planner_snap);
        g_planner_snap = PlannerSnap{};
        bool city_ok = std::find(cities.begin(), cities.end(), snap.city) != cities.end();
        int ci = city_ok ? host_index_of_city(snap.city) : -1;
        if (city_ok && ci >= 0 && guest_planner_allowed(snap.city)) {
            auto cur_blds = vec_of((uint8_t*)snap.city + kCityBuildings);
            auto cur_turrets = turrets_of(snap.city);
            civ_rivals_logic::PlannerSyncMsg msg;
            msg.ci = (uint8_t)ci;

            // 1. Check initial buildings: removed, moved > 2 m, or rotated (BUG-1726)
            for (const auto& ob : snap.buildings) {
                bool still_in = std::find(cur_blds.begin(), cur_blds.end(), ob.ptr) != cur_blds.end();
                if (!still_in || game::noun_id(ob.ptr) != ob.noun) {
                    msg.removed.push_back({ob.noun, {ob.pos.x, ob.pos.y, ob.pos.z}, ob.price});
                } else {
                    net::Vec3 np{};
                    civ_rivals_logic::Quat4 nr{};
                    bool has_nr = read_bld_rot(ob.ptr, nr);
                    bool moved_pos = game::object_position(ob.ptr, np) && net::dist(np, ob.pos) > 2.0f;
                    bool rotated = ob.has_rot && has_nr && civ_rivals_logic::quat_changed(ob.rot, nr);
                    if (moved_pos || rotated) {
                        if (!moved_pos)
                            np = ob.pos;
                        msg.moved.push_back(
                            {ob.noun, {ob.pos.x, ob.pos.y, ob.pos.z}, {np.x, np.y, np.z}, nr, has_nr});
                    }
                }
            }

            // 2. Collect newly kept buildings from g_planner_out for this city (and any new building not in snap)
            std::unordered_set<void*> snap_ptrs;
            for (const auto& ob : snap.buildings)
                snap_ptrs.insert(ob.ptr);
            std::unordered_set<void*> added_ptrs;
            for (size_t i = 0; i < g_planner_out.size();) {
                if (g_planner_out[i].city != snap.city) {
                    i++;
                    continue;
                }
                PlannerOut o = g_planner_out[i];
                bool in = std::find(cur_blds.begin(), cur_blds.end(), o.b) != cur_blds.end();
                bool kept = civlogic::planner_kept(city_ok, in, in && game::noun_id(o.b) == o.noun);
                if (kept) {
                    net::Vec3 pos{};
                    game::object_position(o.b, pos);
                    civ_rivals_logic::Quat4 rot{};
                    bool has_rot = read_bld_rot(o.b, rot);
                    msg.added.push_back({o.noun, {pos.x, pos.y, pos.z}, o.price, rot, has_rot});
                    added_ptrs.insert(o.b);
                    g_planner_sent++;
                } else {
                    g_planner_dropped++;
                }
                g_planner_out.erase(g_planner_out.begin() + i);
            }
            for (void* b : cur_blds) {
                uint32_t noun = b ? game::noun_id(b) : 0;
                if (!b || !type_for_noun(noun) || snap_ptrs.count(b) || added_ptrs.count(b))
                    continue;
                net::Vec3 pos{};
                if (game::object_position(b, pos)) {
                    float pr = vcall<float>(b, 0x5C / 4);
                    civ_rivals_logic::Quat4 rot{};
                    bool has_rot = read_bld_rot(b, rot);
                    msg.added.push_back(
                        {noun, {pos.x, pos.y, pos.z}, (std::isfinite(pr) && pr >= 0.f) ? pr : 0.f, rot, has_rot});
                    g_planner_sent++;
                }
            }

            // 3. Diff turrets (added, moved, or removed in planner; BUG-1782 / CIV-16 + Pass 3 TC-03: encode moved
            // turrets in the dedicated free moved_turrets tail so sell_ratio never taxes moves or corrupts Together wallet)
            std::unordered_set<void*> snap_turret_ptrs;
            for (const auto& ot : snap.turrets) {
                snap_turret_ptrs.insert(ot.ptr);
                bool still_in = false;
                for (const auto& [tp, pos] : cur_turrets) {
                    if (tp == ot.ptr) {
                        still_in = true;
                        if (net::dist(pos, ot.pos) > 1.0f) {
                            msg.moved_turrets.push_back({{ot.pos.x, ot.pos.y, ot.pos.z}, {pos.x, pos.y, pos.z}});
                        }
                        break;
                    }
                }
                if (!still_in)
                    msg.removed_turrets.push_back({ot.pos.x, ot.pos.y, ot.pos.z});
            }
            for (const auto& [tp, pos] : cur_turrets) {
                if (tp && !snap_turret_ptrs.count(tp))
                    msg.added_turrets.push_back({pos.x, pos.y, pos.z});
            }
            int tdelta = (int)cur_turrets.size() - (int)snap.turrets.size();
            msg.turret_delta = (int8_t)std::max(-32, std::min(32, tdelta));

            // 4. Diff ornaments & wall style (BUG-1664 / BUG-1726: detect moved ornaments > 0.5 m)
            auto cur_orns = vec_of((uint8_t*)snap.city + 0x308);
            std::unordered_set<void*> snap_orn_ptrs;
            for (const auto& oo : snap.ornaments) {
                snap_orn_ptrs.insert(oo.ptr);
                bool still_in = std::find(cur_orns.begin(), cur_orns.end(), oo.ptr) != cur_orns.end();
                if (!still_in) {
                    msg.removed_ornaments.push_back({oo.pos.x, oo.pos.y, oo.pos.z});
                } else {
                    net::Vec3 cur_op{};
                    if (ornament_pos(oo.ptr, cur_op) &&
                        civ_rivals_logic::ornament_moved({oo.pos.x, oo.pos.y, oo.pos.z},
                                                         {cur_op.x, cur_op.y, cur_op.z})) {
                        msg.removed_ornaments.push_back({oo.pos.x, oo.pos.y, oo.pos.z});
                        uint32_t cur_prop = F<uint32_t>(oo.ptr, 0x22C);
                        if (cur_prop)
                            msg.added_ornaments.push_back({cur_prop, {cur_op.x, cur_op.y, cur_op.z}});
                    }
                }
            }
            for (void* orn : cur_orns) {
                if (!orn || snap_orn_ptrs.count(orn))
                    continue;
                net::Vec3 op{};
                if (ornament_pos(orn, op)) {
                    uint32_t prop_id = F<uint32_t>(orn, 0x22C);
                    if (prop_id)
                        msg.added_ornaments.push_back({prop_id, {op.x, op.y, op.z}});
                }
            }
            msg.wall_style = snap.wall_style;

            void* pc = player_civ();
            float cur_w = (pc && skg::readable(pc, 0x98 + 4)) ? F<float>(pc, 0x98) : snap.start_wealth;
            msg.net_spend = snap.start_wealth - cur_w;

            bool has_changes = !msg.removed.empty() || !msg.moved.empty() || !msg.added.empty() ||
                               msg.turret_delta != 0 || !msg.removed_turrets.empty() || !msg.moved_turrets.empty() ||
                               msg.wall_style != 0 || !msg.removed_ornaments.empty() || !msg.added_ornaments.empty();
            if (has_changes) {
                bool use_atomic = civ_rivals::active() || !msg.removed.empty() || !msg.moved.empty() ||
                                  msg.turret_delta != 0 || !msg.removed_turrets.empty() || !msg.moved_turrets.empty() ||
                                  msg.wall_style != 0 || !msg.removed_ornaments.empty() ||
                                  !msg.added_ornaments.empty() ||
                                  std::any_of(msg.added.begin(), msg.added.end(),
                                              [](const auto& ab) { return ab.has_rot; });
                if (use_atomic) {
                    net::Writer w;
                    civ_rivals_logic::write_planner_sync(w, msg);
                    send_cmd(w);
                    g_planner_sent_at[snap.city] = now;
                    if (msg.turret_delta != 0 || !msg.removed_turrets.empty() || !msg.moved_turrets.empty())
                        g_turret_sent_at[snap.city] = now;
                    H->log(M, SK_INFO,
                           "civ: planner sync city %d: -%u ~%u +%u buildings, turrets %+d (-%u), spend=%.0f (BUG-1581)",
                           ci, (unsigned)msg.removed.size(), (unsigned)msg.moved.size(), (unsigned)msg.added.size(),
                           (int)msg.turret_delta, (unsigned)msg.removed_turrets.size(), msg.net_spend);
                } else {
                    for (const auto& ab : msg.added) {
                        send_build_cmd(snap.city, ab.noun, {ab.pos.x, ab.pos.y, ab.pos.z}, ab.price);
                        g_planner_sent_at[snap.city] = now;
                    }
                }
            }
            // BUG-1672 (#1, #2): send City rename, Civ rename, and Anthem edits made in City Planner
            if (g_fix_name_anthem_sync) {
                std::string cur_city_name = read_entity_name(snap.city);
                void* cciv = skg::readable(snap.city, kCityCiv + 4) ? F<void*>(snap.city, kCityCiv) : nullptr;
                std::string cur_civ_name = cciv ? read_entity_name(cciv) : std::string{};
                AnthemBlob cur_ant;
                bool has_ant = cciv && read_civ_anthem(cciv, cur_ant);
                uint32_t cur_ah = has_ant ? anthem_hash(cur_ant) : 0u;
                bool city_ch = !cur_city_name.empty() && cur_city_name != snap.start_city_name;
                bool civ_ch = !cur_civ_name.empty() && cur_civ_name != snap.start_civ_name;
                bool ant_ch = has_ant && snap.start_anthem_hash != 0 && cur_ah != snap.start_anthem_hash;
                if (city_ch || civ_ch || ant_ch) {
                    wire::civ::CmdNameAnthemCiv msg;
                    msg.city_idx = (uint8_t)ci;
                    msg.mask = (uint8_t)((city_ch ? 1u : 0u) | (civ_ch ? 2u : 0u) | (ant_ch ? 4u : 0u));
                    if (city_ch) msg.city_name = cur_city_name;
                    if (civ_ch) msg.civ_name = cur_civ_name;
                    if (ant_ch) msg.anthem = cur_ant;
                    net::Writer nw;
                    msg.write(nw);
                    send_cmd(nw);
                    g_planner_sent_at[snap.city] = now;
                }
            }
        }
    }

    if (g_planner_out.empty())
        return;
    for (size_t i = 0; i < g_planner_out.size();) {
        PlannerOut& o = g_planner_out[i];
        bool city_ok = std::find(cities.begin(), cities.end(), o.city) != cities.end();
        bool still_open = city_ok && open == o.city && now - o.t < 600.0;
        if (still_open) {
            i++;
            continue;
        }
        auto bl = (city_ok && o.city) ? vec_of((uint8_t*)o.city + kCityBuildings) : std::vector<void*>{};
        bool in = std::find(bl.begin(), bl.end(), o.b) != bl.end(); // (pointers only: a removed one may be freed)
        bool kept = civlogic::planner_kept(city_ok, in, in && game::noun_id(o.b) == o.noun);
        if (kept && guest_planner_allowed(o.city)) {
            net::Vec3 pos{};
            game::object_position(o.b, pos);
            send_build_cmd(o.city, o.noun, pos, o.price);
            g_planner_sent_at[o.city] = now;
            g_planner_sent++;
            H->log(M, SK_INFO, "civ: planner: the building %08X the planner kept goes to the host (BUG-1417)", o.noun);
        } else {
            g_planner_dropped++;
            H->log(M, SK_INFO, "civ: planner: a building %08X the planner added was taken away again: not sent (BUG-1417)%s",
                   o.noun, o.refunded ? "; sold back, its price came back (BUG-1532)" : "");
        }
        g_planner_out.erase(g_planner_out.begin() + i);
    }
}
void planner_out_clear()
{
    g_planner_snap = PlannerSnap{};
    g_planner_out.clear();
    g_planner_sent_at.clear();
    g_turret_sent_at.clear();
}
std::string planner_out_status()
{
    char b[180];
    snprintf(b, sizeof b, "planner_out: fix=%d adds=%u waiting=%u queued=%u sent=%u dropped=%u refunds=%u\n",
             (int)g_fix_planner_closed, g_planner_adds, (unsigned)g_planner_out.size(), g_planner_queued, g_planner_sent,
             g_planner_dropped, g_planner_refunds);
    return b;
}

using AddBuilding_t = int(SK_THISCALL*)(void*, void*, int);
static AddBuilding_t o_AddBuilding;
static int SK_THISCALL h_AddBuilding(void* city, void* b, int x)
{
    void* ret = __builtin_return_address(0);
    int r = o_AddBuilding(city, b, x);
    const bool space_rivals = spaceext::rivals() || spacerivals::active();
    if (!active() && !g_applying && b && is_guest() && game::mode_id() == modes::kSpace &&
        !space_rivals && !own_world::space_other() &&
        (uintptr_t)ret == a_PlannerAddBuildingRet && !g_fix_space_planner_sync) {
        if (g_fix_space_planner_closed)
            space_note_host_build(city, b, -1, true); // BUG-0902: sent by space_tick once the planner kept it
        else
            send_space_build(city, b); // BUG-0751
    }
    if (!active() && !g_applying && b && is_host() && game::mode_id() == modes::kSpace && !space_rivals &&
        (uintptr_t)ret == a_PlannerAddBuildingRet && g_fix_space_planner_relay && !g_fix_space_planner_sync)
        space_note_host_build(city, b, -1, true); // BUG-0884: the host's own planner building
    if (!active() || g_applying || !b)
        return r;
    net::Vec3 pos;
    game::object_position(b, pos);
    uint32_t noun = game::noun_id(b);
    if (is_host()) {
        broadcast_building(city, noun, pos); // every building the host gets appears on the guests
    } else if (is_guest() && (uintptr_t)ret == a_PlannerAddBuildingRet && g_fix_planner_send) {
        // the guest placed a building in its city planner: the host builds the same one
        float price = vcall<float>(b, 0x5C / 4); // BUG-0807: its price (GetCost), paid in this planner
        g_planner_adds++;                        // (tests: the planner's AddBuilding ran, fix on or off)
        if (g_fix_planner_closed) { // BUG-1417: once the planner closed with it
            if (host_index_of_city(city) >= 0 && g_planner_out.size() < 64) {
                auto it = std::find_if(g_planner_out.begin(), g_planner_out.end(), [&](const PlannerOut& o) { return o.b == b; });
                if (it != g_planner_out.end()) // the same block again (taken away, a new one there): the newest
                    *it = {city, b, noun, price, H->time_seconds(), false};
                else
                    g_planner_out.push_back({city, b, noun, price, H->time_seconds(), false});
                g_planner_queued++;
            }
        } else
            send_build_cmd(city, noun, pos, price);
    }
    return r;
}

// city growth by the civ AI (docs/re/civ.md 1): the guest runs the other nations' AI too, so
// without this its cities grew on their own and got the host's buildings on top (NPC cities had
// more buildings on the guest after a minute). Only the two AI growth callers are blocked;
// CreateBuildingByType (0xBE74A0, the fill-the-city loop 0xCFB827 waits for the count) is not.
// return addresses: SporeCoop::CivGrowth_Budget_Ret / CivGrowth_New_Ret
using CreateBuilding_t = void*(SK_THISCALL*)(void*, uint32_t, uint32_t);
static CreateBuilding_t o_CreateBuilding;
static void* SK_THISCALL h_CreateBuilding(void* city, uint32_t noun, uint32_t type)
{
    uintptr_t ret = (uintptr_t)__builtin_return_address(0);
    if (!g_applying && (ret == a_GrowthRetBudget || ret == a_GrowthRetNew)) {
        if (guest_holds() || (is_host() && (civ_rivals::is_guest_city(city) || civ_rivals::is_reserved_city(city)))) {
            g_n.growth_blocked++;
            return nullptr; // both callers ignore the result (the host's growth comes as MSG_CIV_BUILD; R2 blocks guest-nation AI)
        }
    }
    return o_CreateBuilding(city, noun, type);
}

// New cities of other nations appear over time at the planet's city sites (0xAE3A80 picks the next
// free site, the city materializes a few seconds later through a timed callback, docs/re/civ.md 9).
// The guest's own planet tick founded cities the host never had (and the host's came without their
// first buildings): guests only found the cities the host founds, in the same order.
// (ex, bool instant, void* who): the runtime-checked order (docs/re/civ.md, BUG-0134)
SpawnNextCity_t o_SpawnNextCity;
// BUG-0120: a founding broadcast while a guest was not in Civ (receiving or loading the world) was
// lost. The guest compares the host's city count of every snapshot with its own and founds the next
// site itself when it stays behind (`coop.civ fix cities 0`: only the event, the code before).
bool g_fix_cities = true;
COOP_FIX("civ.cities", "BUG-0120", g_fix_cities, "civ: a guest founds an NPC city it missed from the host's count");
double g_city_short_since = -1, g_last_city_spawn = -1e9;
// BUG-0624: an instant founding of the host (SpawnNextCity(ex, 1, 0): the campaign's shortcut, test tools) was not
// broadcast: guests found it only through the catch-up (2 s short, then a founding with the appearance timer, ~3 s
// at 25 fps), so the city and every vehicle of its nation were missing there 4-7 s and the sync-check reported
// "v: 1 missing on the guest" whenever the host ran at low fps (civ_city_layout, 3 of 3 on a loaded PC). Now the
// host broadcasts it too (noun 1 = instant) and a guest founds it instantly at once; the catch-up founds instantly
// as well (the city is late already). Off: not broadcast, the catch-up with the timer (0.7.8).
bool g_instant_found_fix = true;
COOP_FIX("civ.instant_found", "BUG-0624", g_instant_found_fix,
         "civ: a city the host founds instantly is founded instantly on the guests at once, not by the catch-up seconds later");
static bool SK_THISCALL h_SpawnNextCity(void* ex, int instant, void* who)
{
    if (!g_applying && guest_holds()) { // (BUG-1478: a guest in its own world founds its own)
        g_n.cities_blocked++;
        return false; // both callers ignore the result
    }
    if (game::mode_id() == modes::kCiv && modsdk_hooks::has_hooks(SC_HOOK_CIV_CITY_EVENT)) {
        ScEvCivCityEvent ev{};
        ev.struct_size = static_cast<uint32_t>(sizeof(ev));
        ev.action = 3u; // founded
        ev.city_index = static_cast<uint32_t>(g_host_cities.size());
        ev.old_owner_id = 0u;
        ev.new_owner_id = (who && skg::readable(who, 0x28)) ? pol_of(who) : 0u;
        ev.specialty = 0u;
        ev.is_host = is_host() ? 1u : 0u;
        if (modsdk_hooks::dispatch(SC_HOOK_CIV_CITY_EVENT, &ev) == SC_HOOK_BLOCK)
            return false;
    }
    bool r = o_SpawnNextCity(ex, instant, who);
    if (r && is_host() && game::mode_id() == modes::kCiv && !who && (!instant || g_instant_found_fix)) {
        net::Writer w;
        wire::civ::Build{kNextCitySite, instant ? kFoundInstant : 0u, {0.f, 0.f, 0.f}}.write(w);
        C.sess->broadcast_reliable(net::MSG_CIV_BUILD, w);
        g_n.cities_founded++;
    }
    return r;
}

bool host_spawn_next_city_instant()
{
    if (!is_host() || !a_ExpansionGet || !o_SpawnNextCity)
        return false;
    void* ex = skg::cdecl_call<void*>(a_ExpansionGet);
    if (!ex)
        return false;
    return h_SpawnNextCity(ex, 1, nullptr);
}

// BUG-0494: roads between cities (noun 0x2B8A4E7 "inter_city_road") are the ground objects of trade
// routes: cCity::AddTradeRoute (thiscall(city, other, type) ret 8) pushes {partner, route object, type}
// (stride 0xC) on the vector +0x55C of both cities and, for type 0, makes the road. The host's game makes
// routes in its own AI (an economic vehicle's "create route", diplomacy); the guest's mirrors run none of
// it, so the host's roads never appeared there. Now the host sends its route list (MSG_CIV_BUILD with the
// city index kRoadList) on every change and every 10 s, and a guest adds the routes it lacks with the
// game's own AddTradeRoute. Routes are only added: the game removes them itself in ChangeOwner (a capture,
// mirrored), and RemoveTradeRoute (one side) of a shared route object is not proven safe.
constexpr uintptr_t kCityRoutes = 0x55C; // vector<{cCity* partner, route object*, int type}>, stride 0xC
uintptr_t a_AddTradeRoute;
static double g_roads_sent_at = -100;
static std::vector<std::array<uint8_t, 3>> g_roads_last; // host: the list sent last

std::vector<Route> routes_of(void* city)
{
    std::vector<Route> r;
    auto* b = F<uint8_t*>(city, kCityRoutes);
    auto* e = F<uint8_t*>(city, kCityRoutes + 4);
    if (!b || e < b || (e - b) % 0xC || (e - b) > 0xC * 64)
        return r;
    for (uint8_t* p = b; p < e; p += 0xC)
        r.push_back({*(void**)p, *(void**)(p + 4), *(int*)(p + 8)});
    return r;
}

// host: (index a < index b, type) of every route between two cities of the snapshot's list
static std::vector<std::array<uint8_t, 3>> host_routes()
{
    std::vector<std::array<uint8_t, 3>> out;
    const size_t city_lim = std::max<size_t>(250u, static_cast<size_t>(modsdk_hooks::limit_effective(SC_LIMIT_CITIES)));
    size_t n = std::min<size_t>(g_host_cities.size(), city_lim);
    for (size_t i = 0; i < n; i++)
        for (const Route& r : routes_of(g_host_cities[i])) {
            auto it = std::find(g_host_cities.begin(), g_host_cities.begin() + n, r.partner);
            size_t j = (size_t)(it - g_host_cities.begin());
            if (j < n && i < j && r.type >= 0 && r.type < 256)
                out.push_back({(uint8_t)i, (uint8_t)j, (uint8_t)r.type});
        }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    if (out.size() > 200)
        out.resize(200);
    return out;
}

void host_send_roads(double now)
{
    if (!a_AddTradeRoute)
        return;
    auto r = host_routes();
    if (r == g_roads_last && now - g_roads_sent_at < 10.0)
        return;
    g_roads_last = r;
    g_roads_sent_at = now;
    net::Writer w;
    wire::civ::RoadList{r}.write(w);
    C.sess->broadcast_reliable(net::MSG_CIV_BUILD, w);
    g_n.roads_sent++;
}

bool city_listed(void* c)
{
    auto all = all_cities();
    return c && std::find(all.begin(), all.end(), c) != all.end();
}

bool has_route(void* a, void* b)
{
    for (const Route& r : routes_of(a))
        if (r.partner == b)
            return true;
    return false;
}

bool planner_holds(void* city);
void guest_roads(net::Reader& r)
{
    wire::civ::RoadList rl;
    if (!rl.read_body(r))
        return;
    const auto& list = rl.routes;
    g_n.roads_in++;
    if (!a_AddTradeRoute || game::mode_id() != modes::kCiv)
        return;
    // BUG-1287: a route between two of the host's cities that the host's list does not have any more goes here too
    // (the game removes routes in its AI and diplomacy, which run on the host only); a full list (200) may be cut short
    if (list.size() < 200) {
        const size_t city_lim = std::max<size_t>(250u, static_cast<size_t>(modsdk_hooks::limit_effective(SC_LIMIT_CITIES)));
    size_t n = std::min<size_t>(g_host_cities.size(), city_lim);
        for (size_t i = 0; i < n; i++) {
            void* a = g_host_cities[i];
            if (!a || !city_listed(a) || planner_holds(a))
                continue;
            for (const Route& rt : routes_of(a)) {
                auto it = std::find(g_host_cities.begin(), g_host_cities.begin() + n, rt.partner);
                size_t j = (size_t)(it - g_host_cities.begin());
                if (j >= n || j == i || planner_holds(rt.partner))
                    continue;
                uint8_t lo = (uint8_t)std::min(i, j), hi = (uint8_t)std::max(i, j);
                bool host_has = std::any_of(list.begin(), list.end(), [&](const std::array<uint8_t, 3>& x) {
                    return x[0] == lo && x[1] == hi;
                });
                if (!host_has && remove_route(a, rt.partner)) {
                    H->log(M, SK_INFO, "civ: the trade route %u-%u the host's game removed goes here too (BUG-1287)", lo, hi);
                    break; // (this city's route list changed: its next route at the next list)
                }
            }
        }
    }
    for (auto& x : list) {
        void* a = x[0] < g_host_cities.size() ? g_host_cities[x[0]] : nullptr;
        void* b = x[1] < g_host_cities.size() ? g_host_cities[x[1]] : nullptr;
        if (!a || !b || a == b || !city_listed(a) || !city_listed(b) || planner_holds(a) || planner_holds(b) || has_route(a, b))
            continue;
        {
            callguard::Hold applying(g_applying);
            thiscall<void>(a_AddTradeRoute, a, b, (int)x[2]);
        }
        if (has_route(a, b)) {
            g_n.roads_added++;
            H->log(M, SK_INFO, "civ: the host's trade route %u-%u (type %u) added here (BUG-0494)", x[0], x[1], x[2]);
        } else if (g_n.roads_failed++ < 5)
            H->log(M, SK_WARN, "civ: the host's trade route %u-%u (type %u) did not take here", x[0], x[1], x[2]);
    }
}

// Money is the host's: the guest's local economy (its own copy of the claimed spice derricks, city
// income) ran too and every local gain went to the host as a shared-money delta (+80..+100 every few
// seconds: the treasury grew about twice as fast with a guest). Guests ignore AddMoney for the player
// civilization; their spending still reaches the host (SpendMoney is another function).
// BUG-1236: the game's passive income of the player civilization on the host (the 6 s city and spice derrick tick, the
// two automatic trade deliveries: docs/re/civ.md#civ-income-addmoney) is told to shared.cpp so that it is no
// "<host> earned N money (shared)" notice on every guest every 6 s; the total still carries it. The same three callers
// are the income civ.own_money splits by cities (BUG-1468, civ_wallet.cpp): one classifier for both.
// `coop.fix civ.income_cause off`: the passive income counted as the host's earning (0.7.16.1).
bool g_income_cause_fix = true;
COOP_FIX("civ.income_cause", "BUG-1236", g_income_cause_fix,
         "civ: the cities' passive income on the host is not shown on the guests as the host's earning every 6 s");
static constexpr uintptr_t kCivWealth = 0x98;
static uintptr_t g_passive_income_ret[3]; // SporeCoop::CivIncome_AddMoney_Ret, CivTrade_CityAddMoney_Ret, CivTrade_TraderAddMoney_Ret
static uint32_t g_passive_noted;          // tests
static bool is_passive_income_ret(uintptr_t ret)
{
    for (uintptr_t a : g_passive_income_ret)
        if (a && a == ret)
            return true;
    return false;
}
// GD-39: guard host's own personal refunds (vehicle sell, world-UI building sell) from being split as team windfalls.
static bool g_in_host_personal_refund = false;
CALL_GUARD("civ.host_refund", g_in_host_personal_refund);
void sync_shared_spend_pool(double now);
static void note_shared_host_wealth();
AddMoney_t o_AddMoney;
static void SK_THISCALL h_AddMoney(void* civ, float amount, int difficulty)
{
    uintptr_t ret = (uintptr_t)__builtin_return_address(0);
    // BUG-1478: a guest in another Civ world of its own keeps its own income
    bool in_civ = game::mode_id() == modes::kCiv, guest = is_guest(), holds = guest_holds();
    if (in_civ && civ && modsdk_hooks::has_hooks(SC_HOOK_CIV_WALLET_DELTA)) {
        ScEvCivWalletDelta ev{};
        ev.struct_size = static_cast<uint32_t>(sizeof(ev));
        ev.peer_id = (C.sess && C.sess->connected()) ? static_cast<uint32_t>(C.sess->my_id()) : 0u;
        ev.nation_id = pol_of(civ);
        ev.delta = static_cast<int32_t>(std::lround(amount));
        const float cur_w = skg::readable(civ, kCivWealth + sizeof(float)) ? F<float>(civ, kCivWealth) : 0.f;
        ev.new_balance = static_cast<int32_t>(std::lround(cur_w + amount));
        ev.is_host = is_host() ? 1u : 0u;
        const ScHookResult rc = modsdk_hooks::dispatch(SC_HOOK_CIV_WALLET_DELTA, &ev);
        if (rc == SC_HOOK_BLOCK)
            return;
        if (rc == SC_HOOK_MODIFIED)
            amount = static_cast<float>(ev.delta);
    }
    if (in_civ && civ && modsdk_hooks::has_hooks(SC_HOOK_TRANSACTION)) {
        ScEvTransaction tev{};
        tev.struct_size = static_cast<uint32_t>(sizeof(tev));
        tev.stage = SC_STAGE_CIV;
        tev.peer_id = (C.sess && C.sess->connected()) ? static_cast<uint32_t>(C.sess->my_id()) : 0u;
        tev.currency_id = 2u; // sporebucks
        tev.delta = static_cast<int64_t>(std::llround(amount));
        const float cur_w = skg::readable(civ, kCivWealth + sizeof(float)) ? F<float>(civ, kCivWealth) : 0.f;
        tev.new_balance = static_cast<int64_t>(std::llround(cur_w + amount));
        tev.is_host = is_host() ? 1u : 0u;
        const ScHookResult rc = modsdk_hooks::dispatch(SC_HOOK_TRANSACTION, &tev);
        if (rc == SC_HOOK_BLOCK)
            return;
        if (rc == SC_HOOK_MODIFIED)
            amount = static_cast<float>(tev.delta);
    }
    bool track_shared = in_civ && is_host() && !civ_rivals::active() && !civ_wallet::active() && civ &&
                        civ == player_civ() && skg::readable(civ, kCivWealth + sizeof(float));
    if (track_shared)
        sync_shared_spend_pool(H ? H->time_seconds() : 0.0);
    if (civlogic::guest_income_blocked(g_applying, guest, holds, guest && in_civ && civ == player_civ(), amount)) {
        // BUG-1532 / BUG-1581: allow city planner sell-back refunds (buildings & turrets) on guests in both Civ Rivals
        // and Together mode when atomic planner sync is enabled so local mWealth updates accurately (shared.cpp /
        // civ_wallet syncs it in Together mode; kCmdPlannerSync settles net_spend authoritatively on host in Rivals).
        // BUG-1663: during City Planner vehicle drag-sell (0x00D11730), suppress local vehicle refund because
        // Host authoritatively refunds via kCmdSellVehicle; allowing local AddMoney would double-refund or skew net_spend.
        // Shared money observes AddMoney before the host can reject a late Planner sync.
        void* city = a_PlannerMoneyAddRet && ret == a_PlannerMoneyAddRet ? planner_city() : nullptr;
        bool eligible = !g_in_planner_vehicle_drop && city && guest_planner_allowed(city);
        bool ours_refund = eligible && g_fix_planner_closed && planner_refund_ours();
        bool sync_planner_refund = civ_rivals::active() || g_fix_planner_sync;
        if (!civlogic::planner_refund_passes(g_fix_planner_closed, eligible, ours_refund, sync_planner_refund)) {
            g_n.income_blocked++;
            return;
        }
        g_planner_refunds++;
        H->log(M, SK_INFO, "civ: planner: a building/turret sell refund %.0f goes through (BUG-1532/BUG-1581)", amount);
    }
    bool passive = !g_applying && in_civ && is_host() && civ && is_passive_income_ret(ret) && civ == player_civ() &&
                   skg::readable(civ, kCivWealth + sizeof(float));
    if (!passive) {
        // BUG-1581: guest rival nations have mIsPlayer == 0 on host, so AddMoney(..., difficulty=1) would apply NPC
        // difficulty scaling to diplomatic gifts / tribute / trade deliveries. Pass difficulty=0 for guest nations so
        // they receive the exact player amount (same as host's mIsPlayer == 1 path).
        bool rivals_guest = in_civ && is_host() && civ_rivals::active() && civ_rivals::is_guest_nation(civ);
        bool personal_refund = g_in_host_personal_refund || (a_PlannerMoneyAddRet && ret == a_PlannerMoneyAddRet);
        bool windfall = !g_applying && in_civ && is_host() && !civ_rivals::active() && civ_wallet::active() &&
                        !civ_wallet::host_paying_as() && !personal_refund && civ && civ == player_civ() &&
                        amount > 0.0f && skg::readable(civ, kCivWealth + sizeof(float));
        double before_wf = windfall ? (double)F<float>(civ, kCivWealth) : 0.0;
        o_AddMoney(civ, amount, rivals_guest ? 0 : difficulty);
        if (track_shared)
            note_shared_host_wealth();
        if (windfall) {
            double gain_wf = (double)F<float>(civ, kCivWealth) - before_wf;
            if (std::isfinite(gain_wf) && gain_wf > 0.0)
                civ_wallet::host_windfall(civ, gain_wf);
        }
        if (rivals_guest) {
            if (amount > 0.0f && !is_passive_income_ret(ret))
                civ_rivals::host_broadcast_assign_now();
            else
                civ_rivals::host_mark_assign_dirty();
        }
        return;
    }
    double before = (double)F<float>(civ, kCivWealth);
    o_AddMoney(civ, amount, difficulty);
    if (track_shared)
        note_shared_host_wealth();
    double gain = (double)F<float>(civ, kCivWealth) - before; // the game's difficulty and its cap are in it
    if (!std::isfinite(gain) || gain == 0.0)
        return;
    if (civ_rivals::active()) {
        civ_rivals::host_mark_assign_dirty();
        return; // Rivals: each player keeps its own nation's passive income
    }
    double out = civ_wallet::host_income(civ, gain); // BUG-1468: the guests' parts by their cities
    if (g_income_cause_fix) {
        shared::note_passive(2, gain - out); // the guests' parts leave the money: what stays is still passive
        g_passive_noted++;
    }
}

// BUG-1581: observe SpendMoney so civ_rivals can pair vanilla diplomacy SpendMoney + ApplyRelationship(0x0526E4F2; 0x0526E4FB is "Took over our Spice derrick").
using SpendMoney_t = void(SK_THISCALL*)(void*, float);
static SpendMoney_t o_SpendMoney;
static void SK_THISCALL h_SpendMoney(void* civ, float amount)
{
    bool track_shared = is_host() && game::mode_id() == modes::kCiv && !civ_rivals::active() &&
                        !civ_wallet::active() && civ && civ == player_civ() &&
                        skg::readable(civ, kCivWealth + sizeof(float));
    if (track_shared)
        sync_shared_spend_pool(H ? H->time_seconds() : 0.0);
    o_SpendMoney(civ, amount);
    if (track_shared)
        note_shared_host_wealth();
    if (!g_applying && civ && amount > 0.0f && civ_rivals::active()) {
        if (civ == civ_rivals::my_civ())
            civ_rivals::note_local_spend(civ, amount);
        if (is_host() && civ_rivals::player_of_pol(pol_of(civ)) >= 0)
            civ_rivals::host_mark_assign_dirty();
    }
}

// BUG-1581: guest rival civilizations have mIsPlayer (+0x89) == 0 on host, which causes VehicleSlotsLeft (0x00BF2240 ->
// 0x00BF2110) to cap them at the NPC 3/6 vehicle limit while guest's UI sees the full player cap (causing 13x buys_refused).
static bool g_fix_rivals_slots = true;
COOP_FIX("civ.rivals_slots", "BUG-1581", g_fix_rivals_slots,
         "civ: evaluate VehicleSlotsLeft with the player vehicle cap (not NPC 3/6 cap) for guest rival nations on host");
using SlotsLeft_t = int(SK_THISCALL*)(void*, int);
static SlotsLeft_t o_SlotsLeft;
static int SK_THISCALL h_SlotsLeft(void* civ, int purpose)
{
    // BUG-1581 / BUG-1690: spoof both mIsPlayer (+0x89 = 1) and mbIsSmallCiv (+0x8A = 0) so VehicleSlotsMax
    // (0x00BF2110) grants the exact same +3 base slots and full city cap on Host and Guest.
    if (g_fix_rivals_slots && civ_rivals::active() && civ && skg::readable(civ, 0x8B)) {
        bool is_player_nation = is_host() ? civ_rivals::is_guest_nation(civ) : (civ == civ_rivals::my_civ());
        if (is_player_nation) {
            uint8_t prev_p = F<uint8_t>(civ, 0x89);
            uint8_t prev_s = F<uint8_t>(civ, 0x8A);
            if (prev_p == 0 || prev_s != 0) {
                size_t m1 = 0, m2 = 0;
                if (prev_p == 0) {
                    m1 = game::swap_open(game::swap_undo_u8, (uint8_t*)civ + 0x89, prev_p, "civ.rivals_slots_p");
                    F<uint8_t>(civ, 0x89) = 1;
                }
                if (prev_s != 0) {
                    m2 = game::swap_open(game::swap_undo_u8, (uint8_t*)civ + 0x8A, prev_s, "civ.rivals_slots_s");
                    F<uint8_t>(civ, 0x8A) = 0;
                }
                int r = o_SlotsLeft(civ, purpose);
                if (prev_s != 0) {
                    F<uint8_t>(civ, 0x8A) = prev_s;
                    game::swap_close(m2);
                }
                if (prev_p == 0) {
                    F<uint8_t>(civ, 0x89) = prev_p;
                    game::swap_close(m1);
                }
                return r;
            }
        }
    }
    int raw = o_SlotsLeft(civ, purpose);
    // GD-59: in Together mode, reserve floor(total_slots / players) for teammates when Host queries slots natively.
    if (!g_in_host_buy && g_pending_owner < 0 && !civ_rivals::active() && is_host() && active() &&
        civ == player_civ() && raw > 0 && C.sess) {
        int reserved = together_reserved_slots(civ, purpose, raw, C.sess->my_id());
        if (reserved > 0)
            return std::max(0, raw - reserved);
    }
    return raw;
}

// BUG-1581 / BUG-1690: relay guest vehicle sell/disband (Vehicle_Remove 0xCAA7B0) ONLY from explicit UI sell
// (world UI 0x00CF5BBE or City Planner drag-sell), never from stuck-vehicle auto-recycle (0x00BF74D0).
static bool g_fix_sell_vehicle = true;
COOP_FIX("civ.sell_vehicle", "BUG-1581", g_fix_sell_vehicle,
         "civ: relay guest vehicle sell/disband commands to host and refund the owner");
using VehicleRemove_t = void(SK_THISCALL*)(void*, int);
static VehicleRemove_t o_VehicleRemove;
static void SK_THISCALL h_VehicleRemove(void* v, int refund)
{
    uintptr_t ret = (uintptr_t)__builtin_return_address(0);
    bool from_world_ui = a_VehicleSellRet ? (ret == a_VehicleSellRet) : (refund != 0);
    bool from_planner_drop = g_in_planner_vehicle_drop;
    if (g_fix_sell_vehicle && !g_applying && is_guest() && active() && v &&
        ((refund && from_world_ui) || from_planner_drop)) {
        if (GvRef it = gv_of(v); it && civlogic::owns(it.g->owner, C.sess->my_id())) {
            if (host_holding_cmds())
                say_host_away("selling your vehicle");
            net::Writer w;
            wire::civ::CmdSellVehicle{it.id}.write(w);
            send_cmd(w);
            H->log(M, SK_INFO, "civ: guest selling vehicle #%u (%s): sent to host (BUG-1581/1663/1690)",
                   (unsigned)it.id, from_planner_drop ? "planner" : "world-ui");
            return;
        }
    }
    if (v)
        pause_guard::before_object_destroyed(v, kVehicleNoun); // BUG-2034: close live Planner if it holds v in mMovedObjects
    if (is_host() && refund != 0 && !civ_rivals::active()) {
        callguard::Hold rf(g_in_host_personal_refund);
        o_VehicleRemove(v, refund);
        return;
    }
    o_VehicleRemove(v, refund);
}

// BUG-1663: relay guest vehicle stance toggles (Aggressive=0 / Passive=1, 0x00C9FC00) to Host
using VehicleSetStance_t = void(SK_THISCALL*)(void*, int, bool);
static VehicleSetStance_t o_VehicleSetStance;
static void SK_THISCALL h_VehicleSetStance(void* v, int stance, bool silent)
{
    if (!g_applying && is_guest() && active() && v && (stance == 0 || stance == 1)) {
        if (GvRef it = gv_of(v); it && civlogic::owns(it.g->owner, C.sess->my_id())) {
            net::Writer w;
            wire::civ::CmdVehicleStance{it.id, (uint8_t)stance}.write(w);
            send_cmd(w);
            H->log(M, SK_INFO, "civ: guest toggled vehicle #%u stance -> %d (BUG-1663)", (unsigned)it.id, stance);
        }
    }
    o_VehicleSetStance(v, stance, silent);
}

// BUG-1663: intercept City Planner vehicle buy (0x00D09200) on Guest and route through request_buy()
// instead of spawning a local ghost vehicle and corrupting PlannerSnap::net_spend.
using PlannerSpawnVeh_t = void*(SK_THISCALL*)(void*, uint32_t);
static PlannerSpawnVeh_t o_PlannerSpawnVeh;
static void* SK_THISCALL h_PlannerSpawnVeh(void* planner, uint32_t design_id)
{
    if (!g_applying && is_guest() && active() && game::mode_id() == modes::kCiv) {
        if (void* city = planner_city(); city && host_index_of_city(city) >= 0) {
            int loco = civ_rivals_logic::vehicle_design_loco(design_id);
            if (loco < 0 && a_DesignId && skg::readable(city, kCitySpecialty + 4)) {
                int spec = F<int>(city, kCitySpecialty);
                for (int l = 0; l <= 2; l++) {
                    if ((uint32_t)skg::cdecl_call<int>(a_DesignId, spec, l) == design_id) {
                        loco = l;
                        break;
                    }
                }
            }
            if (loco >= 0) {
                request_buy(city, loco);
                H->log(M, SK_INFO, "civ: guest City Planner vehicle buy design=%08X loco=%d routed via CMD_BUY (BUG-1663)",
                       (unsigned)design_id, loco);
                return nullptr;
            }
        }
    }
    return o_PlannerSpawnVeh(planner, design_id);
}

static uintptr_t a_TurretRepairCost = 0;
static uintptr_t a_CityCaptureFromTalk = 0;
static uintptr_t a_PieMenuHideUTF = 0;
uintptr_t a_VehGetTarget = 0;
static void* city_of_building(void* b);

static void hide_civ_pie_menu()
{
    if (a_PieMenuHideUTF)
        skg::cdecl_call<void>(a_PieMenuHideUTF, 1);
}

// Pass 2 (#302 #5): Hook cCivModeStrategy Advance-to-Space button click handler (EP1 0x00CF82C0, plain ret)
// BEFORE CVG_UnlockUFO increments mLockCount / pauses 0x04BF38A6 so Guests and Civ Rivals catch-up/draft
// players cannot freeze the stage by clicking Advance-to-Space (0x06453746).
using AdvanceToSpace_t = void(SK_THISCALL*)(void*);
static AdvanceToSpace_t o_AdvanceToSpace;
static void SK_THISCALL h_AdvanceToSpace(void* gc)
{
    if (civlogic::advance_to_space_blocked(active(), is_guest(), local_play(), civ_rivals::active(),
                                           civ_rivals::block_advance_to_space())) {
        if (C.feed) {
            if (civ_rivals::active())
                C.feed(i18n::tr("Cannot advance to Space yet: wait for the Host and any active catch-up or draft."));
            else
                C.feed(i18n::tr("Only the Host can advance the planet to the Space stage."));
        }
        return;
    }
    o_AdvanceToSpace(gc);
}

// BUG-1640 / pass2 (#302 #6): intercept Civ world-view pie commands (0x00CF3350) on Guest:
// 0x037EAF27 CitySellBuilding, 0x039A6152 TurretRepair, 0x037EAF2A BuildingRepair,
// 0x037EAF2B DemolishBuilding, and 0x037EAF29 CityEditBuilding (guarding civedit bypass).
// Always hide UTF pie menu via cSPPieMenu_HideUTFMenu(1) (EP1 0x00B7C960), clear raw mp10c (+0x10C)
// on Sell/Demolish or stale targets, and return 1 (handled) so caller 0x00CF4440 closes cleanly with no UAF.
using CivPieCmd_t = uint32_t(SK_THISCALL*)(void*, uint32_t);
static CivPieCmd_t o_CivPieCmd;
static uint32_t SK_THISCALL h_CivPieCmd(void* ui, uint32_t cmd_id)
{
    // Pass 3 TC-08: Gate on guest_holds() (which checks !local_play() && civlogic::guest_holds(...)) so
    // world Pie Menu building/turret actions continue working on Guest's own Civ planet and Host-away local play.
    if (!g_applying && guest_holds() && active() && ui && skg::readable(ui, 0x11C)) {
        using civ_rivals_logic::PieActionMsg;
        using civ_rivals_logic::PieOp;
        if (cmd_id == 0x037EAF29u && civedit::active()) {
            if (C.feed)
                C.feed(i18n::tr("Edit building designs from the City Planner so they sync to all players."));
            hide_civ_pie_menu();
            return 1;
        }
        if (cmd_id == 0x037EAF27u || cmd_id == 0x037EAF2Au || cmd_id == 0x037EAF2Bu) {
            void* bld = F<void*>(ui, 0x10C);
            void* city = bld ? city_of_building(bld) : nullptr;
            int ci = city ? host_index_of_city(city) : -1;
            net::Vec3 bp{};
            if (bld && city && ci >= 0 && game::object_position(bld, bp)) {
                civ_rivals::suppress_local_spend();
                PieOp op = cmd_id == 0x037EAF27u ? PieOp::SellBuilding
                           : (cmd_id == 0x037EAF2Au ? PieOp::RepairBuilding : PieOp::DemolishBuilding);
                net::Writer w;
                civ_rivals_logic::write_pie_action(w, {op, (uint8_t)ci, game::noun_id(bld), {bp.x, bp.y, bp.z}});
                send_cmd(w);
                if (cmd_id == 0x037EAF27u || cmd_id == 0x037EAF2Bu)
                    F<void*>(ui, 0x10C) = nullptr;
                H->log(M, SK_INFO, "civ: guest pie cmd 0x%08X on city %d building %08X relayed to host (BUG-1640)",
                       (unsigned)cmd_id, ci, (unsigned)game::noun_id(bld));
                hide_civ_pie_menu();
                return 1;
            }
            // Stale / already-destroyed mp10c or unmapped city: clear raw pointer and never fall through to UAF.
            if (bld && !city)
                F<void*>(ui, 0x10C) = nullptr;
            hide_civ_pie_menu();
            return 1;
        } else if (cmd_id == 0x039A6152u) {
            void* tur = F<void*>(ui, 0x118);
            void* city = (tur && skg::readable(tur, 0x68C)) ? F<void*>(tur, 0x688) : nullptr;
            int ci = city ? host_index_of_city(city) : -1;
            net::Vec3 tp{};
            if (tur && city && ci >= 0 && game::object_position(tur, tp)) {
                civ_rivals::suppress_local_spend();
                net::Writer w;
                civ_rivals_logic::write_pie_action(w, {PieOp::RepairTurret, (uint8_t)ci, 0u, {tp.x, tp.y, tp.z}});
                send_cmd(w);
                H->log(M, SK_INFO, "civ: guest turret repair on city %d relayed to host (BUG-1640)", ci);
                hide_civ_pie_menu();
                return 1;
            }
            if (tur && !city)
                F<void*>(ui, 0x118) = nullptr;
            hide_civ_pie_menu();
            return 1;
        }
    }
    if (is_host() && cmd_id == 0x037EAF27u && !civ_rivals::active()) {
        callguard::Hold rf(g_in_host_personal_refund);
        return o_CivPieCmd(ui, cmd_id);
    }
    pause_guard::ScopedGameplayUi buy_dialog(cmd_id == 0x04E52FDAu); // BUG-2034: Buy/Capture city confirmation modal
    return o_CivPieCmd(ui, cmd_id);
}

// BUG-1663: wrap City Planner vehicle drop/drag-sell (0x00D11730) so h_AddMoney blocks local refund
// and h_VehicleRemove relays kCmdSellVehicle to Host.
using PlannerDropVeh_t = int(SK_THISCALL*)(void*, uint32_t, uint32_t);
static PlannerDropVeh_t o_PlannerDropVeh;
static int SK_THISCALL h_PlannerDropVeh(void* planner, uint32_t a1, uint32_t a2)
{
    pause_guard::ScopedPlannerOp op;
    if (is_guest() && active() && game::mode_id() == modes::kCiv) {
        callguard::Hold drop(g_in_planner_vehicle_drop);
        return o_PlannerDropVeh(planner, a1, a2);
    }
    return o_PlannerDropVeh(planner, a1, a2);
}

// BUG-1461: an NPC nation's AI update (Civilization_AI 0xBFBD30, every second) moves all of its money (+0x98) into its
// domestic and expansion budgets (+0x4AC / +0x4B0) in CivAI_WealthToBudgets (docs/re/civ.md#civ-npc-money-budgets). On a
// guest the money is the host's (the wsync row civ_money writes +0x98 every 0.5 s); while the host's world stands (a
// caption) the host's AI does not run, the guest's does: it moved the copied money into its budgets at once (the
// guest read 0, the host 1500) and the row put it back again and again. On: while the host's world stands, a guest's
// NPC nations keep their money where the row put it. Off: they move it (0.7.16.1).
static bool g_npc_money_hold_fix = true;
COOP_FIX("civ.npc_money_hold", "BUG-1461", g_npc_money_hold_fix,
         "civ: while the host's world stands a guest's NPC nations keep the money the host's game gave them");
static uint32_t g_npc_money_held; // tests
using WealthToBudgets_t = void(__fastcall*)(void*);
static WealthToBudgets_t o_WealthToBudgets;
static void __fastcall h_WealthToBudgets(void* civ)
{
    if (civ && civ_rivals::active() && (civ_rivals::is_guest_nation(civ) || civ_rivals::is_reserved_nation(civ)))
        return; // R2: guest-assigned (or reconnecting) nation keeps its wealth in mWealth (+0x98), never drained into NPC budgets
    if (g_npc_money_hold_fix && !g_applying && guest_holds() && civ && civ != player_civ() && host_busy::host_stands()) {
        g_npc_money_held++;
        return;
    }
    o_WealthToBudgets(civ);
}

// Vehicles the game spawns on a guest by itself (BUG-0188): the other nations' AI (city tick,
// civilization AI) bought vehicles on every guest, and the next full snapshot killed them again
// (`removed=` grew). These call sites throw the result away (budget arithmetic only, or a null
// check: docs/re/civ.md#civ-ai-vehicle-spawns), so on a guest SpawnVehicle returns null for them.
// Other callers (the cheat message, the Space-only BFBA70, the player's free vehicle) still run.
// Every guest spawn is counted by its caller (`coop.civ spawns`); `coop.civ fix aispawn 0`: the
// code before (tests).
using SpawnVehicle_t = void*(SK_THISCALL*)(void*, int, int, uint32_t, uint32_t, uint32_t, int);
static SpawnVehicle_t o_SpawnVehicle;
std::map<uintptr_t, uint32_t> g_local_spawns;
bool g_fix_aispawn = true;
COOP_FIX("civ.aispawn", "BUG-0188", g_fix_aispawn, "civ: the NPC AI spawns no vehicles on guests");
static uintptr_t g_ai_spawn_ret[6];
static void* SK_THISCALL h_SpawnVehicle(void* city, int purpose, int loco, uint32_t k0, uint32_t k1, uint32_t k2, int space)
{
    uintptr_t ret = (uintptr_t)__builtin_return_address(0);
    bool allow_oob = false;
    if (game::mode_id() == modes::kCiv && modsdk_hooks::has_hooks(SC_HOOK_CIV_VEHICLE_SPAWN)) {
        ScEvCivVehicleSpawn ev{};
        ev.struct_size = static_cast<uint32_t>(sizeof(ev));
        const int ci = city ? host_index_of_city(city) : -1;
        ev.city_index = ci >= 0 ? static_cast<uint32_t>(ci) : 0xFFFFFFFFu;
        ev.owner_id = city ? pol_of(city) : 0u;
        ev.vehicle_kind = (loco >= 0) ? static_cast<uint32_t>(loco) : 0u;
        net::Vec3 cp{};
        if (city && game::object_position(city, cp))
            ev.pos = {cp.x, cp.y, cp.z};
        ev.allow_out_of_bounds = 0u;
        ev.is_host = is_host() ? 1u : 0u;
        const ScHookResult rc = modsdk_hooks::dispatch(SC_HOOK_CIV_VEHICLE_SPAWN, &ev);
        if (rc == SC_HOOK_BLOCK)
            return nullptr;
        if (rc == SC_HOOK_MODIFIED && ev.allow_out_of_bounds != 0u)
            allow_oob = true;
    }
    bool riv_guest = is_host() && (civ_rivals::is_guest_city(city) || civ_rivals::is_reserved_city(city));
    if (!allow_oob && !g_applying && (guest_holds() || riv_guest)) { // (BUG-1478, BUG-1549 R2, BUG-1581)
        if (guest_holds())
            g_local_spawns[ret - H->image_base() + 0x400000]++;
        if (g_fix_aispawn || riv_guest)
            for (uintptr_t a : g_ai_spawn_ret)
                if (a && a == ret) {
                    g_n.ai_spawns_blocked++;
                    return nullptr;
                }
    }
    if (!g_applying && is_guest() && civ_rivals::active())
        civ_rivals::suppress_local_spend();
    void* v = o_SpawnVehicle(city, purpose, loco, k0, k1, k2, space);
    if (v && !g_applying && is_host() && civ_rivals::active())
        civ_rivals::note_vehicle_spawned(city);
    return v;
}

void caption_arm(); // BUG-0224 (below)
using Capture_t = int(SK_THISCALL*)(void*, uint32_t, int, int, int, int);
static Capture_t o_Capture;
using CityCaptureFromTalk_t = void(SK_THISCALL*)(void*, uint32_t, int, int, int);
static CityCaptureFromTalk_t o_CityCaptureFromTalk = nullptr;
// BUG-0775: a capture is credited to the player whose hit took the city (the capture runs inside that hit:
// building / hall TakeDamage -> AddCaptureDamage -> CheckMilitaryCapture -> Capture), else the player who hit it
// last within the joint-siege window; the nearest vehicle only when neither is known (a conversion, a test).
// BUG-0775: credit a captured city to the player whose vehicles took it, not the nearest vehicle.
int g_capture_for = -1; // host: the player a capture made for a command is credited to (BUG-0877, BUG-0878)
bool g_capture_for_active = false; // BUG-1728: CALL_GUARD-paired SEH guard for g_capture_for
CALL_GUARD("civ.capture_for", g_capture_for_active);
static bool g_host_was_away_civ = false; // BUG-1723: tracks Host returning from away/editor to Civ
static double g_host_away_handover_until = -100.0;
bool host_away_capture_window(double now) { return now <= g_host_away_handover_until; }
struct PendingSpecPrompt {
    uint8_t owner = 0xFF;
    int type = -1;
    double expires_at = 0.0;
};
static std::unordered_map<uint32_t, PendingSpecPrompt> g_pending_spec_prompts; // BUG-1723: city serial -> pending Keep/Convert prompt
struct DeferredRivalsSpec {
    uint8_t pid = 0xFF;
    uint32_t pol = 0;
    int type = -1;
    int prev_spec = -1;
    double expires_at = 0.0;
};
static std::unordered_map<uint32_t, DeferredRivalsSpec> g_deferred_rivals_spec; // BUG-1781 (CIV-04): wait for ChangeOwner
void* g_buy_capture_city = nullptr; // BUG-1780 (CIV-02): set by h_Capture during Host CMD_BUYCITY cinematic capture

static void send_rivals_specialty_prompt(void* city, uint8_t pid, int type, int prev_spec)
{
    if (!city || !C.sess || !net::is_player(*C.sess, pid) || type < 0 || type > 2)
        return;
    int ci = host_index_of_city(city);
    if (ci < 0) {
        g_host_cities = all_cities();
        ci = host_index_of_city(city);
    }
    if (ci < 0)
        return;
    if (uint32_t cser = game::object_serial(city))
        g_pending_spec_prompts[cser] = {pid, type, H->time_seconds() + 300.0};
    net::Writer w;
    wire::civ::CmdSpecialtyAsk{(uint8_t)ci, type}.write(w);
    C.sess->send_reliable_to(pid, net::MSG_CIV_CMD, w);
    g_n.spec_asked++;
    H->log(M, SK_INFO,
           "civ: rivals specialty question of city %d (specialty %d, taken as %d) sent to player %u (BUG-1581/1781)",
           ci, prev_spec, type, (unsigned)pid);
}

void on_rivals_city_owner_changed(void* city, uint32_t new_pol)
{
    if (!is_host() || !civ_rivals::active() || !city)
        return;
    uint32_t cser = game::object_serial(city);
    if (!cser)
        return;
    auto it = g_deferred_rivals_spec.find(cser);
    if (it == g_deferred_rivals_spec.end())
        return;
    DeferredRivalsSpec ds = it->second;
    g_deferred_rivals_spec.erase(it);
    if (ds.pol != new_pol || H->time_seconds() > ds.expires_at)
        return;
    send_rivals_specialty_prompt(city, ds.pid, ds.type, ds.prev_spec);
}
static uint8_t capture_credit(void* city); // (below the siege)
// BUG-0878: a capture the guest's own game makes while the host is away (local play: the guest's vehicles fight
// in its game) went nowhere: the game showed "won", Capture was refused here and the host never knew. It goes to
// the host as CMD_CAPTURE (held there until the host is back, civ.cmd_hold). `coop.fix civ.away_capture off`: 0.7.12.
bool g_fix_away_capture = true;
COOP_FIX("civ.away_capture", "BUG-0878", g_fix_away_capture,
         "civ: a city a guest captures while the host is away is captured in the host's game when it is back");
static std::unordered_set<void*> g_away_capture_sent; // guest: cities sent this absence
static double g_last_rivals_autosave = -1e9;          // BUG-1581: throttle Civ Rivals capture autosaves
// P0-15: Hook SporeCoop::cCity_CaptureFromTalk (cCity::ForceChange, EP1 0x00BE9E00 / GOG16 0x00BE9DE0).
// ForceChange clears map1/map2/map3 and forces map1[pol]=f64c BEFORE calling cCity::Capture, so blocking only
// cCity::Capture left protected rival capitals / non-War cities corrupted to 100% attacker allegiance during
// Fanatical Uprising (SW 5) and stranded mbSkipCaptureCinematic (+0x762 = 1).
static void SK_THISCALL h_CityCaptureFromTalk(void* city, uint32_t pol, int type, int instant, int a4)
{
    if (!g_applying &&
        civlogic::guest_holds(g_local_play_gate_fix, is_guest(), game::mode_id() == modes::kCiv, own_world::elsewhere()) &&
        !local_play()) {
        return;
    }
    if (is_host() && game::mode_id() == modes::kCiv && city && civ_rivals::block_capture(city, pol)) {
        if (skg::readable((const uint8_t*)city + 0x762, 1))
            F<uint8_t>(city, 0x762) = 0;
        return;
    }
    o_CityCaptureFromTalk(city, pol, type, instant, a4);
}

// Pass 2 (#320 #6): Gate cCity::MilitaryCapture (EP1 0x00BE9AD0, ret 4) and cCity::ReligiousCapture
// (EP1 0x00BEAB80, plain ret) BEFORE follower-map wipe, capture alert spam, and post-denial City Hall
// disable (vt[0x2C](0)).
using MilitaryCapture_t = void(SK_THISCALL*)(void*, int);
using ReligiousCapture_t = void(SK_THISCALL*)(void*);
static MilitaryCapture_t o_MilitaryCapture;
static ReligiousCapture_t o_ReligiousCapture;

static void SK_THISCALL h_MilitaryCapture(void* city, int arg)
{
    if (city && skg::readable(city, 0x750)) {
        // Pass 3 TC-11: Gate on guest_holds() (includes !local_play() && !elsewhere()) and preserve < 100.0f meters.
        if (!g_applying && guest_holds()) {
            float pct = F<float>(city, kCityCapture);
            if (civlogic::should_clear_blocked_city_capture_meter(pct)) {
                F<float>(city, kCityCapture) = 0.0f;
                F<uint32_t>(city, kCityCapture + 4) = 0xFFFFFFFFu;
            }
            return;
        }
        if (is_host() && active() && game::mode_id() == modes::kCiv) {
            uint32_t cpol = F<uint32_t>(city, kCityCapture + 4);
            float pct = F<float>(city, kCityCapture);
            if (cpol != 0xFFFFFFFFu && pct >= 100.0f && civ_rivals::block_capture(city, cpol)) {
                F<float>(city, kCityCapture) = 0.0f;
                F<uint32_t>(city, kCityCapture + 4) = 0xFFFFFFFFu;
                return;
            }
        }
    }
    o_MilitaryCapture(city, arg);
}

static void SK_THISCALL h_ReligiousCapture(void* city)
{
    if (city && skg::readable(city, 0x758)) {
        // Pass 3 TC-11: Gate on guest_holds() (includes !local_play() && !elsewhere()) and preserve < 100.0f meters.
        if (!g_applying && guest_holds()) {
            float pct = F<float>(city, 0x750);
            if (civlogic::should_clear_blocked_city_capture_meter(pct)) {
                F<float>(city, 0x750) = 0.0f;
                F<uint32_t>(city, 0x754) = 0xFFFFFFFFu;
            }
            return;
        }
        if (is_host() && active() && game::mode_id() == modes::kCiv) {
            uint32_t cpol = F<uint32_t>(city, 0x754);
            float pct = F<float>(city, 0x750);
            if (cpol != 0xFFFFFFFFu && pct >= 100.0f && civ_rivals::block_capture(city, cpol)) {
                F<float>(city, 0x750) = 0.0f;
                F<uint32_t>(city, 0x754) = 0xFFFFFFFFu;
                return;
            }
        }
    }
    o_ReligiousCapture(city);
}

int SK_THISCALL h_Capture(void* city, uint32_t pol, int type, int a3, int a4, int a5)
{
    if (!g_applying && civlogic::guest_holds(g_local_play_gate_fix, is_guest(), game::mode_id() == modes::kCiv,
                                             own_world::elsewhere())) {
        void* pc = player_civ();
        if (local_play()) {
            // While host is away/in editor: send CMD_CAPTURE so host replays it on return (BUG-0878), AND fall
            // through to o_Capture so the city flips immediately on guest during local play.
            if (g_fix_away_capture && pc && pol == pol_of(pc) && !g_away_capture_sent.count(city)) {
                int ci = host_index_of_city(city);
                if (ci >= 0) {
                    g_away_capture_sent.insert(city);
                    g_n.away_captures_sent++;
                    net::Writer w;
                    wire::civ::CmdCapture{(uint8_t)ci, (uint8_t)type}.write(w);
                    H->log(M, SK_INFO, "civ: this game captured city %d while the host is away: sent to the host (BUG-0878)", ci);
                    send_cmd(w);
                }
            }
        } else {
            g_away_capture_sent.clear();
            if (city && skg::readable(city, 0x763))
                F<uint8_t>(city, 0x762) = 0;
            return 0; // captures happen on the host and come back with the snapshot
        }
    }
    if (is_host() && game::mode_id() == modes::kCiv && civ_rivals::block_capture(city, pol)) {
        // Pass 2 (#278 #9): Clear city+0x762 (global SW in-flight capture flag) on blocked capture.
        if (city && skg::readable(city, 0x763))
            F<uint8_t>(city, 0x762) = 0;
        return 0; // BUG-1549 R7: capital inviolable & non-war rival cities protected
    }
    uint32_t prev_pol = (is_host() && game::mode_id() == modes::kCiv && city) ? pol_of(city) : 0;
    int prev_spec = (is_host() && game::mode_id() == modes::kCiv && city && skg::readable(city, kCitySpecialty + 4))
                        ? F<int>(city, kCitySpecialty)
                        : -1;
    if (game::mode_id() == modes::kCiv && city && modsdk_hooks::has_hooks(SC_HOOK_CIV_CITY_EVENT)) {
        ScEvCivCityEvent ev{};
        ev.struct_size = static_cast<uint32_t>(sizeof(ev));
        ev.action = (type == 2) ? 2u : 0u;
        const int ci = host_index_of_city(city);
        ev.city_index = ci >= 0 ? static_cast<uint32_t>(ci) : 0xFFFFFFFFu;
        ev.old_owner_id = prev_pol ? prev_pol : pol_of(city);
        ev.new_owner_id = pol;
        ev.specialty = (prev_spec >= 0) ? static_cast<uint32_t>(prev_spec) : 0u;
        ev.is_host = is_host() ? 1u : 0u;
        const game::LiveRef lr = game::live_ref(city);
        if (lr)
            ev.city = {lr.serial, lr.noun, reinterpret_cast<uintptr_t>(lr.p)};
        if (modsdk_hooks::dispatch(SC_HOOK_CIV_CITY_EVENT, &ev) == SC_HOOK_BLOCK)
            return 0;
    }
    int r = o_Capture(city, pol, type, a3, a4, a5);
    if (is_host() && game::mode_id() == modes::kCiv) {
        g_buy_capture_city = city; // BUG-1780 (CIV-02): signal o_CityBuy that capture was accepted
        caption_arm(); // every capture the host's game runs may show a caption that waits for OK
        if (civ_rivals::active()) {
            civ_rivals::on_city_captured(city, pol);
            int new_pid = civ_rivals::player_of_pol(pol);
            // BUG-1581: only autosave on actual player captures (never NPC-vs-NPC) and throttle to >= 120 s
            if (new_pid >= 0 && prev_pol != pol) {
                double now = H->time_seconds();
                if (now - g_last_rivals_autosave >= 120.0) {
                    g_last_rivals_autosave = now;
                    autosave::milestone("a city captured");
                }
            }
            // BUG-1581 / BUG-1781 (CIV-04): ask guest rival whether to keep or convert specialty once ChangeOwner flips pol_of(city)
            if (g_fix_specialty_buyer && new_pid >= 1 && prev_pol != pol && C.sess &&
                net::is_player(*C.sess, (uint8_t)new_pid) && type >= 0 && type <= 2 &&
                prev_spec >= 0 && prev_spec <= 2 && type != prev_spec) {
                if (pol_of(city) == pol) {
                    send_rivals_specialty_prompt(city, (uint8_t)new_pid, type, prev_spec);
                } else if (uint32_t cser = game::object_serial(city)) {
                    g_deferred_rivals_spec[cser] = {(uint8_t)new_pid, pol, type, prev_spec, H->time_seconds() + 60.0};
                }
            }
            return r;
        }
        void* pc = player_civ();
        if (pc && pol == pol_of(pc) && !g_city_owner.count(city)) {
            // the city goes to the player whose vehicle is closest (who took it)
            uint8_t owner = 0;
            float bd = 1e18f;
            game::LiveScope live; // BUG-1053: one walk of the object list (no game code runs in the loop)
            hv_each([&](const HvRef& x) {
                const HV& hv = *x.h;
                if (hv.owner == 0xFE || !net::is_player(*C.sess, hv.owner))
                    return; // BUG-0031: never a player who is not here
                if (g_cmd_listed_fix && !hv_alive_quiet(x))
                    return; // BUG-1053: removed by the game since the last cycle
                float d = net::dist(veh_pos(x.v), city_pos(city));
                if (d < bd) {
                    bd = d;
                    owner = hv.owner;
                }
            });
            uint8_t credit = capture_credit(city);
            if (credit != 0xFF)
                owner = credit;
            else
                g_n.credit_by[3]++;
            double now = H->time_seconds();
            g_city_owner[city] = owner;
            g_city_captured.insert(city); // BUG-0875 (used with civ.capture_keeps)
            g_capture_by[city] = {owner, now};
            if (g_store_fix && !store::key_of(owner).empty())
                g_city_claim[city] = store::key_of(owner); // E1 (BUG-1153): the captor's
            autosave::milestone("a city captured"); // E2 (BUG-0864)
            auto tkey = std::make_pair(city, owner);
            auto tit = g_capture_toast_at.find(tkey);
            if (tit == g_capture_toast_at.end() || now - tit->second >= 15.0) {
                g_capture_toast_at[tkey] = now;
                if (C.feed)
                    C.feed(C.sess->name_of(owner) + i18n::tr(" captured a city"));
            }
        }
    }
    return r;
}

// ---------------- co-op: siege, roles, alarm, superweapon (docs/re/civ.md, co-op features) -----
// The game sees all players as one civilization: who did it comes from the attacking vehicle and
// the mod's owner table.
constexpr double kJointWindow = 10.0;
uint8_t g_hit_by = 0xFF;                         // the player whose vehicle is hitting right now
std::unordered_map<void*, std::unordered_map<uint8_t, double>> g_siege; // city -> player -> last hit
PLAYER_STATE("civ.siege", [](uint8_t id) { for (auto& [c, m] : g_siege) m.erase(id); }, // BUG-0422
             [](uint8_t id) -> size_t {
                 size_t n = 0;
                 for (auto& [c, m] : g_siege)
                     n += m.count(id);
                 return n;
             });
std::unordered_set<void*> g_joint_told;
static bool g_siege_players_fix = true;
COOP_FIX("civ.siege_players", "BUG-0420", g_siege_players_fix, "civ: an NPC nation's army attacking the same city is not a second player of a joint siege");

static uint8_t capture_credit(void* city) // 0xFF: not known (the nearest vehicle then)
{
    auto here = [](int p) { return p >= 0 && p < net::kMaxPlayers && net::is_player(*C.sess, (uint8_t)p); };
    int cap_for = g_capture_for_active ? g_capture_for : -1;
    if (here(cap_for)) { // a guest's purchase or away capture (or the host's own purchase)
        g_n.credit_by[0]++;
        return (uint8_t)cap_for;
    }
    if (here(g_hit_by)) { // the hit that took it
        g_n.credit_by[1]++;
        return g_hit_by;
    }
    auto it = g_siege.find(city);
    if (it == g_siege.end())
        return 0xFF;
    double now = H->time_seconds(), best = -1;
    uint8_t who = 0xFF;
    for (auto& [p, t] : it->second)
        if (here(p) && now - t < kJointWindow && t > best) {
            best = t;
            who = p;
        }
    if (who != 0xFF)
        g_n.credit_by[2]++;
    return who;
}

// BUG-0877: the purchase of an NPC city (cCivilization::FinishBuyCity -> cCity buy 0xBE99A0: SpendMoney, then
// Capture type 2). On a guest the money went (its spending reaches the shared money) and the Capture was refused:
// the city changed hands nowhere. A guest's purchase now goes to the host as CMD_BUYCITY and the host's game buys
// it (its money, its Capture), credited to that guest. `coop.fix civ.buy_city off`: 0.7.12.
bool g_fix_buy_city = true;
COOP_FIX("civ.buy_city", "BUG-0877", g_fix_buy_city,
         "civ: a guest's purchase of another nation's city is made in the host's game and the city is that guest's");
CityBuy_t o_CityBuy;
static void SK_THISCALL h_CityBuy(void* city, uint32_t pol, float price)
{
    if (game::mode_id() == modes::kCiv && city && modsdk_hooks::has_hooks(SC_HOOK_CIV_CITY_EVENT)) {
        ScEvCivCityEvent ev{};
        ev.struct_size = static_cast<uint32_t>(sizeof(ev));
        ev.action = 1u; // buy
        const int ci = host_index_of_city(city);
        ev.city_index = ci >= 0 ? static_cast<uint32_t>(ci) : 0xFFFFFFFFu;
        ev.old_owner_id = pol_of(city);
        ev.new_owner_id = pol;
        ev.specialty = skg::readable(city, kCitySpecialty + 4) ? static_cast<uint32_t>(std::max(0, F<int>(city, kCitySpecialty))) : 0u;
        ev.is_host = is_host() ? 1u : 0u;
        const game::LiveRef lr = game::live_ref(city);
        if (lr)
            ev.city = {lr.serial, lr.noun, reinterpret_cast<uintptr_t>(lr.p)};
        if (modsdk_hooks::dispatch(SC_HOOK_CIV_CITY_EVENT, &ev) == SC_HOOK_BLOCK)
            return;
    }
    if (game::mode_id() == modes::kCiv && civ_rivals::active() && civ_rivals::block_capture(city, pol)) {
        // BUG-1549 R7 / BUG-2033: cannot buy a player's capital or non-war rival city (do not null civ+0x440 here
        // because FinishBuyCity 0xBF0693 dereferences it on return; civ_rivals::h_CivCommAction clears +0x440 earlier).
        void* my_pc = player_civ();
        if (my_pc && pol == pol_of(my_pc))
            civ_rivals::notify_buy_city_blocked(city);
        return;
    }
    void* pc = g_fix_buy_city && game::mode_id() == modes::kCiv && !g_applying ? player_civ() : nullptr;
    if (pc && pol == pol_of(pc) &&
        civlogic::guest_holds(g_local_play_gate_fix, is_guest(), game::mode_id() == modes::kCiv,
                              own_world::elsewhere())) { // (BUG-1478, H5-2: also hold away city-buy as CMD_BUYCITY)
        int ci = host_index_of_city(city);
        if (ci < 0) {
            if (C.feed)
                C.feed(i18n::tr("this city is not in the host's game: not bought"));
            return;
        }
        if (host_holding_cmds())
            say_host_away("your purchase of the city");
        net::Writer w;
        wire::civ::CmdBuyCity{(uint8_t)ci, price}.write(w);
        send_cmd(w);
        g_n.city_buys_sent++;
        H->log(M, SK_INFO, "civ: this game buys city %d (price %.0f): sent to the host (BUG-0877)", ci, price);
        return;
    }
    if (pc && pol == pol_of(pc) && is_host() && (!g_capture_for_active || g_capture_for < 0)) { // the host's own purchase is the host's
        CaptureForHold cap_hold(C.sess->my_id());
        o_CityBuy(city, pol, price);
        return;
    }
    o_CityBuy(city, pol, price);
}

// BUG-0982: the specialty question of a city the player civilization took (docs/re/civ.md#civ-stage-end): at the end
// of the capture cinematic the game asks GameCiv_CaptureNeedsSpecialty (0xCF7A30) for the player civilization's last
// captured city (+0x44C) and, when its capture type (+0x29C) is not its specialty (+0x540), shows the box
// (cCity_ShowSpecialtyBox: the question and Pause 0x4BF38A7). A guest's purchase (civ.buy_city) or away capture
// runs in the host's game, so the box and its pause came up on the host and the buyer was never asked. Now the host
// sends the question to the city's owner (CMD_SPECIALTY: city, capture type) and goes on unpaused; the guest's game
// shows the game's own box for its copy of the city; its answer (the listener's message 0x40FAFDF: 0x5107B1A takes
// the capture type, 0x5107B19 keeps the specialty) comes back and the host's game sets the specialty.
// `coop.fix civ.specialty_buyer off`: the host's game asks its own player (0.7.13).
bool g_fix_specialty_buyer = true;
COOP_FIX("civ.specialty_buyer", "BUG-0982", g_fix_specialty_buyer,
         "civ: the specialty question of a city a guest bought or captured goes to that guest; the host's game does not pause");
constexpr uintptr_t kCivLastCaptured = 0x44C, kCityCaptureType = 0x29C;
constexpr uint32_t kSpecialtyAnswerMsg = 0x40FAFDF, kSpecialtyTake = 0x5107B1A;
using NeedsSpecialty_t = bool(__cdecl*)();
static NeedsSpecialty_t o_NeedsSpecialty;
using CityListener_t = uint32_t(SK_THISCALL*)(void*, uint32_t, void*);
static CityListener_t o_CityListener;
static uintptr_t a_ShowSpecialtyBox, a_SetSpecialty, a_TimeMgr, a_TimeResume;
std::deque<SpecialtyAsk> g_spec_queue; // guest: questions of the host not shown yet
int g_spec_open = -1;                  // guest: the city index whose box is up (-1: none)
static int g_spec_open_type = 0;
static void* g_spec_answer_data;              // guest: the answer message taken (every city's listener gets it)
// BUG-1479 (audit CIV-10): the first city listener closes the question (g_spec_open = -1), so the guard against the
// same answer at the next listeners sat inside `g_spec_open >= 0` and never ran: every other city's listener passed the
// answer to the game's, which acts for the player civ's last captured city (+0x44C; on a guest the loaded save's):
// SetSpecialty with that city's stale capture type and a second Resume of the box's pause. Now the answer taken is
// dropped at every later listener of the same dispatch (the data is cleared at the next civ::tick, so a later box of
// the game's own with a reused data pointer is the game's). Off (`coop.fix civ.specialty_once off`): 0.7.16.1.
static bool g_fix_specialty_once = true;
COOP_FIX("civ.specialty_once", "BUG-1479", g_fix_specialty_once,
         "civ: a guest's specialty answer is taken once; the other cities' listeners do not apply it to another city");
void* g_spec_took_at;                         // guest, tests: the city whose listener took the last answer
// BUG-1175: the box's own pause (Pause 0x4BF38A7 in cCity_ShowSpecialtyBox) stopped the guest's game time while the
// question was up: the cities the host's game founded meanwhile (the next site after a purchase or a capture) waited
// for the game time (their appearance is a timed callback, docs/re/civ.md 9.3), and so did every vehicle of their
// nations (no civilization here, no mirror): "v: 2 missing on the guest" until the answer. The host's world does not
// stand for one player's question (the host's game is not paused either, BUG-0982): the guest releases the pause the
// box took at once and its answer does not resume it again. Off (`coop.fix civ.specialty_runs off`): the guest's game
// stands until the answer (0.7.14).
static bool g_fix_specialty_runs = true;
COOP_FIX("civ.specialty_runs", "BUG-1175", g_fix_specialty_runs,
         "civ: the guest's world goes on while its specialty question is up (the host's new cities and their vehicles appear)");
constexpr uint32_t kSpecialtyPause = 0x4BF38A7;
static int g_spec_released;                   // guest: the box's pauses released at its showing (not resumed again)
static int pause_count(uint32_t reason)
{
    for (auto& [r, c] : world::pause_reasons())
        if (r == reason)
            return c;
    return 0;
}
LIFECYCLE_STATE("civ.specialty_questions", lifecycle::kSession | lifecycle::kWorld, &g_fix_specialty_buyer,
                [] {
                    g_spec_queue.clear();
                    g_spec_open = -1;
                    g_spec_answer_data = nullptr;
                    g_spec_took_at = nullptr;
                    g_spec_released = 0;
                    g_pending_spec_prompts.clear();
                    g_deferred_rivals_spec.clear();
                },
                []() -> size_t {
                    return g_spec_queue.size() + (g_spec_open >= 0) + g_pending_spec_prompts.size() +
                           g_deferred_rivals_spec.size();
                });

static bool __cdecl h_NeedsSpecialty()
{
    if (g_fix_specialty_buyer && is_host() && game::mode_id() == modes::kCiv && C.sess) {
        void* pc = player_civ();
        void* city = pc ? F<void*>(pc, kCivLastCaptured) : nullptr;
        if (city && game::listed(city)) {
            uint8_t owner = owner_of_city(city);
            if (owner == 0xFF) {
                auto it = g_capture_by.find(city);
                owner = it == g_capture_by.end() ? 0xFF : it->second.owner;
            }
            int type = F<int>(city, kCityCaptureType), spec = F<int>(city, kCitySpecialty);
            int ci = host_index_of_city(city);
            if (owner != 0xFF && owner != C.sess->my_id() && net::is_player(*C.sess, owner) && type >= 0 && type <= 2 &&
                type != spec && ci >= 0) {
                if (uint32_t cser = game::object_serial(city))
                    g_pending_spec_prompts[cser] = {owner, type, H->time_seconds() + 300.0};
                net::Writer w;
                wire::civ::CmdSpecialtyAsk{(uint8_t)ci, type}.write(w);
                C.sess->send_reliable_to(owner, net::MSG_CIV_CMD, w);
                g_n.spec_asked++;
                H->log(M, SK_INFO, "civ: the specialty question of city %d (specialty %d, taken as %d) goes to its owner, "
                       "player %u (BUG-0982)", ci, spec, type, (unsigned)owner);
                return false; // no box, no pause here: the game goes on to its planet check
            }
        }
    }
    pause_guard::ScopedGameplayUi spec_hint; // BUG-2034: first-capture specialty hint / box runs unpaused on Host too
    return o_NeedsSpecialty();
}

static void spec_show_next()
{
    if (g_spec_open >= 0 || g_spec_queue.empty())
        return;
    H->run_outside_frame(
        [](void*) {
            while (g_spec_open < 0 && !g_spec_queue.empty()) {
                SpecialtyAsk a = g_spec_queue.front();
                g_spec_queue.pop_front();
                void* city = a.ci < g_host_cities.size() ? g_host_cities[a.ci] : nullptr;
                if (!is_guest() || game::mode_id() != modes::kCiv || !city || !game::listed(city) || !a_ShowSpecialtyBox)
                    continue;
                F<int>(city, kCityCaptureType) = a.type; // (the box's text and the answer read it)
                g_spec_open = a.ci;
                g_spec_open_type = a.type;
                g_spec_answer_data = nullptr;
                int before = pause_count(kSpecialtyPause);
                thiscall<void>(a_ShowSpecialtyBox, city);
                g_n.spec_shown++;
                H->log(M, SK_INFO, "civ: the host asks this game for the specialty of city %u (BUG-0982)", (unsigned)a.ci);
                g_spec_released = 0;
                if (g_fix_specialty_runs) { // BUG-1175: the box stays up, the game time goes on
                    int took = pause_count(kSpecialtyPause) - before;
                    for (int k = 0; k < took; k++)
                        world::time_pause(kSpecialtyPause, false);
                    g_spec_released = took > 0 ? took : 0;
                    g_n.spec_unpaused += g_spec_released;
                    H->log(M, SK_INFO, "civ: the specialty box of city %u took %d pause(s): released, the world goes on "
                           "(BUG-1175)", (unsigned)a.ci, took);
                }
            }
        },
        nullptr);
}

static uint32_t SK_THISCALL h_CityListener(void* self, uint32_t msg, void* data)
{
    civlogic::SpecAnswer act = msg == kSpecialtyAnswerMsg && is_guest() && data
                                   ? civlogic::spec_answer(g_fix_specialty_once, g_spec_open >= 0,
                                                           data == g_spec_answer_data)
                                   : civlogic::SpecAnswer::Pass;
    if (act == civlogic::SpecAnswer::Drop)
        return 0; // the same answer reaching the next city's listener: taken already (BUG-1479: also once closed)
    if (act == civlogic::SpecAnswer::Take && !IsBadReadPtr(data, 12)) {
        g_spec_answer_data = data;
        g_spec_took_at = (uint8_t*)self - 0x20C; // (the listener is the city's +0x20C)
        uint32_t button = *(uint32_t*)((uint8_t*)data + 8);
        bool take = button == kSpecialtyTake;
        uint8_t ci = (uint8_t)g_spec_open;
        int type = g_spec_open_type;
        g_spec_open = -1;
        void* city = ci < g_host_cities.size() ? g_host_cities[ci] : nullptr;
        if (take && city && game::listed(city) && a_SetSpecialty)
            thiscall<void>(a_SetSpecialty, city, type, 1); // this game's copy at once (the host's follows)
        if (g_spec_released > 0) // BUG-1175: released at its showing already (a second Resume would go under 0)
            g_spec_released = 0;
        else if (a_TimeMgr && a_TimeResume)
            if (void* tm = skg::cdecl_call<void*>(a_TimeMgr)) {
                pause_guard::ScopedSuppressedResume resume_guard;
                thiscall<int>(a_TimeResume, tm, kSpecialtyPause); // the box's own pause
            }
        net::Writer w;
        wire::civ::CmdSpecialtyAnswer{ci, take, type}.write(w);
        send_cmd(w);
        g_n.spec_answered++;
        H->log(M, SK_INFO, "civ: the specialty of city %u answered (%s): sent to the host (BUG-0982)", (unsigned)ci,
               take ? "take the new one" : "keep");
        spec_show_next();
        return 0;
    }
    if (msg == kSpecialtyAnswerMsg && !is_guest() && active() && pause_guard::no_mp_pause_enabled() && self) {
        // BUG-2034: while specialty dialog runs unpaused, verify the player civ's last-captured city is still owned
        // by local playerCiv before letting vanilla cCity_MessageListener apply SetSpecialty to a recaptured city.
        // Only act for pc+kCivLastCaptured; other cities pass through to o_CityListener without touching pause.
        void* city = (uint8_t*)self - 0x20C;
        void* pc = player_civ();
        void* last_cap = (pc && skg::readable(pc, kCivLastCaptured + 4)) ? F<void*>(pc, kCivLastCaptured) : nullptr;
        if (last_cap && city == last_cap &&
            (!game::listed(city) || !skg::readable(city, kPol + 4) || !skg::readable(pc, kPol + 4) ||
             pol_of(city) != pol_of(pc))) {
            if (a_TimeMgr && a_TimeResume)
                if (void* tm = skg::cdecl_call<void*>(a_TimeMgr)) {
                    pause_guard::ScopedSuppressedResume resume_guard;
                    thiscall<int>(a_TimeResume, tm, kSpecialtyPause);
                }
            return 0;
        }
    }
    return o_CityListener(self, msg, data);
}

static void guest_specialty_ask(net::Reader& r)
{
    wire::civ::CmdSpecialtyAsk msg;
    if (!msg.read_body(r))
        return;
    g_spec_queue.push_back({msg.city_idx, msg.type});
    spec_show_next();
}

void host_specialty_answer(uint8_t from, net::Reader& r)
{
    wire::civ::CmdSpecialtyAnswer msg;
    const bool ok = msg.read_body(r);
    const uint8_t ci = msg.city_idx;
    const bool take = msg.take;
    const int type = msg.type;
    void* city = host_city(ci);
    bool riv = civ_rivals::active();
    void* pc = riv ? civ_rivals::civ_of_player(from) : player_civ();
    bool owned = city && (owner_of_city(city) == from || (riv && civ_rivals::player_of_pol(pol_of(city)) == from));
    // BUG-1723: require a live Host-issued Keep/Convert prompt for (from, city, type) so Guests cannot trigger
    // unsolicited mid-game specialty swaps on arbitrary cities (including Rivals capitals).
    uint32_t cser = city ? game::object_serial(city) : 0u;
    auto pit = cser ? g_pending_spec_prompts.find(cser) : g_pending_spec_prompts.end();
    bool prompt_ok = pit != g_pending_spec_prompts.end() && pit->second.owner == from && pit->second.type == type &&
                     H->time_seconds() <= pit->second.expires_at;
    bool cap_pending = city && g_capture_by.count(city) && g_capture_by[city].owner == from;
    bool pol_ok = city && pc && (pol_of(city) == pol_of(pc) || (prompt_ok && cap_pending));
    if (!ok || !city || !pc || !pol_ok || !(owned || (prompt_ok && cap_pending)) || !prompt_ok || type < 0 ||
        type > 2) {
        g_n.spec_rejected++;
        H->log(M, SK_INFO, "civ: a specialty answer of player %u for city %u not taken (%s)", (unsigned)from,
               (unsigned)ci, !prompt_ok ? "no pending specialty prompt" : "not that player's city");
        return;
    }
    g_pending_spec_prompts.erase(pit);
    if (take && a_SetSpecialty) {
        thiscall<void>(a_SetSpecialty, city, type, 1);
        if (riv)
            civ_rivals::on_city_specialty_changed(city, pc, type); // BUG-1581: ensure design keys exist for new specialty
    }
    g_n.spec_applied++;
    H->log(M, SK_INFO, "civ: player %u answered the specialty of city %u: %s (BUG-0982)", (unsigned)from, (unsigned)ci,
           take ? "the new one" : "kept");
}

uint8_t player_of_combatant(void* att)
{
    if (!att || IsBadReadPtr(att, 4))
        return 0xFF;
    void* v = vcall<void*>(att, 0x5C / 4, 0x137E8E0u); // the vehicle behind a combatant
    if (v) {
        HvRef it = hv_find(v);
        return it ? it.h->owner : 0xFF;
    }
    // City turret combatant (cTurret Cast 0x0436F315, mCity at +0x688)
    void* tur = vcall<void*>(att, 0x5C / 4, 0x0436F315u);
    if (tur && skg::readable(tur, 0x68C)) {
        if (void* city = F<void*>(tur, 0x688))
            return owner_of_city(city);
    }
    return 0xFF;
}

// F3 (BUG-0768) / BUG-1680: civ.roles off or Civ Rivals active: nobody has a Governor role, no role bonus
uint8_t role(uint8_t p)
{
    if (civ_rivals::active())
        return 0;
    return C.role_of && p != 0xFF && settings::on(settings::kCivRoles) ? C.role_of(p) : 0;
}

// BUG-0899 / BUG-1781 (CIV-10): Civ friendly fire (Together only; never active in Civ Rivals)
bool g_fix_civ_ff = true;
COOP_FIX("civ.friendly_fire", "BUG-0899", g_fix_civ_ff,
         "civ: with all.friendly_fire on, players' military vehicles can attack and damage other players' vehicles and cities");
bool ff_on() { return g_fix_civ_ff && settings::on(settings::kFriendlyFire) && !civ_rivals::active(); }

static void* city_of_building(void* b)
{
    if (!b)
        return nullptr;
    for (void* city : all_cities()) {
        if (F<void*>(city, 0x320) == b)
            return city;
        for (void* bl : vec_of((uint8_t*)city + kCityBuildings))
            if (bl == b)
                return city;
    }
    return nullptr;
}

// building / city hall TakeDamage (this = building+0x120): a military governor's vehicles hit harder;
// the player is remembered for the capture damage the original adds
using BTakeDamage_t = int(SK_THISCALL*)(void*, float, uint32_t, int, const void*, void*);
static BTakeDamage_t o_BTakeDamage, o_HallTakeDamage, o_TTakeDamage;
static std::unordered_map<void*, double> g_repel_at; // BUG-1581: rate-limit NPC retreat orders at protected capitals
static int b_damage(BTakeDamage_t orig, void* self, float dmg, uint32_t pol, int type, const void* dir, void* att)
{
    if (cosmetic_hit(att)) // BUG-0477: a relayed shot of the host's
        return 0;
    // BUG-1664 / BUG-1726 / pass2 (#278 #8): On Guest in Civ while synced to Host (!local_play()), Host is
    // strictly authoritative for all building & City Hall HP/effects; drop all non-g_applying Guest damage
    // (including SW 0 Napalm dmgType 0 leak and replayed SW FX).
    if (is_guest() && game::mode_id() == modes::kCiv && !local_play() && !g_applying)
        return 0;
    uint8_t p = is_host() && active() ? player_of_combatant(att) : 0xFF;
    bool is_ff_hit = false;
    void* vic_city = nullptr;
    if (is_host() && active() && self) {
        if (void* city = city_of_building((uint8_t*)self - 0x120)) {
            vic_city = city;
            uint8_t co = owner_of_city(city);
            if (civ_rivals::active()) {
                uint8_t att_p = p;
                if (att_p >= net::kMaxPlayers) {
                    int pp = civ_rivals::player_of_pol(pol);
                    if (pp >= 0)
                        att_p = (uint8_t)pp;
                }
                bool is_cap = civ_rivals::is_player_capital(city);
                auto rg = civ_rivals::damage_gate(att_p, co, is_cap, type, civ_rivals::is_reserved_city(city));
                if (rg == civ_rivals_logic::CombatGate::Block) {
                    g_n.ff_blocked++;
                    return 0;
                }
                if (rg == civ_rivals_logic::CombatGate::Allow)
                    is_ff_hit = true;
                // BUG-1581: prevent NPCs from endlessly shelling a protected player capital after ruining its houses
                if (is_cap && civ_rivals::capital_softlock_fix_enabled()) {
                    bool is_hall = (orig == o_HallTakeDamage);
                    bool attacker_is_npc = (att_p >= net::kMaxPlayers);
                    int alive_blds = 0;
                    for (void* bl : vec_of((uint8_t*)city + kCityBuildings))
                        if (bl && type_for_noun(game::noun_id(bl)) && F<int>(bl, kBuildingState) != 2)
                            alive_blds++;
                    float cur_hp = skg::readable(self, 0x3C) ? F<float>(self, 0x38) : 100.0f;
                    float max_hp = vcall<float>(self, 0x58 / 4);
                    auto cap_act = civ_rivals_logic::capital_siege_gate(
                        true, is_hall, attacker_is_npc, alive_blds, cur_hp, max_hp, dmg);
                    if (cap_act == civ_rivals_logic::CapitalDamageAction::BlockAndRepel) {
                        if (att && !IsBadReadPtr(att, 4)) {
                            void* v = vcall<void*>(att, 0x5C / 4, 0x137E8E0u);
                            if (v && civ_rivals::player_of_pol(pol_of(v)) < 0) {
                                double now = H->time_seconds();
                                double& last = g_repel_at[v];
                                if (now - last >= 3.0) {
                                    last = now;
                                    net::Vec3 dst{};
                                    bool have_dst = false;
                                    void* vciv = thiscall<void*>(a_CivByPol, nm(), pol_of(v));
                                    if (vciv) {
                                        auto vcs = vec_of((uint8_t*)vciv + kCivCities);
                                        if (!vcs.empty() && vcs[0]) {
                                            dst = city_pos(vcs[0]);
                                            have_dst = true;
                                        }
                                    }
                                    if (!have_dst) {
                                        net::Vec3 cp = city_pos(city), vp = veh_pos(v);
                                        float dx = vp.x - cp.x, dy = vp.y - cp.y, dz = vp.z - cp.z;
                                        float len = std::sqrt(dx * dx + dy * dy + dz * dz);
                                        if (len < 1.0f) {
                                            dx = 1.0f;
                                            dy = dz = 0.0f;
                                            len = 1.0f;
                                        }
                                        dst = {cp.x + dx / len * 180.0f, cp.y + dy / len * 180.0f,
                                               cp.z + dz / len * 180.0f};
                                    }
                                    o_SetMoveOrder(v, dst.x, dst.y, dst.z, 0);
                                    thiscall<void>(a_OrderStamp, v, 0);
                                }
                            }
                        }
                        return 0;
                    }
                    if (cap_act == civ_rivals_logic::CapitalDamageAction::ClampHp) {
                        dmg = civ_rivals_logic::clamped_hall_damage(cur_hp, max_hp, dmg);
                        if (dmg <= 0.0f)
                            return 0;
                    }
                }
            } else if (p < net::kMaxPlayers) {
                auto gate = civlogic::ff_damage_gate(ff_on(), p, co, (uint8_t)net::kMaxPlayers);
                if (gate == civlogic::FfGate::Block) {
                    g_n.ff_blocked++;
                    return 0;
                }
                if (gate == civlogic::FfGate::Allow) {
                    pol = 0xFFFFFFFFu;
                    g_n.ff_hits++;
                    is_ff_hit = true;
                }
            }
        }
    }
    // Pass 2 (#278 #11): Exclude non-HP Civ damage types (cultural/debuff/bribe/DiploDervish) from Military
    // Governor (+25%) and party::hit() difficulty scaling.
    bool non_hp = civlogic::is_non_hp_civ_damage_type(type);
    if (!non_hp && p != 0xFF && role(p) == 1) {
        dmg *= 1.25f;
        g_n.military_hits++;
    }
    // WP-D1 (BUG-1473) / BUG-1680 / BUG-2076: scale both Player -> NPC and NPC -> Player building/City Hall
    // damage in Civ Together (never in Civ Rivals or friendly fire).
    if (!non_hp && is_host() && active() && !is_ff_hit && !civ_rivals::active() && vic_city) {
        void* pc = player_civ();
        uint32_t ppol = pc ? pol_of(pc) : 0u;
        party::Side vs = (ppol && pol_of(vic_city) == ppol) ? party::Side::Player : party::Side::Npc;
        bool att_player = (p < net::kMaxPlayers);
        bool att_npc = !att_player && (att != nullptr || (pol != 0 && pol != 0xFFFFFFFFu && (!ppol || pol != ppol)));
        party::Side as = att_player ? party::Side::Player : (att_npc ? party::Side::Npc : party::Side::Other);
        dmg = party::hit(dmg, vs, as);
    }
    // Pass 2 (#278 #10): Guest DiploDervish (SW 11, dmgType 0x10) on Host must apply a 90 s friendly floor to
    // (target_pol, caster_pol) in civ_rivals instead of adding to target_civ+0x4B8 (which boosts Host only).
    void* dd_civ = nullptr;
    int dd_prev_4b8 = 0;
    size_t dd_mark = 0;
    if (orig == o_HallTakeDamage && type == 0x10 && is_host() && active() && civ_rivals::active() && vic_city) {
        int caster_pid = (p < net::kMaxPlayers) ? (int)p : civ_rivals::player_of_pol(pol);
        if (caster_pid >= 1 && caster_pid < (int)net::kMaxPlayers) {
            civ_rivals::on_guest_diplo_dervish(vic_city, pol, dmg > 0.0f ? dmg : 90.0f);
            void* tciv = skg::readable(vic_city, kCityCiv + 4) ? F<void*>(vic_city, kCityCiv) : nullptr;
            if (tciv && skg::readable(tciv, 0x4BC)) {
                dd_civ = tciv;
                dd_prev_4b8 = F<int>(tciv, 0x4B8);
                dd_mark = game::swap_open(game::swap_undo_u32, (uint8_t*)tciv + 0x4B8, (uint32_t)dd_prev_4b8,
                                          "civ.diplo_dervish_4b8");
            }
        }
    }
    uint8_t prev = g_hit_by;
    size_t mark = game::swap_open(game::swap_undo_u8, &g_hit_by, prev, "capture attribution"); // BUG-0110
    g_hit_by = is_ff_hit ? 0xFF : p;
    int r = orig(self, dmg, pol, type, dir, att);
    g_hit_by = prev;
    game::swap_close(mark);
    if (dd_civ) {
        F<int>(dd_civ, 0x4B8) = dd_prev_4b8;
        game::swap_close(dd_mark);
    }
    return r;
}
static int SK_THISCALL h_BTakeDamage(void* s, float d, uint32_t pol, int t, const void* dir, void* a)
{
    return b_damage(o_BTakeDamage, s, d, pol, t, dir, a);
}
static int SK_THISCALL h_HallTakeDamage(void* s, float d, uint32_t pol, int t, const void* dir, void* a)
{
    return b_damage(o_HallTakeDamage, s, d, pol, t, dir, a);
}
static int SK_THISCALL h_TTakeDamage(void* s, float d, uint32_t pol, int t, const void* dir, void* a)
{
    if (cosmetic_hit(a))
        return 0;
    // Pass 2 (#278 #8): Drop all non-g_applying Guest turret damage (blocking SW 0 Napalm dmgType 0 leak).
    if (is_guest() && game::mode_id() == modes::kCiv && !local_play() && !g_applying)
        return 0;
    // BUG-1784 (CIV-19) / BUG-2076: mirror b_damage's Together FF gate, Military Governor bonus, and symmetric Party Difficulty scaling.
    uint8_t p = is_host() && active() ? player_of_combatant(a) : 0xFF;
    bool is_ff_hit = false;
    void* vic_city = nullptr;
    if (is_host() && active() && s) {
        uint8_t* tur = (uint8_t*)s - 0x588;
        void* city = skg::readable(tur, 0x68C) ? F<void*>(tur, 0x688) : nullptr;
        vic_city = city;
        if (city) {
            uint8_t co = owner_of_city(city);
            if (civ_rivals::active()) {
                uint8_t att_p = p;
                if (att_p >= net::kMaxPlayers) {
                    int pp = civ_rivals::player_of_pol(pol);
                    if (pp >= 0)
                        att_p = (uint8_t)pp;
                }
                bool is_cap = civ_rivals::is_player_capital(city);
                auto rg = civ_rivals::damage_gate(att_p, co, is_cap, t, civ_rivals::is_reserved_city(city));
                if (rg == civ_rivals_logic::CombatGate::Block) {
                    g_n.ff_blocked++;
                    return 0;
                }
                if (rg == civ_rivals_logic::CombatGate::Allow)
                    is_ff_hit = true;
            } else if (p < net::kMaxPlayers) {
                auto gate = civlogic::ff_damage_gate(ff_on(), p, co, (uint8_t)net::kMaxPlayers);
                if (gate == civlogic::FfGate::Block) {
                    g_n.ff_blocked++;
                    return 0;
                }
                if (gate == civlogic::FfGate::Allow) {
                    pol = 0xFFFFFFFFu;
                    g_n.ff_hits++;
                    is_ff_hit = true;
                }
            }
        }
    }
    bool non_hp = civlogic::is_non_hp_civ_damage_type(t);
    if (!non_hp && p != 0xFF && role(p) == 1) {
        d *= 1.25f;
        g_n.military_hits++;
    }
    if (!non_hp && is_host() && active() && !is_ff_hit && !civ_rivals::active() && vic_city) {
        void* pc = player_civ();
        uint32_t ppol = pc ? pol_of(pc) : 0u;
        party::Side vs = (ppol && pol_of(vic_city) == ppol) ? party::Side::Player : party::Side::Npc;
        bool att_player = (p < net::kMaxPlayers);
        bool att_npc = !att_player && (a != nullptr || (pol != 0 && pol != 0xFFFFFFFFu && (!ppol || pol != ppol)));
        party::Side as = att_player ? party::Side::Player : (att_npc ? party::Side::Npc : party::Side::Other);
        d = party::hit(d, vs, as);
    }
    return o_TTakeDamage(s, d, pol, t, dir, a);
}

// Pass 2 (#302 #27): Hook cCommodityNode::TakeDamage (EP1 0x00BFFC10, ret 0x14; this = node+0x108) and
// OfferToBuyCityOrder_Tick (EP1 0x00DCA740, __cdecl bool, economic geyser buyout/bribe order 11) to
// enforce Civ Rivals Peace/Alliance/offline-reserve geyser protection and Together civ.own_money billing.
using NodeTakeDamage_t = void(SK_THISCALL*)(void*, float, uint32_t, int, const void*, void*);
static NodeTakeDamage_t o_NodeTakeDamage;
static void SK_THISCALL h_NodeTakeDamage(void* self, float dmg, uint32_t pol, int dmg_type, const void* dir, void* att)
{
    if (cosmetic_hit(att))
        return;
    if (is_guest() && game::mode_id() == modes::kCiv && !local_play() && !g_applying)
        return;
    if (is_host() && active() && civ_rivals::active() && self) {
        void* node = (uint8_t*)self - 0x108;
        uint32_t att_pol = pol;
        if (!att_pol || att_pol == 0xFFFFFFFFu) {
            uint8_t ap = player_of_combatant(att);
            if (ap < net::kMaxPlayers) {
                if (void* ac = civ_rivals::civ_of_player(ap))
                    att_pol = pol_of(ac);
            }
        }
        if (civ_rivals::block_geyser_takeover(att_pol, node)) {
            g_n.ff_blocked++;
            return;
        }
    }
    o_NodeTakeDamage(self, dmg, pol, dmg_type, dir, att);
}

using OfferToBuyGeyser_t = bool(SK_CDECL*)(void*, uint32_t, uint32_t, uint32_t, uint32_t, void*, uint32_t, uint32_t);
static OfferToBuyGeyser_t o_OfferToBuyGeyser;
static bool SK_CDECL h_OfferToBuyGeyser(void* veh, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4, void* mem,
                                        uint32_t a6, uint32_t a7)
{
    if (is_host() && active() && veh) {
        if (civ_rivals::active() && a_VehGetTarget) {
            void** tgt_slot = thiscall<void**>(a_VehGetTarget, veh);
            void* tgt = (tgt_slot && skg::readable(tgt_slot, sizeof(void*))) ? *tgt_slot : nullptr;
            if (tgt && skg::readable(tgt, 4) && skg::readable(*(void**)tgt, 0x10)) {
                void* node = vcall<void*>(tgt, 0xC / 4, 0x0403DF5Fu);
                if (node && civ_rivals::block_geyser_takeover(pol_of(veh), node)) {
                    if (a_ClearOrders)
                        thiscall<void>(a_ClearOrders, veh);
                    g_n.ff_blocked++;
                    return false;
                }
            }
        } else if (!civ_rivals::active() && civ_wallet::active()) {
            uint8_t owner = owner_of_vehicle(veh);
            if (owner >= 1 && owner < net::kMaxPlayers) {
                civ_wallet::PayAs pay(owner);
                return o_OfferToBuyGeyser(veh, a1, a2, a3, a4, mem, a6, a7);
            }
        }
    }
    return o_OfferToBuyGeyser(veh, a1, a2, a3, a4, mem, a6, a7);
}
void ff_deal_hall_hit(void* hall, void* attacker_veh, float dmg)
{
    if (!hall || !attacker_veh || !o_HallTakeDamage)
        return;
    static const float zero[3] = {0, 0, 0};
    h_HallTakeDamage((uint8_t*)hall + 0x120, dmg, 0xFFFFFFFFu, 0, zero, (uint8_t*)attacker_veh + 0x508);
}

// capture damage: the city is taken faster when vehicles of two or more players attack it
using AddCapture_t = void(SK_CDECL*)(void*, void*, void*, uint32_t, float, uint32_t, bool);
static AddCapture_t o_AddCapture;
void SK_CDECL h_AddCapture(void* ctx, void* city, void* meter, uint32_t owner, float dmg, uint32_t att, bool f)
{
    if (is_host() && active() && civ_rivals::block_capture_damage(city, g_hit_by, att))
        return; // BUG-1549 R7: capital inviolable & non-war rival city capture blocked
    // BUG-0420: the owner of an NPC nation's vehicle is 0xFE: it counted as a second player (one guest and an NPC
    // army gave the joint-siege bonus). Only a player's vehicles count now; `coop.fix civ.siege_players off`: 0.7.10.
    bool player = g_hit_by != 0xFF && (!g_siege_players_fix || g_hit_by < net::kMaxPlayers);
    if (!player && g_hit_by != 0xFF)
        g_n.siege_npc++;
    if (is_host() && active() && !civ_rivals::active() && city && player) {
        double now = H->time_seconds();
        auto& hits = g_siege[city];
        hits[g_hit_by] = now;
        int players = 0;
        for (auto& [p, t] : hits)
            if (now - t < kJointWindow)
                players++;
        if (players >= 2 && settings::on(settings::kCivSiege)) { // F3 (BUG-0768): civ.joint_siege
            dmg *= 1.5f;
            g_n.joint_hits++;
            if (!g_joint_told.count(city) && C.notice) {
                g_joint_told.insert(city);
                C.notice(i18n::tr("joint siege: the city falls 50% faster"));
            }
        }
    }
    o_AddCapture(ctx, city, meter, owner, dmg, att, f);
}

// religious conversion: a religious governor's preachers near the city convert faster, and even
// more while another player's army besieges it
using Convert_t = void(SK_THISCALL*)(void*, uint32_t, int);
static Convert_t o_Convert;
// BUG-1284 (found by the Lineages fork (PR #196), its BUG-9078): the bonus looked for a governor's vehicle of purpose 2
// (economic) of any nation: the game's purposes are 0 military, 1 religious (cultural), 2 economic (docs/re/civ.md 1),
// so a trader gave the religious bonus and the preachers did not. Now a religious vehicle (1) of the converting nation.
// `coop.fix civ.religious_attribution off`: purpose 2, any nation (0.7.15).
static bool g_religious_attr_fix = true;
COOP_FIX("civ.religious_attribution", "BUG-1284", g_religious_attr_fix,
         "civ: the religious role's conversion bonus comes from its own preachers (religious vehicles), not from traders");
static std::unordered_map<uint32_t, float> g_convert_party_carry; // BUG-2076: per-city fractional conversion carry
LIFECYCLE_STATE(
    "civ.convert_party_carry", lifecycle::kSession | lifecycle::kWorld, nullptr,
    [] { g_convert_party_carry.clear(); },
    []() -> size_t { return g_convert_party_carry.size(); });

static void SK_THISCALL h_Convert(void* city, uint32_t pol, int count)
{
    if (!g_applying && active() && guest_converts_blocked())
        return; // BUG-1285: the host's game converts; its follower maps come (civ_influence.cpp)
    if (is_host() && active() && civ_rivals::block_convert(city, pol))
        return; // BUG-1549 R7: capital cannot be converted & non-war rival city protected
    if (is_host() && active() && !civ_rivals::active() && city && count > 0) {
        net::Vec3 cp = city_pos(city);
        uint8_t preacher = 0xFF;
        game::LiveScope live; // BUG-1053: one walk of the object list (no game code runs in the loop)
        hv_each([&](const HvRef& x) {
            if (preacher == 0xFF && role(x.h->owner) == 3 && (!g_cmd_listed_fix || hv_alive_quiet(x)) &&
                (g_religious_attr_fix ? F<int>(x.v, kVPurpose) == 1 && pol_of(x.v) == pol : F<int>(x.v, kVPurpose) == 2) &&
                net::dist(veh_pos(x.v), cp) < 200.f)
                preacher = x.h->owner; // (the first one)
        });
        if (preacher != 0xFF) {
            float k = 1.5f;
            double now = H->time_seconds();
            auto it = g_siege.find(city);
            if (it != g_siege.end())
                for (auto& [p, t] : it->second)
                    if (p != preacher && now - t < kJointWindow)
                        k = 2.f; // combined arms
            count = (int)std::ceil(count * k);
            g_n.religious_boosts++;
        }
        // BUG-2076: Scale Civ Together religious conversion ticks symmetrically with all.party_difficulty.
        int pct = party::percent_now();
        if (pct != 100) {
            void* pc = player_civ();
            uint32_t ppol = pc ? pol_of(pc) : 0u;
            uint32_t cpol = pol_of(city);
            party::Side vs = (ppol && cpol == ppol) ? party::Side::Player : (cpol ? party::Side::Npc : party::Side::Other);
            party::Side as = (ppol && pol == ppol)
                                 ? party::Side::Player
                                 : ((pol && pol != 0xFFFFFFFFu) ? party::Side::Npc : party::Side::Other);
            if ((vs == party::Side::Npc && as == party::Side::Player) ||
                (vs == party::Side::Player && as == party::Side::Npc)) {
                uint32_t ckey = game::object_serial(city);
                if (g_convert_party_carry.size() >= 256 && !g_convert_party_carry.count(ckey))
                    g_convert_party_carry.clear();
                count = party::scale_int_accum(count, vs, as, pct, g_convert_party_carry[ckey]);
                if (count <= 0)
                    return;
            }
        }
    }
    o_Convert(city, pol, count);
}

// a player's city is attacked: everybody sees it (beacon + notice), and the other players'
// vehicles near it rush there faster for a while
std::unordered_map<void*, Boost> g_boost;
std::unordered_map<void*, double> g_alarm_at;
// BUG-0771 (GitHub #199): the next alarm of a city under siege comes when the last boost has just run out (both
// 20 s). A hit in the game's update after `until` and before this frame's boost_tick found the entry expired but not
// yet restored and read the boosted +0x218 as the vehicle's own speed: x1.5 per 40 s of a siege ("like flash").
// With the fix a vehicle's own speed is read once, when its entry is made; re-arming only moves `until` (BUG-0771).
// BUG-0773: a boost entry dropped while its vehicle lives (out of the host's table, a world change the stage
// adapter saw while the vehicles were still there) put nothing back: the vehicle kept 1.5x (or more) for good
static bool g_fix_boost_restore = true;
COOP_FIX("civ.boost_restore", "BUG-0773", g_fix_boost_restore,
         "civ: a boosted vehicle gets its own speed back when the mod forgets the boost while the vehicle lives");
// BUG-0876: the alarm boosted every vehicle near the city that was not its owner's, NPC nations' too (owner 0xFE):
// the army attacking the city drove faster as well
static bool g_fix_boost_players = true;
COOP_FIX("civ.boost_players", "BUG-0876", g_fix_boost_players,
         "civ: the city alarm boosts only the other players' vehicles, not NPC nations' (the attackers)");
// the vehicle still carries the boost the mod wrote (not the game's own value after a RecalcStats, not another
// vehicle at a reused address)
static bool boost_ours(void* v, const Boost& b)
{
    return exists(v) && pol_of(v) == b.pol && F<float>(v, 0x218) == b.orig * b.mult;
}

static void show_alarm(void* city, uint8_t kind, uint8_t owner)
{
    if (!city || !C.beacon)
        return;
    std::string who = owner == kShared ? "the capital" : C.sess->name_of(owner) + "'s city";
    C.beacon(city_pos(city), (kind ? "† " : "× ") + who + (kind ? " is being converted" : " is under attack"),
             20.0, 0xFFFF4040);
}

using OnAttacked_t = void(SK_THISCALL*)(void*, int, uint32_t);
static OnAttacked_t o_OnAttacked;
void SK_THISCALL h_OnAttacked(void* city, int kind, uint32_t att)
{
    o_OnAttacked(city, kind, att);
    if (!is_host() || !active() || kind > 1 || civ_rivals::active())
        return; // Rivals mode: no Together co-op alarm/speed boost
    uint8_t owner = owner_of_city(city);
    void* pc = player_civ();
    if (owner == 0xFF || (pc && att == pol_of(pc)))
        return;
    double now = H->time_seconds();
    // GD-60: 60 s per-city alarm cooldown (keeping 20 s boost duration); check find() so first alarm never skips early in boot.
    if (auto ait = g_alarm_at.find(city); ait != g_alarm_at.end() && now - ait->second < civlogic::kAlarmCooldown)
        return;
    g_alarm_at[city] = now;
    g_n.alarms++;
    int ci = host_index_of_city(city);
    net::Writer w;
    wire::civ::Alarm{(uint8_t)ci, (uint8_t)kind, owner}.write(w);
    C.sess->broadcast_reliable(net::MSG_CIV_ALARM, w);
    show_alarm(city, (uint8_t)kind, owner);
    if (C.notice) {
        if (owner == kShared) {
            C.notice(kind ? i18n::tr("the capital is being converted: help!")
                          : i18n::tr("the capital is under attack: help!"));
        } else {
            char b[200];
            snprintf(b, sizeof b,
                     kind ? i18n::tr("%s's city is being converted: help!")
                          : i18n::tr("%s's city is under attack: help!"),
                     C.sess->name_of(owner).c_str());
            C.notice(b);
        }
    }
    // GD-60: combat/armed vehicles (not economic traders) within 600 m rush faster for 20 s:
    // +50% (1.5x) for teammates / shared capital, +25% (1.25x) for defending city owner's own vehicles.
    net::Vec3 cp = city_pos(city);
    hv_each([&](const HvRef& x) {
        void* v = x.v;
        if (!exists(v)) // the table is rebuilt every 0.1 s: a vehicle freed meanwhile
            return;
        if (net::dist(veh_pos(v), cp) > 600.f)
            return;
        int purpose = skg::readable(v, kVPurpose + 4) ? F<int>(v, kVPurpose) : 0;
        float mult = civlogic::alarm_speed_multiplier(x.h->owner, owner, purpose, g_fix_boost_players);
        if (mult <= 0.0f)
            return;
        auto [bi, fresh] = g_boost.try_emplace(v);
        Boost& b = bi->second;
        if (fresh) { // BUG-0771: the own speed once per entry
            b.orig = F<float>(v, 0x218);
            b.pol = pol_of(v);
            b.mult = mult;
        } else if (mult > b.mult) {
            b.mult = mult;
        }
        b.until = now + civlogic::kAlarmBoostDuration;
    });
}

void boost_tick(double now)
{
    for (auto it = g_boost.begin(); it != g_boost.end();) {
        void* v = it->first;
        // BUG-0040: object_alive reads the vehicle's own memory and cannot tell a freed one: only a
        // vehicle in the game's own list is written to
        bool alive = hv_find(v) && exists(v);
        if (!alive) {
            if (g_fix_boost_restore && boost_ours(v, it->second)) { // BUG-0773: it lives, out of the table only
                F<float>(v, 0x218) = it->second.orig;
                g_n.boost_restored++;
            }
            it = g_boost.erase(it);
            continue;
        }
        if (now > it->second.until) {
            F<float>(v, 0x218) = it->second.orig; // back to its own speed
            it = g_boost.erase(it);
            continue;
        }
        float want = it->second.orig * it->second.mult; // RecalcStats rewrites it: keep it up every tick
        if (F<float>(v, 0x218) != want)
            F<float>(v, 0x218) = want;
        ++it;
    }
}

// superweapons are fired by a vote of all players
// Verified GOG 2024 0x00BF8BB0 (cCivilization::FireSuperweapon): returns void (both native callers ignore eax).
using FireSW_t = void(SK_THISCALL*)(void*, int, const float*);
static FireSW_t o_FireSW;
static bool g_sw_bypass;
CALL_GUARD("civ.sw_bypass", g_sw_bypass); // BUG-1047
// BUG-0117: the vote's weapon and target are its own (captured), not statics a second request
// overwrote
int g_sw_last_req = -1, g_sw_fired = -1; // host: last guest request, weapon type the last guest vote fired

// Call native FireSuperweapon (void) and detect deterministically whether it actually fired by observing
// the exact post-launch mutations at 0x00BF8DB1..0x00BF8E2F: mWealth (+0x98) spend, cooldown timer
// restart at (+0x490)[type] (cGameTime +0x08..+0x18), or global superweapon flag (+0x4CC) for types 2/5/8.
static bool fire_sw_checked(void* civ, int type, const float* target)
{
    if (!o_FireSW || !civ)
        return false;
    constexpr uintptr_t kCivSwTimersOff = 0x490;
    constexpr uintptr_t kCivGlobalSwUsedOff = 0x4CC;
    bool has_wealth = skg::readable(civ, kCivWealth + sizeof(float));
    float wealth_before = has_wealth ? F<float>(civ, kCivWealth) : 0.0f;
    bool has_global = skg::readable(civ, kCivGlobalSwUsedOff + 1);
    uint8_t global_before = has_global ? F<uint8_t>(civ, kCivGlobalSwUsedOff) : 0;

    void* timer_ptr = nullptr;
    uint64_t accum_before = 0, start_before = 0;
    uint8_t running_before = 0;
    if (type >= 0 && type < 12 && skg::readable(civ, kCivSwTimersOff + 8)) {
        uint32_t tb = F<uint32_t>(civ, kCivSwTimersOff);
        uint32_t te = F<uint32_t>(civ, kCivSwTimersOff + 4);
        size_t need = (size_t)(type + 1) * 32u;
        if (tb && te >= tb && (size_t)(te - tb) >= need) {
            void* tp = (void*)(uintptr_t)(tb + (uint32_t)type * 32u);
            if (skg::readable(tp, 32)) {
                timer_ptr = tp;
                accum_before = F<uint64_t>(tp, 0x08);
                start_before = F<uint64_t>(tp, 0x10);
                running_before = F<uint8_t>(tp, 0x18);
            }
        }
    }

    o_FireSW(civ, type, target);

    bool wealth_spent = false;
    if (has_wealth && skg::readable(civ, kCivWealth + sizeof(float))) {
        float wealth_after = F<float>(civ, kCivWealth);
        if (std::isfinite(wealth_before) && std::isfinite(wealth_after) && wealth_after < wealth_before - 0.5f)
            wealth_spent = true;
    }
    bool global_used = has_global && !global_before && skg::readable(civ, kCivGlobalSwUsedOff + 1) &&
                       F<uint8_t>(civ, kCivGlobalSwUsedOff) != 0;
    bool timer_started = false;
    if (timer_ptr && skg::readable(timer_ptr, 32)) {
        uint64_t accum_after = F<uint64_t>(timer_ptr, 0x08);
        uint64_t start_after = F<uint64_t>(timer_ptr, 0x10);
        uint8_t running_after = F<uint8_t>(timer_ptr, 0x18);
        if (running_after != 0 && (running_before == 0 || start_after != start_before || accum_after != accum_before))
            timer_started = true;
    }
    return wealth_spent || timer_started || global_used;
}

static bool fire_sw_impl(void* civ, int type, const float* target)
{
    if (modsdk_hooks::has_hooks(SC_HOOK_CIV_SUPERWEAPON)) {
        ScEvCivSuperweapon ev{};
        ev.struct_size = static_cast<uint32_t>(sizeof(ev));
        ev.peer_id = (C.sess && C.sess->connected()) ? static_cast<uint32_t>(C.sess->my_id()) : 0u;
        ev.weapon_type = static_cast<uint32_t>(type);
        ev.target_city_index = 0xFFFFFFFFu;
        if (target && skg::readable(target, 12))
            ev.target_pos = {target[0], target[1], target[2]};
        ev.is_host = is_host() ? 1u : 0u;
        if (modsdk_hooks::dispatch(SC_HOOK_CIV_SUPERWEAPON, &ev) == SC_HOOK_BLOCK)
            return false;
    }
    // BUG-1549 R7 / BUG-1581: in Civ Rivals, superweapons cannot target rival capitals, and rivals do not vote.
    // On a guest, always relay CMD_SUPER to host without calling native o_FireSW on the NPC-origin guest civ.
    if (civ_rivals::active() && !g_sw_bypass) {
        int fpid = civ ? civ_rivals::player_of_pol(pol_of(civ)) : -1;
        uint8_t att_pid = (fpid >= 0 && fpid < net::kMaxPlayers) ? (uint8_t)fpid : 255;
        if (civ_rivals::block_superweapon(att_pid, type, target))
            return false;
        if (is_host()) {
            float pos[3] = {target ? target[0] : 0.f, target ? target[1] : 0.f, target ? target[2] : 0.f};
            if (!civ_rivals_logic::valid_superweapon_target(type, pos))
                return false;
            bool ok = fire_sw_checked(civ, type, target);
            civ_rivals::host_broadcast_assign_now();
            return ok;
        }
        if (is_guest()) {
            float pos[3] = {target ? target[0] : 0.f, target ? target[1] : 0.f, target ? target[2] : 0.f};
            if (!civ_rivals_logic::valid_superweapon_target(type, pos))
                return false;
            net::Writer w;
            wire::civ::CmdSuper{type, {pos[0], pos[1], pos[2]}}.write(w);
            send_cmd(w);
            return false;
        }
    }
    // F3 (BUG-0768): civ.superweapon_vote off: the host's (and a guest's own) superweapon fires at once
    if (g_sw_bypass || !active() || C.sess->players().size() < 2)
        return fire_sw_checked(civ, type, target);
    if (is_host() && !settings::on(settings::kCivSwVote)) {
        g_n.sw_unvoted++;
        return fire_sw_checked(civ, type, target);
    }
    float pos[3] = {target ? target[0] : 0, target ? target[1] : 0, target ? target[2] : 0};
    if (is_guest() && !guest_holds()) // BUG-1478: a guest in another Civ world of its own fires its own
        return fire_sw_checked(civ, type, target);
    if (!civ_rivals_logic::valid_superweapon_target(type, pos))
        return false;
    if (is_guest()) { // the host asks everybody
        net::Writer w;
        wire::civ::CmdSuper{type, {pos[0], pos[1], pos[2]}}.write(w);
        send_cmd(w);
        return false;
    }
    // BUG-0117 / BUG-1722: capture stage_epoch instead of raw civ* to avoid UAF across save/editor/exit,
    // and always pass non-null p.data() because 0x00BF8C32 dereferences target unconditionally.
    std::array<float, 3> p{pos[0], pos[1], pos[2]};
    uint32_t epoch = game::stage_epoch(modes::kCiv);
    if (C.vote && C.vote(C.sess->my_id(), C.sess->name_of(C.sess->my_id()) + i18n::tr(" wants to fire a superweapon"),
                         i18n::tr("the superweapon fires"),
                         [epoch, type, p] {
                             if (!is_host() || game::mode_id() != modes::kCiv ||
                                 game::stage_epoch(modes::kCiv) != epoch)
                                 return;
                             void* live_civ = player_civ();
                             if (!live_civ)
                                 return;
                             {
                                 callguard::Hold sw_bypass(g_sw_bypass);
                                 o_FireSW(live_civ, type, p.data());
                             }
                         }))
        g_n.votes++;
    else {
        g_n.sw_refused++;
        if (C.feed)
            C.feed(i18n::tr("superweapon: another vote is running, ask again when it is over"));
    }
    return false;
}

static void SK_THISCALL h_FireSW_detour(void* civ, int type, const float* target)
{
    fire_sw_impl(civ, type, target);
}

bool SK_THISCALL h_FireSW(void* civ, int type, const float* target)
{
    return fire_sw_impl(civ, type, target);
}

// BUG-1468: a guest's superweapon is paid from its own money (civ.own_money; FireSuperweapon takes its cost from
// mWealth +0x98 itself, docs/re/civ.md): the game's own check refuses it when that money is short
static uint32_t g_sw_paid_own, g_sw_short_own; // tests
static void sw_fire_for(uint8_t from, void* pc, int type, const float* pos)
{
    civ_wallet::PayAs pay(from);
    bool fired = false;
    if (from != 0) {
        callguard::Hold suppress_cam(g_suppress_sw_camera);
        fired = fire_sw_checked(pc, type, pos);
    } else {
        fired = fire_sw_checked(pc, type, pos);
    }
    if (!pay.paying())
        return;
    (fired ? g_sw_paid_own : g_sw_short_own)++;
    if (!fired && C.sess) {
        net::Writer nw;
        nw.str8(i18n::tr("superweapon: not fired (not enough money of your own, or it cannot fire now)"));
        C.sess->send_reliable_to(from, net::MSG_NOTICE, nw);
    }
}
void host_superweapon_request(uint8_t from, net::Reader& r)
{
    wire::civ::CmdSuper sw;
    const bool ok = sw.read_body(r);
    const int type = sw.type;
    const float pos[3] = {sw.pos[0], sw.pos[1], sw.pos[2]};
    void* pc = civ_rivals::active() ? civ_rivals::civ_of_player(from) : player_civ();
    // the game's superweapon types are 0..11 (GetSuperweaponCost, docs/re/civ.md); BUG-1780 (CIV-03) rejects near-zero targeted pos
    if (!ok || !pc || !civ_rivals_logic::valid_superweapon_target(type, pos))
        return;
    if (civ_rivals::active()) {
        if (civ_rivals::block_superweapon(from, type, pos)) {
            if (C.sess) {
                net::Writer nw;
                nw.str8(i18n::tr("superweapon blocked: rival capitals are inviolable"));
                C.sess->send_reliable_to(from, net::MSG_NOTICE, nw);
            }
            return;
        }
        g_sw_last_req = type;
        if (from != 0 && civ_rivals::sw_spend_enabled()) {
            // BUG-1563: guest cCivilization has mIsPlayer == 0 on host; validate funds before firing and
            // clamp mWealth (+0x98) to before - cost with zeroed NPC budgets so native SpendMoney / NPC
            // budget refill cannot bypass funds or double-spend.
            int foreign = civ_rivals::foreign_city_count(pc);
            float cost = civ_rivals_logic::superweapon_cost(type, foreign);
            float before = civ_rivals::civ_money(pc);
            if (!civ_rivals_logic::can_afford_superweapon(before, cost)) {
                civ_rivals::record_sw_refused_funds();
                if (C.sess) {
                    char msg[128];
                    snprintf(msg, sizeof msg, i18n::tr("superweapon refused: need %.0f Sporebucks (have %.0f)"), cost,
                             before);
                    net::Writer nw;
                    nw.str8(msg);
                    C.sess->send_reliable_to(from, net::MSG_NOTICE, nw);
                }
                return;
            }
            bool fired = false;
            {
                callguard::Hold sw_bypass(g_sw_bypass);
                callguard::Hold suppress_cam(g_suppress_sw_camera);
                civ_rivals::SwToolsBorrow tools_borrow(pc);
                fired = fire_sw_checked(pc, type, pos);
            }
            if (!fired) {
                if (C.sess) {
                    net::Writer nw;
                    nw.str8(i18n::tr("superweapon: not fired (locked or cooling down)"));
                    C.sess->send_reliable_to(from, net::MSG_NOTICE, nw);
                }
                return;
            }
            g_sw_fired = type;
            civ_rivals::host_finalize_sw_spend(from, pc, before, cost);
            civ_rivals::host_notify_sw_fired(from, type); // RTS-13: start guest's local cooldown in g_isolated_sw_timers
            return;
        }
        bool fired = false;
        {
            callguard::Hold sw_bypass(g_sw_bypass);
            if (from != 0) {
                callguard::Hold suppress_cam(g_suppress_sw_camera);
                civ_rivals::SwToolsBorrow tools_borrow(pc);
                fired = fire_sw_checked(pc, type, pos);
            } else {
                civ_rivals::SwToolsBorrow tools_borrow(pc);
                fired = fire_sw_checked(pc, type, pos);
            }
        }
        if (fired) {
            g_sw_fired = type;
            civ_rivals::host_notify_sw_fired(from, type);
        }
        civ_rivals::host_broadcast_assign_now();
        return;
    }
    if (!C.vote)
        return;
    g_sw_last_req = type;
    if (!settings::on(settings::kCivSwVote)) { // F3 (BUG-0768): no vote, the guest's superweapon fires now
        {
            callguard::Hold sw_bypass(g_sw_bypass);
            g_sw_fired = type;
            sw_fire_for(from, pc, type, pos);
        }
        g_n.sw_unvoted++;
        return;
    }
    std::array<float, 3> p{pos[0], pos[1], pos[2]};
    uint32_t epoch = game::stage_epoch(modes::kCiv);
    if (C.vote(from, C.sess->name_of(from) + i18n::tr(" wants to fire a superweapon"), i18n::tr("the superweapon fires"),
               [epoch, type, p, from] {
                   if (!is_host() || game::mode_id() != modes::kCiv || game::stage_epoch(modes::kCiv) != epoch)
                       return;
                   void* live_pc = player_civ();
                   if (!live_pc)
                       return;
                   {
                       callguard::Hold sw_bypass(g_sw_bypass);
                       g_sw_fired = type;
                       sw_fire_for(from, live_pc, type, p.data());
                   }
               }))
        g_n.votes++;
    else { // tell the sender its request was not taken
        g_n.sw_refused++;
        net::Writer nw;
        nw.str8(i18n::tr("superweapon: another vote is running, ask again when it is over"));
        C.sess->send_reliable_to(from, net::MSG_NOTICE, nw);
    }
}

// ---- BUG-0484: city turrets ----
// A city's turrets (cCity +0x354, noun 0x436F342) are made by City_AddTurret 0xBE39A0 (the next free turret slot):
// the city growth 0xBE5890 buys them from the city's budget (two calls), so a guest's game, whose growth runs
// on its own copy of an NPC city, put turrets there that the host's never had (and the other way round), and
// the snapshot carried none. Now the guest's growth makes none (like its buildings, CivGrowth_*_Ret) and the
// host sends the places of one city's turrets per snapshot cycle (chunk 0xFB, when they changed and every 3 s);
// a guest adds the ones it lacks with City_AddTurret and removes the ones the host does not have (two looks in
// a row, as reconcile_buildings).
constexpr uint8_t kTurretChunk = 0xFB;
constexpr uintptr_t kCityTurrets = 0x354;
uintptr_t a_AddTurret, a_RemoveTurret, a_TurretRet1, a_TurretRet2;
AddTurret_t o_AddTurret;
static std::unordered_map<void*, std::pair<uint32_t, double>> g_turret_sent; // host: city -> hash, when
static std::unordered_map<void*, int> g_turret_seen;                          // guest: city -> mismatches in a row
static bool __fastcall h_AddTurret(void* city)
{
    uintptr_t ret = (uintptr_t)__builtin_return_address(0);
    if (!g_applying && (ret == a_TurretRet1 || ret == a_TurretRet2) &&
        ((is_guest() && game::mode_id() == modes::kCiv && !local_play()) ||
         (is_host() && (civ_rivals::is_guest_city(city) || civ_rivals::is_reserved_city(city))))) {
        g_n.turrets_blocked++;
        return false; // both growth calls ignore the result (the host's turrets come with the snapshot; R2 blocks guest-nation AI)
    }
    return o_AddTurret(city);
}
std::vector<std::pair<void*, net::Vec3>> turrets_of(void* city)
{
    std::vector<std::pair<void*, net::Vec3>> out;
    for (void* t : vec_of((uint8_t*)city + kCityTurrets)) {
        net::Vec3 p;
        if (t && game::object_position(t, p) && out.size() < 40)
            out.push_back({t, p});
    }
    return out;
}
void host_send_turrets(size_t ci, void* city, double now)
{
    if (!a_AddTurret)
        return;
    auto ts = turrets_of(city);
    uint32_t h = 2166136261u + (uint32_t)ts.size();
    for (auto& [t, p] : ts) {
        h = (h ^ pos_key(p)) * 16777619u;
        // BUG-1689: include quantized turret HP and ruin state (t+0x588+0x34 == 2) in hash so destroyed turrets sync immediately
        int hp_q = skg::readable((uint8_t*)t + 0x588 + 0x38, 4) ? (int)std::lround(F<float>(t, 0x588 + 0x38)) : 0;
        uint32_t ruin_b = (skg::readable((uint8_t*)t + 0x588 + 0x34, 4) && F<int>(t, 0x588 + 0x34) == 2) ? 1u : 0u;
        h = (h ^ ((uint32_t)hp_q * 3u + ruin_b)) * 16777619u;
    }
    auto& last = g_turret_sent[city];
    if (last.first == h && now - last.second < 3.0)
        return;
    last = {h, now};
    wire::civ::TurretChunk tc;
    tc.city_idx = (uint8_t)ci;
    tc.has_hp = true;
    tc.positions.reserve(ts.size());
    tc.hp.reserve(ts.size());
    tc.ruined.reserve(ts.size());
    for (auto& [t, p] : ts) {
        tc.positions.push_back(p);
        float hp = skg::readable((uint8_t*)t + 0x588 + 0x38, 4) ? F<float>(t, 0x588 + 0x38) : 0.0f;
        uint8_t ruined = (skg::readable((uint8_t*)t + 0x588 + 0x34, 4) && F<int>(t, 0x588 + 0x34) == 2) ? 1u : 0u;
        tc.hp.push_back(hp);
        tc.ruined.push_back(ruined);
    }
    net::Writer w;
    tc.write(w);
    for (auto& pl : C.sess->players())
        if (pl.id != 0)
            C.sess->send_unreliable_to(pl.id, net::MSG_CIV_STATE, w);
    g_n.turret_tx++;

    // BUG-1664 / BUG-1699: periodically sync city ornaments + wall style for this city when changed
    uint32_t cid = game::object_serial(city);
    auto orns = vec_of((uint8_t*)city + 0x308);
    uint32_t ws = (cid && g_wall_style_by_city.count(cid)) ? g_wall_style_by_city[cid] : 0u;
    uint32_t oh = 2166136261u ^ ws ^ (uint32_t)orns.size();
    std::vector<wire::civ::OrnamentEntry> olist;
    for (void* orn : orns) {
        net::Vec3 op{};
        if (orn && ornament_pos(orn, op)) {
            uint32_t prop = F<uint32_t>(orn, 0x22C);
            if (prop) {
                oh = (oh ^ prop ^ pos_key(op)) * 16777619u;
                if (olist.size() < 32)
                    olist.push_back({prop, op});
            }
        }
    }
    if (cid) {
        cap_city_meta_map(g_orn_sent, cid);
        auto& olast = g_orn_sent[cid];
        if (olast.first != oh || now - olast.second >= 6.0) {
            olast = {oh, now};
            net::Writer ow;
            wire::civ::OrnamentChunk{(uint8_t)ci, ws, std::move(olist)}.write(ow);
            for (auto& pl : C.sess->players())
                if (pl.id != 0)
                    C.sess->send_unreliable_to(pl.id, net::MSG_CIV_STATE, ow);
        }
    }

    // BUG-1672 (#1, #2): sync live City name, Civ name, and Anthem on change (or every 8 s)
    if (g_fix_name_anthem_sync && cid) {
        std::string cname = read_entity_name(city);
        void* cciv = skg::readable(city, kCityCiv + 4) ? F<void*>(city, kCityCiv) : nullptr;
        uint32_t cpol = cciv ? pol_of(cciv) : 0u;
        std::string vname = cciv ? read_entity_name(cciv) : std::string{};
        AnthemBlob ab;
        bool has_ant = cciv && read_civ_anthem(cciv, ab);
        uint32_t nh = 2166136261u ^ cpol;
        for (char c : cname) nh = (nh ^ (uint8_t)c) * 16777619u;
        for (char c : vname) nh = (nh ^ (uint8_t)c) * 16777619u;
        if (has_ant) nh = (nh ^ anthem_hash(ab)) * 16777619u;
        cap_city_meta_map(g_name_anthem_sent, cid);
        auto& nlast = g_name_anthem_sent[cid];
        if ((!cname.empty() || !vname.empty() || has_ant) && (nlast.first != nh || now - nlast.second >= 8.0)) {
            nlast = {nh, now};
            net::Writer nw;
            wire::civ::NameAnthemChunk{(uint8_t)ci, cpol, cname, vname, has_ant, ab}.write(nw);
            for (auto& pl : C.sess->players())
                if (pl.id != 0)
                    C.sess->send_unreliable_to(pl.id, net::MSG_CIV_STATE, nw);
        }
    }
}

static void guest_name_anthem(net::Reader& r)
{
    if (!g_fix_name_anthem_sync)
        return;
    wire::civ::NameAnthemChunk msg;
    if (!msg.read_body(r) || game::mode_id() != modes::kCiv || local_play())
        return;
    const uint8_t ci = msg.city_idx;
    const uint32_t cpol = msg.cpol;
    const std::string& cname = msg.city_name;
    const std::string& vname = msg.civ_name;
    const bool has_ant = msg.has_anthem;
    const AnthemBlob& ab = msg.anthem;
    void* city = ci < g_host_cities.size() ? g_host_cities[ci] : nullptr;
    if (!city || !city_listed(city) || planner_holds(city) || planner_send_holds(city))
        return;
    callguard::Hold applying(g_applying);
    if (!cname.empty())
        write_entity_name(city, cname);
    void* cciv = cpol && a_CivByPol ? thiscall<void*>(a_CivByPol, nm(), cpol)
                                    : (skg::readable(city, kCityCiv + 4) ? F<void*>(city, kCityCiv) : nullptr);
    if (cciv) {
        if (!vname.empty())
            write_entity_name(cciv, vname);
        if (has_ant)
            apply_civ_anthem(cciv, ab);
    }
}

static void guest_ornaments(net::Reader& r)
{
    wire::civ::OrnamentChunk chunk;
    if (!chunk.read_body(r))
        return;
    const uint8_t ci = chunk.city_idx;
    const uint32_t ws = chunk.wall_style;
    using OEntry = wire::civ::OrnamentEntry;
    std::vector<OEntry> want = std::move(chunk.entries);
    void* city = ci < g_host_cities.size() ? g_host_cities[ci] : nullptr;
    if (!city || !city_listed(city) || local_play() || planner_holds(city) || planner_send_holds(city) ||
        game::mode_id() != modes::kCiv)
        return;
    // BUG-1700: defer wall rebuilds and ornament creation/removal out of Present via run_outside_frame.
    game::LiveRef city_ref = game::live_ref(city, 0x018C43E8u);
    if (!city_ref)
        return;
    uint32_t epoch = game::stage_epoch(modes::kCiv);
    auto do_apply = [city_ref, epoch, ws, want = std::move(want)]() {
        if (!is_guest() || local_play() || game::mode_id() != modes::kCiv ||
            game::stage_epoch(modes::kCiv) != epoch)
            return;
        void* live_city = game::live(city_ref);
        if (!live_city || !city_listed(live_city) || planner_holds(live_city) || planner_send_holds(live_city))
            return;
        callguard::Hold applying(g_applying);
        uint32_t cid = game::object_serial(live_city);
        if (ws && (!cid || !g_wall_style_by_city.count(cid) || g_wall_style_by_city[cid] != ws))
            apply_wall_style_on_city(live_city, ws);
        auto local = vec_of((uint8_t*)live_city + 0x308);
        std::vector<bool> used(local.size(), false);
        std::vector<OEntry> missing;
        for (const auto& w : want) {
            bool found = false;
            for (size_t k = 0; k < local.size() && !found; k++) {
                net::Vec3 lp{};
                if (!used[k] && local[k] && ornament_pos(local[k], lp) && F<uint32_t>(local[k], 0x22C) == w.prop &&
                    net::dist(lp, w.pos) < 0.5f) {
                    used[k] = found = true;
                }
            }
            if (!found)
                missing.push_back(w);
        }
        std::vector<net::Vec3> extra_pos;
        for (size_t k = 0; k < local.size(); k++) {
            net::Vec3 lp{};
            if (!used[k] && local[k] && ornament_pos(local[k], lp))
                extra_pos.push_back(lp);
        }
        for (const auto& ep : extra_pos)
            remove_ornament_near(live_city, ep);
        for (const auto& m : missing)
            add_ornament_in_city(live_city, m.prop, m.pos);
    };
    if (!sk_post_outside_frame(H, std::move(do_apply)))
        do_apply();
}
static int find_free_turret_slot_near(void* city, const net::Vec3& p)
{
    if (!city || !skg::readable((uint8_t*)city + 0x4B4 + 0x50, 8))
        return -1;
    uint8_t* sb = F<uint8_t*>(city, 0x4B4 + 0x50);
    uint8_t* se = F<uint8_t*>(city, 0x4B4 + 0x54);
    if (!sb || se <= sb || (se - sb) > 32 * 0x18)
        return -1;
    int n = (int)((se - sb) / 0x18);
    int best = -1;
    float best_d = 6.5f;
    for (int i = 0; i < n; i++) {
        uint8_t* slot = sb + i * 0x18;
        if (!skg::readable(slot, 0x18) || slot[0] != 0)
            continue;
        net::Vec3 sp{F<float>(slot, 0x0C), F<float>(slot, 0x10), F<float>(slot, 0x14)};
        float d = net::dist(sp, p);
        if (d < best_d) {
            best_d = d;
            best = i;
        }
    }
    return best;
}

static void guest_turrets(net::Reader& r)
{
    wire::civ::TurretChunk chunk;
    if (!chunk.read_body(r))
        return;
    const uint8_t ci = chunk.city_idx;
    std::vector<net::Vec3> hp = std::move(chunk.positions);
    const bool have_hp = chunk.has_hp;
    std::vector<float> hhp = std::move(chunk.hp);
    std::vector<uint8_t> hruin = std::move(chunk.ruined);
    g_n.turret_rx++;
    void* city = ci < g_host_cities.size() ? g_host_cities[ci] : nullptr;
    if (!a_AddTurret || !city || local_play() || planner_holds(city) || turret_send_holds(city) ||
        game::mode_id() != modes::kCiv)
        return;
    // BUG-1728: defer turret damage/repair/removal/creation out of Present via run_outside_frame with LiveRef + epoch.
    game::LiveRef city_ref = game::live_ref(city, 0x018C43E8u);
    if (!city_ref)
        return;
    uint32_t epoch = game::stage_epoch(modes::kCiv);
    auto do_apply = [city_ref, epoch, hp = std::move(hp), have_hp, hhp = std::move(hhp),
                     hruin = std::move(hruin)]() {
        if (!is_guest() || local_play() || game::mode_id() != modes::kCiv ||
            game::stage_epoch(modes::kCiv) != epoch)
            return;
        void* live_city = game::live(city_ref);
        if (!live_city || !city_listed(live_city) || planner_holds(live_city) || turret_send_holds(live_city))
            return;
        auto local = turrets_of(live_city);
        std::vector<bool> used(local.size(), false);
        std::vector<net::Vec3> missing_pos;
        static const float zero[3] = {0, 0, 0};
        for (size_t i = 0; i < hp.size(); i++) {
            const auto& p = hp[i];
            int match_k = -1;
            float best_d = 6.f;
            for (size_t k = 0; k < local.size(); k++) {
                if (used[k])
                    continue;
                float d = net::dist(local[k].second, p);
                if (d < best_d) {
                    best_d = d;
                    match_k = (int)k;
                }
            }
            if (match_k >= 0) {
                used[(size_t)match_k] = true;
                if (have_hp) {
                    void* t = local[(size_t)match_k].first;
                    if (t && skg::readable((uint8_t*)t + 0x588 + 0x3C, 4)) {
                        int& state = F<int>(t, 0x588 + 0x34);
                        float& cur_hp = F<float>(t, 0x588 + 0x38);
                        bool want_ruin = hruin[i] != 0;
                        if (want_ruin && state != 2 && (o_TTakeDamage || a_CombatantDamage)) {
                            callguard::Hold applying(g_applying);
                            // BUG-2032: Call cTurret::TakeDamage (o_TTakeDamage) rather than base CombatantDamage
                            // so ruined turrets play their ruin/smoke/explosion visuals on Guest.
                            if (o_TTakeDamage)
                                o_TTakeDamage((uint8_t*)t + 0x588, cur_hp + 10.f, 0xFFFFFFFFu, 0, zero, nullptr);
                            else
                                thiscall<int>(a_CombatantDamage, (uint8_t*)t + 0x588, cur_hp + 10.f, 0xFFFFFFFFu, 0,
                                              (const float*)zero, (void*)nullptr);
                        } else if (!want_ruin && state == 2) {
                            callguard::Hold applying(g_applying);
                            vcall<void>((uint8_t*)t + 0x588, 0x2C / 4, 0);
                            if (std::isfinite(hhp[i]) && hhp[i] > 0.0f)
                                cur_hp = hhp[i];
                        } else if (!want_ruin && std::isfinite(hhp[i]) && hhp[i] >= 0.0f &&
                                   std::fabs(cur_hp - hhp[i]) > 1.f) {
                            cur_hp = hhp[i];
                        }
                    }
                }
            } else {
                missing_pos.push_back(p);
            }
        }
        std::vector<void*> extra;
        for (size_t k = 0; k < local.size(); k++)
            if (!used[k])
                extra.push_back(local[k].first);
        int& seen = g_turret_seen[live_city];
        if (missing_pos.empty() && extra.empty()) {
            seen = 0;
            return;
        }
        if (++seen < 2)
            return;
        seen = 0;
        callguard::Hold applying(g_applying);
        for (void* t : extra) {
            thiscall<void>(a_RemoveTurret, live_city, t, 0);
            g_n.turrets_removed++;
        }
        // BUG-1690 / BUG-1722: CivCity_PlaceTurretSlot & City_AddTurret return bool in AL (upper 24 bits dirty).
        for (const auto& mp : missing_pos) {
            int slot_idx = a_PlaceTurretSlot ? find_free_turret_slot_near(live_city, mp) : -1;
            bool placed = false;
            if (slot_idx >= 0 && a_PlaceTurretSlot)
                placed = thiscall<uint8_t>(a_PlaceTurretSlot, live_city, slot_idx) != 0;
            if (!placed)
                placed = o_AddTurret(live_city);
            if (placed)
                g_n.turrets_added++;
        }
    };
    if (!sk_post_outside_frame(H, std::move(do_apply)))
        do_apply();
}

// BUG-1726: apply Host's authoritative per-city specialties (kSpecialtyChunk 0xF4, chunks=0) to all cities on Guest.
static void guest_specialty_chunk(net::Reader& r)
{
    wire::civ::SpecialtyChunk chunk;
    if (!chunk.read_body(r) || !is_guest() || local_play() || game::mode_id() != modes::kCiv || !a_SetSpecialty)
        return;
    std::vector<uint8_t> specs = std::move(chunk.specs);
    uint32_t epoch = game::stage_epoch(modes::kCiv);
    auto do_apply = [epoch, specs = std::move(specs)]() {
        if (!is_guest() || local_play() || game::mode_id() != modes::kCiv ||
            game::stage_epoch(modes::kCiv) != epoch || !a_SetSpecialty)
            return;
        for (size_t i = 0; i < specs.size() && i < g_host_cities.size(); i++) {
            uint8_t want = specs[i];
            if (want > 2)
                continue;
            void* city = g_host_cities[i];
            if (!city || !city_listed(city) || planner_holds(city) || !skg::readable(city, kCitySpecialty + 4))
                continue;
            if (F<int>(city, kCitySpecialty) != (int)want) {
                callguard::Hold applying(g_applying);
                thiscall<void>(a_SetSpecialty, city, (int)want, 0);
            }
        }
    };
    if (!sk_post_outside_frame(H, std::move(do_apply)))
        do_apply();
}

bool save_filter(void* o, uint32_t noun);
void save_start();
void save_end();
// BUG-0549: a guest's mirror vehicle drawn at scale 10 where the host's vehicle has 0.81 (play_civ detector
// `Civilization:scale:vehicle`). The guest's game itself gives the mirror the 10: the model-ready handler of the
// vehicle (0xCA76B0, message 0x2B978C46) runs 0xCA40B0, which sets loco SetScale(10.0) (return address 0xCA41DA,
// loco vtable 0x1474BE8) when it finds its ground object; the host's vehicle never took that path (the
// BUG-0485 diagnostic logged the caller on guests only). The vehicle's scale is a replicated field now
// (fields.h, the class of BUG-0461 / BUG-0475): the host sends its vehicles' scale, a guest's mirror that
// differs gets it.
static const fields::Field kVehFields[] = {fields::kScale};
static void veh_each(void (*cb)(uint16_t, void*, void*), void* u)
{
    auto alive = all_vehicles();
    for (void* v : alive) {
        HvRef it = hv_find(v);
        if (it && it.id)
            cb(it.id, v, u);
    }
}
static uint64_t g_veh_live_frame = ~0ull;
static std::unordered_set<void*> g_veh_live;
void* veh_mirror(uint16_t id)
{
    GvRef it = gv_find(id);
    if (!it || !it.v)
        return nullptr;
    if (H->frame_index() != g_veh_live_frame) {
        g_veh_live_frame = H->frame_index();
        g_veh_live.clear();
        for (void* v : all_vehicles())
            g_veh_live.insert(v);
    }
    if (!g_veh_live.count(it.v))
        return nullptr;
    if (g_veh_lifetime_fix && !gv_ok(it)) // (BUG-0951 / BUG-2006)
        return nullptr;
    return it.v;
}

bool init(const SkHost* host, SkMod* mod, Ctx ctx)
{
    H = host;
    M = mod;
    C = std::move(ctx);
    struct {
        uintptr_t* a;
        const char* n;
    } syms[] = {
        {&a_GetAllCivs, "Simulator::cGameNounManager::GetAllCivilizations"},
        {&a_GetAllCities, "Simulator::cGameNounManager::GetAllCities"},
        {&a_GetAllVehicles, "Simulator::cGameNounManager::GetAllVehicles"},
        {&a_CivByPol, "Simulator::cGameNounManager::GetCivilizationByPoliticalID"},
        {&a_PlayerCiv, "Simulator::cGameNounManager::GetPlayerCivilization"},
        {&a_GetMoney, "Simulator::cCivilization::GetMoney"},
        {&a_SpendMoney, "Simulator::cCivilization::SpendMoney"},
        {&a_CreateVehicle, "Simulator::cCivilization::CreateVehicle"},
        {&a_SlotsLeft, "Simulator::cCivilization::VehicleSlotsLeft"},
        {&a_VehicleCost, "Simulator::cCivilization::GetVehicleCost"},
        {&a_DesignKey, "Simulator::cCivilization::GetDesignKey"},
        {&a_DesignId, "Simulator::VehicleDesignId"},
        {&a_SpawnVehicle, "Simulator::cCity::SpawnVehicle"},
        {&a_AddBuilding, "Simulator::cCity::AddBuilding"},
        {&a_SetBuildingModel, "Simulator::cCity::SetBuildingModel"},
        {&a_SnapToSlot, "Simulator::cCity::SnapBuildingToSlot"},
        {&a_ChangeOwner, "Simulator::cCity::ChangeOwner"},
        {&a_Capture, "Simulator::cCity::Capture"},
        {&a_SetOrder, "Simulator::cVehicle::SetOrder"},
        {&a_SetMoveOrder, "Simulator::cVehicle::SetMoveOrder"},
        {&a_OrderStamp, "Simulator::cVehicle::OrderStamp"},
        {&a_Die, "Simulator::cVehicle::Die"},
        {&a_SetSelected, "Simulator::cVehicle::SetIsSelected"},
        {&a_PushEvent, "Simulator::cVehicle::PushEvent"},
        {&a_BTTick, "Simulator::BehaviorTreeTickGeneric"},
        {&a_CreateInstance, "Simulator::cGameNounManager::CreateInstance"},
        {&a_UIMessage, "UI::RolloverCivCity::HandleUIMessage"},
        {&a_CreateBuilding, "Simulator::cCity::CreateBuilding"},
        {&a_NodeClaim, "Simulator::cCommodityNode::Claim"},
        {&a_NodeUnclaim, "Simulator::cCommodityNode::Unclaim"},
        {&a_SetCapture, "Simulator::cCity::SetCaptureProgress"},
        {&a_SpawnNextCity, "Simulator::cCivExpansion::SpawnNextCity"},
        {&a_ExpansionGet, "Simulator::cCivExpansion::Get"},
        {&a_CinematicMgr, "Simulator::cCinematicManager::Get"},
        {&a_DestroyBuilding, "Simulator::cCity::DestroyBuilding"},
        {&a_CombatantDamage, "Simulator::cCombatant::TakeDamage"},
        {&a_AddMoney, "Simulator::cCivilization::AddMoney"},
        {&a_VehicleVt, "Simulator::cVehicle::vftable"},
        {&a_PlannerAddBuildingRet, "SporeCoop::CityPlanner_AddBuilding_Ret"},
        {&a_GrowthRetBudget, "SporeCoop::CivGrowth_Budget_Ret"},
        {&a_GrowthRetNew, "SporeCoop::CivGrowth_New_Ret"},
    };
    g_ok = true;
    for (auto& s : syms)
        if (!(*s.a = H->sym(s.n))) {
            H->log(M, SK_WARN, "civ: missing symbol %s", s.n);
            g_ok = false;
        }
    if (!g_ok)
        return false;
    H->hook_create(M, (void*)a_BTTick, (void*)h_BT, (void**)&o_BT);
    a_WriteCityData = H->sym("SporeCoop::City_WriteCityData"); // optional (BUG-0901, GOG 2024)
    a_LayoutClearObject = H->sym("SporeCoop::Layout_ClearObject"); // optional (BUG-1690)
    a_CitySetPartsOwner = H->sym("SporeCoop::City_SetPartsOwner"); // optional (BUG-1690)
    a_PlaceTurretSlot = H->sym("SporeCoop::CivCity_PlaceTurretSlot"); // optional (BUG-1690)
    a_VehicleSellRet = H->sym("SporeCoop::VehicleSell_WorldUI_Ret"); // optional (BUG-1690)
    a_ClearOrders = H->sym("SporeCoop::Vehicle_ClearOrders"); // optional (BUG-1689)
    a_CityAddOrnament = H->sym("SporeCoop::City_AddOrnament"); // optional (BUG-1664)
    a_CityPlaceInLayout = H->sym("SporeCoop::City_PlaceInLayout"); // optional (BUG-1664)
    a_OrnamentSetModel = H->sym("SporeCoop::cOrnament_SetModel"); // optional (BUG-1664)
    a_CityRebuildWalls = H->sym("SporeCoop::City_RebuildWalls"); // optional (BUG-1664)
    a_TurretRepairCost = H->sym("SporeCoop::Turret_GetRepairCost"); // optional (BUG-1640)
    a_CityCaptureFromTalk = H->sym("SporeCoop::cCity_CaptureFromTalk"); // optional (BUG-1640)
    a_CityMusicLoadState = H->sym("SporeCoop::CityMusic_LoadState"); // optional (BUG-1672)
    a_GetPlayerEmpire = H->sym("Simulator::GetPlayerEmpire"); // optional (BUG-1672)
    a_StrAssign = H->sym("wstring_copy"); // optional (BUG-1672)
    a_CanBuyCity = H->sym("Simulator::cCity::CanBuyCity"); // BUG-1723: authoritative CMD_BUYCITY validation
    a_GetBuyPrice = H->sym("Simulator::cCity::GetBuyPrice"); // BUG-1723: authoritative CMD_BUYCITY price
    a_NodeStartClaiming = H->sym("SporeCoop::cCommodityNode_StartClaiming"); // BUG-2043
    a_NodeCancelClaiming = H->sym("SporeCoop::cCommodityNode_CancelClaiming"); // BUG-2043
    a_CivUIAddVehicle = H->sym("SporeCoop::cCivUI_AddVehicleToRoster"); // BUG-2044
    a_CivUIUpdateOrderIcon = H->sym("SporeCoop::cCivUI_UpdateVehicleOrderIcon"); // BUG-2044
    a_CombatantShowRollover = H->sym("SporeCoop::Combatant_ShowRollover"); // BUG-2045
    a_ShowRolloverForDuration = H->sym("SporeCoop::ShowRolloverForDuration"); // BUG-2045
    a_GameCivGet = H->sym("SporeCoop::GameCiv_Get"); // BUG-2044 / BUG-2046
    a_GameCivShowPlanetWon = H->sym("SporeCoop::GameCiv_ShowPlanetWon"); // BUG-2046
    a_GameCivIsPlanetOwned = H->sym("SporeCoop::GameCiv_IsPlanetOwned"); // BUG-2046
    a_PlayerDiff = H->sym("SporeCoop::cPlayer_DifficultyLevel");         // P1-31 (EP1 0x00C755C0)
    {
        // P1-31: Verified EP1 dc04aee5 cCivModeStrategy::GetBuildingSellRefundRatio (0x00CF7BB0),
        // ASLR-rebased via H->rebase with 19-byte relative-call prologue verification.
        static constexpr uint8_t kSellMultPrologue[19] = {
            0xE8, 0x4B, 0x58, 0xE4, 0xFF, 0x8B, 0xC8, 0xE8, 0x84, 0x01,
            0x27, 0x00, 0x8B, 0xC8, 0xE8, 0xFD, 0xD9, 0xF7, 0xFF};
        uintptr_t cand = H->rebase(0x00CF7BB0u);
        if (skg::readable((const void*)cand, sizeof(kSellMultPrologue)) &&
            std::memcmp((const void*)cand, kSellMultPrologue, sizeof(kSellMultPrologue)) == 0) {
            a_SellRefundMult = cand;
        }
    }
    // Pass 2 (#280 VA-P1-07): Resolve cCityDisplayStrategy::RemoveVehicle (EP1 dc04aee5 0x00CEAFF0, ret 4).
    {
        static constexpr uint8_t kRemVehPrologue[16] = {
            0x83, 0xEC, 0x08, 0x57, 0x8B, 0xF9, 0xE8, 0x15, 0x09, 0xE7, 0xFF, 0x3D, 0x04, 0x4C, 0x65, 0x01};
        uintptr_t cand = H->rebase(0x00CEAFF0u);
        if (skg::readable((const void*)cand, sizeof(kRemVehPrologue)) &&
            std::memcmp((const void*)cand, kRemVehPrologue, sizeof(kRemVehPrologue)) == 0) {
            a_CivUIRemoveVehicle = cand;
        }
    }
    // Pass 2 (#302 #6): Resolve cSPPieMenu_HideUTFMenu (EP1 dc04aee5 0x00B7C960, __cdecl void(int)).
    {
        uintptr_t cand = H->rebase(0x00B7C960u);
        const uint8_t* b = (const uint8_t*)cand;
        if (skg::readable(b, 13) && b[0] == 0x8B && b[1] == 0x0D &&
            *(const uint32_t*)(b + 2) == (uint32_t)H->rebase(0x0168817Cu) && b[6] == 0x53 && b[7] == 0x33 &&
            b[8] == 0xDB && b[9] == 0x3B && b[10] == 0xCB && b[11] == 0x74 && b[12] == 0x44) {
            a_PieMenuHideUTF = cand;
        }
    }
    // Pass 2 (#302 #27): Resolve cVehicle::GetTarget (EP1 dc04aee5 0x00CA7360, __thiscall void**()).
    {
        uintptr_t cand = H->rebase(0x00CA7360u);
        const uint8_t* b = (const uint8_t*)cand;
        static constexpr uint8_t kVehTgtHead[10] = {0xB8, 0x01, 0x00, 0x00, 0x00, 0x56, 0x8B, 0xF1, 0x84, 0x05};
        if (skg::readable(b, 16) && std::memcmp(b, kVehTgtHead, sizeof(kVehTgtHead)) == 0 &&
            *(const uint32_t*)(b + 10) == (uint32_t)H->rebase(0x01699AF8u) && b[14] == 0x75 && b[15] == 0x1D) {
            a_VehGetTarget = cand;
        }
    }
    // Pass 2 (#302 #5): Hook Advance-to-Space click handler (EP1 dc04aee5 0x00CF82C0, plain ret).
    {
        static constexpr uint8_t kAdvSpacePrologue[20] = {
            0x81, 0xEC, 0x90, 0x00, 0x00, 0x00, 0x56, 0x57, 0xE8, 0x33,
            0x51, 0xE4, 0xFF, 0x8B, 0xC8, 0xE8, 0xBC, 0xDC, 0xE2, 0xFF};
        uintptr_t cand = H->rebase(0x00CF82C0u);
        if (skg::readable((const void*)cand, sizeof(kAdvSpacePrologue)) &&
            std::memcmp((const void*)cand, kAdvSpacePrologue, sizeof(kAdvSpacePrologue)) == 0) {
            H->hook_create(M, (void*)cand, (void*)h_AdvanceToSpace, (void**)&o_AdvanceToSpace);
        }
    }
    // Pass 2 (#320 #6): Hook cCity::MilitaryCapture (EP1 0x00BE9AD0, ret 4) & ReligiousCapture (EP1 0x00BEAB80, plain ret).
    {
        static constexpr uint8_t kMilCapPrologue[17] = {
            0x51, 0x56, 0x8B, 0xF1, 0x8B, 0x8E, 0x90, 0x05, 0x00, 0x00, 0x8B, 0x01, 0x8B, 0x50, 0x4C, 0xFF, 0xD2};
        uintptr_t cand = H->rebase(0x00BE9AD0u);
        if (skg::readable((const void*)cand, sizeof(kMilCapPrologue)) &&
            std::memcmp((const void*)cand, kMilCapPrologue, sizeof(kMilCapPrologue)) == 0) {
            H->hook_create(M, (void*)cand, (void*)h_MilitaryCapture, (void**)&o_MilitaryCapture);
        }
    }
    {
        static constexpr uint8_t kRelCapPrologue[18] = {
            0x51, 0x55, 0x8B, 0xE9, 0x56, 0x8B, 0xB5, 0x54, 0x07, 0x00, 0x00, 0x89, 0x74, 0x24, 0x08, 0x83, 0xFE, 0xFF};
        uintptr_t cand = H->rebase(0x00BEAB80u);
        if (skg::readable((const void*)cand, sizeof(kRelCapPrologue)) &&
            std::memcmp((const void*)cand, kRelCapPrologue, sizeof(kRelCapPrologue)) == 0) {
            H->hook_create(M, (void*)cand, (void*)h_ReligiousCapture, (void**)&o_ReligiousCapture);
        }
    }
    // Pass 2 (#302 #27): Hook cCommodityNode::TakeDamage (EP1 0x00BFFC10, ret 0x14) & OfferToBuyCityOrder_Tick (EP1 0x00DCA740).
    {
        static constexpr uint8_t kNodeDmgPrologue[17] = {
            0x81, 0xEC, 0xA0, 0x00, 0x00, 0x00, 0x55, 0x56, 0x8B, 0xB4, 0x24, 0xBC, 0x00, 0x00, 0x00, 0x8B, 0xE9};
        uintptr_t cand = H->rebase(0x00BFFC10u);
        if (skg::readable((const void*)cand, sizeof(kNodeDmgPrologue)) &&
            std::memcmp((const void*)cand, kNodeDmgPrologue, sizeof(kNodeDmgPrologue)) == 0) {
            H->hook_create(M, (void*)cand, (void*)h_NodeTakeDamage, (void**)&o_NodeTakeDamage);
        }
    }
    {
        static constexpr uint8_t kBuyGeyserPrologue[16] = {
            0x51, 0x57, 0xE8, 0xC9, 0x11, 0xD9, 0xFF, 0x8B, 0x7C, 0x24, 0x0C, 0x3D, 0x04, 0x4C, 0x65, 0x01};
        uintptr_t cand = H->rebase(0x00DCA740u);
        if (skg::readable((const void*)cand, sizeof(kBuyGeyserPrologue)) &&
            std::memcmp((const void*)cand, kBuyGeyserPrologue, sizeof(kBuyGeyserPrologue)) == 0) {
            H->hook_create(M, (void*)cand, (void*)h_OfferToBuyGeyser, (void**)&o_OfferToBuyGeyser);
        }
    }
    if (a_CivUIAddVehicle)
        H->hook_create(M, (void*)a_CivUIAddVehicle, (void*)h_CivUIAddVehicle, (void**)&o_CivUIAddVehicle);
    if (a_CivUIUpdateOrderIcon)
        H->hook_create(M, (void*)a_CivUIUpdateOrderIcon, (void*)h_CivUIUpdateOrderIcon, (void**)&o_CivUIUpdateOrderIcon);
    if (a_WriteCityData)
        H->hook_create(M, (void*)a_WriteCityData, (void*)h_WriteCityData, (void**)&o_WriteCityData);
    a_PlannerMoneyAddRet = H->sym("SporeCoop::CommunityEditor_Money_AddRet"); // optional (BUG-1532, GOG 2024)
    if (uintptr_t kg = H->sym("SporeCoop::Vehicle_KeepOnValidGround")) // optional (BUG-0186, GOG 2024)
        H->hook_create(M, (void*)kg, (void*)h_KeepGround, (void**)&o_KeepGround);
    H->hook_create(M, (void*)a_SetSelected, (void*)h_SetSelected, (void**)&o_SetSelected);
    H->hook_create(M, (void*)a_SetOrder, (void*)h_SetOrder, (void**)&o_SetOrder);
    H->hook_create(M, (void*)a_SetMoveOrder, (void*)h_SetMoveOrder, (void**)&o_SetMoveOrder);
    H->hook_create(M, (void*)a_UIMessage, (void*)h_UIMessage, (void**)&o_UIMessage);
    H->hook_create(M, (void*)a_AddBuilding, (void*)h_AddBuilding, (void**)&o_AddBuilding);
    H->hook_create(M, (void*)a_Capture, (void*)h_Capture, (void**)&o_Capture);
    if (a_CityCaptureFromTalk) // P0-15: guard cCity::ForceChange before it wipes follower maps
        H->hook_create(M, (void*)a_CityCaptureFromTalk, (void*)h_CityCaptureFromTalk, (void**)&o_CityCaptureFromTalk);
    if (uintptr_t cb = H->sym("SporeCoop::cCity_Buy")) // BUG-0877 (optional)
        H->hook_create(M, (void*)cb, (void*)h_CityBuy, (void**)&o_CityBuy);
    { // BUG-0982 (optional)
        uintptr_t ns = H->sym("SporeCoop::GameCiv_CaptureNeedsSpecialty"), cl = H->sym("SporeCoop::cCity_MessageListener");
        a_ShowSpecialtyBox = H->sym("SporeCoop::cCity_ShowSpecialtyBox");
        a_SetSpecialty = H->sym("SporeCoop::cCity_SetSpecialty");
        a_TimeMgr = H->sym("Simulator::cGameTimeManager::Get");
        a_TimeResume = H->sym("Simulator::cGameTimeManager::Resume");
        if (ns && cl && a_ShowSpecialtyBox && a_SetSpecialty) {
            H->hook_create(M, (void*)ns, (void*)h_NeedsSpecialty, (void**)&o_NeedsSpecialty);
            H->hook_create(M, (void*)cl, (void*)h_CityListener, (void**)&o_CityListener);
        }
    }
    H->hook_create(M, (void*)a_CreateBuilding, (void*)h_CreateBuilding, (void**)&o_CreateBuilding);
    H->hook_create(M, (void*)a_SpawnNextCity, (void*)h_SpawnNextCity, (void**)&o_SpawnNextCity);
    H->hook_create(M, (void*)a_AddMoney, (void*)h_AddMoney, (void**)&o_AddMoney);
    H->hook_create(M, (void*)a_SpendMoney, (void*)h_SpendMoney, (void**)&o_SpendMoney); // BUG-1581: diplo gift tracking
    H->hook_create(M, (void*)a_SlotsLeft, (void*)h_SlotsLeft, (void**)&o_SlotsLeft);    // BUG-1581: guest rival vehicle cap
    g_passive_income_ret[0] = H->sym("SporeCoop::CivIncome_AddMoney_Ret"); // BUG-1236 (docs/re/civ.md#civ-income-addmoney)
    g_passive_income_ret[1] = H->sym("SporeCoop::CivTrade_CityAddMoney_Ret");
    g_passive_income_ret[2] = H->sym("SporeCoop::CivTrade_TraderAddMoney_Ret");
    {
        static const char* rets[6] = {"SporeCoop::CivAI_CityTick_SpawnVehicle_Ret", "SporeCoop::CivAI_CityOrders_SpawnVehicle_Ret",
                                      "SporeCoop::CivAI_BF9960_SpawnVehicle_Ret", "SporeCoop::CivAI_BF9FB0_SpawnVehicle_Ret",
                                      "SporeCoop::CivAI_BFA7A0_SpawnVehicle_Ret", "SporeCoop::CivAI_BFB160_SpawnVehicle_Ret"};
        for (int i = 0; i < 6; i++)
            g_ai_spawn_ret[i] = H->sym(rets[i]);
    }
    H->hook_create(M, (void*)a_SpawnVehicle, (void*)h_SpawnVehicle, (void**)&o_SpawnVehicle);
    // co-op mechanics (optional: a missing symbol only disables that mechanic)
    struct Opt {
        const char* name;
        void* hook;
        void** orig;
    } opts[] = {
        {"Simulator::cBuilding::TakeDamage", (void*)h_BTakeDamage, (void**)&o_BTakeDamage},
        {"Simulator::cCityHall::TakeDamage", (void*)h_HallTakeDamage, (void**)&o_HallTakeDamage},
        {"Simulator::cTurret::TakeDamage", (void*)h_TTakeDamage, (void**)&o_TTakeDamage},
        {"Simulator::cVehicle::TakeDamage", (void*)h_VTakeDamage, (void**)&o_VTakeDamage}, // BUG-0477
        {"Simulator::cCity::AddCaptureDamage", (void*)h_AddCapture, (void**)&o_AddCapture},
        {"Simulator::cCity::ConvertCitizens", (void*)h_Convert, (void**)&o_Convert},
        {"Simulator::cCity::OnAttacked", (void*)h_OnAttacked, (void**)&o_OnAttacked},
        {"Simulator::cCivilization::FireSuperweapon", (void*)h_FireSW_detour, (void**)&o_FireSW},
    };
    for (auto& o : opts)
        if (uintptr_t a = H->sym(o.name))
            H->hook_create(M, (void*)a, o.hook, o.orig);
    if (uintptr_t a = H->sym("SporeCoop::CivAI_WealthToBudgets")) // BUG-1461 (optional)
        H->hook_create(M, (void*)a, (void*)h_WealthToBudgets, (void**)&o_WealthToBudgets);
    // BUG-0484 (optional): the turret growth of a guest's cities, the host's turrets
    a_AddTurret = H->sym("SporeCoop::City_AddTurret");
    a_RemoveTurret = H->sym("SporeCoop::City_RemoveTurret");
    a_TurretRet1 = H->sym("SporeCoop::CivGrowth_Turret_Ret1");
    a_TurretRet2 = H->sym("SporeCoop::CivGrowth_Turret_Ret2");
    if (a_AddTurret && a_RemoveTurret && a_TurretRet1 && a_TurretRet2)
        H->hook_create(M, (void*)a_AddTurret, (void*)h_AddTurret, (void**)&o_AddTurret);
    else
        a_AddTurret = 0;
    if (uintptr_t di = H->sym("Simulator::cGameNounManager::DestroyInstance")) { // BUG-0539
        gamefixes::set_destroy_listener(on_destroy_instance); // BUG-0623: gamefixes owns the hook
        a_DestroyInst = di;
    }
    a_ToolMouseUp = H->sym("Simulator::cToolManager::OnMouseUp"); // BUG-0530 (optional)
    if (a_ToolMouseUp)
        H->hook_create(M, (void*)a_ToolMouseUp, (void*)h_ToolMouseUp, (void**)&o_ToolMouseUp);
    a_FireTool = H->sym("Simulator::cToolManager::FireTool"); // BUG-0477 (optional)
    a_ToolMgrGet = H->sym("Simulator::cToolManager::Get");
    sw_fx_init(); // BUG-1664: broadcast all 12 superweapon visual FX to guests
    savestrip::add_filter(save_filter); // BUG-0470
    savestrip::add_save_hooks(save_start, save_end);
    own_designs_init(); // BUG-1274
    influence_init(); // BUG-1285, BUG-1286, BUG-1287 (optional)
    // the city planner (BUG-0491, BUG-0493; GOG 2024 symbols, optional)
    a_DestroyInstance = H->sym("Simulator::cGameNounManager::DestroyInstance");
    a_VehicleRemove = H->sym("SporeCoop::Vehicle_Remove");
    if (a_VehicleRemove) // BUG-1581: relay guest vehicle sell/disband commands to host
        H->hook_create(M, (void*)a_VehicleRemove, (void*)h_VehicleRemove, (void**)&o_VehicleRemove);
    if (uintptr_t vs = H->sym("SporeCoop::Vehicle_SetStance")) // BUG-1663: vehicle stance sync
        H->hook_create(M, (void*)vs, (void*)h_VehicleSetStance, (void**)&o_VehicleSetStance);
    if (uintptr_t ps = H->sym("SporeCoop::CommunityEditor_SpawnVehicle")) // BUG-1663: planner vehicle buy
        H->hook_create(M, (void*)ps, (void*)h_PlannerSpawnVeh, (void**)&o_PlannerSpawnVeh);
    if (uintptr_t pd = H->sym("SporeCoop::CommunityEditor_DropVehicle")) // BUG-1663: planner vehicle drag-sell
        H->hook_create(M, (void*)pd, (void*)h_PlannerDropVeh, (void**)&o_PlannerDropVeh);
    if (uintptr_t pc = H->sym("SporeCoop::CivPie_HandleCommand")) // BUG-1640: world-view pie commands
        H->hook_create(M, (void*)pc, (void*)h_CivPieCmd, (void**)&o_CivPieCmd);
    a_AddTradeRoute = H->sym("Simulator::cCity::AddTradeRoute"); // BUG-0494 (optional)
    if ((a_EditorUpdate = H->sym("SporeCoop::CommunityEditor_Update")))
        H->hook_create(M, (void*)a_EditorUpdate, (void*)h_EditorUpdate, (void**)&o_EditorUpdate);
    if (uintptr_t dc = H->sym("SporeCoop::AssetDiscovery_AddCard"))
        H->hook_create(M, (void*)dc, (void*)h_DiscoveryCard, (void**)&o_DiscoveryCard);
    if ((a_EditorPickUp = H->sym("SporeCoop::CommunityEditor_PickUp")))
        H->hook_create(M, (void*)a_EditorPickUp, (void*)h_EditorPickUp, (void**)&o_EditorPickUp);
    fields::add_kind({fields::K_CIV_VEHICLE, "civ_vehicle", nullptr, kVehFields, 1, veh_each, veh_mirror,
                      [] { return g_ok && game::mode_id() == modes::kCiv; }}); // BUG-0549
    species_init(); // WP-C1 (BUG-1273, optional)
    civ_rivals::init(); // WP-R5 (BUG-1549): Civilization Rivals mode
    return true;
}

static bool host_handle_extra_cmd(uint8_t from, net::Reader& r);
static void host_drain_held_planner_syncs();

void tick(double now)
{
    // BUG-1728: top-of-frame SEH sanity reset for g_capture_for (callguard::reset clears g_capture_for_active).
    if (!g_capture_for_active)
        g_capture_for = -1;
    g_roster_spawning_owner = 0xFF;
    veh_hunt_tick();
    if (g_fix_specialty_once) // BUG-1479: the answer's dispatch is over (every city's listener had it)
        g_spec_answer_data = nullptr;
    if (g_ok && C.sess && C.sess->connected())
        space_tick(now); // BUG-0766 / BUG-0884
    civ_rivals::tick_any_stage(now); // RTS-13: restore perspective on stage/mode exit before active() early return
    bool riv_now = civ_rivals::active();
    if (riv_now != g_was_rivals_active) {
        // B7.1: clear Together's kept-city cache and claims whenever Civ Rivals turns on or off
        g_was_rivals_active = riv_now;
        g_kept_cities.clear();
        g_kept_key.clear();
        g_kept_tried = false;
        g_city_claim.clear();
        g_veh_claim.clear();
        g_cities_matched = g_vehs_matched = false;
        g_claims_serial = 0;
    }
    if (!active()) {
        // BUG-1723: remember Host leaving Civ (editor/menu/load) so returning opens the BUG-0878 away-capture window.
        if (g_ok && is_host() && C.sess && C.sess->connected())
            g_host_was_away_civ = true;
        return;
    }
    if (is_host() && g_host_was_away_civ) {
        g_host_was_away_civ = false;
        g_host_away_handover_until = now + 30.0;
    }
    civ_rivals::tick(now); // WP-R5 (BUG-1549): nation takeover, perspective swap, NPC rels & stage end
    prune_gone();
    if (!g_local_gifts.pending.empty()) {
        bool held = is_host() ? civlogic::city_order_waiting(g_held.q) : host_busy::host_stands() || local_play();
        g_local_gifts.update(now, C.sess->my_id(), held, owner_of_city);
    }
    species_tick(now); // WP-C1 (BUG-1273)
    g_cmd_world = modes::current_world();
    // BUG-0693 / BUG-1690 / BUG-1804: commands that came while away or while Host City Planner paused Civ run once settled
    std::unordered_set<uint8_t> expired_notified;
    g_held.tick(
        held_row(), !planner_open(), modes::current_world(), now,
        [now](const net::HeldCommands::Cmd& c) {
            if (c.bytes.empty())
                return post_spec_pick(c.from);
            g_host_away_handover_until = std::max(g_host_away_handover_until, now + 15.0);
            net::Reader r(c.bytes.data(), c.bytes.size());
            H->log(M, SK_INFO, "civ: a command of player %u held while away runs now", c.from);
            if (!host_handle_extra_cmd(c.from, r))
                host_command(c.from, r);
        },
        [now, &expired_notified](const net::HeldCommands::Cmd& c, bool wrong_world) {
            if (c.bytes.empty())
                return civ_rivals::host_resolve_spec_pick(c.from, false);
            H->log(M, SK_INFO, "civ: dropped held command of player %u (%s, age %.0f s, BUG-1804)",
                   (unsigned)c.from, wrong_world ? "world changed" : "expired", now - c.at);
            if (!wrong_world && C.sess && expired_notified.insert(c.from).second) {
                net::Writer nw;
                nw.str8(i18n::tr("your queued action expired while host was away"));
                C.sess->send_reliable_to(c.from, net::MSG_NOTICE, nw);
            }
        });
    if (is_host()) {
        host_drain_held_planner_syncs();
        host_tick(now);
    } else if (is_guest()) {
        planner_out_tick(now); // BUG-1417
        guest_tick(now);
    }
    own_designs_tick(now); // BUG-1274
}

static bool in_space_rivals() { return spaceext::rivals() || spacerivals::active(); }

static uint32_t space_player_empire_pol()
{
    static uintptr_t a_emp_id = H ? H->sym("Simulator::GetPlayerEmpireID") : 0;
    return a_emp_id ? skg::cdecl_call<uint32_t>(a_emp_id) : 0xFFFFFFFFu;
}

// BUG-0751: guest, Space: a building bought in a colony's planner goes to the host with the planet it is on
static void send_space_build_to_host(uint32_t place, uint32_t noun, const net::Vec3& cp, const net::Vec3& pos)
{
    if (in_space_rivals() || (is_guest() && own_world::space_other()))
        return;
    net::Writer w;
    wire::civ::CmdSpaceBuild{place, noun, cp, pos}.write(w);
    C.sess->send_reliable_to(0, net::MSG_CIV_CMD, w);
    g_n.space_builds_sent++;
    H->log(M, SK_INFO, "civ: space planner: a building %08X in the city at (%.0f %.0f %.0f) on %08X sent to the host (BUG-0751)",
           noun, cp.x, cp.y, cp.z, place);
}

// the 0.7.11 send at AddBuilding (civ.space_planner_closed off)
static void send_space_build(void* city, void* b)
{
    uint32_t place = C.space_place ? C.space_place() : 0;
    if (!(place & 0x40000000u))
        return;
    // the building is not placed yet when the planner adds it (its position reads (0 0 0)): the city's position finds
    // the city on the host, its free slot takes the building there as here
    net::Vec3 pos;
    game::object_position(b, pos);
    send_space_build_to_host(place, game::noun_id(b), city_pos(city), pos);
}

void* local_city_near(const net::Vec3& p);

static std::vector<SpaceBuild> g_space_held;
// host: its own planner building (placed by the planner a moment after AddBuilding: its position reads 0 0 0 then)
struct SpaceOut {
    void* b;
    void* city;
    uint32_t place, noun;
    net::Vec3 cp;
    double t;
    int except;
    bool planner; // this game's own planner building (host: BUG-0884, guest: BUG-0902): sent when the planner closed
                  // with it (a drag that does not end on a free plot adds the building and takes it away again: lab
                  // 20261110-193142)
};
static std::vector<SpaceOut> g_space_out;
static double g_space_place_since;

// BUG-1627: Space colony city planner snapshot (Host and Guest) and held incoming diffs.
struct SpacePlannerSnap {
    void* city = nullptr;
    uint32_t place = 0;
    net::Vec3 city_pos{};
    std::vector<civlogic::SpaceSnapBuilding> buildings;
    std::vector<civlogic::SpaceSnapTurret> turrets;
    std::string start_city_name;
};
struct HeldSpacePlannerSync {
    uint8_t from = 0;
    uint32_t world = 0;
    civlogic::SpacePlannerSyncMsg msg;
    double tried = 0.0;
    double next_try = 0.0;
};
static SpacePlannerSnap g_space_planner_snap;
static std::vector<HeldSpacePlannerSync> g_space_planner_held;

static void read_building_raw_key(void* b, uint32_t out[3])
{
    out[0] = out[1] = out[2] = 0;
    if (!b || !skg::readable(b, kBModelKey + 12))
        return;
    const uint32_t* mk = &F<uint32_t>(b, kBModelKey);
    if (!mk[0] || mk[0] == 0xFFFFFFFFu || mk[1] != kBuildingModelType)
        return;
    if (auto it = g_bld_rekeyed.find(b);
        it != g_bld_rekeyed.end() && it->second.serial == game::object_serial(b) && it->second.ours == mk[0]) {
        out[0] = it->second.orig[0];
        out[1] = it->second.orig[1];
        out[2] = it->second.orig[2];
        return;
    }
    uint32_t raw[3] = {0, 0, 0};
    if (designs::unremap_host_design(mk[0], raw)) {
        out[0] = raw[0];
        out[1] = raw[1];
        out[2] = raw[2];
        return;
    }
    out[0] = mk[0];
    out[1] = mk[1];
    out[2] = mk[2];
}

static void capture_space_city_state(void* city, std::vector<civlogic::SpaceSnapBuilding>& blds,
                                     std::vector<civlogic::SpaceSnapTurret>& turrets)
{
    blds.clear();
    turrets.clear();
    if (!city)
        return;
    for (void* bl : vec_of((uint8_t*)city + kCityBuildings)) {
        uint32_t noun = bl ? game::noun_id(bl) : 0;
        net::Vec3 p{};
        if (!bl || !type_for_noun(noun) || !game::object_position(bl, p))
            continue;
        civlogic::SpaceSnapBuilding sb;
        sb.token = (uintptr_t)bl;
        sb.noun = noun;
        sb.pos = {p.x, p.y, p.z};
        read_building_raw_key(bl, sb.model_key);
        blds.push_back(sb);
    }
    for (const auto& [t, p] : turrets_of(city))
        turrets.push_back({(uintptr_t)t, {p.x, p.y, p.z}});
}

static uint32_t space_building_did(void* b)
{
    switch (game::noun_id(b)) {
    case 0x018EB106u: return 0x4E3F7777u; // House
    case 0x018EA2CCu: return 0x47C10953u; // Factory
    case 0x01A56ABAu: return 0x72C49181u; // Entertainment
    case 0x018EA1EBu: return 0x99E92F05u; // City Hall
    }
    return 0;
}

static void apply_space_building_model(void* b, uint8_t from, const uint32_t model_key[3])
{
    if (!b || !model_key[0] || model_key[1] != kBuildingModelType)
        return;
    if (is_guest() && from == 0) {
        bool wait = false;
        creations::Key hk =
            creations::host_design({model_key[0], model_key[1], model_key[2]}, creations::kMkBuilding, &wait);
        if (wait)
            return; // host_buildings_tick will rekey once the creation finishes arriving
        creations::Model dm = creations::ensure_model(hk, creations::kMkBuilding);
        creations::Key target = dm.key.instance ? dm.key : hk;
        if (!target.instance)
            return;
        uint32_t k[3] = {target.instance, target.type, target.group};
        set_building_key(b, k);
        if (target.instance != model_key[0])
            g_bld_rekeyed[b] =
                BldRekey{{model_key[0], model_key[1], model_key[2]}, target.instance, game::object_serial(b)};
    } else if (creations::key_known({model_key[0], model_key[1], model_key[2]})) {
        creations::Model dm =
            creations::ensure_model({model_key[0], model_key[1], model_key[2]}, creations::kMkBuilding);
        if (dm.key.instance) {
            uint32_t k[3] = {dm.key.instance, dm.key.type, dm.key.group};
            set_building_key(b, k);
        }
    } else if (from != 0) {
        // BUG-1647 (#4) / BUG-1782 (VIS-03): resolve Guest's custom building design matching this building's exact design id.
        uint32_t did = space_building_did(b);
        creations::Key dk = did ? species::design(from, did) : creations::Key{};
        if (dk.instance && dk.type == kBuildingModelType) {
            creations::Model dm = creations::ensure_model(dk, creations::kMkBuilding);
            creations::Key target = dm.key.instance ? dm.key : dk;
            if (target.instance) {
                uint32_t k[3] = {target.instance, target.type, target.group};
                set_building_key(b, k);
            }
        }
    }
}

static bool apply_space_planner_sync_here(uint8_t from, const civlogic::SpacePlannerSyncMsg& msg, bool& want_retry)
{
    want_retry = false;
    if (in_space_rivals() || (is_guest() && own_world::space_other()))
        return false;
    void* city = local_city_near({msg.city_pos.x, msg.city_pos.y, msg.city_pos.z});
    if (!city) {
        want_retry = true;
        return false;
    }
    uint32_t my_pol = space_player_empire_pol();
    if (!my_pol || my_pol == 0xFFFFFFFFu || pol_of(city) != my_pol) {
        H->log(M, SK_WARN,
               "civ: space planner sync from player %u on %08X rejected: city pol %08X != player empire %08X",
               (unsigned)from, msg.place, pol_of(city), my_pol);
        return false;
    }

    auto find_bld = [&](uint32_t noun, const civlogic::SpaceVec3& want) -> void* {
        net::Vec3 wp{want.x, want.y, want.z};
        void* best = nullptr;
        float bd = 15.0f;
        void* fb = nullptr;
        float fbd = 40.0f;
        for (void* bl : vec_of((uint8_t*)city + kCityBuildings)) {
            if (!bl || game::noun_id(bl) != noun)
                continue;
            net::Vec3 bp{};
            if (!game::object_position(bl, bp))
                continue;
            float d = net::dist(bp, wp);
            if (d < bd) {
                bd = d;
                best = bl;
            }
            if (d < fbd) {
                fbd = d;
                fb = bl;
            }
        }
        return best ? best : fb;
    };

    int blds_removed_ok = 0, blds_moved_ok = 0, blds_added_ok = 0;
    int turrets_removed_ok = 0, turrets_added_ok = 0;
    std::vector<const civlogic::SpacePlannerMoved*> to_rebuild;

    g_build_from = from;
    {
        callguard::Hold applying(g_applying);
        // 1. Destroys first so freed slots are available for moves and additions.
        for (const auto& rb : msg.removed) {
            if (void* b = find_bld(rb.noun, rb.pos)) {
                thiscall<void>(a_DestroyBuilding, city, b);
                blds_removed_ok++;
            }
        }
        // 2. Moves: destroy all moved buildings first so slot swaps succeed.
        for (const auto& mv : msg.moved) {
            if (void* b = find_bld(mv.noun, mv.from)) {
                thiscall<void>(a_DestroyBuilding, city, b);
                to_rebuild.push_back(&mv);
            }
        }
        for (const auto* mv : to_rebuild) {
            if (build_in_city(city, mv->noun, {mv->to.x, mv->to.y, mv->to.z}, false))
                blds_moved_ok++;
            else
                build_in_city(city, mv->noun, {mv->from.x, mv->from.y, mv->from.z}, false);
        }
        // 3. Turret removals.
        if (a_AddTurret && a_RemoveTurret) {
            for (const auto& tp : msg.removed_turrets) {
                auto ts = turrets_of(city);
                void* best = nullptr;
                float bd = 12.0f;
                net::Vec3 want{tp.x, tp.y, tp.z};
                for (auto& [t, p] : ts) {
                    float d = net::dist(p, want);
                    if (d < bd) {
                        bd = d;
                        best = t;
                    }
                }
                if (!best && !ts.empty())
                    best = ts.back().first;
                if (best) {
                    thiscall<void>(a_RemoveTurret, city, best, 0);
                    turrets_removed_ok++;
                }
            }
        }
        // 4. Building additions with resolved Sporepedia model keys.
        for (const auto& ab : msg.added) {
            if (void* b = build_in_city(city, ab.noun, {ab.pos.x, ab.pos.y, ab.pos.z}, false)) {
                apply_space_building_model(b, from, ab.model_key);
                blds_added_ok++;
            }
        }
        // 5. Turret additions.
        int want_add_turrets = (a_AddTurret && a_RemoveTurret)
                                   ? std::max(0, std::min(32, (int)msg.turret_delta + turrets_removed_ok))
                                   : 0;
        for (int i = 0; i < want_add_turrets; i++) {
            if (o_AddTurret(city))
                turrets_added_ok++;
            else
                break;
        }
        // 6. Write live city back into cCityData so leaving the planet / saving preserves everything.
        space_write_city(city);
    }
    g_build_from = -1;

    spacemap::sync_colony_cities_now(msg.place & 0x3FFFFFFFu);
    g_n.space_planner_sync_applied++;
    H->log(M, SK_INFO,
           "civ: space planner sync from player %u on %08X applied: -%d ~%d +%d blds, +%d/-%d turrets (BUG-1627)",
           (unsigned)from, msg.place, blds_removed_ok, blds_moved_ok, blds_added_ok, turrets_added_ok,
           turrets_removed_ok);
    return true;
}

void note_space_planet_persisted(uint8_t sender, uint32_t planet)
{
    size_t before = g_space_planner_held.size();
    std::erase_if(g_space_planner_held, [&](const HeldSpacePlannerSync& h) {
        return h.from == sender && (h.msg.place & 0x3FFFFFFFu) == planet;
    });
    if (g_space_planner_held.size() < before)
        g_n.space_planner_sync_persisted += (uint32_t)(before - g_space_planner_held.size());
}

static uint32_t space_place_now() { return C.space_place ? C.space_place() : 0; }

// the building made in this game's city near cp (not paid: the buyer paid; the shared money follows)
void* space_build_here(const SpaceBuild& sb, bool quiet)
{
    if (in_space_rivals() || (is_guest() && own_world::space_other()))
        return nullptr;
    void* city = local_city_near(sb.cp);
    uint32_t my_pol = space_player_empire_pol();
    if (city && (!my_pol || my_pol == 0xFFFFFFFFu || pol_of(city) != my_pol)) {
        H->log(M, SK_WARN, "civ: space planner: rejected building %08X in foreign city (pol %08X != %08X)", sb.noun,
               pol_of(city), my_pol);
        return nullptr;
    }
    g_build_from = sb.from; // the buyer already has it
    void* b{};
    {
        callguard::Hold applying(g_applying);      // not sent again by this game's h_AddBuilding
        b = city ? build_in_city(city, sb.noun, sb.p, false) : nullptr;
        if (b)
            space_write_city(city); // BUG-0901
    }
    g_build_from = -1;
    if (quiet && !b)
        return b;
    H->log(M, b ? SK_INFO : SK_WARN, "civ: space planner: %s's building %08X in the city at (%.0f %.0f %.0f) %s",
           sb.from >= 0 ? C.sess->name_of((uint8_t)sb.from).c_str() : "?", sb.noun, sb.cp.x, sb.cp.y, sb.cp.z,
           b ? "built" : city ? g_build_fail : "no city near it");
    return b;
}

static void space_send(const SpaceBuild& sb, int except)
{
    if (in_space_rivals())
        return;
    net::Writer w;
    wire::civ::CmdSpaceBuild{sb.place, sb.noun, sb.cp, sb.p}.write(w);
    C.sess->broadcast_reliable(net::MSG_CIV_CMD, w, except);
    g_n.space_relayed++;
}

// host: a building it got in a colony city goes to the guests (BUG-0884), once the planner placed it; guest: its own
// planner building goes to the host (BUG-0902), once the planner closed with it
static void space_note_host_build(void* city, void* b, int except, bool planner)
{
    if (!g_fix_space_planner_relay || in_space_rivals() || (is_guest() && own_world::space_other()) || !city || !b ||
        C.sess->players().size() < 2 + (except >= 0 ? 1 : 0))
        return;
    uint32_t place = space_place_now();
    if (!(place & 0x40000000u) || g_space_out.size() >= 64)
        return;
    g_space_out.push_back({b, city, place, game::noun_id(b), city_pos(city), H->time_seconds(), except, planner});
}

static void space_hold(const SpaceBuild& sb, uint32_t mine)
{
    if (g_space_held.size() >= 128)
        g_space_held.erase(g_space_held.begin());
    g_space_held.push_back(sb);
    H->log(M, SK_INFO, "civ: space planner: a building %08X for %08X kept until this game is there (now at %08X; %u kept)",
           sb.noun, sb.place, mine, (unsigned)g_space_held.size());
}

static bool read_space_build(net::Reader& r, SpaceBuild& sb, int from)
{
    wire::civ::CmdSpaceBuild msg;
    if (!msg.read(r))
        return false;
    sb.from = from;
    sb.place = msg.place;
    sb.noun = msg.noun;
    sb.cp = msg.city_pos;
    sb.p = msg.pos;
    sb.world = modes::current_world();
    sb.relayed = false;
    // BUG-1728: validate finite coordinates and whitelisted building noun before holding/building/relaying.
    return type_for_noun(sb.noun) != 0 &&
           std::isfinite(sb.cp.x) && std::isfinite(sb.cp.y) && std::isfinite(sb.cp.z) &&
           std::isfinite(sb.p.x) && std::isfinite(sb.p.y) && std::isfinite(sb.p.z);
}

// host, Space: a guest's colony planner building
static void host_space_build(uint8_t from, net::Reader& r)
{
    if (in_space_rivals() || own_world::peer_elsewhere(from))
        return;
    SpaceBuild sb;
    if (!read_space_build(r, sb, from))
        return;
    uint32_t mine = space_place_now();
    if (game::mode_id() != modes::kSpace || mine != sb.place) {
        g_n.space_builds_away++;
        H->log(M, SK_INFO, "civ: space planner: %s's building %08X on %08X not built: this game is at %08X (BUG-0751)",
               C.sess->name_of(from).c_str(), sb.noun, sb.place, mine);
        // BUG-1733: relay Guest 1 -> Guest 2 immediately even while Host is on another planet (avoid double-relay on drain).
        if (g_fix_space_planner_relay) {
            space_send(sb, from);
            sb.relayed = true;
        }
        space_hold(sb, mine); // BUG-0766
        return;
    }
    void* b = space_build_here(sb);
    if (b)
        g_n.space_builds_in++;
    else
        g_n.space_builds_failed++;
    if (b)
        space_note_host_build(local_city_near(sb.cp), b, from); // BUG-0884: the other guests
}

// guest, Space: the host's colony building (its own or another guest's), BUG-0884
static void guest_space_build(net::Reader& r)
{
    if (in_space_rivals() || own_world::space_other())
        return;
    SpaceBuild sb;
    if (!read_space_build(r, sb, 0))
        return;
    g_n.space_relay_in++;
    uint32_t mine = space_place_now();
    if (game::mode_id() != modes::kSpace || mine != sb.place || H->time_seconds() - g_space_place_since < 5.0)
        space_hold(sb, mine);
    else
        space_build_here(sb);
}

// every frame in any mode: the kept buildings of the planet this game is on now (5 s after it came: its cities are
// made), the host's own planner buildings once placed
static void space_tick(double now)
{
    uint32_t place = game::mode_id() == modes::kSpace ? space_place_now() : 0;
    if (place != g_n.space_place_seen) {
        g_n.space_place_seen = place;
        g_space_place_since = now;
    }
    const bool space_rivals = in_space_rivals();
    const bool guest_other_space = is_guest() && own_world::space_other();
    // Remap host's custom colony building designs on Space planet surfaces too (BUG-0670 / BUG-1274).
    if (game::mode_id() == modes::kSpace && (place & 0x40000000u) && !guest_other_space) {
        if (is_guest())
            host_buildings_tick(now);
        own_designs_tick(now);
    }
    // BUG-1627 / BUG-1647 (#4): atomic Space colony city planner open snapshot & close diff (Together mode only;
    // never leak building/turret diffs to rivals in Space Rivals or across separate Space saves).
    if (g_fix_space_planner_sync && !space_rivals && !guest_other_space && game::mode_id() == modes::kSpace &&
        (place & 0x40000000u)) {
        void* open = planner_city();
        if (open && g_space_planner_snap.city != open && city_listed(open)) {
            g_space_planner_snap = SpacePlannerSnap{};
            g_space_planner_snap.city = open;
            g_space_planner_snap.place = place;
            g_space_planner_snap.city_pos = city_pos(open);
            g_space_planner_snap.start_city_name = read_entity_name(open);
            capture_space_city_state(open, g_space_planner_snap.buildings, g_space_planner_snap.turrets);
        } else if (g_space_planner_snap.city && open != g_space_planner_snap.city) {
            SpacePlannerSnap snap = std::move(g_space_planner_snap);
            g_space_planner_snap = SpacePlannerSnap{};
            if (snap.place == place && city_listed(snap.city)) {
                std::vector<civlogic::SpaceSnapBuilding> after_b;
                std::vector<civlogic::SpaceSnapTurret> after_t;
                capture_space_city_state(snap.city, after_b, after_t);
                civlogic::SpacePlannerSyncMsg msg = civlogic::diff_space_planner(
                    snap.place, {snap.city_pos.x, snap.city_pos.y, snap.city_pos.z}, snap.buildings, after_b,
                    snap.turrets, after_t);
                if (!msg.empty()) {
                    net::Writer w;
                    civlogic::write_space_planner_sync(w, msg);
                    if (is_host())
                        C.sess->broadcast_reliable(net::MSG_CIV_CMD, w);
                    else if (is_guest())
                        C.sess->send_reliable_to(0, net::MSG_CIV_CMD, w);
                    g_n.space_planner_sync_sent++;
                    space_write_city(snap.city);
                    spacemap::sync_colony_cities_now(snap.place & 0x3FFFFFFFu);
                    H->log(M, SK_INFO,
                           "civ: space planner sync on %08X sent: -%u ~%u +%u blds, turrets %+d (-%u) (BUG-1627)",
                           snap.place, (unsigned)msg.removed.size(), (unsigned)msg.moved.size(),
                           (unsigned)msg.added.size(), (int)msg.turret_delta, (unsigned)msg.removed_turrets.size());
                }
                // BUG-1672 (#1): live Space Colony Planner rename sync (Together mode only)
                if (g_fix_name_anthem_sync) {
                    std::string after_name = read_entity_name(snap.city);
                    if (!after_name.empty() && after_name != snap.start_city_name) {
                        net::Writer nw;
                        wire::civ::CmdNameAnthemSpaceColony{snap.place, snap.city_pos, after_name}.write(nw);
                        if (is_host())
                            C.sess->broadcast_reliable(net::MSG_CIV_CMD, nw);
                        else if (is_guest())
                            C.sess->send_reliable_to(0, net::MSG_CIV_CMD, nw);
                        space_write_city(snap.city);
                    }
                }
            }
        }
    } else if (g_space_planner_snap.city) {
        g_space_planner_snap = SpacePlannerSnap{};
    }
    // BUG-1672 (#1): apply held Space colony renames once on the target planet
    if (g_fix_name_anthem_sync && !space_rivals && !guest_other_space && !g_space_rename_held.empty()) {
        uint32_t world = modes::current_world();
        for (size_t i = 0; i < g_space_rename_held.size();) {
            auto& hr = g_space_rename_held[i];
            if (hr.world != world) {
                g_space_rename_held.erase(g_space_rename_held.begin() + i);
                continue;
            }
            if (game::mode_id() == modes::kSpace && place == hr.place && now - g_space_place_since >= 5.0 &&
                !planner_city()) {
                void* city = local_city_near(hr.city_pos);
                if (city && city_listed(city)) {
                    write_entity_name(city, hr.name);
                    space_write_city(city);
                    g_space_rename_held.erase(g_space_rename_held.begin() + i);
                    continue;
                }
            }
            i++;
        }
    }
    // BUG-1672 (#1) / BUG-1733: bidirectional live Space Together Empire name sync (cEmpire+0x3C)
    if (g_fix_name_anthem_sync && !space_rivals && !guest_other_space && (is_host() || is_guest()) &&
        game::mode_id() == modes::kSpace && a_GetPlayerEmpire && now - g_empire_name_at >= 1.0) {
        g_empire_name_at = now;
        void* emp = skg::cdecl_call<void*>(a_GetPlayerEmpire);
        if (emp && skg::readable((uint8_t*)emp + 0x3C, 8)) {
            const char16_t* b = F<const char16_t*>(emp, 0x3C);
            if (b && skg::readable(b, 2)) {
                std::string ename = u16_to_utf8(b);
                if (!ename.empty() && ename != g_empire_name_sent) {
                    bool first_guest_obs = is_guest() && g_empire_name_sent.empty();
                    g_empire_name_sent = ename;
                    if (!first_guest_obs) {
                        net::Writer nw;
                        wire::civ::CmdNameAnthemSpaceEmpire{ename}.write(nw);
                        if (is_host())
                            C.sess->broadcast_reliable(net::MSG_CIV_CMD, nw);
                        else
                            C.sess->send_reliable_to(0, net::MSG_CIV_CMD, nw);
                    }
                }
            }
        }
    }
    if (!space_rivals && !guest_other_space && !g_space_planner_held.empty()) {
        uint32_t world = modes::current_world();
        bool p_open = planner_city() != nullptr;
        for (size_t i = 0; i < g_space_planner_held.size();) {
            HeldSpacePlannerSync& h = g_space_planner_held[i];
            auto act = civlogic::space_planner_hold_step(h.world, world, h.msg.place, place,
                                                         now - g_space_place_since, p_open, now, h.next_try);
            if (act == civlogic::SpaceHoldAction::Drop) {
                g_space_planner_held.erase(g_space_planner_held.begin() + i);
                continue;
            }
            if (act == civlogic::SpaceHoldAction::Wait) {
                i++;
                continue;
            }
            bool retry = false;
            bool ok = apply_space_planner_sync_here(h.from, h.msg, retry);
            if (!ok && retry && (!h.tried || now - h.tried < 60.0)) {
                h.tried = h.tried ? h.tried : now;
                h.next_try = now + 2.0;
                i++;
                continue;
            }
            if (!ok)
                g_n.space_builds_failed++;
            g_space_planner_held.erase(g_space_planner_held.begin() + i);
        }
    }
    if (!space_rivals && !guest_other_space && !g_space_out.empty()) {
        std::vector<void*> cities = place ? all_cities() : std::vector<void*>{};
        for (size_t i = 0; i < g_space_out.size();) {
            SpaceOut& o = g_space_out[i];
            bool city_ok = o.place == place && std::find(cities.begin(), cities.end(), o.city) != cities.end();
            auto bl = (city_ok && o.city) ? vec_of((uint8_t*)o.city + kCityBuildings) : std::vector<void*>{};
            bool alive = city_ok && std::find(bl.begin(), bl.end(), o.b) != bl.end();
            net::Vec3 pos{};
            if (alive)
                game::object_position(o.b, pos);
            bool placed = alive && (pos.x != 0 || pos.y != 0 || pos.z != 0);
            bool open = alive && o.planner && planner_city() == o.city && now - o.t < 600.0;
            if (!alive || (!open && (placed || now - o.t > 3.0))) {
                if (alive && is_host()) {
                    SpaceBuild sb{0, o.place, o.noun, modes::current_world(), o.cp, pos};
                    space_send(sb, o.except);
                    H->log(M, SK_INFO, "civ: space planner: a building %08X in the city at (%.0f %.0f %.0f) on %08X sent to the guests (BUG-0884)",
                           o.noun, o.cp.x, o.cp.y, o.cp.z, o.place);
                } else if (alive && is_guest())
                    send_space_build_to_host(o.place, o.noun, o.cp, pos); // BUG-0902
                if (!alive && o.planner) {
                    g_n.space_planner_dropped++;
                    H->log(M, SK_INFO, "civ: space planner: a building %08X the planner added in the city at (%.0f %.0f %.0f) "
                           "was taken away again: not sent (BUG-0902)", o.noun, o.cp.x, o.cp.y, o.cp.z);
                }
                g_space_out.erase(g_space_out.begin() + i);
            } else
                i++;
        }
    }
    if (space_rivals || guest_other_space || g_space_held.empty() || !(place & 0x40000000u) ||
        now - g_space_place_since < 5.0)
        return;
    uint32_t world = modes::current_world();
    for (size_t i = 0; i < g_space_held.size();) {
        SpaceBuild sb = g_space_held[i];
        if (sb.world != world) { // another world loaded: not this galaxy's planet
            g_space_held.erase(g_space_held.begin() + i);
            continue;
        }
        if (sb.place != place) {
            i++;
            continue;
        }
        if (sb.tried && now < sb.next_try) {
            i++;
            continue;
        }
        g_space_held.erase(g_space_held.begin() + i);
        void* b = space_build_here(sb, sb.tried != 0);
        if (b)
            g_n.space_held_built++;
        else if (!strcmp(g_build_fail, "no free slot") && (!sb.tried || now - sb.tried < 60.0)) {
            // the planet's cities are made again from its record when it becomes the active planet: a plot freed in
            // this session may come back later, or the city is still settling: tried again every 2 s for 60 s
            sb.tried = sb.tried ? sb.tried : now;
            sb.next_try = now + 2.0;
            g_space_held.insert(g_space_held.begin() + i, sb);
            i++;
            continue;
        } else
            g_n.space_builds_failed++;
        if (b && is_host() && !sb.relayed)
            space_note_host_build(local_city_near(sb.cp), b, sb.from);
    }
}

// BUG-1480 (audit CIV-11): a guest's CMD_SPACE_BUILD went the Space way only while the host's game was in Space; in an
// editor (the captain's outfitter) or a load it fell into the Civ command hold, which runs only in Civ: the building the
// guest paid for never came to the host's colony, and host_space_build's own hold (BUG-0766) was never reached. Now it
// is routed by the command in any mode outside Civ (host_space_build keeps it until this game is on that planet); its
// first byte is also the superweapon request of a Civ guest, so outside Space it is told by its size (civ_logic.h).
// Off (`coop.fix civ.space_build_route off`): 0.7.16.1.
static bool g_fix_space_build_route = true;
COOP_FIX("civ.space_build_route", "BUG-1480", g_fix_space_build_route,
         "civ: a guest's colony building that reaches the host in an editor or a load is kept until the host is on that planet");

extern float g_build_fail_cost; // defined in civ_host.cpp (BUG-2015)

// Host-verified guest spend tracking for Civ Together shared-treasury refunds (when civ.own_money is off).
// Prevents spoofed kCmdPlannerSync / CMD_BUILD packets from minting Sporebucks on full cities.
struct PendingSharedRefund {
    uint8_t from = 0;
    double amount = 0.0;
    double expires_at = 0.0;
    std::string why;
};
static bool g_shared_w_init = false;
static double g_shared_w_last = 0.0;
static civlogic::SharedSpendPool g_shared_spend_pool;
static std::vector<PendingSharedRefund> g_shared_pending_refunds;
LIFECYCLE_STATE(
    "civ.shared_refund_pool", lifecycle::kSession | lifecycle::kWorld, nullptr,
    [] {
        g_shared_w_init = false;
        g_shared_w_last = 0.0;
        g_shared_spend_pool.reset();
        g_shared_pending_refunds.clear();
    },
    []() -> size_t { return g_shared_pending_refunds.size(); });
PLAYER_STATE("civ.shared_pending_refunds",
             [](uint8_t id) {
                 std::erase_if(g_shared_pending_refunds,
                               [id](const PendingSharedRefund& r) { return r.from == id; });
             },
             [](uint8_t id) -> size_t {
                 size_t n = 0;
                 for (const auto& r : g_shared_pending_refunds)
                     n += (r.from == id);
                 return n;
             });

static void note_shared_host_wealth()
{
    if (!is_host() || game::mode_id() != modes::kCiv || civ_rivals::active() || civ_wallet::active())
        return;
    void* pc = player_civ();
    if (pc && skg::readable(pc, kCivWealth + sizeof(float))) {
        g_shared_w_last = (double)F<float>(pc, kCivWealth);
        g_shared_w_init = true;
    }
}

static void notify_build_refund(uint8_t from, float back, bool own, const char* why)
{
    if (!C.sess || from == C.sess->my_id())
        return;
    char t[256];
    snprintf(t, sizeof t, i18n::tr("the host's game could not build your building (%s)%s"),
             why && *why ? i18n::tr(why) : i18n::tr("refused"),
             back > 0.f ? (own ? i18n::tr(": its price is back in your money")
                               : i18n::tr(": its price is back in the shared money"))
                        : "");
    net::Writer nw;
    nw.str8(t);
    C.sess->send_reliable_to(from, net::MSG_NOTICE, nw);
    H->log(M, SK_INFO, "civ: planner sync building of player %u not built here (%s): %.0f back to the money (BUG-0807/BUG-1581)",
           (unsigned)from, why ? why : "", back);
}

void sync_shared_spend_pool(double now)
{
    if (!is_host() || !active() || civ_rivals::active() || civ_wallet::active())
        return;
    void* pc = player_civ();
    if (!pc || !skg::readable(pc, kCivWealth + sizeof(float)))
        return;
    double cur = (double)F<float>(pc, kCivWealth);
    if (!g_shared_w_init) {
        g_shared_w_init = true;
        g_shared_w_last = cur;
        return;
    }
    // Any drop in playerCiv mWealth outside h_AddMoney / h_SpendMoney / host refund comes from guest MSG_RES_ADD spending.
    // BUG-2243: ignore external wealth increases (shared income / coop.res add) so they never drive the pool negative.
    double ext_drop = g_shared_w_last - cur;
    g_shared_w_last = cur;
    g_shared_spend_pool.note_external_drop(ext_drop);
    for (auto it = g_shared_pending_refunds.begin(); it != g_shared_pending_refunds.end();) {
        if (now > it->expires_at || !(it->amount > 0.5)) {
            it = g_shared_pending_refunds.erase(it);
            continue;
        }
        if (!o_AddMoney)
            break;
        double pay = g_shared_spend_pool.take_refund(it->amount);
        if (!(pay > 0.5))
            break;
        it->amount -= pay;
        o_AddMoney(pc, (float)pay, 0);
        g_shared_w_last = (double)F<float>(pc, kCivWealth);
        g_n.build_refunds++;
        g_build_refunded += (float)pay;
        notify_build_refund(it->from, (float)pay, false, it->why.c_str());
        if (!(it->amount > 0.5))
            it = g_shared_pending_refunds.erase(it);
        else
            ++it;
    }
}

void together_note_build_settled(uint8_t from, float built_cost, float sell_refund, float failed_want = 0.0f)
{
    if (!C.sess || from == C.sess->my_id() || civ_rivals::active())
        return;
    double built = (std::isfinite(built_cost) && built_cost > 0.0f) ? (double)built_cost : 0.0;
    double sell = (std::isfinite(sell_refund) && sell_refund > 0.0f) ? (double)sell_refund : 0.0;
    if (civ_wallet::host_has_wallet(from)) {
        civ_wallet::host_note_planner_settle(from, built, sell);
        return;
    }
    double now = H ? H->time_seconds() : 0.0;
    sync_shared_spend_pool(now);
    g_shared_spend_pool.note_settled(built, sell, (double)failed_want);
    sync_shared_spend_pool(now);
}

// Together-mode build refund helper backed strictly by host-verified guest spending (never untrusted wire prices/net_spend).
void together_request_build_refund(uint8_t from, float paid, const char* why)
{
    if (!C.sess || from == C.sess->my_id() || civ_rivals::active())
        return;
    if (const fix::Info* fi = fix::find("civ.build_refund"); fi && fi->on && !*fi->on)
        return;
    float want = civlogic::refund_amount(paid, 100000.f);
    if (!(want > 0.5f)) {
        notify_build_refund(from, 0.f, civ_wallet::host_has_wallet(from), why);
        return;
    }
    if (civ_wallet::host_has_wallet(from)) {
        double paid_now = civ_wallet::host_request_verified_refund(from, (double)want, why);
        if (paid_now > 0.5) {
            g_n.build_refunds++;
            g_build_refunded += (float)paid_now;
            notify_build_refund(from, (float)paid_now, true, why);
        } else {
            notify_build_refund(from, 0.f, true, why);
        }
        return;
    }
    double now = H ? H->time_seconds() : 0.0;
    sync_shared_spend_pool(now);
    void* pc = player_civ();
    double paid_now = 0.0;
    if (pc && o_AddMoney) {
        paid_now = g_shared_spend_pool.take_refund((double)want);
        if (paid_now > 0.5) {
            o_AddMoney(pc, (float)paid_now, 0);
            note_shared_host_wealth();
            g_n.build_refunds++;
            g_build_refunded += (float)paid_now;
        }
    }
    double rem = (double)want - paid_now;
    if (rem > 0.5) {
        if (g_shared_pending_refunds.size() >= 16)
            g_shared_pending_refunds.erase(g_shared_pending_refunds.begin());
        g_shared_pending_refunds.push_back({from, rem, now + 3.0, why ? why : ""});
    }
    notify_build_refund(from, (float)paid_now, false, why);
}

static civlogic::HeldPlannerQueue<civ_rivals_logic::PlannerSyncMsg> g_held_planner_syncs;
PLAYER_STATE("civ.held_planner_syncs", [](uint8_t id) { g_held_planner_syncs.forget_player(id); },
             [](uint8_t id) -> size_t { return g_held_planner_syncs.held_of(id); });

static void host_apply_planner_sync(uint8_t from, void* city, const civ_rivals_logic::PlannerSyncMsg& msg, bool from_held)
{
    bool riv = civ_rivals::active();
    if (from_held && (!city || !city_listed(city)))
        city = nullptr;
    if (riv && city && civ_rivals::player_of_pol(pol_of(city)) == from)
        g_city_owner[city] = from;
    uint8_t co = city ? owner_of_city(city) : 0xFF;

    if (!city || !civlogic::planner_edit_allowed(co, from, host_city_transfer_pending(city))) {
        if (riv)
            civ_rivals::host_broadcast_assign_now();
        // BUG-1724: never refund invalid city indices or unowned cities from wire-supplied prices.
        g_n.cmds_rejected++;
        H->log(M, SK_INFO, "civ: rejected planner sync for city %u from player %u (owner=%u) (BUG-1581)",
               (unsigned)msg.ci, (unsigned)from, (unsigned)co);
        return;
    }

    const game::LiveRef cref = game::live_ref(city, 0x018C43E8u);
    const uint32_t cur_epoch = game::stage_epoch(modes::kCiv);
    const bool holds_city = planner_holds(city);
    if (g_held_planner_syncs.should_defer(from_held, holds_city, cref, cur_epoch)) {
        if (!g_held_planner_syncs.enqueue(from, cref, cur_epoch, msg)) {
            g_n.cmds_rejected++;
            H->log(M, SK_INFO,
                   "civ: dropped planner sync for city %u from player %u (held queue full=%zu or stale ref, BUG-2148)",
                   (unsigned)msg.ci, (unsigned)from, g_held_planner_syncs.size());
            return;
        }
        g_n.planner_held++;
        g_n.cmds_done++;
        H->log(M, SK_INFO, "civ: held planner sync for city %u from player %u (%s, BUG-1581/BUG-2148)",
               (unsigned)msg.ci, (unsigned)from, holds_city ? "host planner open" : "pending city edit waiting");
        return;
    }

    void* hall = skg::readable(city, 0x324) ? F<void*>(city, 0x320) : nullptr;
    auto find_bld = [&](uint32_t noun, const civ_rivals_logic::Vec3& want) -> void* {
        // BUG-1724: strictly exclude City Hall (+0x320 / 0x018EA1EB) and non-whitelisted nouns.
        if (!type_for_noun(noun))
            return nullptr;
        net::Vec3 wp{want.x, want.y, want.z};
        void* best = nullptr;
        float bd = 15.0f;
        void* fb = nullptr;
        float fbd = 40.0f;
        for (void* bl : vec_of((uint8_t*)city + kCityBuildings)) {
            if (!bl || bl == hall || !type_for_noun(game::noun_id(bl)) || game::noun_id(bl) != noun)
                continue;
            net::Vec3 bp{};
            if (!game::object_position(bl, bp))
                continue;
            float d = net::dist(bp, wp);
            if (d < bd) {
                bd = d;
                best = bl;
            }
            if (d < fbd) {
                fbd = d;
                fb = bl;
            }
        }
        return best ? best : fb;
    };

    struct PendingMoveRebuild {
        const civ_rivals_logic::PlannerMoveItem* mv = nullptr;
        float hp = -1.0f;
        bool ruined = false;
    };
    std::vector<PendingMoveRebuild> to_rebuild;
    float sell_ratio = current_sell_refund_ratio(); // P1-31: 1.0f Easy / 0.75f Normal / 0.5f Hard
    float applied_add_cost = 0.0f, applied_rem_refund = 0.0f;
    int blds_removed_ok = 0, blds_moved_ok = 0, blds_added_ok = 0;
    int turrets_removed_ok = 0, turrets_added_ok = 0;

    // 1. Apply removals and moves first (these never cost money and establish verified refund credit).
    {
        callguard::Hold applying(g_applying);
        for (const auto& rb : msg.removed) {
            if (void* b = find_bld(rb.noun, rb.pos)) {
                bool ruined = skg::readable(b, kBuildingState + 4) && F<int>(b, kBuildingState) == 2;
                float native_pr = vcall<float>(b, 0x5C / 4);
                // BUG-1724 / P1-31: skip refunding ruined buildings and apply difficulty-scaled sell multiplier.
                applied_rem_refund += civ_rivals_logic::building_sell_refund(native_pr, ruined, sell_ratio);
                thiscall<void>(a_DestroyBuilding, city, b);
                blds_removed_ok++;
            }
        }
        // BUG-1782 (CIV-07): rotate in place when dist(from, to) <= 1.0f; preserve HP/ruin state on real moves.
        for (const auto& mv : msg.moved) {
            if (void* b = find_bld(mv.noun, mv.from)) {
                if (civ_rivals_logic::dist3(mv.from, mv.to) <= 1.0f) {
                    if (mv.has_rot)
                        apply_bld_rot(b, mv.rot);
                    blds_moved_ok++;
                    continue;
                }
                bool ruined = skg::readable(b, kBuildingState + 4) && F<int>(b, kBuildingState) == 2;
                float hp = skg::readable(b, kBuildingState + 8) ? F<float>(b, kBuildingState + 4) : -1.0f;
                thiscall<void>(a_DestroyBuilding, city, b);
                to_rebuild.push_back({&mv, hp, ruined});
            }
        }
    }
    static const float zero_dir[3] = {0.f, 0.f, 0.f};
    g_build_from = from;
    for (const auto& pm : to_rebuild) {
        const auto* mv = pm.mv;
        auto restore_moved_bld = [&](void* b) {
            if (mv->has_rot)
                apply_bld_rot(b, mv->rot); // BUG-1726: apply building rotation
            if (pm.ruined && a_CombatantDamage && skg::readable(b, kBuildingState + 8)) {
                callguard::Hold applying(g_applying);
                thiscall<int>(a_CombatantDamage, (uint8_t*)b + 0x120, F<float>(b, kBuildingState + 4) + 1.f,
                              0xFFFFFFFFu, 0, (const float*)zero_dir, (void*)nullptr);
            } else if (!pm.ruined && std::isfinite(pm.hp) && pm.hp > 0.0f && skg::readable(b, kBuildingState + 8)) {
                float& cur_hp = F<float>(b, kBuildingState + 4);
                if (pm.hp < cur_hp - 0.5f) {
                    if (a_CombatantDamage) {
                        callguard::Hold applying(g_applying);
                        thiscall<int>(a_CombatantDamage, (uint8_t*)b + 0x120, cur_hp - pm.hp, 0xFFFFFFFFu, 0,
                                      (const float*)zero_dir, (void*)nullptr);
                    }
                    if (F<int>(b, kBuildingState) != 2 && std::fabs(cur_hp - pm.hp) > 0.5f)
                        cur_hp = pm.hp;
                }
            }
        };
        if (void* b = build_in_city(city, mv->noun, {mv->to.x, mv->to.y, mv->to.z}, false)) {
            restore_moved_bld(b);
            blds_moved_ok++;
        } else if (void* rb = build_in_city(city, mv->noun, {mv->from.x, mv->from.y, mv->from.z}, false)) {
            restore_moved_bld(rb); // preserve ruined/HP/rotation on failed-move rollback (no free repair)
        }
    }
    g_build_from = -1;

    if (a_AddTurret && a_RemoveTurret) {
        callguard::Hold applying(g_applying);
        for (const auto& tp : msg.removed_turrets) {
            auto ts = turrets_of(city);
            void* best = nullptr;
            float bd = 12.0f;
            net::Vec3 want{tp.x, tp.y, tp.z};
            for (auto& [t, p] : ts) {
                float d = net::dist(p, want);
                if (d < bd) {
                    bd = d;
                    best = t;
                }
            }
            if (!best && !ts.empty())
                best = ts.back().first;
            if (best) {
                thiscall<void>(a_RemoveTurret, city, best, 0);
                turrets_removed_ok++;
            }
        }
        // Pass 3 TC-03: Apply free moved turrets outside turrets_removed_ok/turrets_added_ok spend/refund math.
        // Capped to existing city turrets and matched 1-for-1 against actually removed turrets (no free minting).
        if (!msg.moved_turrets.empty()) {
            const size_t existing_cnt = turrets_of(city).size();
            const size_t move_cap = civ_rivals_logic::cap_moved_turrets(msg.moved_turrets.size(), existing_cnt);
            std::vector<civ_rivals_logic::PlannerTurretMoveItem> removed_for_move;
            removed_for_move.reserve(move_cap);
            for (size_t i = 0; i < move_cap; i++) {
                const auto& mt = msg.moved_turrets[i];
                auto ts = turrets_of(city);
                void* best = nullptr;
                float bd = 12.0f;
                net::Vec3 want_from{mt.from.x, mt.from.y, mt.from.z};
                for (auto& [t, p] : ts) {
                    float d = net::dist(p, want_from);
                    if (d < bd) {
                        bd = d;
                        best = t;
                    }
                }
                if (best) {
                    thiscall<void>(a_RemoveTurret, city, best, 0);
                    removed_for_move.push_back(mt);
                }
            }
            for (const auto& mt : removed_for_move) {
                bool placed = false;
                if (a_PlaceTurretSlot) {
                    net::Vec3 want_to{mt.to.x, mt.to.y, mt.to.z};
                    int slot_idx = find_free_turret_slot_near(city, want_to);
                    if (slot_idx >= 0)
                        placed = thiscall<uint8_t>(a_PlaceTurretSlot, city, slot_idx) != 0;
                    if (!placed) {
                        net::Vec3 want_from{mt.from.x, mt.from.y, mt.from.z};
                        int orig_idx = find_free_turret_slot_near(city, want_from);
                        if (orig_idx >= 0)
                            placed = thiscall<uint8_t>(a_PlaceTurretSlot, city, orig_idx) != 0;
                    }
                }
                if (!placed)
                    (void)o_AddTurret(city);
            }
        }
    }

    // BUG-1724 / P1-31: apply difficulty-scaled sell multiplier to removed turrets as well as removed buildings.
    float max_refund = applied_rem_refund +
                       (float)turrets_removed_ok * civ_rivals_logic::kDefaultTurretCost * sell_ratio;
    if (!riv && max_refund > 0.5f)
        civ_wallet::host_note_local_credit(from, max_refund); // BUG-1724: allow Guest's legitimate local sell refund in K_REPORT
    auto city_bld_slots = [](void* c) -> int {
        if (!c || !skg::readable((const uint8_t*)c + kCitySlots, 8))
            return 0;
        uint8_t* sb = F<uint8_t*>(c, kCitySlots);
        uint8_t* se = F<uint8_t*>(c, kCitySlots + 4);
        if (!sb || se <= sb || (se - sb) > 64 * 0x18)
            return 0;
        return std::min(32, (int)((se - sb) / 0x18));
    };
    auto city_turret_slots = [](void* c) -> int {
        if (!c || !skg::readable((const uint8_t*)c + 0x4B4 + 0x50, 8))
            return 0;
        uint8_t* sb = F<uint8_t*>(c, 0x4B4 + 0x50);
        uint8_t* se = F<uint8_t*>(c, 0x4B4 + 0x54);
        if (!sb || se <= sb || (se - sb) > 32 * 0x18)
            return 0;
        return (int)((se - sb) / 0x18);
    };
    int total_bld_slots = city_bld_slots(city);
    int total_turret_slots = city_turret_slots(city);
    int max_turret_req = total_turret_slots;
    if (!msg.added_turrets.empty())
        max_turret_req = std::min(max_turret_req, (int)msg.added_turrets.size());
    int want_add_turrets = (a_AddTurret && a_RemoveTurret)
                               ? std::max(0, std::min(max_turret_req, (int)msg.turret_delta + turrets_removed_ok))
                               : 0;
    float planned_add_blds = 0.0f;
    for (const auto& ab : msg.added)
        if (std::isfinite(ab.price) && ab.price > 0.0f)
            planned_add_blds += ab.price;
    float planned_max_spend = planned_add_blds + (float)want_add_turrets * civ_rivals_logic::kDefaultTurretCost;
    float planned_delta = civ_rivals_logic::clamp_planner_net_spend(msg.net_spend, planned_max_spend, max_refund);

    // 2. In Rivals mode, verify affordability BEFORE spawning any new buildings or turrets.
    bool abort_additions = false;
    if (riv && planned_delta > 0.5f) {
        void* pc = civ_rivals::civ_of_player(from);
        float cur_w = pc ? civ_rivals::civ_money(pc) : 0.0f;
        if (!pc || cur_w + 0.5f < planned_delta) {
            abort_additions = true;
            if (pc && max_refund > 0.5f)
                o_AddMoney(pc, max_refund, 0);
            if (C.sess) {
                char notice[160];
                snprintf(notice, sizeof notice, i18n::tr("planner: not enough Sporebucks (need %.0f, have %.0f)"),
                         planned_delta, cur_w);
                net::Writer nw;
                nw.str8(notice);
                C.sess->send_reliable_to(from, net::MSG_NOTICE, nw);
            }
            g_n.cmds_rejected++;
            H->log(M, SK_INFO,
                   "civ: aborted planner additions for player %u city %u: need %.0f, have %.0f (refunded %.0f for removals)",
                   (unsigned)from, (unsigned)msg.ci, planned_delta, cur_w, max_refund);
        }
    }

    // 3. Apply new buildings and turrets if affordable (or Together mode, where guest already paid locally).
    std::vector<void*> spawned_blds;
    std::unordered_set<void*> prev_turrets;
    if (!abort_additions) {
        int blds_refunded = 0;
        std::vector<std::pair<float, std::string>> failed_bld_refunds;
        float want_turret_refund = 0.0f;
        g_build_from = from;
        for (const auto& ab : msg.added) {
            if (void* b = build_in_city(city, ab.noun, {ab.pos.x, ab.pos.y, ab.pos.z}, false)) {
                if (ab.has_rot)
                    apply_bld_rot(b, ab.rot); // BUG-1726: apply building rotation
                float native_pr = vcall<float>(b, 0x5C / 4);
                float pr = civ_rivals_logic::authoritative_building_price(native_pr, ab.price);
                if (std::isfinite(pr) && pr > 0.0f)
                    applied_add_cost += pr;
                blds_added_ok++;
                spawned_blds.push_back(b);
            } else if (!riv && type_for_noun(ab.noun) != 0) {
                // BUG-1724 / BUG-2015: only consider whitelisted building nouns, capped to authoritative building
                // cost and the city's actual building slot capacity, then settled strictly against verified spend below.
                float cap = civ_rivals_logic::catalog_max_building_cost(ab.noun);
                if (g_build_fail_cost > 0.0f)
                    cap = std::min(cap, g_build_fail_cost);
                float safe_price = (std::isfinite(ab.price) && ab.price > 0.0f) ? std::min(ab.price, cap) : 0.0f;
                if (safe_price > 0.0f && total_bld_slots > 0 && blds_added_ok + blds_refunded < total_bld_slots) {
                    failed_bld_refunds.push_back({safe_price, g_build_fail ? g_build_fail : ""});
                    blds_refunded++;
                }
            }
        }
        g_build_from = -1;

        if (want_add_turrets > 0 && a_AddTurret && a_RemoveTurret) {
            if (riv) {
                for (auto& [t, p] : turrets_of(city)) {
                    (void)p;
                    prev_turrets.insert(t);
                }
            }
            callguard::Hold applying(g_applying);
            for (int i = 0; i < want_add_turrets; i++) {
                bool placed = false;
                if ((size_t)i < msg.added_turrets.size() && a_PlaceTurretSlot) {
                    net::Vec3 tp{msg.added_turrets[i].x, msg.added_turrets[i].y, msg.added_turrets[i].z};
                    int slot_idx = find_free_turret_slot_near(city, tp);
                    if (slot_idx >= 0)
                        placed = thiscall<uint8_t>(a_PlaceTurretSlot, city, slot_idx) != 0;
                }
                if (!placed)
                    placed = o_AddTurret(city);
                if (placed)
                    turrets_added_ok++;
                else
                    break;
            }
            if (!riv && turrets_added_ok < want_add_turrets) {
                // Cap Together turret refund to net-newly-purchased turrets that fit this city's turret slots
                // (never trusting raw msg.net_spend; settled strictly against verified host spend below).
                int paid_new_turrets = std::max(0, std::min(max_turret_req, (int)msg.turret_delta));
                int net_added_turrets = std::max(0, turrets_added_ok - turrets_removed_ok);
                int unpaid_turrets =
                    std::min(want_add_turrets - turrets_added_ok, std::max(0, paid_new_turrets - net_added_turrets));
                float unpaid = (float)unpaid_turrets * civ_rivals_logic::kDefaultTurretCost;
                if (unpaid > 0.5f)
                    want_turret_refund = unpaid;
            }
        }

        if (!riv) {
            // Settle verified built cost and verified destroyed-sell value before issuing any failure refunds.
            float verified_built_cost =
                applied_add_cost + (float)turrets_added_ok * civ_rivals_logic::kDefaultTurretCost;
            float total_failed_want = want_turret_refund > 0.5f ? want_turret_refund : 0.0f;
            for (const auto& [price, why] : failed_bld_refunds) {
                (void)why;
                total_failed_want += civlogic::refund_amount(price, 100000.f);
            }
            together_note_build_settled(from, verified_built_cost, max_refund, total_failed_want);
            for (const auto& [price, why] : failed_bld_refunds)
                together_request_build_refund(from, price, why.c_str());
            if (want_turret_refund > 0.5f)
                together_request_build_refund(from, want_turret_refund, "no free turret slot");
        }
    }

    // 4. Rivals authoritative settlement: charge net delta (rolling back additions if charge still fails) or credit net refund.
    if (riv && !abort_additions) {
        float max_spend = applied_add_cost + (float)turrets_added_ok * civ_rivals_logic::kDefaultTurretCost;
        float failed_add = std::max(0.0f, planned_max_spend - max_spend);
        float effective_spend = msg.net_spend - failed_add;
        // RTS-10: enforce authoritative [max_spend - max_refund, max_spend] bounds so spoofed wire net_spend cannot underpay.
        float delta = civ_rivals_logic::authoritative_planner_net_spend(effective_spend, max_spend, max_refund);
        if (delta > 0.5f) {
            if (!civ_rivals::host_charge_player(from, delta)) {
                callguard::Hold applying(g_applying);
                for (void* b : spawned_blds)
                    thiscall<void>(a_DestroyBuilding, city, b);
                if (turrets_added_ok > 0 && a_RemoveTurret) {
                    for (auto& [t, p] : turrets_of(city)) {
                        (void)p;
                        if (!prev_turrets.count(t))
                            thiscall<void>(a_RemoveTurret, city, t, 0);
                    }
                }
                blds_added_ok = 0;
                turrets_added_ok = 0;
                if (void* pc = civ_rivals::civ_of_player(from); pc && max_refund > 0.5f)
                    o_AddMoney(pc, max_refund, 0);
                if (C.sess) {
                    char notice[160];
                    snprintf(notice, sizeof notice, i18n::tr("planner: not enough Sporebucks (need %.0f)"), delta);
                    net::Writer nw;
                    nw.str8(notice);
                    C.sess->send_reliable_to(from, net::MSG_NOTICE, nw);
                }
                abort_additions = true;
                g_n.cmds_rejected++;
                H->log(M, SK_INFO,
                       "civ: rolled back planner additions for player %u city %u: host_charge_player(%.0f) failed",
                       (unsigned)from, (unsigned)msg.ci, delta);
            }
        } else if (delta < -0.5f) {
            if (void* pc = civ_rivals::civ_of_player(from))
                o_AddMoney(pc, -delta, 0);
        }
    }

    // 5. Apply cosmetic city ornaments & wall style (BUG-1664 / BUG-1700; deferred outside Present)
    if (!msg.removed_ornaments.empty() || !msg.added_ornaments.empty() || msg.wall_style != 0) {
        game::LiveRef city_ref = game::live_ref(city, 0x018C43E8u);
        uint32_t epoch = game::stage_epoch(modes::kCiv);
        auto rem_orns = msg.removed_ornaments;
        auto add_orns = msg.added_ornaments;
        uint32_t ws = msg.wall_style;
        auto do_cosmetics = [city_ref, epoch, rem_orns = std::move(rem_orns), add_orns = std::move(add_orns), ws]() {
            if (!is_host() || game::mode_id() != modes::kCiv || game::stage_epoch(modes::kCiv) != epoch)
                return;
            void* live_city = game::live(city_ref);
            if (!live_city || !city_listed(live_city))
                return;
            callguard::Hold applying(g_applying);
            for (const auto& ro : rem_orns) {
                if (std::isfinite(ro.x) && std::isfinite(ro.y) && std::isfinite(ro.z))
                    remove_ornament_near(live_city, {ro.x, ro.y, ro.z});
            }
            for (const auto& ao : add_orns) {
                if (std::isfinite(ao.pos.x) && std::isfinite(ao.pos.y) && std::isfinite(ao.pos.z))
                    add_ornament_in_city(live_city, ao.prop_id, {ao.pos.x, ao.pos.y, ao.pos.z});
            }
            if (ws != 0)
                apply_wall_style_on_city(live_city, ws);
            if (uint32_t cid = game::object_serial(live_city))
                g_orn_sent.erase(cid);
        };
        if (city_ref && !sk_post_outside_frame(H, std::move(do_cosmetics)))
            do_cosmetics();
    }

    if (blds_moved_ok || blds_added_ok)
        g_hp_sent.erase(city); // BUG-1782 (CIV-07): push updated building orientations promptly
    if (turrets_added_ok || turrets_removed_ok) {
        g_turret_sent.erase(city);
        if (H)
            host_send_turrets(msg.ci, city, H->time_seconds());
    }
    if (riv)
        civ_rivals::host_broadcast_assign_now();
    if (!abort_additions)
        g_n.cmds_done++;
    if (H)
        H->log(M, SK_INFO,
               "civ: planner sync applied for player %u city %u: -%d ~%d +%d blds, +%d/-%d turrets (BUG-1581)",
               (unsigned)from, (unsigned)msg.ci, blds_removed_ok, blds_moved_ok, blds_added_ok,
               turrets_added_ok, turrets_removed_ok);
}

static void host_drain_held_planner_syncs()
{
    g_held_planner_syncs.drain(
        planner_city() != nullptr, game::stage_epoch(modes::kCiv),
        [](const game::LiveRef& ref) { return game::alive(ref); },
        [](uint8_t from, void* live_city, const civ_rivals_logic::PlannerSyncMsg& msg) {
            host_apply_planner_sync(from, live_city, msg, true);
        });
}

// BUG-1581: handle WP-3 extended host commands (kCmdPlannerSync, kCmdSellVehicle) and refresh Civ Rivals
// city ownership before legacy CMD_BUILD / CMD_BUY in host_command. Returns true if consumed.
static bool host_handle_extra_cmd(uint8_t from, net::Reader& r)
{
    if (!r.left())
        return false;
    net::Reader peek = r;
    uint8_t kind = peek.u8();
    if (!peek.ok())
        return false;

    if (kind == civ_rivals_logic::kCmdPlannerSync) {
        r.u8();
        civ_rivals_logic::PlannerSyncMsg msg;
        if (!civ_rivals_logic::read_planner_sync(r, msg)) {
            g_n.cmds_rejected++;
            return true;
        }
        host_apply_planner_sync(from, host_city(msg.ci), msg, false);
        return true;
    }

    if (kind == kCmdNameAnthem) {
        r.u8();
        uint8_t sub = r.u8();
        if (sub != 0 || !g_fix_name_anthem_sync)
            return true;
        wire::civ::CmdNameAnthemCiv msg;
        if (!msg.read_sub_body(r)) {
            g_n.cmds_rejected++;
            return true;
        }
        const uint8_t ci = msg.city_idx;
        uint8_t mask = msg.mask;
        const std::string& cname = msg.city_name;
        const std::string& vname = msg.civ_name;
        const AnthemBlob& ab = msg.anthem;
        void* city = host_city(ci);
        if (!city || !city_listed(city)) {
            g_n.cmds_rejected++;
            return true;
        }
        uint32_t cpol = pol_of(city);
        bool riv = civ_rivals::active();
        // BUG-1728: in Together mode require city ownership for city renames, and disallow arbitrary guest
        // overwrites of the shared civilization name/anthem (Rivals allows on guest's own nation).
        bool allowed = false;
        if (riv) {
            allowed = civ_rivals::player_of_pol(cpol) == from;
        } else if (cpol != 0 && player_civ() && cpol == pol_of(player_civ())) {
            uint8_t co = owner_of_city(city);
            bool city_ok = (co == from || co == kShared);
            // BUG-1782 (CIV-17): in Together mode strip only civ-name/anthem bits for non-host senders so city rename applies.
            if (from != 0)
                mask &= ~(2u | 4u);
            allowed = (from == 0) || (city_ok && (mask & 1u) != 0);
        }
        if (!allowed) {
            g_n.cmds_rejected++;
            return true;
        }
        if ((mask & 1u) && !cname.empty())
            write_entity_name(city, cname);
        void* cciv = skg::readable(city, kCityCiv + 4) ? F<void*>(city, kCityCiv) : nullptr;
        if (cciv) {
            if ((mask & 2u) && !vname.empty())
                write_entity_name(cciv, vname);
            if (mask & 4u)
                apply_civ_anthem(cciv, ab);
        }
        if (uint32_t cid = game::object_serial(city))
            g_name_anthem_sent.erase(cid); // push immediately to all guests
        g_n.cmds_done++;
        return true;
    }

    if (kind == civ_rivals_logic::kCmdSellVehicle) {
        r.u8();
        wire::civ::CmdSellVehicle sv;
        const bool ok = sv.read_body(r);
        const uint16_t vid = sv.vid;
        HvRef x = hv_by_id(vid);
        if (!ok || !x || !hv_live(x) || !civlogic::owns(x.h->owner, from)) {
            g_n.cmds_rejected++;
            return true;
        }
        if (o_VehicleRemove) {
            if (civ_rivals::active()) {
                o_VehicleRemove(x.v, 1);
                civ_rivals::host_broadcast_assign_now();
            } else {
                civ_wallet::PayAs pay(from);
                o_VehicleRemove(x.v, 1);
            }
            g_n.cmds_done++;
            H->log(M, SK_INFO, "civ: sold vehicle #%u for player %u (BUG-1581)", (unsigned)vid, (unsigned)from);
        }
        return true;
    }

    if (kind == civ_rivals_logic::kCmdVehicleStance) {
        r.u8();
        wire::civ::CmdVehicleStance vs;
        const bool ok = vs.read_body(r);
        const uint16_t vid = vs.vid;
        const uint8_t stance = vs.stance;
        HvRef x = hv_by_id(vid);
        if (!ok || stance > 1 || !x || !hv_live(x) || !civlogic::owns(x.h->owner, from)) {
            g_n.cmds_rejected++;
            return true;
        }
        if (o_VehicleSetStance) {
            o_VehicleSetStance(x.v, (int)stance, false);
            g_n.cmds_done++;
            H->log(M, SK_INFO, "civ: set vehicle #%u stance=%u for player %u (BUG-1663)", (unsigned)vid,
                   (unsigned)stance, (unsigned)from);
        }
        return true;
    }

    if (kind == civ_rivals_logic::kCmdPieAction) {
        r.u8();
        civ_rivals_logic::PieActionMsg msg;
        if (!civ_rivals_logic::read_pie_action(r, msg)) {
            g_n.cmds_rejected++;
            return true;
        }
        void* city = host_city(msg.ci);
        bool riv = civ_rivals::active();
        if (riv && city && civ_rivals::player_of_pol(pol_of(city)) == from)
            g_city_owner[city] = from;
        uint8_t co = city ? owner_of_city(city) : 0xFF;
        // The old owner is still visible until the earlier gift runs outside the frame.
        if (!city || (co != from && co != kShared) ||
            (msg.op == civ_rivals_logic::PieOp::SellBuilding && host_city_transfer_pending(city))) {
            g_n.cmds_rejected++;
            return true;
        }
        void* hall = skg::readable(city, 0x324) ? F<void*>(city, 0x320) : nullptr;
        auto find_bld = [&](uint32_t noun, const civ_rivals_logic::Vec3& want) -> void* {
            // BUG-1724: never allow City Hall (+0x320 / 0x018EA1EB) or non-whitelisted nouns to be sold/demolished.
            if (noun && !type_for_noun(noun))
                return nullptr;
            net::Vec3 wp{want.x, want.y, want.z};
            void* best = nullptr;
            float bd = 15.0f;
            for (void* bl : vec_of((uint8_t*)city + kCityBuildings)) {
                uint32_t bn = bl ? game::noun_id(bl) : 0;
                if (!bl || bl == hall || !type_for_noun(bn) || (noun && bn != noun))
                    continue;
                net::Vec3 bp{};
                if (game::object_position(bl, bp)) {
                    float d = net::dist(bp, wp);
                    if (d < bd) {
                        bd = d;
                        best = bl;
                    }
                }
            }
            return best;
        };
        auto charge_player = [&](float cost) -> bool {
            if (!std::isfinite(cost) || cost <= 0.0f)
                return true;
            if (riv)
                return civ_rivals::host_charge_player(from, cost);
            void* pc = player_civ();
            if (!pc)
                return false;
            civ_wallet::PayAs pay(from);
            float avail = thiscall<float>(a_GetMoney, pc);
            if (!civlogic::can_pay(avail, cost))
                return false;
            thiscall<void>(a_SpendMoney, pc, cost);
            return true;
        };
        auto credit_player = [&](float amt) {
            if (!std::isfinite(amt) || amt <= 0.0f)
                return;
            if (riv) {
                civ_rivals::host_credit_player(from, amt);
                civ_rivals::host_broadcast_assign_now();
            } else if (!civ_wallet::host_refund(from, amt)) {
                if (void* pc = player_civ(); pc && o_AddMoney) {
                    sync_shared_spend_pool(H->time_seconds());
                    o_AddMoney(pc, amt, 0);
                    note_shared_host_wealth();
                }
            }
        };
        using civ_rivals_logic::PieOp;
        if (msg.op == PieOp::SellBuilding || msg.op == PieOp::DemolishBuilding) {
            void* b = find_bld(msg.noun, msg.pos);
            if (!b) {
                g_n.cmds_rejected++;
                return true;
            }
            bool ruined = skg::readable(b, kBuildingState + 4) && F<int>(b, kBuildingState) == 2;
            if (msg.op == PieOp::SellBuilding && ruined) {
                // BUG-1724: ruined buildings cannot be sold for cash.
                g_n.cmds_rejected++;
                return true;
            }
            float refund = 0.0f;
            if (msg.op == PieOp::SellBuilding) {
                float pr = vcall<float>(b, 0x5C / 4);
                refund = civ_rivals_logic::building_sell_refund(pr, ruined, current_sell_refund_ratio());
            }
            {
                callguard::Hold applying(g_applying);
                thiscall<void>(a_DestroyBuilding, city, b);
            }
            if (refund > 0.0f)
                credit_player(refund);
            g_n.cmds_done++;
            return true;
        }
        if (msg.op == PieOp::RepairBuilding) {
            void* b = find_bld(msg.noun, msg.pos);
            if (!b) {
                g_n.cmds_rejected++;
                return true;
            }
            float cost = vcall<float>(b, 0x60 / 4);
            if (!std::isfinite(cost) || cost < 0.0f)
                cost = 0.0f;
            if (!charge_player(cost)) {
                g_n.cmds_rejected++;
                return true;
            }
            {
                callguard::Hold applying(g_applying);
                vcall<void>((uint8_t*)b + 0x120, 0x2C / 4, 0);
            }
            if (riv)
                civ_rivals::host_broadcast_assign_now();
            g_hp_sent.erase(city);
            g_n.cmds_done++;
            return true;
        }
        if (msg.op == PieOp::RepairTurret) {
            net::Vec3 wp{msg.pos.x, msg.pos.y, msg.pos.z};
            void* tur = nullptr;
            float bd = 12.0f;
            for (auto& [t, p] : turrets_of(city)) {
                float d = net::dist(p, wp);
                if (d < bd) {
                    bd = d;
                    tur = t;
                }
            }
            if (!tur) {
                g_n.cmds_rejected++;
                return true;
            }
            float cost = a_TurretRepairCost ? thiscall<float>(a_TurretRepairCost, tur) : 0.0f;
            if (!std::isfinite(cost) || cost < 0.0f)
                cost = 0.0f;
            if (!charge_player(cost)) {
                g_n.cmds_rejected++;
                return true;
            }
            {
                callguard::Hold applying(g_applying);
                vcall<void>((uint8_t*)tur + 0x588, 0x2C / 4, 0);
            }
            if (riv)
                civ_rivals::host_broadcast_assign_now();
            g_turret_sent.erase(city);
            host_send_turrets(msg.ci, city, H->time_seconds());
            g_n.cmds_done++;
            return true;
        }
        return true;
    }

    if (kind == civ_rivals_logic::kCmdCommSurrender) {
        r.u8();
        wire::civ::CmdCommSurrender cs;
        const bool ok = cs.read_body(r);
        const uint32_t speaker_pol = cs.speaker_pol;
        // BUG-1723: reject kCmdCommSurrender unconditionally in Civ Rivals (prevents cross-mode Host annexation).
        if (!ok || !speaker_pol || !a_CityCaptureFromTalk || civ_rivals::active()) {
            g_n.cmds_rejected++;
            return true;
        }
        void* sc = thiscall<void*>(a_CivByPol, nm(), speaker_pol);
        void* pc = player_civ();
        // BUG-1723: verify NPC nation actually offered / is eligible for surrender on Host.
        if (!sc || !pc || sc == pc || !civ_rivals::host_npc_surrender_allowed(sc, pc, from)) {
            g_n.cmds_rejected++;
            return true;
        }
        // BUG-1728: defer a_CityCaptureFromTalk mutations out of Present via run_outside_frame + CaptureForHold.
        uint32_t epoch = game::stage_epoch(modes::kCiv);
        auto do_surrender = [epoch, speaker_pol, from]() {
            if (!is_host() || !active() || civ_rivals::active() || game::stage_epoch(modes::kCiv) != epoch ||
                !a_CityCaptureFromTalk)
                return;
            void* live_sc = thiscall<void*>(a_CivByPol, nm(), speaker_pol);
            void* live_pc = player_civ();
            if (!live_sc || !live_pc || live_sc == live_pc ||
                !civ_rivals::host_npc_surrender_allowed(live_sc, live_pc, from))
                return;
            uint32_t actor_pol = pol_of(live_pc);
            int cap_type = 0;
            auto pcs = vec_of((uint8_t*)live_pc + kCivCities);
            if (!pcs.empty() && skg::readable(pcs[0], kCitySpecialty + 4))
                cap_type = F<int>(pcs[0], kCitySpecialty);
            auto scs = vec_of((uint8_t*)live_sc + kCivCities);
            {
                CaptureForHold cap_hold(from);
                for (void* c : scs) {
                    if (c && !civ_rivals::block_capture(c, actor_pol))
                        thiscall<void>(a_CityCaptureFromTalk, c, actor_pol, cap_type, 1, 1);
                }
            }
            g_n.cmds_done++;
            H->log(M, SK_INFO, "civ: accepted NPC pol=0x%08X surrender for player %u (Together, BUG-1640/1723/1728)",
                   (unsigned)speaker_pol, (unsigned)from);
        };
        if (!sk_post_outside_frame(H, std::move(do_surrender)))
            do_surrender();
        return true;
    }

    // BUG-1581: refresh g_city_owner from political ID before legacy CMD_BUILD/CMD_BUY in Civ Rivals
    if ((kind == CMD_BUILD || kind == CMD_BUY) && civ_rivals::active()) {
        uint8_t ci = peek.u8();
        if (peek.ok()) {
            void* city = host_city(ci);
            if (city && civ_rivals::player_of_pol(pol_of(city)) == from)
                g_city_owner[city] = from;
        }
    }
    return false;
}

void on_message(uint8_t type, uint8_t from, net::Reader& r)
{
    if (!active() && type == net::MSG_CIV_CMD && g_ok && r.left()) {
        net::Reader peek = r;
        uint8_t pk = peek.u8();
        if (pk == kCmdNameAnthem && g_fix_name_anthem_sync) {
            r.u8();
            uint8_t sub = r.u8();
            if (in_space_rivals() || (is_host() && from != 0 && own_world::peer_elsewhere(from)) ||
                (is_guest() && own_world::space_other()))
                return;
            if (sub == 1 && ((is_host() && from != 0) || (is_guest() && from == 0))) { // Space colony rename
                wire::civ::CmdNameAnthemSpaceColony msg;
                // BUG-1702: validate wire coordinates are finite before caching/relaying.
                if (!msg.read_sub_body(r))
                    return;
                if (is_host() && from != 0) {
                    net::Writer rw;
                    msg.write(rw);
                    C.sess->broadcast_reliable(net::MSG_CIV_CMD, rw, from);
                }
                if (g_space_rename_held.size() >= 64)
                    g_space_rename_held.erase(g_space_rename_held.begin());
                g_space_rename_held.push_back({modes::current_world(), msg.place, msg.city_pos, std::move(msg.name)});
            } else if (sub == 2 && ((is_guest() && from == 0) || (is_host() && from != 0))) {
                // BUG-1733 / BUG-1735: bidirectional Space Together empire rename, deferred out of Present.
                wire::civ::CmdNameAnthemSpaceEmpire msg;
                if (msg.read_sub_body(r) && a_GetPlayerEmpire && a_StrAssign &&
                    game::mode_id() == modes::kSpace) {
                    std::string ename = std::move(msg.name);
                    g_empire_name_sent = ename;
                    if (is_host() && from != 0) {
                        net::Writer rw;
                        wire::civ::CmdNameAnthemSpaceEmpire{ename}.write(rw);
                        C.sess->broadcast_reliable(net::MSG_CIV_CMD, rw, from);
                    }
                    uint32_t sp_epoch = game::stage_epoch(modes::kSpace);
                    auto do_rename = [sp_epoch, ename = std::move(ename)]() {
                        if (game::mode_id() != modes::kSpace || game::stage_epoch(modes::kSpace) != sp_epoch ||
                            in_space_rivals() || (is_guest() && own_world::space_other()) || !a_GetPlayerEmpire ||
                            !a_StrAssign)
                            return;
                        void* emp = skg::cdecl_call<void*>(a_GetPlayerEmpire);
                        if (emp && skg::readable((uint8_t*)emp + 0x3C, 12)) {
                            std::u16string u16 = utf8_to_u16(ename);
                            if (!u16.empty())
                                thiscall<void>(a_StrAssign, (uint8_t*)emp + 0x3C, u16.c_str(),
                                               u16.c_str() + u16.size());
                        }
                    };
                    if (!sk_post_outside_frame(H, std::move(do_rename)))
                        do_rename();
                }
            }
            return;
        }
        if (pk == civlogic::kCmdSpacePlannerSync) {
            r.u8();
            if (in_space_rivals() || (is_host() && from != 0 && own_world::peer_elsewhere(from)) ||
                (is_guest() && own_world::space_other()))
                return; // BUG-1647 (#4): never leak or apply Space Colony Planner diffs in Space Rivals or separate Space saves
            civlogic::SpacePlannerSyncMsg msg;
            if (!civlogic::read_space_planner_sync(r, msg))
                return;
            uint8_t origin = (is_guest() && from == 0 && r.left() >= 1) ? r.u8() : from;
            g_n.space_planner_sync_in++;
            if (is_host() && from != 0) {
                net::Writer rw;
                civlogic::write_space_planner_sync(rw, msg);
                rw.u8(from); // BUG-1647 (#4): preserve true Guest sender ID when relaying Guest 1 -> Guest 2
                C.sess->broadcast_reliable(net::MSG_CIV_CMD, rw, from);
                if (g_space_planner_held.size() >= 128)
                    g_space_planner_held.erase(g_space_planner_held.begin());
                g_space_planner_held.push_back({from, modes::current_world(), std::move(msg), 0.0, 0.0});
            } else if (is_guest() && from == 0) {
                if (g_space_planner_held.size() >= 128)
                    g_space_planner_held.erase(g_space_planner_held.begin());
                g_space_planner_held.push_back({origin, modes::current_world(), std::move(msg), 0.0, 0.0});
            }
            return;
        }
    }
    if (!active() && type == net::MSG_CIV_CMD && g_ok && is_host() &&
        civlogic::space_build_routed(g_fix_space_build_route, game::mode_id() == modes::kSpace, r.left()) && r.left()) {
        net::Reader peek = r;
        if (peek.u8() == CMD_SPACE_BUILD) {
            if (!in_space_rivals() && !own_world::peer_elsewhere(from))
                host_space_build(from, r); // BUG-0751
            return;
        }
    }
    if (!active() && type == net::MSG_CIV_CMD && g_ok && is_guest() && from == 0 && r.left()) { // BUG-0884
        net::Reader peek = r;
        if (peek.u8() == CMD_SPACE_BUILD) {
            if (!in_space_rivals() && !own_world::space_other())
                guest_space_build(r);
            return;
        }
    }
    if (!active()) {
        if (type == net::MSG_CIV_CMD && g_fix_cmd_hold && g_ok && is_host() && r.left()) { // BUG-0693
            hold_command(from, r);
            H->log(M, SK_INFO, "civ: a command of player %u held: this game is not in Civ (mode %08X)", from, game::mode_id());
        }
        if (type == net::MSG_CIV_BUILD && g_ok && is_guest()) {
            net::Reader peek = r;
            uint8_t ci = peek.u8();
            uint32_t noun = peek.u32();
            if (peek.ok() && ci == kNextCitySite && (noun == 0 || noun == kFoundInstant)) {
                g_n.founds_outside++;
                H->log(M, SK_INFO, "civ: the host founded a city while this game is outside the Civ mode (mode %08X)",
                       game::mode_id());
            }
        }
        return;
    }
    prune_gone();
    if (type == net::MSG_CIV_STATE && is_guest()) {
        net::Reader peek = r;
        peek.u16();
        uint8_t chunk = peek.u8(), chunks = peek.u8();
        if (peek.ok() && (chunk == kShotChunk || chunk == kShotChunkFired) && chunks == 0) { // BUG-0477: the host's shooters
            guest_shots(peek, chunk == kShotChunkFired);
        } else if (peek.ok() && chunk == kHpChunk && chunks == 0) // BUG-0529: buildings' hit points
            guest_building_hp(peek);
        else if (peek.ok() && chunk == kTurretChunk && chunks == 0) // BUG-0484: turrets
            guest_turrets(peek);
        else if (peek.ok() && chunk == kTribeChunk && chunks == 0) // BUG-0539: old tribe villages
            guest_tribes(peek);
        else if (peek.ok() && chunk == kInfluenceChunk && chunks == 0) // BUG-1285, BUG-1287: religion, economy
            guest_influence(peek);
        else if (peek.ok() && chunk == kVehKinChunk && chunks == 0) // BUG-0438: 20 Hz moving-vehicle kinematics
            guest_veh_kin(r);
        else if (peek.ok() && chunk == kSwFxChunk && chunks == 0) // BUG-1664: superweapon visual FX replay
            guest_sw_fx(peek);
        else if (peek.ok() && chunk == kOrnamentChunk && chunks == 0) // BUG-1664: city ornaments & wall style sync
            guest_ornaments(peek);
        else if (peek.ok() && chunk == kNameAnthemChunk && chunks == 0) // BUG-1672: city/civ name & anthem sync
            guest_name_anthem(peek);
        else if (peek.ok() && chunk == kSpecialtyChunk && chunks == 0) // BUG-1726: all-city specialty sync
            guest_specialty_chunk(peek);
        else if (peek.ok() && chunk == kNodeCaptureChunk && chunks == 0) // BUG-2043: spice geyser capture & hostile bars
            guest_node_captures(peek);
        else if (peek.ok() && chunk == kVehRosterChunk && chunks == 0) // BUG-2044: vehicle order badges & under-attack pulse
            guest_veh_roster_status(peek);
        else if (peek.ok() && chunk == kTradeCashVfxChunk && chunks == 0) // BUG-2045: trade delivery +Sporebucks VFX
            guest_trade_cash_vfx(peek);
        else if (!g_veh_hold) // (tests, BUG-0951: `coop.civ vehhold`)
            guest_state(r);
    }
    else if (type == net::MSG_CIV_CMD && is_host()) {
        // Planner may have closed while HeldPump is still settling. Keep dependent
        // orders behind earlier buys, transfers and specialty picks until replay.
        if (r.left() && civlogic::city_order(r.cur(), r.left()) && civlogic::city_order_waiting(g_held.q))
            return hold_command(from, r);
        if (g_fix_cmd_hold && planner_open() && r.left()) {
            // BUG-2034: an unpaused planner need not stall movement outside its moved-objects map.
            // Keep the BUG-1690 hold for paused games, economy, attacks and vehicles in the planner.
            net::Reader peek = r;
            uint8_t cmd = peek.u8();
            bool live = cmd == CMD_MOVE && pause_guard::no_mp_pause_enabled() && !world::time_paused() &&
                        !world::save_busy() && !world::load_queued() && !world::cinematic_playing();
            auto free_vehicle = [from](uint16_t id) {
                HvRef x = hv_by_id(id);
                return x && civlogic::owns(x.h->owner, from) && game::alive(game::LiveRef{x.v, x.serial, kVehicleNoun}) &&
                       !planner_moves(x.v);
            };
            if (cmd != civlogic::kCmdSpacePlannerSync && cmd != civ_rivals_logic::kCmdPlannerSync &&
                civlogic::planner_holds_order(r, live, free_vehicle)) {
                hold_command(from, r);
                H->log(M, SK_INFO, "civ: holding command %u of player %u while host City Planner is open (queued=%u, BUG-1804)",
                       (unsigned)cmd, (unsigned)from, (unsigned)g_held.q.q.size());
                return;
            }
        }
        if (!host_handle_extra_cmd(from, r))
            host_command(from, r, &g_held.q);
    }
    else if (type == net::MSG_CIV_CMD && is_guest() && from == 0 && r.left()) { // BUG-0982: the host's question
        if (r.u8() == kCmdSpecialty)
            guest_specialty_ask(r);
    }
    else if (type == net::MSG_CIV_BUILD && is_guest())
        guest_build(r);
    else if (type == net::MSG_CIV_ALARM && is_guest()) {
        wire::civ::Alarm al;
        if (al.read(r) && al.city_idx < g_host_cities.size())
            show_alarm(g_host_cities[al.city_idx], al.kind, al.owner);
    }
}

extern void clear_held_builds();
extern size_t held_builds_count();
extern void clear_shots_in();

// the tables keyed by game pointers that only the co-op mechanics use (BUG-0040, BUG-0059): a new
// session or world must not inherit them (a city or vehicle at a reused address)
static void clear_coop_tables(bool restore_speed)
{
    if (restore_speed && g_ok && game::mode_id() == modes::kCiv && nm()) {
        g_exist_frame = ~0ull; // the game's vehicle list of now (a load may have freed the ones listed this frame)
        for (auto& [v, b] : g_boost)
            if (g_fix_boost_restore ? boost_ours(v, b) : exists(v)) {
                F<float>(v, 0x218) = b.orig;
                g_n.boost_restored++;
            }
    }
    g_boost.clear();
    g_alarm_at.clear();
    g_siege.clear();
    g_joint_told.clear();
    g_city_gifted.clear();
    g_city_captured.clear(); // BUG-0875
    g_capture_by.clear();
    g_capture_toast_at.clear();
    g_bfix_seen.clear();
    g_ui_city = nullptr;
    g_buy_capture_city = nullptr;
    clear_held_builds();
    g_held_planner_syncs.clear();
    g_shots.clear(); // BUG-0477
    clear_shots_in();
    g_turret_shooters.clear();
    g_hp_sent.clear();
    g_turret_sent.clear();
    g_turret_seen.clear();
    g_orn_sent.clear();
    g_name_anthem_sent.clear();
    g_space_rename_held.clear();
    g_empire_name_sent.clear();
    g_empire_name_at = -10.0;
    g_wall_style_by_city.clear();
    g_tribe_extra_seen.clear();
    g_repel_at.clear();
    g_away_capture_sent.clear(); // BUG-1727: reset unreset Civ containers
    clear_guest_wait_design();
    clear_host_offslot_seen();
    g_host_was_away_civ = false;
    g_host_away_handover_until = -100.0;
    g_roster_spawning_owner = 0xFF;
}

void on_session_end()
{
    guest_cancel_claiming_nodes(true); // pass2 (#302 P2 #7): cancel Guest mid-claim geysers on disconnect (never Host)
    took_clear(); // BUG-1416
    planner_out_clear(); // BUG-1417
    g_held.clear(); // BUG-0693
    g_space_held.clear(); // BUG-0766 / BUG-0884
    g_space_out.clear();
    g_space_planner_snap = SpacePlannerSnap{}; // BUG-1627
    g_space_planner_held.clear();
    own_designs_session_end(); // BUG-1274 (before BUG-0670's: the culture keys first)
    host_buildings_session_end(); // BUG-0670
    caption_disarm(); // BUG-0224
    clear_coop_tables(true);
    g_shots.clear();
    clear_shots_in();
    g_turret_shooters.clear();
    g_hp_sent.clear();
    g_turret_sent.clear();
    g_turret_seen.clear();
    g_orn_sent.clear();
    g_name_anthem_sent.clear();
    g_space_rename_held.clear();
    g_empire_name_sent.clear();
    g_empire_name_at = -10.0;
    g_wall_style_by_city.clear();
    g_tribe_extra_seen.clear();
    hv_clear();
    gv_clear();
    reset_veh_kin(); // BUG-0438
    g_city_owner.clear();
    g_host_cities.clear();
    g_split_for.clear();
    g_kept_cities.clear(); // B7.1: never leak kept-city cache across sessions
    g_kept_key.clear();
    g_kept_tried = false;
    g_was_rivals_active = false;
    g_city_short_since = -1;
}
LIFECYCLE_HOOK("civ.session", lifecycle::kSessionEnd, -44, [](const lifecycle::Ctx&) { on_session_end(); }, true); // C2 (BUG-1141): end_session

// a load (or a stage change): every vehicle and city of the old world is freed. Before BUG-0059 civ
// had no such reset: the host kept the old vehicle table (a new vehicle at a reused address kept an
// old id and a player owner, even an NPC nation's one) and the guest the old host-city table.
void on_world_change()
{
    // the vehicle / building editors have no co-op adapter either (coop.cpp sees "no local" as a
    // world change): the world stays, and the owners must not be lost with it
    uint32_t m = game::mode_id();
    if (m == modes::kEdit || m == modes::kEditor)
        return;
    g_n.world_resets++;
    took_clear(); // BUG-1416: the taken mirrors' civilizations are freed with the world
    planner_out_clear(); // BUG-1417 (the cities are freed)
    g_bld_rekeyed.clear(); // BUG-0670 (the buildings are freed)
    caption_disarm();
    reset_veh_kin(); // BUG-0438
    // BUG-0773: after a real load the vehicles are gone and nothing is written (boost_ours: in the game's list now,
    // the same nation, still the speed the mod wrote); a world change seen while they live gives their speed back
    clear_coop_tables(g_fix_boost_restore);
    // BUG-0223: the tables are forgotten here, not through on_session_end (its restoring clear
    // would write +0x218 into the old world's vehicles if the order ever changed)
    hv_clear();
    gv_clear();
    reset_veh_kin(); // BUG-0438
    g_city_owner.clear();
    g_host_cities.clear();
    g_split_for.clear();
    g_kept_tried = false; // BUG-0950: the next split gives the new world's kept owners back
    g_claims_serial = 0; // E1 (BUG-1153): the claims of the world loaded now come from the store again
    g_city_claim.clear();
    g_veh_claim.clear();
    g_cities_matched = g_vehs_matched = false;
    g_kept_key.clear();
    g_wall_style_by_city.clear();
    g_orn_sent.clear();
    g_name_anthem_sent.clear();
    g_space_rename_held.clear();
    g_empire_name_sent.clear();
    g_kept_at = H->time_seconds() + 3.0; // nothing is written over the kept owners before that
    g_city_short_since = -1;
    g_cities_waiting_told = 0;
    g_rx.reset();
    g_exist_frame = ~0ull;
}

// BUG-0223: which Civ world is open. Before, a single frame without the stage's local entity (an
// anchor built from the player civ's first city) counted as a world change: the host dropped the
// vehicle table, every city's owner and the boosts while the world was still there. C2 (BUG-1141):
// world_id.h is the one answer (the stage counter, leaving Civ for a mode that is not an editor,
// another player civilization object or save file); coop.cpp fires the hook below.
// C2 (BUG-1141): the Civ world that was open changed or closed (world_id.h fires it; an editor
// visit keeps it, decision 2)
LIFECYCLE_HOOK("civ.world", lifecycle::kWorldChange, -44, [](const lifecycle::Ctx& c) {
    // BUG-1699: clear city metadata caches on Space planet/world transitions as well as Civ world changes.
    if (c.from_stage == stage_epoch::index_of(modes::kSpace)) {
        g_wall_style_by_city.clear();
        g_orn_sent.clear();
        g_name_anthem_sent.clear();
        g_space_rename_held.clear();
        g_empire_name_sent.clear();
        return;
    }
    if (c.from_stage != stage_epoch::index_of(modes::kCiv))
        return;
    g_n.world_checks_fired++;
    if (g_ok)
        H->log(M, SK_INFO, "civ: the world changed (%s, epoch %u)", world_id::why_name((world_id::Why)c.why),
               game::stage_epoch(modes::kCiv));
    on_world_change();
}, true);
// the Civ world's root object for world_id.h (coop.cpp): the player civilization, null outside Civ
const void* world_anchor()
{
    if (game::mode_id() != modes::kCiv || !g_ok || !nm())
        return nullptr;
    if (const void* orig = civ_rivals::orig_player_civ_ptr())
        return orig;
    return player_civ();
}


void for_each_owned(void (*fn)(void* obj, const net::Vec3& pos, uint8_t owner, bool city, void* user), void* user)
{
    if (!active())
        return;
    struct CityEntry {
        void* o;
        net::Vec3 p;
        uint8_t owner;
    };
    struct VehEntry {
        void* o;
        net::Vec3 p;
        uint8_t owner;
        bool selected;
        bool on_screen;
        float screen_dist2;
    };
    std::vector<CityEntry> cities;
    std::vector<VehEntry> vehs;
    if (g_cmd_listed_fix) { // BUG-1053: only objects the game's list has now (one walk), the callbacks after it
        game::LiveScope live;
        for (auto& [c, o] : g_city_owner)
            if (c && o != kShared && game::listed(c))
                cities.push_back({c, city_pos(c), o});
        if (is_host()) {
            hv_each([&](const HvRef& x) {
                if (x.h->owner != 0xFE && hv_alive_quiet(x)) {
                    bool sel = skg::readable(x.v, kVSelected + 1) && F<uint8_t>(x.v, kVSelected) != 0;
                    vehs.push_back({x.v, veh_pos(x.v), x.h->owner, sel, false, 1e30f});
                }
            });
        } else {
            gv_each([&](const GvRef& x) {
                if (x.v && x.g->owner != 0xFE && gv_ok(x)) {
                    bool sel = skg::readable(x.v, kVSelected + 1) && F<uint8_t>(x.v, kVSelected) != 0;
                    vehs.push_back({x.v, veh_pos(x.v), x.g->owner, sel, false, 1e30f});
                }
            });
        }
    } else {
        for (auto& [c, o] : g_city_owner)
            if (c && game::object_alive(c) && o != kShared)
                cities.push_back({c, city_pos(c), o});
        if (is_host()) {
            hv_each([&](const HvRef& x) {
                if (x.h->owner != 0xFE) {
                    bool sel = skg::readable(x.v, kVSelected + 1) && F<uint8_t>(x.v, kVSelected) != 0;
                    vehs.push_back({x.v, veh_pos(x.v), x.h->owner, sel, false, 1e30f});
                }
            });
        } else {
            gv_each([&](const GvRef& x) {
                if (x.v && x.g->owner != 0xFE) {
                    bool sel = skg::readable(x.v, kVSelected + 1) && F<uint8_t>(x.v, kVSelected) != 0;
                    vehs.push_back({x.v, veh_pos(x.v), x.g->owner, sel, false, 1e30f});
                }
            });
        }
    }

    // Cities are always emitted (never clustered or capped).
    for (const auto& c : cities)
        fn(c.o, c.p, c.owner, true, user);

    // B8: cluster nearby vehicles of the same owner and cap emitted vehicle tags per player so a
    // 25-60+ plane/boat fleet does not flood the screen with stacked nameplates.
    int sw = 0, sh = 0;
    if (H && H->screen_size)
        H->screen_size(&sw, &sh);
    float cx = sw > 0 ? sw * 0.5f : 0.f;
    float cy = sh > 0 ? sh * 0.5f : 0.f;
    if (H && H->world_to_screen) {
        for (auto& v : vehs) {
            float len = std::sqrt(v.p.x * v.p.x + v.p.y * v.p.y + v.p.z * v.p.z);
            float up = len > 1.f ? 6.f / len : 0.f;
            float w[3] = {v.p.x + v.p.x * up, v.p.y + v.p.y * up, v.p.z + v.p.z * up}, sc[2] = {};
            if (H->world_to_screen(w, sc) && std::isfinite(sc[0]) && std::isfinite(sc[1])) {
                bool in_bounds = sw <= 0 || sh <= 0 ||
                                 (sc[0] >= -60.f && sc[0] <= sw + 60.f && sc[1] >= -60.f && sc[1] <= sh + 60.f);
                if (in_bounds) {
                    v.on_screen = true;
                    float dx = sc[0] - cx, dy = sc[1] - cy;
                    v.screen_dist2 = dx * dx + dy * dy;
                }
            }
        }
    }
    std::sort(vehs.begin(), vehs.end(), [](const VehEntry& a, const VehEntry& b) {
        if (a.selected != b.selected)
            return a.selected > b.selected;
        if (a.on_screen != b.on_screen)
            return a.on_screen > b.on_screen;
        if (a.screen_dist2 != b.screen_dist2)
            return a.screen_dist2 < b.screen_dist2;
        return (uintptr_t)a.o < (uintptr_t)b.o;
    });
    constexpr float kVehClusterRadius = 22.0f;
    constexpr size_t kMaxVehTagsPerOwner = 6;
    std::unordered_map<uint8_t, std::vector<net::Vec3>> emitted;
    for (const auto& v : vehs) {
        auto& kept = emitted[v.owner];
        if (kept.size() >= kMaxVehTagsPerOwner)
            continue;
        bool near_existing = false;
        for (const net::Vec3& kp : kept) {
            if (net::dist(v.p, kp) < kVehClusterRadius) {
                near_existing = true;
                break;
            }
        }
        if (near_existing)
            continue;
        kept.push_back(v.p);
        fn(v.o, v.p, v.owner, false, user);
    }
}

std::string status()
{
    char b[768];
    if (C.sess && C.sess->role() == net::Role::Host)
        snprintf(b, sizeof b,
                 "civ(host): vehicles=%u cities=%u owned_cities=%u cmds_done=%u rejected=%u builds_sent=%u gifts=%u "
                 "trade_pairs=%d trade_total=%d joint_hits=%u military_hits=%u religious=%u alarms=%u votes=%u sw_unvoted=%u boosts=%u "
                 "cities_founded=%u unselected=%u movie=%d buys_refused=%u chunks=%u max_chunk=%u siege_npc=%u creature_orders=%u/%u cmd_gone=%u\n",
                 (unsigned)hv_count(), (unsigned)g_host_cities.size(), (unsigned)g_city_owner.size(), g_n.cmds_done,
                 g_n.cmds_rejected, g_n.builds_sent, g_n.gifts, g_trade_pairs, g_trade_total, g_n.joint_hits, g_n.military_hits,
                 g_n.religious_boosts, g_n.alarms, g_n.votes, g_n.sw_unvoted, (unsigned)g_boost.size(), g_n.cities_founded, g_n.unselected, (int)movie_playing(), g_n.buys_refused, g_n.last_chunks,
                 g_n.max_chunk, g_n.siege_npc, g_n.creature_near, g_n.creature_moves, g_n.cmd_gone);
    else
        snprintf(b, sizeof b,
                 "civ(guest): mirrors=%u created=%u removed=%u cities=%u cmds_sent=%u builds_in=%u captures_in=%u "
                 "orders_dropped=%u growth_blocked=%u nodes_in=%u cities_in=%u cities_blocked=%u unselected=%u movie=%d "
                 "buildings_fixed=+%u/-%u off_slot=%u moved=%u ruins_in=%u ruins_differ=%u incomplete=%u older_chunks=%u income_blocked=%u cities_caught_up=%u ai_spawns_blocked=%u away_orders=%u local=%d founds_outside=%u mirror_place_skipped=%u away_ground=%u removed_local=%u\n",
                 (unsigned)gv_count(), g_n.created, g_n.removed, (unsigned)g_host_cities.size(), g_n.cmds_sent, g_n.builds_in,
                 g_n.captures_in, g_n.orders_dropped, g_n.growth_blocked, g_n.nodes_in, g_n.cities_in, g_n.cities_blocked, g_n.unselected, (int)movie_playing(), g_n.bfix_added,
                 g_n.bfix_removed, g_n.bfix_off_slot, g_n.bfix_moved, g_n.ruins_in, g_n.ruins_differ, g_rx.incomplete, g_rx.older, g_n.income_blocked, g_n.cities_caught_up, g_n.ai_spawns_blocked, g_n.away_orders, (int)local_play(), g_n.founds_outside, g_n.mirror_place_skipped, g_n.away_ground_checks, g_n.removed_local);
    char pl[260];
    snprintf(pl, sizeof pl, "planner: open=%d held=%u kills_held=%u kills_waiting=%u picks_refused=%u builds_held=%u build_orphans=%u save_stripped=%u cards_skipped=%u owner_unknown=%u met=%d build_refunds=%u/%.0f\n",
             planner_city() ? 1 : 0, g_n.planner_held, g_n.planner_kills_held, (unsigned)kill_waiting_count(),
             g_n.planner_picks_refused, (unsigned)held_builds_count(), g_n.build_orphans, g_n.save_stripped, g_n.cards_skipped, g_n.owner_unknown, g_met,
             g_n.build_refunds, g_build_refunded);
    char sh[320];
    snprintf(sh, sizeof sh, "shots: seen=%u tx=%u rx=%u active=%u fired=%u no_mirror=%u no_tool=%u hits_dropped=%u hits=%u no_attacker=%u att_vt=%08X targets=%u/%u no_target=%u counted=%d tried=%u refused=%u stops=%u released=%u\n",
             g_shots_seen, g_shots_tx, g_shots_rx, (unsigned)g_shots_in.size(), g_shots_fired,
             g_shots_nomirror, g_shots_notool, g_hits_dropped, g_n.hits_guest, g_n.hits_noatt, (unsigned)g_hit_att_vt, g_n.shots_tgt_found, g_n.shots_tgt_wanted, g_n.shots_notarget, (int)g_fix_shot_fired, g_n.shots_tried, g_n.shots_refused, g_n.shot_stops_seen, g_n.shot_released);
    char spb[240]; // BUG-0751
    snprintf(spb, sizeof spb, "space_planner: sent=%u built=%u away=%u failed=%u kept=%u kept_built=%u relayed=%u relay_in=%u dropped=%u city_written=%u\n",
             g_n.space_builds_sent, g_n.space_builds_in, g_n.space_builds_away, g_n.space_builds_failed,
             (unsigned)g_space_held.size(), g_n.space_held_built, g_n.space_relayed, g_n.space_relay_in,
             g_n.space_planner_dropped, g_n.space_city_written);
    char bh[160];
    snprintf(bh, sizeof bh, "building_hp: tx=%u rx=%u lowered=%u raised=%u no_match=%u\n", g_n.hp_tx, g_n.hp_rx, g_n.hp_lowered,
             g_n.hp_raised, g_n.hp_nomatch);
    std::string lf = "local_fire:";
    for (auto& [ra, e] : g_local_fire) {
        char x[64];
        snprintf(x, sizeof x, " %08X=%u/%u(vt %08X)", (unsigned)ra, e.fired, e.calls, (unsigned)e.owner_vt);
        lf += x;
    }
    lf += " tools:";
    for (auto& [k, n] : g_shot_tools) {
        char x[32];
        snprintf(x, sizeof x, " %08X=%u", k, n);
        lf += x;
    }
    lf += "\n";
    char tr[120];
    snprintf(tr, sizeof tr, "tribe_ruins: tx=%u rx=%u removed=%u\n", g_n.tribes_tx, g_n.tribes_rx, g_n.tribes_removed);
    lf += tr;
    lf += ff_status();
    char mo[320]; // BUG-1236, BUG-1461, BUG-1478
    snprintf(mo, sizeof mo, "money: npc_money_held=%u passive_noted=%u income_cause=%d local_play_gate=%d holds=%d world_cmds_dropped=%u sw_paid_own=%u sw_short_own=%u\n",
             g_npc_money_held, g_passive_noted, (int)g_income_cause_fix, (int)g_local_play_gate_fix, (int)guest_holds(), g_n.world_cmds_dropped,
             g_sw_paid_own, g_sw_short_own);
    lf += mo;
    char tu[160];
    snprintf(tu, sizeof tu, "turrets: tx=%u rx=%u blocked=%u added=%u removed=%u\n", g_n.turret_tx, g_n.turret_rx,
             g_n.turrets_blocked, g_n.turrets_added, g_n.turrets_removed);
    char ts[128];
    snprintf(ts, sizeof ts, "turret_shots: fix=%d seen=%u fired=%u bad_combatant=%u\n", (int)g_fix_turret_weapon,
             g_n.turret_shots_seen, g_n.turret_fired, g_n.bad_comb);
    return std::string(b) + pl + sh + ts + bh + tu + lf + spb;
}

void for_each_target(void (*fn)(const char* kind, int id, int owner, const net::Vec3& pos, void* user), void* user)
{
    if (!active())
        return;
    if (g_cmd_listed_fix) { // BUG-1053: only objects the game's list has now (one walk), the callbacks after it
        struct E {
            const char* kind;
            int id, owner;
            net::Vec3 p;
        };
        std::vector<E> es;
        {
            game::LiveScope live;
            for (size_t i = 0; i < g_host_cities.size(); i++)
                if (void* c = g_host_cities[i]; c && game::listed(c)) {
                    uint8_t o = owner_of_city(c);
                    es.push_back({"city", (int)i, o == 0xFF ? -1 : (int)o, city_pos(c)});
                }
            if (is_host()) {
                hv_each([&](const HvRef& x) {
                    if (x.h->owner != 0xFE && hv_alive_quiet(x))
                        es.push_back({"vehicle", x.id, x.h->owner, veh_pos(x.v)});
                });
            } else
                gv_each([&](const GvRef& x) {
                    if (x.g->owner != 0xFE && gv_ok(x)) // (BUG-0951)
                        es.push_back({"vehicle", x.id, x.g->owner, veh_pos(x.v)});
                });
        }
        for (auto& e : es)
            fn(e.kind, e.id, e.owner, e.p, user);
        return;
    }
    for (size_t i = 0; i < g_host_cities.size(); i++)
        if (void* c = g_host_cities[i]) {
            uint8_t o = owner_of_city(c);
            fn("city", (int)i, o == 0xFF ? -1 : (int)o, city_pos(c), user);
        }
    if (is_host()) {
        hv_each([&](const HvRef& x) {
            if (x.h->owner != 0xFE && game::object_alive(x.v))
                fn("vehicle", x.id, x.h->owner, veh_pos(x.v), user);
        });
    } else {
        gv_each([&](const GvRef& x) {
            if (x.g->owner != 0xFE && gv_ok(x)) // (BUG-0951)
                fn("vehicle", x.id, x.g->owner, veh_pos(x.v), user);
        });
    }
}

std::string list()
{
    std::string out;
    char b[300];
    if (!g_ok || !nm())
        return out;
    void* pc = player_civ();
    auto cities = all_cities();
    for (size_t i = 0; i < cities.size(); i++) {
        void* c = cities[i];
        net::Vec3 p = city_pos(c);
        uint8_t o = owner_of_city(c);
        auto blds = vec_of((uint8_t*)c + 0x340);
        int ruins = 0; // buildings destroyed (combatant +0x120, state +0x34 == 2; 0x8E8220)
        float hp = 0;
        for (void* bl : blds) {
            ruins += F<int>(bl, 0x120 + 0x34) == 2;
            hp += F<float>(bl, 0x120 + 0x38);
        }
        snprintf(b, sizeof b,
                 "city %d %p pol=%08X%s owner=%d buildings=%u pos=(%.0f %.0f %.0f) capture=%.0f/%08X convert=%.0f buy=%.0f "
                 "ruins=%d hp=%.0f spec=%d\n",
                 host_index_of_city(c), c, pol_of(c), pc && pol_of(c) == pol_of(pc) ? " (player)" : "",
                 o == 0xFF ? -1 : (int)o, (unsigned)blds.size(), p.x, p.y, p.z, F<float>(c, 0x748),
                 F<uint32_t>(c, 0x74C), F<float>(c, 0x750), F<float>(c, 0x758), ruins, hp, F<int>(c, kCitySpecialty));
        out += b;
    }
    for (void* v : all_vehicles()) {
        net::Vec3 p = veh_pos(v);
        uint16_t id = 0;
        if (C.sess && C.sess->role() == net::Role::Host) {
            HvRef it = hv_find(v);
            id = it ? it.id : 0;
        } else {
            GvRef it = gv_of(v);
            id = it ? it.id : 0;
        }
        uint8_t o = owner_of_vehicle(v);
        // the current order (mOrders +0xB68, element {target, pos, type, issuer}): type, -1 none
        uint8_t* ob = F<uint8_t*>(v, kVOrders);
        uint8_t* oe = F<uint8_t*>(v, kVOrders + 4);
        int otype = ob && oe > ob ? *(int*)(ob + 0x10) : -1;
        // the order's own place (element +4, Vector3; BUG-0222: tests check whose order the game took)
        float ox = otype >= 0 ? *(float*)(ob + 4) : 0, oy = otype >= 0 ? *(float*)(ob + 8) : 0,
              oz = otype >= 0 ? *(float*)(ob + 12) : 0;
        snprintf(b, sizeof b,
                 "  veh #%u %p pol=%08X owner=%d purpose=%d loco=%d sel=%u hp=%.0f pos=(%.1f %.1f %.1f) order=%d "
                 "opos=(%.1f %.1f %.1f) scale=%.2f model=%08X serial=%u\n",
                 id, v, pol_of(v), o == 0xFF ? -1 : (int)o, F<int>(v, kVPurpose), F<int>(v, kVLoco),
                 F<uint8_t>(v, kVSelected), F<float>(v, kVHp), p.x, p.y, p.z, otype, ox, oy, oz, game::object_scale(v),
                 F<uint32_t>(v, kVModelKey), (unsigned)game::object_serial(v)); // (serial: the game's object, BUG-1481)
        out += b;
        GvRef gx = id && !(C.sess && C.sess->role() == net::Role::Host) ? gv_find(id) : GvRef{};
        if (gx) { // BUG-0186: the guest's view of the mirror (on the same line)
            out.pop_back();
            const GV& gi = *gx.g;
            const net::Vec3& ev = gi.est.vel;
            snprintf(b, sizeof b, " age=%.1f err=%.1f pushed=%.1f pushed5s=%.1f vel=%.1f top=%.1f jumps=%u htop=%.1f\n",
                     H->time_seconds() - gi.seen, gi.err, gi.pushed, gi.pushed_max,
                     std::sqrt(ev.x * ev.x + ev.y * ev.y + ev.z * ev.z), F<float>(v, 0x218), gi.est.capped,
                     gi.host_top);
            out += b;
        }
    }
    return out;
}

// coop.census (census.h): every vehicle with its net id, owner (player id, 254 an NPC civ's) and
// position; key = the political id of its civilization
void census_rows(std::vector<census::Row>& out)
{
    if (!g_ok || !nm())
        return;
    bool host = C.sess && C.sess->role() == net::Role::Host;
    for (void* v : all_vehicles()) {
        census::Row r;
        r.kind = 'v';
        if (host) {
            HvRef it = hv_find(v);
            r.id = it ? it.id : -1;
        } else {
            GvRef it = gv_of(v);
            r.id = it ? it.id : -1;
        }
        r.own = r.id < 0 ? "local" : host ? "host" : "mirror";
        uint8_t o = owner_of_vehicle(v);
        r.owner = o == 0xFF ? -1 : o;
        r.key = pol_of(v);
        r.alive = F<uint8_t>(v, kVDead) ? 0 : 1;
        r.hp = F<float>(v, kVHp);
        r.pos = veh_pos(v);
        out.push_back(r);
    }
}

// ---- debug (tests): the same hooked paths the UI uses ----
void* local_vehicle(uint16_t id)
{
    if (C.sess && C.sess->role() == net::Role::Host)
        return hv_by_id(id).v;
    return gv_live(id); // (BUG-0951)
}

bool near_vehicle(const net::Vec3& p, float radius)
{
    struct Ctx { const net::Vec3* p; float r; uint8_t me; bool hit; } ctx{&p, radius, (uint8_t)(C.sess ? C.sess->my_id() : 0), false};
    for_each_target([](const char* kind, int, int owner, const net::Vec3& pos, void* user) {
        auto* q = (Ctx*)user;
        if (!q->hit && owner == q->me && !strcmp(kind, "vehicle") && net::dist(pos, *q->p) < q->r)
            q->hit = true;
    }, &ctx);
    return ctx.hit;
}

bool center(net::Vec3& p)
{
    if (!g_ok || game::mode_id() != modes::kCiv)
        return false;
    void* pc = player_civ();
    auto cs = pc ? vec_of((uint8_t*)pc + kCivCities) : std::vector<void*>{};
    if (cs.empty())
        return false;
    p = city_pos(cs[0]);
    return true;
}

std::vector<net::Vec3> local_positions()
{
    std::vector<net::Vec3> v;
    uint8_t me = C.sess ? C.sess->my_id() : 0;
    for (void* x : all_vehicles())
        if (owner_of_vehicle(x) == me)
            v.push_back(game::position(x));
    return v;
}


void for_each_diag(void (*fn)(const char* key, const net::Vec3& p, void* user), void* user)
{
    if (!active() || is_host())
        return;
    double now = H->time_seconds();
    char k[8];
    gv_each([&](const GvRef& x) {
        const GV& g = *x.g;
        if (!gv_ok(x) || now - g.seen > 3.0) // (BUG-0951)
            return;
        snprintf(k, sizeof k, "w%u", (unsigned)x.id);
        fn(k, g.est.at(now, net::g_lead_fix ? net::g_one_way : 0.03), user);
        snprintf(k, sizeof k, "e%u", (unsigned)x.id);
        fn(k, net::Vec3{(float)(now - g.est.t), net::dist(net::Vec3{}, g.est.vel), g.err}, user);
    });
}

std::vector<syncdbg::Entry> sync_entries()
{
    std::vector<syncdbg::Entry> v;
    auto alive = all_vehicles();
    auto live = [&](void* x) { return std::find(alive.begin(), alive.end(), x) != alive.end(); };
    if (C.sess && C.sess->role() == net::Role::Host) {
        hv_each([&](const HvRef& x) {
            if (live(x.v))
                v.push_back({"v" + std::to_string(x.id), veh_pos(x.v), veh_rot(x.v)});
        });
    } else {
        gv_each([&](const GvRef& x) {
            if (x.v && live(x.v))
                v.push_back({"v" + std::to_string(x.id), veh_pos(x.v), veh_rot(x.v)});
        });
    }
    return v;
}

// Spore keeps map vehicles selected behind the Planner. F9 must ignore them until it closes.
static void own_selection(std::vector<uint16_t>& vehicles, int& city)
{
    uint8_t me = C.sess->my_id();
    city = -1;
    bool editing = planner_city() != nullptr;
    game::LiveScope live; // (BUG-1053: one walk)
    if (!editing && C.sess->role() == net::Role::Host) {
        hv_each([&](const HvRef& x) {
            if (x.h->owner == me && (!g_cmd_listed_fix || hv_alive_quiet(x)) && F<uint8_t>(x.v, kVSelected))
                vehicles.push_back(x.id);
        });
    } else if (!editing)
        gv_each([&](const GvRef& x) {
            if (x.v && x.g->owner == me && (g_cmd_listed_fix ? gv_ok(x) : true) && F<uint8_t>(x.v, kVSelected)) // (BUG-1053)
                vehicles.push_back(x.id);
        });
    // The guest's closing diff must be sent before a gift, even on the close frame.
    bool ui_mine = g_ui_city && g_ui_city != g_planner_snap.city && owner_of_city(g_ui_city) == me;
    int ui_idx = ui_mine ? host_index_of_city(g_ui_city) : -1;
    civlogic::GivePick pick = civlogic::choose_give_target(editing, !vehicles.empty(), ui_mine, ui_idx);
    if (pick.kind == civlogic::GiveKind::City)
        city = pick.city_idx;
}

int own_selected(bool* is_city)
{
    if (!active())
        return 0;
    std::vector<uint16_t> v;
    int city;
    own_selection(v, city);
    if (is_city)
        *is_city = v.empty() && city >= 0;
    return v.empty() ? (city >= 0 ? 1 : 0) : (int)v.size();
}

int give_selected(uint8_t to)
{
    if (!active() || civ_rivals::active() || to == C.sess->my_id())
        return 0;
    std::vector<uint16_t> v;
    int city;
    own_selection(v, city);
    if (v.empty() && city < 0)
        return 0;
    wire::civ::CmdGive g;
    g.what = v.empty() ? 1 : 0;
    g.to = to;
    if (v.empty()) {
        auto ref = game::live_ref(g_ui_city, kCityNoun);
        if (!ref)
            return 0;
        g_local_gifts.pending[ref.p] = {ref, H->time_seconds()};
        g.ids.push_back((uint16_t)city);
    } else {
        g.ids.assign(v.begin(), v.begin() + std::min<size_t>(v.size(), wire::civ::CmdGive::kMaxIds));
    }
    net::Writer w;
    g.write(w);
    if (C.sess->role() == net::Role::Host) {
        net::Reader r(w.data.data(), w.data.size());
        if (v.empty() && (planner_open() || civlogic::city_order_waiting(g_held.q)))
            hold_command(C.sess->my_id(), r);
        else
            host_command(C.sess->my_id(), r);
    } else
        send_cmd(w);
    if (v.empty())
        g_ui_city = nullptr;
    return v.empty() ? 1 : (int)v.size();
}

} // namespace civ
