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
#include "modsdk_hooks.h"
#include "pause_guard_rt.h"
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

int tool_type(void* tool) { return vcall<int>(tool, 0x58 / 4); }

void for_each_player_tool(void (*fn)(void* tool, int type, const net::Vec3& pos, void* user), void* user)
{
    void* t = g_ok ? player_tribe() : nullptr;
    if (!t || IsBadReadPtr((uint8_t*)t + kToolsOff, 8))
        return;
    void** b = F<void**>(t, kToolsOff);
    void** e = F<void**>(t, kToolsOff + 4);
    if (!b || e < b || e - b > 64 || IsBadReadPtr(b, (e - b) * 4))
        return;
    std::vector<void*> v(b, e); // a copy: fn may make a tool (the vector grows)
    for (void* tool : v) {
        net::Vec3 p;
        if (tool && game::object_alive(tool) && game::object_position(tool, p))
            fn(tool, tool_type(tool), p, user);
    }
}

// the rotation of the model's up (+Z) onto the planet's up at p (the planet's centre is the origin)
net::Quat upright(const net::Vec3& p)
{
    float l = std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z);
    if (l < 1.f)
        return {0, 0, 0, 1};
    float nx = p.x / l, ny = p.y / l, nz = p.z / l;
    net::Quat q{-ny, nx, 0.f, 1.f + nz};
    float ql = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (ql < 1e-4f)
        return {1, 0, 0, 0};
    return {q.x / ql, q.y / ql, q.z / ql, q.w / ql};
}

static uintptr_t a_LayoutSlotRemove = 0;
static uintptr_t a_LayoutSlotSet = 0;
static uintptr_t a_LayoutFindSlot = 0;
static uintptr_t a_TribeCreateTotem_bldg = 0;
static uintptr_t a_ChooseNewHutModel_bldg = 0;
static uintptr_t a_UpgradeFirepit_bldg = 0;

using NotifyToolSel_t = void(SK_THISCALL*)(void*);
static NotifyToolSel_t o_NotifyToolSel = nullptr;
static void SK_THISCALL h_NotifyToolSel(void* self)
{
    if (!self || !skg::readable((const uint8_t*)self + 0x19D0, 4) || !F<void*>(self, 0x19D0))
        return;
    o_NotifyToolSel(self);
}

static bool probe_ep1_bytes(uintptr_t addr, const uint8_t* sig, size_t n)
{
    if (!addr || !skg::readable((const void*)addr, n))
        return false;
    return std::memcmp((const void*)addr, sig, n) == 0;
}

static bool read_tribe_layout_slots(void* tribe, uint8_t*& out_layout, uint8_t*& out_beg, size_t& out_count)
{
    out_layout = nullptr;
    out_beg = nullptr;
    out_count = 0;
    if (!tribe || !skg::readable((const uint8_t*)tribe + 0x40C, 4))
        return false;
    uint8_t* layout = (uint8_t*)tribe + 0x3B4;
    uint8_t* beg = F<uint8_t*>(layout, 0x50);
    uint8_t* end = F<uint8_t*>(layout, 0x54);
    if (!beg || end < beg || ((uintptr_t)(end - beg) % 24u) != 0u)
        return false;
    size_t count = (size_t)(end - beg) / 24u;
    if (count == 0 || count > 256 || !skg::readable(beg, count * 24u))
        return false;
    out_layout = layout;
    out_beg = beg;
    out_count = count;
    return true;
}

static void clear_tool_layout_slot(void* tribe, void* tool)
{
    if (!tribe || !tool || !a_LayoutSlotRemove)
        return;
    uint8_t* layout = nullptr;
    uint8_t* beg = nullptr;
    size_t count = 0;
    if (!read_tribe_layout_slots(tribe, layout, beg, count))
        return;
    void* gd = game::cast(tool, 0x017F243Bu);
    if (!gd)
        gd = tool;
    for (size_t i = 0; i < count; i++) {
        uint8_t* slot = beg + i * 24u;
        void* obj = F<void*>(slot, 4);
        if (obj == gd || obj == tool)
            thiscall<void>(a_LayoutSlotRemove, slot);
    }
}

static bool tool_dragged(void* tool) { return skg::readable((const uint8_t*)tool + kToolDragOff, 1) && F<uint8_t>(tool, kToolDragOff) != 0; }

static void sync_tool_layout_slot(void* tribe, void* tool, const net::Vec3& pos)
{
    if (!tribe || !tool || !a_LayoutSlotSet || !std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z))
        return;
    uint8_t* layout = nullptr;
    uint8_t* beg = nullptr;
    size_t count = 0;
    if (!read_tribe_layout_slots(tribe, layout, beg, count))
        return;
    void* gd = game::cast(tool, 0x017F243Bu);
    if (!gd)
        gd = tool;

    int target_idx = -1;
    float p[3] = {pos.x, pos.y, pos.z};
    if (a_LayoutFindSlot) {
        target_idx = thiscall<int>(a_LayoutFindSlot, layout, (const float*)p);
    } else {
        std::vector<tribe_logic::LayoutSlotPos> sps;
        sps.reserve(count);
        for (size_t i = 0; i < count; i++) {
            const float* c = (const float*)(beg + i * 24u + 0x0Cu);
            sps.push_back({c[0], c[1], c[2]});
        }
        target_idx = tribe_logic::find_nearest_layout_slot(sps, pos.x, pos.y, pos.z);
    }
    if (target_idx < 0 || (size_t)target_idx >= count)
        return;

    auto live_tools = tribe_tools(tribe);
    std::vector<std::pair<void*, void*>> live_pairs;
    live_pairs.reserve(live_tools.size());
    for (void* lt : live_tools) {
        if (!lt)
            continue;
        void* lgd = game::cast(lt, 0x017F243Bu);
        live_pairs.push_back({lt, lgd ? lgd : lt});
    }

    std::vector<tribe_logic::LayoutSlotState> slot_states(count);
    std::vector<void*> slot_live_tools(count, nullptr);
    for (size_t i = 0; i < count; i++) {
        uint8_t* slot = beg + i * 24u;
        const float* c = (const float*)(slot + 0x0Cu);
        void* occ = F<void*>(slot, 4);
        auto& st = slot_states[i];
        st.x = c[0];
        st.y = c[1];
        st.z = c[2];
        st.occupied = (occ != nullptr);
        if (occ == gd || occ == tool) {
            st.is_self = true;
        } else if (occ != nullptr) {
            for (const auto& [lt, lgd] : live_pairs) {
                if (lt == tool || lgd == gd)
                    continue;
                if (occ == lt || occ == lgd) {
                    st.is_live_other = true;
                    st.other_dragged = tool_dragged(lt);
                    slot_live_tools[i] = lt;
                    break;
                }
            }
        }
    }

    // Pass 3 TC-01: Plan slot relocation before mutating mToolLayout so no live tool is ever evicted/orphaned.
    auto plan = tribe_logic::plan_tool_layout_sync(slot_states, target_idx, pos.x, pos.y, pos.z);
    if (!plan.valid || plan.tool_dst_idx < 0 || (size_t)plan.tool_dst_idx >= count)
        return;
    if ((plan.clear_self_old || plan.clear_stale_occupant || plan.relocate_other_from >= 0) && !a_LayoutSlotRemove)
        return;

    if (plan.clear_self_old) {
        for (size_t i = 0; i < count; i++) {
            if ((int)i == plan.tool_dst_idx)
                continue;
            uint8_t* slot = beg + i * 24u;
            void* occ = F<void*>(slot, 4);
            if (occ == gd || occ == tool)
                thiscall<void>(a_LayoutSlotRemove, slot);
        }
    }

    if (plan.relocate_other_from >= 0 && plan.relocate_other_to >= 0 &&
        (size_t)plan.relocate_other_from < count && (size_t)plan.relocate_other_to < count) {
        uint8_t* src_slot = beg + (size_t)plan.relocate_other_from * 24u;
        uint8_t* dst_slot = beg + (size_t)plan.relocate_other_to * 24u;
        void* other_occ = F<void*>(src_slot, 4);
        void* other_tool = slot_live_tools[(size_t)plan.relocate_other_from];
        if (other_occ) {
            if (F<void*>(dst_slot, 4) != nullptr)
                thiscall<void>(a_LayoutSlotRemove, dst_slot);
            thiscall<void>(a_LayoutSlotSet, dst_slot, other_occ); // AddRef before RemoveObject to preserve refcount
            thiscall<void>(a_LayoutSlotRemove, src_slot);
            const float* rc = (const float*)(dst_slot + 0x0Cu);
            if (other_tool && std::isfinite(rc[0]) && std::isfinite(rc[1]) && std::isfinite(rc[2]))
                game::set_object_position(other_tool, {rc[0], rc[1], rc[2]});
        }
    } else if (plan.clear_stale_occupant) {
        uint8_t* dst_slot = beg + (size_t)plan.tool_dst_idx * 24u;
        if (F<void*>(dst_slot, 4) != nullptr)
            thiscall<void>(a_LayoutSlotRemove, dst_slot);
    }

    uint8_t* dst_slot = beg + (size_t)plan.tool_dst_idx * 24u;
    void* cur_occ = F<void*>(dst_slot, 4);
    if (cur_occ != gd && cur_occ != tool) {
        if (cur_occ != nullptr) {
            if (!a_LayoutSlotRemove)
                return;
            thiscall<void>(a_LayoutSlotRemove, dst_slot);
        }
        thiscall<void>(a_LayoutSlotSet, dst_slot, gd);
    }
    if (plan.tool_dst_idx != target_idx) {
        const float* dc = (const float*)(dst_slot + 0x0Cu);
        if (std::isfinite(dc[0]) && std::isfinite(dc[1]) && std::isfinite(dc[2]))
            game::set_object_position(tool, {dc[0], dc[1], dc[2]});
    }
}

bool sync_tool_layout_for(void* tool, const net::Vec3& pos)
{
    if (!tool || !std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z))
        return false;
    if (!game::set_object_position(tool, pos))
        return false;
    void* owner_tribe = nullptr;
    if (skg::readable((const uint8_t*)tool + 0x1F8, 4)) {
        void* cand = F<void*>(tool, 0x1F8);
        if (cand && game::listed(cand, kTribeNoun))
            owner_tribe = cand;
    }
    if (!owner_tribe && g_ok)
        owner_tribe = player_tribe();
    if (owner_tribe)
        sync_tool_layout_slot(owner_tribe, tool, pos);
    return true;
}

