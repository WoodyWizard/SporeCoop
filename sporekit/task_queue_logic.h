// Portable task queue ownership and scheduling primitives shared by sporekit/console.cpp
// and native host unit tests (tests/pump_tests.cpp).
#pragma once

#include "../sdk/include/sporekit.h"
#include "task_drop.h"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <utility>

namespace sk {

// Move-only RAII wrapper for owned task payloads (BUG-2221).
// Guarantees destroy(user) runs at most once, and when moved out of the queue before destruction,
// runs strictly outside g_task_mu on both normal execution and unload cancellation.
struct OwnedUser {
    SkTaskDestroyFn destroy = nullptr;
    void* user = nullptr;

    OwnedUser() = default;
    OwnedUser(SkTaskDestroyFn d, void* u) : destroy(d), user(u) {}
    OwnedUser(const OwnedUser&) = delete;
    OwnedUser& operator=(const OwnedUser&) = delete;
    OwnedUser(OwnedUser&& o) noexcept : destroy(o.destroy), user(o.user)
    {
        o.destroy = nullptr;
        o.user = nullptr;
    }
    OwnedUser& operator=(OwnedUser&& o) noexcept
    {
        if (this != &o) {
            release();
            destroy = o.destroy;
            user = o.user;
            o.destroy = nullptr;
            o.user = nullptr;
        }
        return *this;
    }
    ~OwnedUser() { release(); }

    void release()
    {
        SkTaskDestroyFn d = destroy;
        void* u = user;
        destroy = nullptr;
        user = nullptr;
        if (d)
            d(u);
    }
};

struct Task {
    std::function<void()> fn;
    const void* code = nullptr;         // a mod's function (h_run_on_main / h_run_outside_frame), else null
    const void* destroy_code = nullptr; // a mod's destroy function (h_run_outside_frame_owned), else null
    OwnedUser owned;
    bool frame_only = false; // tests (SK_CMD_FRAME_ONLY): run by a frame's pump only, not the window procedure's

    Task() = default;
    Task(std::function<void()> f, const void* c = nullptr, bool fo = false)
        : fn(std::move(f)), code(c), frame_only(fo) {}
    Task(std::function<void()> f, const void* c, const void* dc, SkTaskDestroyFn d, void* u)
        : fn(std::move(f)), code(c), destroy_code(dc), owned(d, u), frame_only(false) {}
    Task(const Task&) = delete;
    Task& operator=(const Task&) = delete;
    Task(Task&&) noexcept = default;
    Task& operator=(Task&&) noexcept = default;
    ~Task() = default;
};

inline bool code_in_range(const void* code, uintptr_t lo, uintptr_t hi)
{
    auto addr = (uintptr_t)code;
    return code != nullptr && addr >= lo && addr < hi;
}

inline bool task_in_range(const Task& t, uintptr_t lo, uintptr_t hi)
{
    return code_in_range(t.code, lo, hi) || code_in_range(t.destroy_code, lo, hi);
}

inline Task make_owned_task(SkTaskFn fn, SkTaskDestroyFn destroy, void* user)
{
    return Task(fn ? std::function<void()>([fn, user] { fn(user); }) : std::function<void()>(),
                (const void*)fn, (const void*)destroy, destroy, user);
}

// BUG-2225: pop the first eligible main-thread task. When allow_frame_only is true (in_frame(),
// i.e. Present), every task is eligible in FIFO order. When false (loop frame mode or WndProc
// WM_SK_PUMP), ordinary tasks advance in FIFO order past waiting frame_only test tasks without
// granting frame privileges outside Present.
template <class Queue, class TaskOut>
bool pop_next_main_task(Queue& q, bool allow_frame_only, TaskOut& out)
{
    for (auto it = q.begin(); it != q.end(); ++it) {
        if (!it->frame_only || allow_frame_only) {
            out = std::move(*it);
            q.erase(it);
            return true;
        }
    }
    return false;
}

} // namespace sk
