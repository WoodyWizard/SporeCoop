#include "core.h"

namespace sk {

struct Sub {
    SkMod* mod;
    SkEventFn fn;
    void* user;
    bool dead;
};

struct FireFrame {
    uintptr_t sp;
    DWORD tid;
};

static_assert(SK_EV_COUNT <= 32, "SK_EV_COUNT exceeds dirty bitmask width");

static std::vector<Sub> g_subs[SK_EV_COUNT];
static std::vector<FireFrame> g_fire_stack; // active fire() frames; pruned on SEH unwind via stack pointer
static uint32_t g_dirty_mask = 0;           // bit (1u << ev) set when any Sub in g_subs[ev] is marked dead

int subscribe(SkMod* mod, int event, SkEventFn fn, void* user)
{
    if (event < 0 || event >= SK_EV_COUNT)
        return -1;
    g_subs[event].push_back({mod, fn, user, false});
    return 0;
}

static void sweep(int ev)
{
    auto& v = g_subs[ev];
    for (size_t i = 0; i < v.size();)
        if (v[i].dead)
            v.erase(v.begin() + i);
        else
            i++;
}

static void sweep_dirty()
{
    if (!g_fire_stack.empty() || !g_dirty_mask)
        return;
    uint32_t mask = g_dirty_mask;
    g_dirty_mask = 0;
    for (int e = 0; e < SK_EV_COUNT; e++)
        if (mask & (1u << e))
            sweep(e);
}

void events_cut_off(uintptr_t sp)
{
    if (g_fire_stack.empty())
        return;
    DWORD tid = GetCurrentThreadId();
    bool cut = false;
    while (!g_fire_stack.empty() && g_fire_stack.back().tid == tid && sp >= g_fire_stack.back().sp) {
        g_fire_stack.pop_back();
        cut = true;
    }
    if (cut && g_fire_stack.empty())
        sweep_dirty();
}

void unsubscribe(SkMod* mod, int event, SkEventFn fn, void* user)
{
    if (event < 0 || event >= SK_EV_COUNT)
        return;
    events_cut_off((uintptr_t)__builtin_frame_address(0));
    bool marked = false;
    for (auto& s : g_subs[event])
        if (s.mod == mod && s.fn == fn && s.user == user) {
            s.dead = true;
            marked = true;
        }
    if (marked)
        g_dirty_mask |= (1u << event);
    if (g_fire_stack.empty())
        sweep_dirty();
}

void unsubscribe_all(SkMod* mod)
{
    events_cut_off((uintptr_t)__builtin_frame_address(0));
    for (int e = 0; e < SK_EV_COUNT; e++) {
        bool marked = false;
        for (auto& s : g_subs[e])
            if (s.mod == mod) {
                s.dead = true;
                marked = true;
            }
        if (marked)
            g_dirty_mask |= (1u << e);
    }
    if (g_fire_stack.empty())
        sweep_dirty();
}

void fire(int event, void* arg)
{
    if (event < 0 || event >= SK_EV_COUNT)
        return;
    uintptr_t sp = (uintptr_t)__builtin_frame_address(0);
    events_cut_off(sp);
    g_fire_stack.push_back({sp, GetCurrentThreadId()});
    struct FirePop {
        ~FirePop()
        {
            if (!g_fire_stack.empty())
                g_fire_stack.pop_back();
            sweep_dirty();
        }
    } pop_guard;
    for (size_t i = 0; i < g_subs[event].size(); i++) {
        if (g_subs[event][i].dead)
            continue;
        SkEventFn fn = g_subs[event][i].fn;
        void* user = g_subs[event][i].user;
        fn(user, event, arg);
    }
}

} // namespace sk