void* make_player_tool(int type, const net::Vec3& pos)
{
    void* t = g_ok ? player_tribe() : nullptr;
    if (!t || type < 1 || type > 10 || !a_ToolModelReset || !a_SetToolPurchased)
        return nullptr;
    if (modsdk_hooks::has_hooks(SC_HOOK_TRIBE_BUILDING)) {
        ScEvTribeBuilding ev{};
        ev.struct_size = static_cast<uint32_t>(sizeof(ev));
        ev.action = 0u; // place
        ev.tribe_id = skg::readable(t, 0x28) ? game::object_serial(t) : 0u;
        ev.building_type = static_cast<uint32_t>(type);
        ev.pos = {pos.x, pos.y, pos.z};
        ev.is_host = is_host() ? 1u : 0u;
        if (modsdk_hooks::dispatch(SC_HOOK_TRIBE_BUILDING, &ev) == SC_HOOK_BLOCK)
            return nullptr;
    }
    // the palette's placement (0xD13C05): CreateTool (vt 0xB4), SetTribe (tool vt 0x64), 0xC9D2D0; the
    // finish (0xD10F90) puts it into a layout slot of the village and sets the purchased bit
    void* tool = vcall<void*>(t, 0xB4 / 4, type);
    if (!tool)
        return nullptr;
    vcall<void>(tool, 0x64 / 4, t);
    thiscall<void>(a_ToolModelReset, tool);
    void* sp = game::cast(tool, 0x1186577);
    if (sp) {
        float p[3] = {pos.x, pos.y, pos.z};
        net::Quat r = upright(pos);
        float q[4] = {r.x, r.y, r.z, r.w};
        vcall<void>(sp, 0x38 / 4, (const float*)p);
        vcall<void>(sp, 0x3C / 4, (const float*)q);
    }
    sync_tool_layout_slot(t, tool, pos);
    thiscall<void>(a_SetToolPurchased, t, type);
    if (skg::readable(tool, 0xA4)) {
        F<uint32_t>(tool, 0x84) |= 8u; // BUG-1858: mark placed tool rack state bits as native placement does
        F<uint8_t>(tool, 0xA2) = 0;    // BUG-2027: clear cSpatialObject+0x6E mbInvalidPlacement (renders bright red at 0x00E92A64)
    }
    return tool;
}

std::vector<void*> tribe_tools(void* t)
{
    std::vector<void*> v;
    if (!t || IsBadReadPtr((uint8_t*)t + kToolsOff, 8))
        return v;
    void** b = F<void**>(t, kToolsOff);
    void** e = F<void**>(t, kToolsOff + 4);
    if (!b || e < b || e - b > 64 || IsBadReadPtr(b, (e - b) * 4))
        return v;
    for (void** it = b; it < e; ++it)
        if (*it && game::object_alive(*it))
            v.push_back(*it);
    return v;
}
void* g_test_dragged; // tests: the tool `coop.tribe buy` drags

// this game's tribe of the host's index i (the host: its own list; a guest: the mapping of the last tribe state)
void* tribe_of_index(int i)
{
    if (i < 0)
        return nullptr;
    if (is_host()) {
        auto ts = all_tribes();
        return i < (int)ts.size() && i < 32 ? ts[i] : nullptr;
    }
    void* t = i < (int)g_guest.local_tribe_of.size() ? g_guest.local_tribe_of[i] : nullptr;
    if (t && g_world_map_fix) { // BUG-0672: a tribe of this world only (the entry may be of a world that is gone)
        auto ts = all_tribes();
        if (std::find(ts.begin(), ts.end(), t) == ts.end()) {
            if (g_map_stale_skipped++ < 8)
                H->log(M, SK_WARN, "tribe: the host's tribe %d maps to %p, no tribe of this world: not used (BUG-0672)", i, t);
            return nullptr;
        }
    }
    return t;
}

void for_each_tool(bool all, ToolFn fn, void* user)
{
    if (!g_ok)
        return;
    void* pt = player_tribe();
    std::vector<void*> ts;
    if (all)
        ts = all_tribes();
    else if (pt)
        ts.push_back(pt);
    for (size_t ti = 0; ti < ts.size() && ti < 64; ti++) {
        void* t = ts[ti];
        int ix = -1;
        if (is_host())
            ix = all ? (ti < 32 ? (int)ti : -1) : -1;
        else
            for (size_t i = 0; i < g_guest.local_tribe_of.size(); i++)
                if (g_guest.local_tribe_of[i] == t) {
                    ix = (int)i;
                    break;
                }
        if (is_host() && !all) { // the player tribe's index in the host's table
            auto at = all_tribes();
            auto f = std::find(at.begin(), at.end(), t);
            ix = f != at.end() && f - at.begin() < 32 ? (int)(f - at.begin()) : -1;
        }
        for (void* tool : tribe_tools(t)) { // a copy: fn may make or remove a tool
            net::Vec3 p;
            if (tool_dragged(tool) || !game::object_position(tool, p))
                continue;
            fn(tool, tool_type(tool), ix, t == pt, p, user);
        }
    }
}

// queue_bar_rebuild() is declared in tribe_internal.h (BUG-1561 / BUG-2000).

void* make_tool_in(void* t, int type, const net::Vec3& pos)
{
    if (!t || type < 1 || type > 10 || !a_ToolModelReset || !a_SetToolPurchased)
        return nullptr;
    void* tool = vcall<void*>(t, 0xB4 / 4, type);
    if (!tool)
        return nullptr;
    vcall<void>(tool, 0x64 / 4, t);
    thiscall<void>(a_ToolModelReset, tool);
    void* sp = game::cast(tool, 0x1186577);
    if (sp) {
        float p[3] = {pos.x, pos.y, pos.z};
        net::Quat r = upright(pos);
        float q[4] = {r.x, r.y, r.z, r.w};
        vcall<void>(sp, 0x38 / 4, (const float*)p);
        vcall<void>(sp, 0x3C / 4, (const float*)q);
    }
    sync_tool_layout_slot(t, tool, pos);
    thiscall<void>(a_SetToolPurchased, t, type);
    if (skg::readable(tool, 0xA4)) {
        F<uint32_t>(tool, 0x84) |= 8u; // BUG-1858: mark placed tool rack state bits as native placement does
        F<uint8_t>(tool, 0xA2) = 0;    // BUG-2027: clear cSpatialObject+0x6E mbInvalidPlacement (renders bright red at 0x00E92A64)
    }
    if (t == player_tribe() && type >= 1 && type <= 6)
        queue_bar_rebuild();
    return tool;
}

void* make_tool(int tribe, int type, const net::Vec3& pos)
{
    void* t = g_ok ? tribe_of_index(tribe) : nullptr;
    if (!t || net::dist(tribe_pos(t), pos) > 150.f) // a tool stands in its village (a stale mapping: not here)
        return nullptr;
    return make_tool_in(t, type, pos);
}

int has_tool_type(int tribe, int type)
{
    void* t = g_ok ? tribe_of_index(tribe) : nullptr;
    if (!t)
        return -1;
    for (void* tool : tribe_tools(t))
        if (tool_type(tool) == type)
            return 1;
    return 0;
}

// GD-56 (BUG-1810): Track Tribe Together tool shack buyer/owner on Host so non-owner Guests cannot sell/move others' shacks.
struct TogetherToolOwner {
    uint32_t serial = 0;
    std::string owner_key;
    uint8_t owner_id = 0;
};
static std::unordered_map<void*, TogetherToolOwner> g_together_tool_owner;
std::unordered_map<uint8_t, double> g_tool_owner_notice_at;
static std::map<std::pair<uint8_t, int>, double> g_together_tool_unpaid_at;
static uint32_t g_host_last_pt_tools = 0;
LIFECYCLE_STATE(
    "tribe.tool_owner", lifecycle::kSession | lifecycle::kWorld, nullptr,
    [] {
        g_together_tool_owner.clear();
        g_tool_owner_notice_at.clear();
        g_together_tool_unpaid_at.clear();
        g_host_last_pt_tools = 0;
    },
    []() -> size_t { return g_together_tool_owner.size() + g_together_tool_unpaid_at.size(); });

std::string stable_player_key(uint8_t pid)
{
    std::string k = store::key_of(pid);
    if (!k.empty())
        return k;
    return pid == 0 ? std::string("host") : ("slot:" + std::to_string((unsigned)pid));
}

static bool together_tool_can_modify(uint8_t from, void* tool)
{
    if (!tool || from == 0)
        return true;
    std::string actor_key = stable_player_key(from);
    auto it = g_together_tool_owner.find(tool);
    if (it != g_together_tool_owner.end() && it->second.serial == game::object_serial(tool)) {
        bool owner_present = false;
        if (C.sess) {
            for (const auto& pl : C.sess->players()) {
                if (stable_player_key(pl.id) == it->second.owner_key ||
                    (it->second.owner_key.empty() && pl.id == it->second.owner_id)) {
                    owner_present = true;
                    break;
                }
            }
        }
        return tribe_logic::can_modify_together_tool_shack(from, actor_key, it->second.owner_id, it->second.owner_key,
                                                           owner_present);
    }
    // Untracked shack in player_tribe() was placed by Host (or came from Host's save): Host is present.
    return tribe_logic::can_modify_together_tool_shack(from, actor_key, 0, stable_player_key(0), true);
}

static void notify_tool_shack_denied(uint8_t from)
{
    if (!C.notice || !C.sess)
        return;
    double now = H ? H->time_seconds() : 0.0;
    double last = g_tool_owner_notice_at.count(from) ? g_tool_owner_notice_at[from] : -1e9;
    if (now - last < 4.0)
        return;
    g_tool_owner_notice_at[from] = now;
    C.notice(C.sess->name_of(from) + ": " +
             i18n::tr("you can only sell or move your own tool shacks"));
}

