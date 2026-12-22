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

void* make_player_tool(int type, const net::Vec3& pos)
{
    void* t = g_ok ? player_tribe() : nullptr;
    if (!t || type < 1 || type > 10 || !a_ToolModelReset || !a_SetToolPurchased)
        return nullptr;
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
static bool tool_dragged(void* tool) { return F<uint8_t>(tool, kToolDragOff) != 0; }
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
LIFECYCLE_STATE(
    "tribe.tool_owner", lifecycle::kSession | lifecycle::kWorld, nullptr,
    [] {
        g_together_tool_owner.clear();
        g_tool_owner_notice_at.clear();
    },
    []() -> size_t { return g_together_tool_owner.size(); });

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
             i18n::tr("you can only sell or move your own tool shacks",
                      "вы можете продавать или перемещать только свои хижины инструментов"));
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
                vcall<void>(t, 0xB8 / 4, tool);
                if (t == player_tribe() && kind >= 1 && kind <= 6)
                    queue_bar_rebuild(); // BUG-1778 (TRIBE-15): drop removed tool slot from ability bar
                return true;
            }
    return false;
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
    int32_t food = rivals_on ? tribe_rivals::player_food(from) : 0;
    auto plan = tribe_rivals::plan_tool_buy(rivals_on, from, type, d, replacing, food, pt != nullptr);
    if (!plan.ok) {
        if (rivals_on && from != 0 && plan.food_cost > 0)
            tribe_rivals::sync_player_food(from);
        return false;
    }
    // the palette's placement of a type the tribe has: the old one goes (0xD13C05: RemoveObject, RemoveTool)
    for (void* tool : tribe_tools(pt))
        if (tool_type(tool) == type) {
            g_together_tool_owner.erase(tool);
            vcall<void>(pt, 0xB8 / 4, tool);
        }
    void* tool = make_tool_in(pt, type, pos);
    if (tool) {
        if (!rivals_on)
            g_together_tool_owner[tool] = {game::object_serial(tool), stable_player_key(from), from};
        if (plan.food_cost > 0)
            tribe_rivals::spend_player_food(from, plan.food_cost);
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
    []() -> size_t { return 0; });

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

static void* planner_held_tool(void* editor)
{
    if (!editor || !skg::readable((const uint8_t*)editor + 0xC4, 4))
        return nullptr;
    void* spatial = F<void*>(editor, 0xC4);
    if (!vtable_ok(spatial, 0xBC))
        return nullptr;
    void* gd = vcall<void*>(spatial, 0xB8 / 4, (uint32_t)0x0116D858u); // kTribeToolTypeId
    return (gd && game::listed(gd, kToolNoun) && skg::readable(gd, 0x1FC)) ? gd : nullptr;
}

static void relay_or_broadcast_tool_move(void* tool, const net::Vec3& old_pos, bool reliable = true)
{
    if (!active() || game::mode_id() != modes::kTribe || !tool || !game::listed(tool, kToolNoun))
        return;
    void* tt = F<void*>(tool, 0x1F8);
    int kind = tool_type(tool);
    if (!tt || !tribe_logic::valid_tribe_tool_kind(kind))
        return;
    net::Vec3 new_pos;
    net::Quat rot;
    if (!tool_get_pose(tool, new_pos, rot))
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

using CommunityEditorDrop_t = int(SK_THISCALL*)(void*, int, int);
static CommunityEditorDrop_t o_CommunityEditorDrop = nullptr;
static int SK_THISCALL h_CommunityEditorDrop(void* editor, int a1, int a2)
{
    pause_guard::ScopedPlannerOp op;
    void* tool = (active() && game::mode_id() == modes::kTribe) ? planner_held_tool(editor) : nullptr;
    uint32_t ser = tool ? game::object_serial(tool) : 0;
    net::Vec3 old_pos{};
    net::Quat old_rot{};
    bool had = tool && tool_get_pose(tool, old_pos, old_rot);
    int res = o_CommunityEditorDrop(editor, a1, a2);
    if (had && game::alive(game::LiveRef{tool, ser, kToolNoun}))
        relay_or_broadcast_tool_move(tool, old_pos, true);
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

void buildings_init()
{
    if (uintptr_t a = H->sym("SporeCoop::CommunityEditor_Drop")) // BUG-1662
        H->hook_create(M, (void*)a, (void*)h_CommunityEditorDrop, (void**)&o_CommunityEditorDrop);
    if (uintptr_t a = H->sym("SporeCoop::CommunityEditor_Rotate")) // BUG-1662
        H->hook_create(M, (void*)a, (void*)h_CommunityEditorRotate, (void**)&o_CommunityEditorRotate);
    if (uintptr_t a = H->sym("SporeCoop::TribeUI_SetStance")) // BUG-1662
        H->hook_create(M, (void*)a, (void*)h_TribeUISetStance, (void**)&o_TribeUISetStance);
}

} // namespace tribe