bool remove_tool(void* tool)
{
    if (!g_ok || !tool)
        return false;
    g_together_tool_owner.erase(tool);
    int kind = tool_type(tool);
    for (void* t : all_tribes())
        for (void* x : tribe_tools(t))
            if (x == tool) {
                clear_tool_layout_slot(t, tool);
                vcall<void>(t, 0xB8 / 4, tool);
                if (t == player_tribe() && kind >= 1 && kind <= 6)
                    queue_bar_rebuild(); // BUG-1778 (TRIBE-15): drop removed tool slot from ability bar
                return true;
            }
    return false;
}

bool can_modify_together_tool(uint8_t from, void* tool, bool notify_denied)
{
    bool ok = together_tool_can_modify(from, tool);
    if (!ok && notify_denied)
        notify_tool_shack_denied(from);
    return ok;
}

// Defined in tribe.cpp (keeps tribe_internal.h untouched).
extern int32_t together_tribe_food();
extern bool consume_together_food_paid(int32_t cost, double now);
extern bool spend_together_food(int32_t cost);

static bool tribe_tool_unlocked_for(bool rivals_on, uint8_t from, void* pt, int type)
{
    if (from == 0 || type == 10)
        return true; // Host local or Fire Pit (always unlocked)
    if (type < 1 || type > 9)
        return false;
    if (pt && skg::readable(pt, 0x19DC) && (F<uint32_t>(pt, 0x19D8) & (1u << type)) != 0)
        return true; // already purchased/unlocked on this tribe (includes Draft/Gift unlocks)
    if (!rivals_on) {
        // Together mode: base starter tools (1=Flaming Torches, 2=Stone Axes, 5=Maracas) plus cTribeUI+0xA8 unlocks.
        if (type == 1 || type == 2 || type == 5)
            return true;
        uint16_t mask = read_unlocked_tool_mask();
        return (mask & (1u << (type - 1))) != 0;
    }
    uint32_t tier = pt && skg::readable(pt, 0x3C) ? F<uint32_t>(pt, 0x38) : 0u;
    uint16_t planner = tier == 0 && (type == 3 || type == 6) ? tribe_rivals::starter_tool_mask() : 0u;
    return tribe_rivals::rival_tool_unlocked(type, tier, planner);
}

uint32_t g_tools_bought;
bool buy_player_tool_for(uint8_t from, int type, const net::Vec3& pos)
{
    const bool rivals_on = tribe_rivals::active();
    void* pt = g_ok ? (rivals_on ? tribe_rivals::tribe_of_player(from) : player_tribe()) : nullptr;
    if (!std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z))
        return false;
    float d = pt ? net::dist(tribe_pos(pt), pos) : 1e9f;
    bool replacing = false;
    if (pt) {
        for (void* tool : tribe_tools(pt)) {
            net::Vec3 p;
            if (tool_type(tool) != type || !game::object_position(tool, p))
                continue;
            if (net::dist(p, pos) < 2.f)
                return false; // there already
            if (tool_dragged(tool))
                return false; // this game's player is placing one of the type now
            if (!rivals_on && !together_tool_can_modify(from, tool)) {
                notify_tool_shack_denied(from);
                return false; // GD-56: non-owner Guest cannot replace/move another player's shack
            }
            replacing = true;
        }
    }
    const bool unlocked = replacing || tribe_tool_unlocked_for(rivals_on, from, pt, type);
    const double now = H ? H->time_seconds() : 0.0;
    int32_t food = rivals_on ? tribe_rivals::player_food(from) : together_tribe_food();
    bool charge_together_food = false;
    if (!rivals_on && from != 0 && !replacing && unlocked && type >= 1 && type <= 9) {
        int32_t cost = tribe_rivals::tool_buy_cost(type, false);
        if (cost > 0 && !consume_together_food_paid(cost, now)) {
            // Defer once (~1 s) if MSG_RES_ADD is racing just behind worldobj tool_buy, then enforce Host food spend.
            auto key = std::make_pair(from, type);
            auto it = g_together_tool_unpaid_at.find(key);
            if (it == g_together_tool_unpaid_at.end() || now - it->second > 15.0) {
                g_together_tool_unpaid_at[key] = now;
                return false;
            }
            if (now - it->second < 1.0)
                return false;
            charge_together_food = true;
        }
    }
    auto plan = tribe_rivals::plan_tool_buy(rivals_on, from, type, d, replacing, food, pt != nullptr, unlocked,
                                            charge_together_food);
    if (!plan.ok) {
        if (rivals_on && from != 0 && plan.food_cost > 0)
            tribe_rivals::sync_player_food(from);
        return false;
    }
    if (!rivals_on && from != 0)
        g_together_tool_unpaid_at.erase({from, type});
    // the palette's placement of a type the tribe has: the old one goes (0xD13C05: RemoveObject, RemoveTool)
    for (void* tool : tribe_tools(pt))
        if (tool_type(tool) == type) {
            g_together_tool_owner.erase(tool);
            clear_tool_layout_slot(pt, tool);
            vcall<void>(pt, 0xB8 / 4, tool);
        }
    void* tool = make_tool_in(pt, type, pos);
    if (tool) {
        if (!rivals_on) {
            g_together_tool_owner[tool] = {game::object_serial(tool), stable_player_key(from), from};
            if (type >= 1 && type <= 9)
                g_host_last_pt_tools |= (1u << type);
        }
        if (plan.food_cost > 0) {
            if (rivals_on)
                tribe_rivals::spend_player_food(from, plan.food_cost);
            else
                (void)spend_together_food(plan.food_cost);
        }
        g_tools_bought++;
    }
    return tool != nullptr;
}

bool buy_player_tool(int type, const net::Vec3& pos)
{
    return buy_player_tool_for(0, type, pos);
}

// ---------------- BUG-1642 Together tool sell + BUG-1662 Planner move/rotate & stance emote ----------------
static bool tool_get_pose(void* tool, net::Vec3& out_pos, net::Quat& out_rot)
{
    void* sp = tool ? game::cast(tool, 0x1186577u) : nullptr;
    if (!sp || !vtable_ok(sp, 0x40))
        return false;
    const float* p = vcall<const float*>(sp, 0x2C / 4);
    const float* q = vcall<const float*>(sp, 0x30 / 4);
    if (!p || !q || !skg::readable(p, 12) || !skg::readable(q, 16))
        return false;
    if (!std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(p[2]) || !std::isfinite(q[0]) ||
        !std::isfinite(q[1]) || !std::isfinite(q[2]) || !std::isfinite(q[3]))
        return false;
    out_pos = {p[0], p[1], p[2]};
    out_rot = {q[0], q[1], q[2], q[3]};
    return true;
}

static bool tool_set_pose(void* tool, const net::Vec3& pos, const net::Quat& rot)
{
    void* sp = tool ? game::cast(tool, 0x1186577u) : nullptr;
    if (!sp || !vtable_ok(sp, 0x40))
        return false;
    if (!std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z) || !std::isfinite(rot.x) ||
        !std::isfinite(rot.y) || !std::isfinite(rot.z) || !std::isfinite(rot.w))
        return false;
    float p[3] = {pos.x, pos.y, pos.z};
    float q[4] = {rot.x, rot.y, rot.z, rot.w};
    vcall<void>(sp, 0x38 / 4, (const float*)p);
    vcall<void>(sp, 0x3C / 4, (const float*)q);
    if (skg::readable((const uint8_t*)tool + 0x1F8, 4)) {
        if (void* owner_tribe = F<void*>(tool, 0x1F8))
            sync_tool_layout_slot(owner_tribe, tool, pos);
    }
    return true;
}

static double g_last_rotate_tx = -10.0;
static net::Vec3 g_last_rotate_pos{};
static net::Quat g_last_rotate_rot{};
static double g_move_tool_rx_at[8] = {};
LIFECYCLE_STATE(
    "tribe.tool_move_pace", lifecycle::kSession | lifecycle::kWorld, nullptr,
    [] {
        g_last_rotate_tx = -10.0;
        g_last_rotate_pos = {};
        g_last_rotate_rot = {};
        for (double& t : g_move_tool_rx_at)
            t = 0.0;
    },
    []() -> size_t {
        size_t n = 0;
        if (g_last_rotate_tx > -9.0)
            n++;
        if (g_last_rotate_pos.x != 0.f || g_last_rotate_pos.y != 0.f || g_last_rotate_pos.z != 0.f)
            n++;
        if (g_last_rotate_rot.x != 0.f || g_last_rotate_rot.y != 0.f || g_last_rotate_rot.z != 0.f ||
            g_last_rotate_rot.w != 1.f)
            n++;
        for (double t : g_move_tool_rx_at)
            if (t != 0.0)
                n++;
        return n;
    });

static void host_broadcast_tool_pose(void* tribe, int kind, const net::Vec3& old_pos, const net::Vec3& new_pos,
                                     const net::Quat& rot, uint8_t skip_pid = 0xFF, bool reliable = true)
{
    if (!is_host() || !active() || !tribe)
        return;
    net::Vec3 tp = tribe_pos(tribe);
    net::Writer w;
    w.u8(tribe_logic::kAnimToolPose);
    w.f32(tp.x); w.f32(tp.y); w.f32(tp.z);
    w.u8((uint8_t)kind);
    w.f32(old_pos.x); w.f32(old_pos.y); w.f32(old_pos.z);
    w.f32(new_pos.x); w.f32(new_pos.y); w.f32(new_pos.z);
    w.f32(rot.x); w.f32(rot.y); w.f32(rot.z); w.f32(rot.w);
    for (const auto& pl : C.sess->players()) {
        if (pl.id != C.sess->my_id() && pl.id != skip_pid) {
            if (reliable)
                C.sess->send_reliable_to(pl.id, net::MSG_TRIBE_ANIM, w);
            else
                C.sess->send_unreliable_to(pl.id, net::MSG_TRIBE_ANIM, w);
        }
    }
}

void on_tool_pose_msg(net::Reader& r)
{
    if (!is_guest() || game::mode_id() != modes::kTribe || local_play())
        return;
    net::Vec3 tp{r.f32(), r.f32(), r.f32()};
    int kind = (int)r.u8();
    net::Vec3 old_pos{r.f32(), r.f32(), r.f32()};
    net::Vec3 new_pos{r.f32(), r.f32(), r.f32()};
    net::Quat rot{r.f32(), r.f32(), r.f32(), r.f32()};
    auto v3_ok = [](const net::Vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); };
    if (!r.ok() || !tribe_logic::valid_tribe_tool_kind(kind) || !v3_ok(tp) || !v3_ok(old_pos) || !v3_ok(new_pos) ||
        !std::isfinite(rot.x) || !std::isfinite(rot.y) || !std::isfinite(rot.z) || !std::isfinite(rot.w))
        return;
    void* match_tribe = nullptr;
    float best_td = 25.0f;
    for (void* lt : all_tribes()) {
        float d = net::dist(tribe_pos(lt), tp);
        if (d < best_td) {
            best_td = d;
            match_tribe = lt;
        }
    }
    if (!match_tribe)
        return;
    void* best_tool = nullptr;
    float best_d = 1e9f;
    for (void* tool : tribe_tools(match_tribe)) {
        if (tool_type(tool) != kind)
            continue;
        net::Vec3 cur;
        if (!game::object_position(tool, cur))
            continue;
        float d = std::min(net::dist(cur, old_pos), net::dist(cur, new_pos));
        if (d < best_d) {
            best_d = d;
            best_tool = tool;
        }
    }
    if (best_tool)
        tool_set_pose(best_tool, new_pos, rot);
}

static void* planner_tool_at(void* editor, uintptr_t off)
{
    if (!editor || !skg::readable((const uint8_t*)editor + off, 4))
        return nullptr;
    void* spatial = F<void*>(editor, off);
    if (!vtable_ok(spatial, 0xBC))
        return nullptr;
    void* gd = vcall<void*>(spatial, 0xB8 / 4, (uint32_t)0x0116D858u); // kTribeToolTypeId
    return (gd && game::listed(gd, kToolNoun) && skg::readable(gd, 0x1FC)) ? gd : nullptr;
}

static void* planner_held_tool(void* editor) { return planner_tool_at(editor, 0xC4); }

static bool find_tool_layout_slot_center(void* tribe, void* tool, int preferred_slot, net::Vec3& out_pos)
{
    uint8_t* layout = nullptr;
    uint8_t* beg = nullptr;
    size_t count = 0;
    if (!tribe || !tool || !read_tribe_layout_slots(tribe, layout, beg, count))
        return false;
    void* gd = game::cast(tool, 0x017F243Bu);
    if (!gd)
        gd = tool;
    auto try_slot = [&](size_t idx) -> bool {
        if (idx >= count)
            return false;
        uint8_t* slot = beg + idx * 24u;
        void* occ = F<void*>(slot, 4);
        if (occ != gd && occ != tool)
            return false;
        const float* c = (const float*)(slot + 0x0Cu);
        if (!std::isfinite(c[0]) || !std::isfinite(c[1]) || !std::isfinite(c[2]))
            return false;
        out_pos = {c[0], c[1], c[2]};
        return true;
    };
    if (preferred_slot >= 0 && try_slot((size_t)preferred_slot))
        return true;
    for (size_t i = 0; i < count; i++) {
        if (try_slot(i))
            return true;
    }
    return false;
}

static void relay_or_broadcast_tool_move_pose(void* tool, const net::Vec3& old_pos, const net::Vec3& new_pos,
                                              const net::Quat& rot, bool reliable = true)
{
    if (!active() || game::mode_id() != modes::kTribe || !tool || !game::listed(tool, kToolNoun))
        return;
    void* tt = F<void*>(tool, 0x1F8);
    int kind = tool_type(tool);
    if (!tt || !tribe_logic::valid_tribe_tool_kind(kind))
        return;
    if (!std::isfinite(new_pos.x) || !std::isfinite(new_pos.y) || !std::isfinite(new_pos.z) ||
        !std::isfinite(rot.x) || !std::isfinite(rot.y) || !std::isfinite(rot.z) || !std::isfinite(rot.w))
        return;
    if (is_host()) {
        host_broadcast_tool_pose(tt, kind, old_pos, new_pos, rot, 0xFF, reliable);
    } else if (is_guest() && !local_play()) {
        void* my_t = tribe_rivals::active() ? tribe_rivals::tribe_of_player(C.sess->my_id()) : player_tribe();
        if (tt != my_t)
            return;
        net::Writer w;
        w.u8(tribe_logic::kCmdMoveTool);
        w.u8(0);
        w.u32((uint32_t)kind);
        Target tgt;
        tgt.kind = 2;
        tgt.noun = kToolNoun;
        tgt.pos = old_pos;
        write_target(w, tgt);
        w.f32(new_pos.x); w.f32(new_pos.y); w.f32(new_pos.z);
        w.f32(rot.x); w.f32(rot.y); w.f32(rot.z); w.f32(rot.w);
        w.u8(reliable ? 1u : 0u); // BUG-1778 (TRIBE-14): optional trailing is_final (1 = final Drop, 0 = Rotate)
        if (reliable)
            C.sess->send_reliable_to(0, net::MSG_TRIBE_CMD, w);
        else
            C.sess->send_unreliable_to(0, net::MSG_TRIBE_CMD, w);
        g_cmds_sent++;
    }
}

static void relay_or_broadcast_tool_move(void* tool, const net::Vec3& old_pos, bool reliable = true)
{
    if (!active() || game::mode_id() != modes::kTribe || !tool || !game::listed(tool, kToolNoun))
        return;
    net::Vec3 new_pos;
    net::Quat rot;
    if (!tool_get_pose(tool, new_pos, rot))
        return;
    relay_or_broadcast_tool_move_pose(tool, old_pos, new_pos, rot, reliable);
}

using CommunityEditorDrop_t = int(SK_THISCALL*)(void*, int, int);
static CommunityEditorDrop_t o_CommunityEditorDrop = nullptr;
static int SK_THISCALL h_CommunityEditorDrop(void* editor, int a1, int a2)
{
    pause_guard::ScopedPlannerOp op;
    const bool in_tribe = active() && game::mode_id() == modes::kTribe;
    void* tool = in_tribe ? planner_held_tool(editor) : nullptr;
    uint32_t ser = tool ? game::object_serial(tool) : 0;
    net::Vec3 old_pos{};
    net::Quat old_rot{};
    bool had = tool && tool_get_pose(tool, old_pos, old_rot);
    // Pass 3 TC-01: Snapshot mpSwapObject (editor+0xC8) and mSlotIndex (editor+0xF8) before EndObjectPlacement
    // clears mpSwapObject and starts animating it into mSlots[orig_slot] via mAnimatedObjectMap (EP1 0x00D11302).
    void* swap_tool = in_tribe ? planner_tool_at(editor, 0xC8) : nullptr;
    if (swap_tool == tool)
        swap_tool = nullptr;
    uint32_t swap_ser = swap_tool ? game::object_serial(swap_tool) : 0;
    net::Vec3 swap_old_pos{};
    net::Quat swap_old_rot{};
    bool had_swap = swap_tool && tool_get_pose(swap_tool, swap_old_pos, swap_old_rot);
    int orig_slot = (in_tribe && editor && skg::readable((const uint8_t*)editor + 0xF8, 4)) ? F<int>(editor, 0xF8) : -1;
    int res = o_CommunityEditorDrop(editor, a1, a2);
    if (had && game::alive(game::LiveRef{tool, ser, kToolNoun})) {
        relay_or_broadcast_tool_move(tool, old_pos, true);
        if (modsdk_hooks::has_hooks(SC_HOOK_TRIBE_BUILDING)) {
            ScEvTribeBuilding ev{};
            ev.struct_size = static_cast<uint32_t>(sizeof(ev));
            ev.action = 0u; // place
            void* pt = player_tribe();
            ev.tribe_id = (pt && skg::readable(pt, 0x28)) ? game::object_serial(pt) : 0u;
            ev.building_type = 0u;
            net::Vec3 cur_pos = old_pos;
            net::Quat cur_rot = old_rot;
            (void)tool_get_pose(tool, cur_pos, cur_rot);
            ev.pos = {cur_pos.x, cur_pos.y, cur_pos.z};
            ev.is_host = is_host() ? 1u : 0u;
            ev.building = {ser, kToolNoun, reinterpret_cast<uintptr_t>(tool)};
            modsdk_hooks::dispatch(SC_HOOK_TRIBE_BUILDING, &ev);
        }
    }
    if (had_swap && game::alive(game::LiveRef{swap_tool, swap_ser, kToolNoun})) {
        void* swap_tribe = F<void*>(swap_tool, 0x1F8);
        net::Vec3 cur_swap_pos{};
        net::Quat swap_rot = swap_old_rot;
        (void)tool_get_pose(swap_tool, cur_swap_pos, swap_rot);
        net::Vec3 dst_pos{};
        if (find_tool_layout_slot_center(swap_tribe, swap_tool, orig_slot, dst_pos) &&
            net::dist(swap_old_pos, dst_pos) > 0.05f) {
            relay_or_broadcast_tool_move_pose(swap_tool, swap_old_pos, dst_pos, swap_rot, true);
        }
    }
    return res;
}

using CommunityEditorRotate_t = int(SK_THISCALL*)(void*, int, int);
static CommunityEditorRotate_t o_CommunityEditorRotate = nullptr;
static int SK_THISCALL h_CommunityEditorRotate(void* editor, int a1, int a2)
{
    pause_guard::ScopedPlannerOp op;
    void* tool = (active() && game::mode_id() == modes::kTribe) ? planner_held_tool(editor) : nullptr;
    uint32_t ser = tool ? game::object_serial(tool) : 0;
    net::Vec3 old_pos{};
    net::Quat old_rot{};
    bool had = tool && tool_get_pose(tool, old_pos, old_rot);
    int res = o_CommunityEditorRotate(editor, a1, a2);
    if (had && game::alive(game::LiveRef{tool, ser, kToolNoun})) {
        // BUG-1720: Throttle drag-rotation pose updates to ~10 Hz + epsilon and send unreliably (Drop sends reliable).
        net::Vec3 cur_pos{};
        net::Quat cur_rot{};
        double now = H ? H->time_seconds() : 0.0;
        if (tool_get_pose(tool, cur_pos, cur_rot)) {
            float pd = net::dist(cur_pos, g_last_rotate_pos);
            float dot = std::fabs(cur_rot.x * g_last_rotate_rot.x + cur_rot.y * g_last_rotate_rot.y +
                                  cur_rot.z * g_last_rotate_rot.z + cur_rot.w * g_last_rotate_rot.w);
            if (tribe_logic::should_send_rotate_pose(now, g_last_rotate_tx, pd, dot)) {
                g_last_rotate_tx = now;
                g_last_rotate_pos = cur_pos;
                g_last_rotate_rot = cur_rot;
                relay_or_broadcast_tool_move(tool, old_pos, false);
            }
        }
    }
    return res;
}

void guest_relay_together_sell(int kind)
{
    if (!is_guest() || !active() || tribe_rivals::active() || !tribe_logic::valid_tribe_tool_kind(kind))
        return;
    net::Writer w;
    w.u8(tribe_logic::kCmdSellTool);
    w.u8(0);
    w.u32((uint32_t)kind);
    write_target(w, {});
    w.f32(0.f); w.f32(0.f); w.f32(0.f);
    C.sess->send_reliable_to(0, net::MSG_TRIBE_CMD, w);
    g_cmds_sent++;
    H->log(M, SK_INFO, "tribe: guest relayed Together tool shack sell kind=%d (BUG-1642)", kind);
}

bool host_sell_together_tool(uint8_t from, int kind)
{
    if (!is_host() || !active() || tribe_rivals::active() || from == 0 || !tribe_logic::valid_tribe_tool_kind(kind))
        return false;
    void* pt = player_tribe();
    if (!pt)
        return false;
    for (void* tool : tribe_tools(pt)) {
        if (tool_type(tool) == kind) {
            if (!together_tool_can_modify(from, tool)) {
                notify_tool_shack_denied(from); // GD-56: refuse non-owner Guest selling another player's shack
                return false;
            }
            if (remove_tool(tool)) {
                H->log(M, SK_INFO, "tribe: removed Together tool shack kind=%d sold by guest %u (BUG-1642)", kind,
                       (unsigned)from);
                return true;
            }
        }
    }
    return false;
}

bool host_move_tool_ex(uint8_t from, int kind, const net::Vec3& old_pos, const net::Vec3& new_pos,
                       const net::Quat& rot, bool is_final)
{
    if (!is_host() || !active() || from == 0 || from >= 8 || !tribe_logic::valid_tribe_tool_kind(kind))
        return false;
    // BUG-1720 & BUG-1778 (TRIBE-14): Per-player rate limit on intermediate Rotate (20 Hz); bypass on final Drop.
    double now = H ? H->time_seconds() : 0.0;
    if (!tribe_logic::allow_move_tool_rx(now, g_move_tool_rx_at[from], is_final))
        return false;
    if (!is_final)
        g_move_tool_rx_at[from] = now;
    const bool rivals_on = tribe_rivals::active();
    void* owner_tribe = rivals_on ? tribe_rivals::tribe_of_player(from) : player_tribe();
    if (!owner_tribe)
        return false;
    net::Vec3 tp = tribe_pos(owner_tribe);
    if (!tribe_logic::valid_tool_move_pos(tp.x, tp.y, tp.z, new_pos.x, new_pos.y, new_pos.z))
        return false;
    void* best = nullptr;
    float best_d = 1e9f;
    for (void* tool : tribe_tools(owner_tribe)) {
        if (tool_type(tool) != kind)
            continue;
        net::Vec3 cur;
        if (!game::object_position(tool, cur))
            continue;
        float d = net::dist(cur, old_pos);
        if (d < best_d) {
            best_d = d;
            best = tool;
        }
    }
    if (!best)
        return false;
    if (!rivals_on && !together_tool_can_modify(from, best)) {
        // GD-56: refuse non-owner Guest moving another player's shack; snap visual pose back on final drop.
        if (is_final) {
            net::Vec3 cp{};
            net::Quat cq{};
            if (tool_get_pose(best, cp, cq))
                host_broadcast_tool_pose(owner_tribe, kind, new_pos, cp, cq, 0, true);
            notify_tool_shack_denied(from);
        }
        return false;
    }
    if (!tool_set_pose(best, new_pos, rot))
        return false;
    host_broadcast_tool_pose(owner_tribe, kind, old_pos, new_pos, rot, from, is_final);
    return true;
}

bool host_move_tool(uint8_t from, int kind, const net::Vec3& old_pos, const net::Vec3& new_pos, const net::Quat& rot)
{
    return host_move_tool_ex(from, kind, old_pos, new_pos, rot, false);
}

using TribeUISetStance_t = void(SK_THISCALL*)(void*, int, bool);
static TribeUISetStance_t o_TribeUISetStance = nullptr;
static void SK_THISCALL h_TribeUISetStance(void* ui, int stance, bool play_audio)
{
    if (game::mode_id() == modes::kTribe && modsdk_hooks::has_hooks(SC_HOOK_TRIBE_STANCE)) {
        ScEvTribeStance ev{};
        ev.struct_size = static_cast<uint32_t>(sizeof(ev));
        void* pt = player_tribe();
        ev.tribe_id = (pt && skg::readable(pt, 0x28)) ? game::object_serial(pt) : 0u;
        ev.other_tribe_id = 0u;
        ev.old_stance = -1;
        ev.new_stance = stance;
        ev.is_host = is_host() ? 1u : 0u;
        const ScHookResult rc = modsdk_hooks::dispatch(SC_HOOK_TRIBE_STANCE, &ev);
        if (rc == SC_HOOK_BLOCK)
            return;
        if (rc == SC_HOOK_MODIFIED)
            stance = ev.new_stance;
    }
    o_TribeUISetStance(ui, stance, play_audio);
    if (!is_guest() || !active() || local_play() || game::mode_id() != modes::kTribe)
        return;
    // BUG-1662: Relay stance cheer/threaten emote to Host so Host runs BT_PostStimulus(0, 8) on Guest's selected members.
    uint8_t me = C.sess->my_id();
    std::vector<uint16_t> ids;
    g_guest.mirrors.for_each([&](GEntry& e_) {
        if (e_.ref.p && e_.data.owner == me && !game::is_dead(e_.ref.p) && F<uint8_t>(e_.ref.p, kSelectedOff))
            ids.push_back(e_.id);
    });
    if (!ids.empty())
        send_cmd(tribe_logic::kCmdStanceEmote, ids, stance, {}, {});
}

bool host_stance_emote(uint8_t from, int stance, const std::vector<uint16_t>& ids)
{
    if (!is_host() || !active() || from == 0 || !a_BTPostStimulus || (stance != 0 && stance != 1))
        return false;
    void* sender_tribe = tribe_rivals::active() ? tribe_rivals::tribe_of_player(from) : player_tribe();
    if (!sender_tribe)
        return false;
    int ran = 0;
    for (uint16_t id : ids) {
        HEntry* hm = g_host.members.find(id);
        void* c = hm ? hm->ref.p : nullptr;
        if (!c || hm->data.owner != from || !hm_alive(hm->ref) || game::is_dead(c) || F<void*>(c, kOwnerTribeOff) != sender_tribe)
            continue;
        if (!skg::readable((uint8_t*)c + 0xB4C, 4))
            continue;
        uint8_t* ai = F<uint8_t*>(c, 0xB4C);
        if (!ai || !skg::readable(ai + 8, 0x20))
            continue;
        thiscall<void*>(a_BTPostStimulus, ai + 8, 0u, 8u, 5.0f, (void*)nullptr);
        ran++;
    }
    return ran > 0;
}

FrameTool g_frame_tool;
void frame_tool_run()
{
    FrameTool f = g_frame_tool;
    g_frame_tool.armed = false;
    void* t = f.ix >= 0 && f.ix < (int)g_guest.local_tribe_of.size() ? g_guest.local_tribe_of[f.ix] : nullptr;
    net::Vec3 c = t ? tribe_pos(t) : net::Vec3{};
    float l = std::sqrt(c.x * c.x + c.y * c.y + c.z * c.z);
    H->log(M, SK_INFO, "tribe: tests: frametool tribe %d (mapped to %p) type %d", f.ix, t, f.type);
    H->run_outside_frame([](void*) {}, nullptr);
    if (l < 1.f)
        return;
    net::Vec3 p{c.x + 0.3f * f.metres, c.y, c.z};
    void* tool = make_tool(f.ix, f.type, p);
    H->log(M, SK_INFO, "tribe: tests: frametool made %p", tool);
}

// ---------------- BUG-2039: Tribal Main Hut & Tool Shack live HP bars & damage/fire visuals ----------------
static bool g_building_hp_sync_fix = true;
COOP_FIX("tribe.building_hp_sync", "BUG-2039", g_building_hp_sync_fix,
         "tribe: sync live Main Hut and Tool Shack HP bars and damage/fire visuals to guests non-lethally");

struct HostBldgHpSnap {
    uint32_t serial = 0;
    float hp = -1.f;
    float max_hp = 0.f;
};
struct PendingBldgHp {
    net::Vec3 tribe_pos{};
    uint8_t is_hut = 0;
    uint8_t tool_kind = 0;
    net::Vec3 pos{};
    float hp = 0.f;
    float max_hp = 0.f;
};
static std::unordered_map<void*, HostBldgHpSnap> g_host_bldg_hp;
static double g_last_bldg_hp_scan = 0.0;
static double g_last_bldg_hp_full = 0.0;
static std::vector<PendingBldgHp> g_pending_bldg_hp;
static bool g_bldg_hp_queued = false;
LIFECYCLE_STATE(
    "tribe.building_hp_sync", lifecycle::kSession | lifecycle::kWorld, &g_building_hp_sync_fix,
    [] {
        g_host_bldg_hp.clear();
        g_last_bldg_hp_scan = 0.0;
        g_last_bldg_hp_full = 0.0;
        g_pending_bldg_hp.clear();
        g_bldg_hp_queued = false;
    },
    []() -> size_t { return g_host_bldg_hp.size() + g_pending_bldg_hp.size(); });

static bool read_building_combatant(void* obj, float& out_hp, float& out_max_hp, int& out_state)
{
    if (!obj || !skg::readable(obj, 0x160))
        return false;
    out_state = F<int>(obj, 0x120 + 0x34);
    out_hp = F<float>(obj, 0x120 + 0x38);
    out_max_hp = F<float>(obj, 0x120 + 0x2C);
    if (vtable_ok((const uint8_t*)obj + 0x120, 0x5C)) {
        float vmax = vcall<float>((uint8_t*)obj + 0x120, 0x58 / 4);
        if (std::isfinite(vmax) && vmax > 0.0f)
            out_max_hp = vmax;
    }
    return std::isfinite(out_hp) && std::isfinite(out_max_hp) && out_max_hp > 0.0f;
}

void building_hp_host_tick(double now)
{
    if (!g_building_hp_sync_fix || !is_host() || !active() || !C.sess || game::mode_id() != modes::kTribe)
        return;
    if (now - g_last_bldg_hp_scan < 0.30)
        return;
    g_last_bldg_hp_scan = now;
    const bool full_refresh = (now - g_last_bldg_hp_full >= 2.0);
    if (full_refresh)
        g_last_bldg_hp_full = now;

    std::unordered_set<void*> alive_objs;
    std::vector<PendingBldgHp> out;
    bool any_full_repair = false;
    auto scan_one = [&](void* obj, uint32_t noun, const net::Vec3& tpos, uint8_t is_hut, uint8_t tk) {
        if (!obj || !game::listed(obj, noun))
            return;
        float hp = 0.f, max_hp = 0.f;
        int state = 0;
        if (!read_building_combatant(obj, hp, max_hp, state) || state == 2 || hp <= 0.0f)
            return;
        net::Vec3 bpos = tpos;
        if (!is_hut && !game::object_position(obj, bpos))
            return;
        if (is_hut) {
            net::Vec3 hp_pos{};
            if (game::object_position(obj, hp_pos))
                bpos = hp_pos;
        }
        alive_objs.insert(obj);
        uint32_t ser = game::object_serial(obj);
        auto it = g_host_bldg_hp.find(obj);
        bool changed = false;
        if (it == g_host_bldg_hp.end() || it->second.serial != ser) {
            changed = (hp < max_hp - 0.5f);
            g_host_bldg_hp[obj] = {ser, hp, max_hp};
        } else if (tribe_logic::building_hp_changed_enough(it->second.hp, hp, 1.0f)) {
            if (tribe_logic::is_building_full_repair_transition(it->second.hp, hp, max_hp))
                any_full_repair = true;
            changed = true;
            it->second.hp = hp;
            it->second.max_hp = max_hp;
        }
        bool damaged = (hp < max_hp - 0.5f);
        if ((changed || (full_refresh && damaged)) && out.size() < 28)
            out.push_back({tpos, is_hut, tk, bpos, hp, max_hp});
    };

    for (void* t : all_tribes()) {
        if (!t || !skg::readable((const uint8_t*)t + 0x368, 4))
            continue;
        net::Vec3 tpos = tribe_pos(t);
        if (void* hut = F<void*>(t, 0x368))
            scan_one(hut, kHutNoun, tpos, 1u, 0u);
        for (void* tool : tribe_tools(t)) {
            if (!tool || !game::listed(tool, kToolNoun) || tool_dragged(tool))
                continue;
            int tk = tool_type(tool);
            if (!tribe_logic::valid_tribe_tool_kind(tk)) // skip firepit (10)
                continue;
            scan_one(tool, kToolNoun, tpos, 0u, (uint8_t)tk);
        }
    }
    for (auto it = g_host_bldg_hp.begin(); it != g_host_bldg_hp.end();)
        it = alive_objs.count(it->first) ? std::next(it) : g_host_bldg_hp.erase(it);

    if (out.empty())
        return;
    net::Writer w;
    w.u8(tribe_logic::kAnimBuildingHp);
    w.u8((uint8_t)out.size());
    for (const auto& e : out) {
        w.f32(e.tribe_pos.x);
        w.f32(e.tribe_pos.y);
        w.f32(e.tribe_pos.z);
        w.u8(e.is_hut);
        w.u8(e.tool_kind);
        w.f32(e.pos.x);
        w.f32(e.pos.y);
        w.f32(e.pos.z);
        w.f32(e.hp);
        w.f32(e.max_hp);
    }
    for (const auto& pl : C.sess->players())
        if (pl.id != C.sess->my_id()) {
            if (any_full_repair)
                C.sess->send_reliable_to(pl.id, net::MSG_TRIBE_ANIM, w);
            else
                C.sess->send_unreliable_to(pl.id, net::MSG_TRIBE_ANIM, w);
        }
}

static void flush_building_hp_task(void*)
{
    g_bldg_hp_queued = false;
    if (!g_building_hp_sync_fix || !is_guest() || local_play() || game::mode_id() != modes::kTribe) {
        g_pending_bldg_hp.clear();
        return;
    }
    auto items = std::move(g_pending_bldg_hp);
    g_pending_bldg_hp.clear();
    auto local_tribes = all_tribes();
    static const float zero[3] = {0.f, 0.f, 0.f};
    for (const auto& e : items) {
        if (!std::isfinite(e.hp) || e.hp <= 0.0f)
            continue;
        void* match_tribe = nullptr;
        float best_td = 30.0f;
        for (void* lt : local_tribes) {
            float d = net::dist(tribe_pos(lt), e.tribe_pos);
            if (d < best_td) {
                best_td = d;
                match_tribe = lt;
            }
        }
        if (!match_tribe)
            continue;
        void* obj = nullptr;
        if (e.is_hut) {
            void* hut = skg::readable((const uint8_t*)match_tribe + 0x368, 4) ? F<void*>(match_tribe, 0x368) : nullptr;
            if (hut && game::listed(hut, kHutNoun))
                obj = hut;
        } else {
            float best_d = 25.0f;
            for (void* tool : tribe_tools(match_tribe)) {
                if (!tool || !game::listed(tool, kToolNoun) || tool_type(tool) != (int)e.tool_kind)
                    continue;
                net::Vec3 cur{};
                if (!game::object_position(tool, cur))
                    continue;
                float d = net::dist(cur, e.pos);
                if (d < best_d) {
                    best_d = d;
                    obj = tool;
                }
            }
        }
        if (!obj || !vtable_ok((const uint8_t*)obj + 0x120, 0x5C))
            continue;
        float cur_hp = 0.f, local_max = 0.f;
        int state = 0;
        if (!read_building_combatant(obj, cur_hp, local_max, state) || state == 2)
            continue;
        float target_hp = tribe_logic::clamp_guest_building_hp(e.hp, e.max_hp, local_max);
        float delta = tribe_logic::non_lethal_building_damage_delta(cur_hp, target_hp);
        if (delta > 0.0f) {
            // Non-lethal TakeDamage with attackerPol = 0xFFFFFFFF and attacker = nullptr:
            // skips ApplyRelationship and AI retaliate, updates fire/smoke mState == 1, and triggers floating HP rollover.
            vcall<int>((uint8_t*)obj + 0x120, 0x18 / 4, delta, 0xFFFFFFFFu, 0, zero, (void*)nullptr);
            if (skg::readable(obj, 0x160) && F<int>(obj, 0x120 + 0x34) != 2 &&
                F<float>(obj, 0x120 + 0x38) < tribe_logic::kGuestBuildingMinHp) {
                F<float>(obj, 0x120 + 0x38) = tribe_logic::kGuestBuildingMinHp;
            }
        } else if (target_hp > cur_hp + 0.5f) {
            float hi = (std::isfinite(local_max) && local_max > 0.0f) ? local_max : target_hp;
            float healed = std::min(target_hp, hi);
            F<float>(obj, 0x120 + 0x38) = healed;
            if (tribe_logic::should_clear_building_damaged_state(F<int>(obj, 0x120 + 0x34), healed, local_max)) {
                F<int>(obj, 0x120 + 0x34) = 0;
            }
        }
    }
}

void on_building_hp_msg(net::Reader& r)
{
    if (!g_building_hp_sync_fix || !is_guest() || local_play() || game::mode_id() != modes::kTribe)
        return;
    uint8_t n = r.u8();
    if (!r.ok() || n > 28)
        return;
    std::vector<PendingBldgHp> batch;
    batch.reserve(n);
    for (uint8_t i = 0; i < n && r.ok(); i++) {
        PendingBldgHp e;
        e.tribe_pos = {r.f32(), r.f32(), r.f32()};
        e.is_hut = r.u8();
        e.tool_kind = r.u8();
        e.pos = {r.f32(), r.f32(), r.f32()};
        e.hp = r.f32();
        e.max_hp = r.f32();
        if (!r.ok() || !std::isfinite(e.tribe_pos.x) || !std::isfinite(e.tribe_pos.y) || !std::isfinite(e.tribe_pos.z) ||
            !std::isfinite(e.pos.x) || !std::isfinite(e.pos.y) || !std::isfinite(e.pos.z) || !std::isfinite(e.hp) ||
            !std::isfinite(e.max_hp))
            return;
        batch.push_back(e);
    }
    if (!r.ok() || batch.empty() || !H)
        return;
    for (const auto& incoming : batch) {
        bool merged = false;
        for (auto& existing : g_pending_bldg_hp) {
            if (existing.is_hut == incoming.is_hut && existing.tool_kind == incoming.tool_kind &&
                net::dist(existing.tribe_pos, incoming.tribe_pos) < 5.0f &&
                net::dist(existing.pos, incoming.pos) < 5.0f) {
                existing = incoming;
                merged = true;
                break;
            }
        }
        if (!merged && g_pending_bldg_hp.size() < 64)
            g_pending_bldg_hp.push_back(incoming);
    }
    if (!g_bldg_hp_queued) {
        g_bldg_hp_queued = true;
        H->run_outside_frame(flush_building_hp_task, nullptr);
    }
}

// ---------------- BUG-2040: Village Planner earned tool unlocks + 3D Totem Pole segments & Outfitter flags ----------------
static bool g_planner_totem_sync_fix = true;
COOP_FIX("tribe.planner_totem_sync", "BUG-2040", g_planner_totem_sync_fix,
         "tribe: sync Village Planner earned tool unlocks (cTribeUI+0xA8), 3D Totem Pole segments, and Outfitter flags");

static uintptr_t a_TribeUIGet_bldg = 0;
static uintptr_t a_ToolSetAt_bldg = 0;
static uintptr_t a_UnlockToolNotify_bldg = 0;
static uintptr_t a_TotemAddSeg_bldg = 0;

struct TotemSegRec {
    uint8_t kind = 0;
    float r = 1.f, g = 1.f, b = 1.f;
};
struct TribeTotemSnap {
    net::Vec3 pos{};
    uint8_t tier = 0;
    bool has_tier = false;
    std::vector<TotemSegRec> segs;
};
struct PlannerTotemSnap {
    uint16_t tool_mask = 0;
    uint8_t outfitter_flags = 0;
    std::vector<TribeTotemSnap> tribes;
};
static double g_last_planner_poll = 0.0;
static double g_last_planner_tx = -100.0;
static uint16_t g_last_sent_tool_mask = 0xFFFFu;
static uint8_t g_last_sent_outfitter = 0xFFu;
static std::vector<uint8_t> g_last_sent_totem_counts;
static std::vector<uint8_t> g_last_sent_totem_tiers;
static PlannerTotemSnap g_pending_planner_totem;
static bool g_planner_totem_queued = false;
static bool g_tool_mask_initialized = false;
LIFECYCLE_STATE(
    "tribe.planner_totem_sync", lifecycle::kSession | lifecycle::kWorld, &g_planner_totem_sync_fix,
    [] {
        g_last_planner_poll = 0.0;
        g_last_planner_tx = -100.0;
        g_last_sent_tool_mask = 0xFFFFu;
        g_last_sent_outfitter = 0xFFu;
        g_last_sent_totem_counts.clear();
        g_last_sent_totem_tiers.clear();
        g_pending_planner_totem = PlannerTotemSnap{};
        g_planner_totem_queued = false;
        g_tool_mask_initialized = false;
    },
    []() -> size_t {
        return g_last_sent_totem_counts.size() + g_last_sent_totem_tiers.size() + g_pending_planner_totem.tribes.size();
    });

bool ensure_tribe_totem_pole(void* tribe)
{
    if (!tribe || !skg::readable(tribe, 0x19D4))
        return false;
    if (F<void*>(tribe, 0x19D0) != nullptr)
        return true;
    if (!a_TribeCreateTotem_bldg || !F<void*>(tribe, 0x2D4))
        return false;
    thiscall<bool>(a_TribeCreateTotem_bldg, tribe);
    return F<void*>(tribe, 0x19D0) != nullptr;
}

void apply_tribe_hut_upgrade_visuals(void* tribe)
{
    if (!tribe || game::mode_id() != modes::kTribe || !skg::readable((const uint8_t*)tribe + 0x368, 4))
        return;
    void* hut = F<void*>(tribe, 0x368);
    if (!hut || !game::listed(hut, kHutNoun))
        return;
    if (a_ChooseNewHutModel_bldg) {
        ScopedTribePtr spoof(g_spoof_player_tribe, tribe, true, "tribe.choose_hut_model");
        thiscall<void>(a_ChooseNewHutModel_bldg, tribe);
    }
    if (a_UpgradeFirepit_bldg) {
        bool has_firepit = false;
        for (void* tool : tribe_tools(tribe)) {
            if (tool_type(tool) == 10) {
                has_firepit = true;
                break;
            }
        }
        if (has_firepit)
            thiscall<void>(a_UpgradeFirepit_bldg, tribe);
    }
    if (o_NotifyToolSel && skg::readable((const uint8_t*)tribe + 0x19D0, 4) && F<void*>(tribe, 0x19D0))
        o_NotifyToolSel(tribe);
}

uint16_t read_unlocked_tool_mask()
{
    if (!a_TribeUIGet_bldg)
        return 0;
    void* ui = skg::cdecl_call<void*>(a_TribeUIGet_bldg);
    if (!ui || !skg::readable((const uint8_t*)ui + 0xA8, 0x10))
        return 0;
    uint8_t* map = (uint8_t*)ui + 0xA8;
    void** buckets = F<void**>(map, 4);
    uint32_t nb = F<uint32_t>(map, 8);
    if (!buckets || nb == 0 || nb > 4096 || !skg::readable(buckets, nb * sizeof(void*)))
        return 0;
    uint16_t mask = 0;
    for (uint32_t i = 0; i < nb; i++) {
        uint32_t* nd = (uint32_t*)buckets[i];
        for (int steps = 0; nd && steps < 256 && skg::readable(nd, 12); steps++) {
            int key = (int)nd[0];
            // P1-21: cTribeModeStrategy::IsObjectAllowed (EP1 0x00CD7070) checks key presence only;
            // ClearNodeField4 (EP1 0x00CD7010) zeroes nd[1] ("NEW!" star badge) when Village Planner closes.
            if (tribe_logic::is_unlocked_tool_map_key(key))
                mask |= (uint16_t)(1u << (key - 1));
            nd = (uint32_t*)nd[2];
        }
    }
    return mask;
}

void sync_outfitter_flags_for_tier(uint32_t tier)
{
    // 0x0575E6E1..3 are one-shot TRG_Upgrade cinematic flags, not Outfitter unlocks.
    // Leaving them untouched preserves vanilla upgrade cutscenes while Outfitter unlocks come from tribe+0x38.
    (void)tier;
}

static void read_totem_segments(void* tribe, std::vector<TotemSegRec>& out)
{
    out.clear();
    if (!tribe || !skg::readable((const uint8_t*)tribe + 0x19D0, 4))
        return;
    void* totem = F<void*>(tribe, 0x19D0);
    if (!totem || !skg::readable(totem, 0x140))
        return;
    uintptr_t k_beg = F<uintptr_t>(totem, 0x11C);
    uintptr_t k_end = F<uintptr_t>(totem, 0x120);
    if (!k_beg || k_end < k_beg || ((k_end - k_beg) % 4u) != 0u)
        return;
    size_t kn = std::min<size_t>((size_t)(k_end - k_beg) / 4u, tribe_logic::kMaxTotemSegments);
    if (kn == 0 || !skg::readable((const void*)k_beg, kn * 4u))
        return;
    uintptr_t c_beg = F<uintptr_t>(totem, 0x130);
    uintptr_t c_end = F<uintptr_t>(totem, 0x134);
    size_t cn = (c_beg && c_end >= c_beg && ((c_end - c_beg) % 12u) == 0u) ? (size_t)(c_end - c_beg) / 12u : 0u;
    if (cn > 0 && !skg::readable((const void*)c_beg, std::min(cn, kn) * 12u))
        cn = 0;
    const int* kinds = (const int*)k_beg;
    for (size_t i = 0; i < kn; i++) {
        TotemSegRec seg;
        seg.kind = (uint8_t)std::clamp(kinds[i], 0, 1);
        if (i < cn) {
            const float* rgb = (const float*)(c_beg + i * 12u);
            if (std::isfinite(rgb[0]) && std::isfinite(rgb[1]) && std::isfinite(rgb[2])) {
                seg.r = std::clamp(rgb[0], 0.f, 1.f);
                seg.g = std::clamp(rgb[1], 0.f, 1.f);
                seg.b = std::clamp(rgb[2], 0.f, 1.f);
            }
        }
        out.push_back(seg);
    }
}

void planner_totem_host_tick(double now)
{
    if (!g_planner_totem_sync_fix || !is_host() || !active() || !C.sess || game::mode_id() != modes::kTribe)
        return;
    if (now - g_last_planner_poll < 1.0)
        return;
    g_last_planner_poll = now;

    const bool rivals_on = tribe_rivals::active();
    if (!rivals_on) {
        if (void* pt = player_tribe()) {
            uint32_t cur_tools = 0;
            for (void* tool : tribe_tools(pt)) {
                int k = tool_type(tool);
                if (k >= 1 && k <= 9)
                    cur_tools |= (1u << k);
            }
            uint32_t added = cur_tools & ~g_host_last_pt_tools;
            if (g_host_last_pt_tools != 0 && added != 0) {
                for (int k = 1; k <= 9; k++) {
                    if (added & (1u << k)) {
                        int32_t cost = tribe_rivals::tool_buy_cost(k, false);
                        if (cost > 0)
                            (void)consume_together_food_paid(cost, now); // consume Host's own local rack spend
                    }
                }
            }
            g_host_last_pt_tools = cur_tools | (1u << 15);
        }
    }
    uint16_t tool_mask = rivals_on ? 0u : read_unlocked_tool_mask();
    uint8_t outfitter = 0u;

    std::vector<void*> ptribes;
    if (rivals_on) {
        for (uint8_t p = 0; p < 8; p++) {
            if (void* t = tribe_rivals::tribe_of_player(p))
                if (std::find(ptribes.begin(), ptribes.end(), t) == ptribes.end())
                    ptribes.push_back(t);
        }
    } else if (void* pt = player_tribe()) {
        ptribes.push_back(pt);
    }

    std::vector<TribeTotemSnap> snaps;
    std::vector<uint8_t> counts;
    std::vector<uint8_t> tiers;
    for (void* t : ptribes) {
        if (snaps.size() >= 8)
            break;
        TribeTotemSnap ts;
        ts.pos = tribe_pos(t);
        ts.tier = skg::readable((const uint8_t*)t + 0x38, 4) ? (uint8_t)std::min<uint32_t>(F<uint32_t>(t, 0x38), 2u) : 0u;
        ts.has_tier = true;
        read_totem_segments(t, ts.segs);
        counts.push_back((uint8_t)ts.segs.size());
        tiers.push_back(ts.tier);
        snaps.push_back(std::move(ts));
    }

    bool changed = (tool_mask != g_last_sent_tool_mask) || (outfitter != g_last_sent_outfitter) ||
                   (counts != g_last_sent_totem_counts) || (tiers != g_last_sent_totem_tiers);
    if (!changed && now - g_last_planner_tx < 5.0)
        return;
    g_last_sent_tool_mask = tool_mask;
    g_last_sent_outfitter = outfitter;
    g_last_sent_totem_counts = counts;
    g_last_sent_totem_tiers = tiers;
    g_last_planner_tx = now;

    net::Writer w;
    w.u8(tribe_logic::kAnimPlannerTotem);
    w.u16(tool_mask);
    w.u8(outfitter);
    w.u8((uint8_t)snaps.size());
    for (const auto& ts : snaps) {
        w.f32(ts.pos.x);
        w.f32(ts.pos.y);
        w.f32(ts.pos.z);
        w.u8((uint8_t)ts.segs.size());
        for (const auto& seg : ts.segs) {
            w.u8(seg.kind);
            w.f32(seg.r);
            w.f32(seg.g);
            w.f32(seg.b);
        }
    }
    for (const auto& ts : snaps)
        w.u8(ts.tier);
    for (const auto& pl : C.sess->players()) {
        if (pl.id == C.sess->my_id())
            continue;
        if (changed)
            C.sess->send_reliable_to(pl.id, net::MSG_TRIBE_ANIM, w);
        else
            C.sess->send_unreliable_to(pl.id, net::MSG_TRIBE_ANIM, w);
    }
}

static void flush_planner_totem_task(void*)
{
    g_planner_totem_queued = false;
    if (!g_planner_totem_sync_fix || !is_guest() || local_play() || game::mode_id() != modes::kTribe)
        return;
    PlannerTotemSnap snap = std::move(g_pending_planner_totem);
    g_pending_planner_totem = PlannerTotemSnap{};

    const bool rivals_on = tribe_rivals::active();
    // 1. Earned tool rack unlocks (cTribeUI+0xA8) in Tribe Together
    if (!rivals_on && a_TribeUIGet_bldg && a_ToolSetAt_bldg) {
        void* ui = skg::cdecl_call<void*>(a_TribeUIGet_bldg);
        if (ui && skg::readable((const uint8_t*)ui + 0xA8, 0x18)) {
            uint16_t local_mask = read_unlocked_tool_mask();
            uint32_t missing = tribe_logic::diff_tool_unlock_mask(snap.tool_mask, local_mask);
            bool notify = g_tool_mask_initialized; // skip notify spam on initial mid-join catch-up
            g_tool_mask_initialized = true;
            for (int kind = 1; kind <= 9; kind++) {
                if ((missing & (1u << (kind - 1))) == 0)
                    continue;
                if (notify && a_UnlockToolNotify_bldg)
                    skg::cdecl_call<void>(a_UnlockToolNotify_bldg, kind);
                int k = kind;
                int* slot = thiscall<int*>(a_ToolSetAt_bldg, (uint8_t*)ui + 0xA8, &k);
                if (slot)
                    *slot = 1;
            }
        }
    }

    // 2. 3D Totem Pole spawning & segments (tribe+0x19D0) and hut tier visuals for both Together and Rivals
    if (snap.tribes.empty())
        return;
    auto local_tribes = all_tribes();
    for (const auto& rec : snap.tribes) {
        void* match = nullptr;
        float best_d = 30.0f;
        for (void* lt : local_tribes) {
            float d = net::dist(tribe_pos(lt), rec.pos);
            if (d < best_d) {
                best_d = d;
                match = lt;
            }
        }
        if (!match || !skg::readable((const uint8_t*)match + 0x19D0, 4))
            continue;
        if (rec.has_tier && skg::readable((const uint8_t*)match + 0x38, 4)) {
            uint32_t cur_tier = F<uint32_t>(match, 0x38);
            bool need_upgrade = (cur_tier != (uint32_t)rec.tier);
            if (!need_upgrade && rec.tier > 0 && skg::readable((const uint8_t*)match + 0x368, 4)) {
                if (void* hut = F<void*>(match, 0x368)) {
                    float hp = 0.f, max_hp = 0.f;
                    int st = 0;
                    if (read_building_combatant(hut, hp, max_hp, st) && max_hp < 500.0f)
                        need_upgrade = true;
                }
            }
            if (need_upgrade) {
                F<uint32_t>(match, 0x38) = (uint32_t)rec.tier;
                apply_tribe_hut_upgrade_visuals(match);
            }
        }
        if (rivals_on || !rec.segs.empty())
            (void)ensure_tribe_totem_pole(match);
        if (!a_TotemAddSeg_bldg || rec.segs.empty())
            continue;
        void* totem = F<void*>(match, 0x19D0);
        if (!totem || !skg::readable(totem, 0x140))
            continue;
        std::vector<TotemSegRec> local_segs;
        read_totem_segments(match, local_segs);
        size_t to_add = tribe_logic::totem_segments_to_add(local_segs.size(), rec.segs.size());
        for (size_t i = local_segs.size(); i < local_segs.size() + to_add && i < rec.segs.size(); i++) {
            float rgb[3] = {rec.segs[i].r, rec.segs[i].g, rec.segs[i].b};
            thiscall<void>(a_TotemAddSeg_bldg, totem, (int)rec.segs[i].kind, (const void*)rgb);
        }
    }
}

void on_planner_totem_msg(net::Reader& r)
{
    if (!g_planner_totem_sync_fix || !is_guest() || local_play() || game::mode_id() != modes::kTribe)
        return;
    PlannerTotemSnap snap;
    snap.tool_mask = r.u16();
    snap.outfitter_flags = r.u8();
    uint8_t tn = r.u8();
    if (!r.ok() || tn > 8)
        return;
    for (uint8_t i = 0; i < tn && r.ok(); i++) {
        TribeTotemSnap ts;
        ts.pos = {r.f32(), r.f32(), r.f32()};
        uint8_t sn = r.u8();
        if (!r.ok() || sn > tribe_logic::kMaxTotemSegments || !std::isfinite(ts.pos.x) || !std::isfinite(ts.pos.y) ||
            !std::isfinite(ts.pos.z))
            return;
        for (uint8_t j = 0; j < sn && r.ok(); j++) {
            TotemSegRec seg;
            seg.kind = r.u8();
            seg.r = r.f32();
            seg.g = r.f32();
            seg.b = r.f32();
            if (!r.ok() || seg.kind > 1 || !std::isfinite(seg.r) || !std::isfinite(seg.g) || !std::isfinite(seg.b))
                return;
            ts.segs.push_back(seg);
        }
        snap.tribes.push_back(std::move(ts));
    }
    if (!r.ok() || !H)
        return;
    if (r.left() >= snap.tribes.size()) {
        for (auto& ts : snap.tribes) {
            uint8_t tier = r.u8();
            if (!r.ok())
                return;
            ts.tier = (uint8_t)std::min<uint8_t>(tier, 2u);
            ts.has_tier = true;
        }
    }
    g_pending_planner_totem = std::move(snap);
    if (!g_planner_totem_queued) {
        g_planner_totem_queued = true;
        H->run_outside_frame(flush_planner_totem_task, nullptr);
    }
}

void buildings_init()
{
    {
        uintptr_t a = H->rebase(0x00AFA020u);
        static const uint8_t kSig[16] = {0x8B, 0xC1, 0x33, 0xD2, 0x88, 0x10, 0x89, 0x50,
                                         0x08, 0x8B, 0x48, 0x04, 0x89, 0x50, 0x04, 0x3B};
        if (probe_ep1_bytes(a, kSig, sizeof(kSig)))
            a_LayoutSlotRemove = a;
    }
    {
        uintptr_t a = H->rebase(0x00AF9FB0u);
        static const uint8_t kSig[16] = {0x53, 0x56, 0x8B, 0xF1, 0x57, 0x8B, 0x7C, 0x24,
                                         0x10, 0xC6, 0x06, 0x01, 0x8B, 0x5E, 0x04, 0x3B};
        if (probe_ep1_bytes(a, kSig, sizeof(kSig)))
            a_LayoutSlotSet = a;
    }
    {
        uintptr_t a = H->rebase(0x00AFAAF0u);
        static const uint8_t kFindSigHead[10] = {0x8B, 0x51, 0x54, 0x2B, 0x51, 0x50, 0xF3, 0x0F, 0x10, 0x0D};
        static const uint8_t kFindSigTail[2] = {0xB8, 0xAB};
        if (probe_ep1_bytes(a, kFindSigHead, sizeof(kFindSigHead)) &&
            probe_ep1_bytes(a + 14u, kFindSigTail, sizeof(kFindSigTail)))
            a_LayoutFindSlot = a;
    }
    a_TribeCreateTotem_bldg = H->sym("SporeCoop::Tribe_CreateTotem");
    {
        uintptr_t a = H->rebase(0x00C999D0u);
        static const uint8_t kSig[16] = {0x83, 0xEC, 0x0C, 0x56, 0x8B, 0xF1, 0xC7, 0x44,
                                         0x24, 0x04, 0xBA, 0x56, 0x32, 0x09, 0xC7, 0x44};
        if (probe_ep1_bytes(a, kSig, sizeof(kSig)))
            H->hook_create(M, (void*)a, (void*)h_NotifyToolSel, (void**)&o_NotifyToolSel);
    }
    {
        uintptr_t a = H->rebase(0x00C99DC0u);
        static const uint8_t kSig[16] = {0x83, 0xEC, 0x18, 0x53, 0x55, 0x56, 0x57, 0x8B,
                                         0xF9, 0x8B, 0x87, 0x20, 0x01, 0x00, 0x00, 0x8B};
        if (probe_ep1_bytes(a, kSig, sizeof(kSig)))
            a_ChooseNewHutModel_bldg = a;
    }
    {
        uintptr_t a = H->rebase(0x00C91BD0u);
        static const uint8_t kSig[16] = {0x83, 0xEC, 0x0C, 0x53, 0x56, 0x57, 0x6A, 0x0A,
                                         0x8B, 0xF1, 0xE8, 0x91, 0xDC, 0xFF, 0xFF, 0xBB};
        if (probe_ep1_bytes(a, kSig, sizeof(kSig)))
            a_UpgradeFirepit_bldg = a;
    }
    a_TribeUIGet_bldg = H->sym("SporeCoop::cTribeUI_Get");           // BUG-2040
    a_ToolSetAt_bldg = H->sym("SporeCoop::TribeToolSet_At");         // BUG-2040
    a_UnlockToolNotify_bldg = H->sym("SporeCoop::Tribe_UnlockToolNotify"); // BUG-2040
    a_TotemAddSeg_bldg = H->sym("SporeCoop::Totem_AddSegment");      // BUG-2040
    if (uintptr_t a = H->sym("SporeCoop::CommunityEditor_Drop")) // BUG-1662
        H->hook_create(M, (void*)a, (void*)h_CommunityEditorDrop, (void**)&o_CommunityEditorDrop);
    if (uintptr_t a = H->sym("SporeCoop::CommunityEditor_Rotate")) // BUG-1662
        H->hook_create(M, (void*)a, (void*)h_CommunityEditorRotate, (void**)&o_CommunityEditorRotate);
    if (uintptr_t a = H->sym("SporeCoop::TribeUI_SetStance")) // BUG-1662
        H->hook_create(M, (void*)a, (void*)h_TribeUISetStance, (void**)&o_TribeUISetStance);
}

} // namespace tribe
