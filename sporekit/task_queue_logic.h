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

// BUG-2219 / BUG-1878 / BUG-0672: coalesced outside-frame wakeup and per-frame budget state.
// All fields are protected by the task queue mutex; PostMessageW and task execution always happen
// outside the mutex.
struct OutPumpState {
    static constexpr double kBudgetMs = 8.0;
    static constexpr size_t kMaxPerPump = 256;

    bool wake_posted = false;      // a WM_SK_PUMP_OUT message is already queued
    bool deferred = false;         // pending tasks wait for next outside_tasks_resume()
    bool budget_exhausted = false; // current frame interval's 8 ms budget is spent
    bool pumping = false;          // currently executing inside pump_outside_tasks()
    uintptr_t pump_sp = 0;         // stack pointer of active pump for SEH unwind cut-off recovery
    double spent_ms = 0.0;         // cumulative work ms spent since last outside_tasks_resume()
};

inline void out_pump_check_seh_unwind_locked(OutPumpState& state, uintptr_t cur_sp)
{
    if (state.pumping && cur_sp != 0 && state.pump_sp != 0 && cur_sp >= state.pump_sp) {
        state.pumping = false;
        state.pump_sp = 0;
    }
}

template <class Mutex, class Queue, class PostWake>
void enqueue_outside_task(Mutex& mu, Queue& q, OutPumpState& state, Task task, bool outpump_fix, PostWake post_wake)
{
    bool should_post = false;
    {
        std::lock_guard<Mutex> lk(mu);
        q.push_back(std::move(task));
        if (!outpump_fix) {
            should_post = true;
        } else if (state.pumping) {
            // Active pump inspects !q.empty() under mu before returning.
        } else if (state.budget_exhausted || state.deferred) {
            state.deferred = true;
        } else if (!state.wake_posted) {
            state.wake_posted = true;
            should_post = true;
        }
    }
    if (should_post && !post_wake() && outpump_fix) {
        std::lock_guard<Mutex> lk(mu);
        state.wake_posted = false;
        if (!q.empty())
            state.deferred = true;
    }
}

template <class Mutex, class Queue, class PostWake>
void resume_outside_tasks(Mutex& mu, Queue& q, OutPumpState& state, uintptr_t cur_sp, PostWake post_wake)
{
    bool should_post = false;
    {
        std::lock_guard<Mutex> lk(mu);
        out_pump_check_seh_unwind_locked(state, cur_sp);
        if (state.pumping) {
            if (!q.empty())
                state.deferred = true;
            return;
        }
        state.spent_ms = 0.0;
        state.budget_exhausted = false;
        if (state.deferred || !q.empty()) {
            state.deferred = false;
            if (!q.empty() && !state.wake_posted) {
                state.wake_posted = true;
                should_post = true;
            }
        }
    }
    if (should_post && !post_wake()) {
        std::lock_guard<Mutex> lk(mu);
        state.wake_posted = false;
        if (!q.empty())
            state.deferred = true;
    }
}

template <class Mutex, class Queue, class NowMs, class PostWake>
size_t pump_outside_tasks_step(Mutex& mu, Queue& q, OutPumpState& state, bool inside_present, bool outpump_fix,
                               uintptr_t cur_sp, NowMs now_ms, PostWake post_wake)
{
    size_t limit = 0;
    double budget_left_ms = OutPumpState::kBudgetMs;
    bool legacy_repost = false;
    bool enter = false;
    {
        std::lock_guard<Mutex> lk(mu);
        out_pump_check_seh_unwind_locked(state, cur_sp);
        state.wake_posted = false;
        if (state.pumping) {
            if (!q.empty())
                state.deferred = true;
        } else if (inside_present) {
            if (outpump_fix) {
                if (!q.empty())
                    state.deferred = true;
            } else {
                legacy_repost = true;
            }
        } else if (outpump_fix && state.budget_exhausted) {
            if (!q.empty())
                state.deferred = true;
        } else {
            limit = q.size() < OutPumpState::kMaxPerPump ? q.size() : OutPumpState::kMaxPerPump;
            if (limit > 0) {
                if (outpump_fix) {
                    budget_left_ms = OutPumpState::kBudgetMs - state.spent_ms;
                    if (budget_left_ms < 0.0)
                        budget_left_ms = 0.0;
                }
                state.pumping = true;
                state.pump_sp = cur_sp;
                enter = true;
            }
        }
    }
    if (legacy_repost)
        post_wake();
    if (!enter)
        return 0;

    double t0 = now_ms();
    size_t ran = 0;
    bool hit_budget = false;
    struct ExitGuard {
        Mutex& mu;
        Queue& q;
        OutPumpState& state;
        bool outpump_fix;
        double t0;
        bool& hit_budget;
        NowMs& now_ms;
        PostWake& post_wake;
        bool done = false;

        void finish()
        {
            if (done)
                return;
            done = true;
            double elapsed = now_ms() - t0;
            if (elapsed < 0.0)
                elapsed = 0.0;
            bool should_legacy_repost = false;
            {
                std::lock_guard<Mutex> lk(mu);
                state.pumping = false;
                state.pump_sp = 0;
                if (outpump_fix) {
                    state.spent_ms += elapsed;
                    if (hit_budget || state.spent_ms >= OutPumpState::kBudgetMs)
                        state.budget_exhausted = true;
                }
                if (!q.empty()) {
                    if (outpump_fix)
                        state.deferred = true;
                    else
                        should_legacy_repost = true;
                }
            }
            if (should_legacy_repost)
                post_wake();
        }
        ~ExitGuard() { finish(); }
    } exit_guard{mu, q, state, outpump_fix, t0, hit_budget, now_ms, post_wake};

    for (; ran < limit; ran++) {
        if (ran > 0) {
            double elapsed = now_ms() - t0;
            if (elapsed >= budget_left_ms) {
                hit_budget = true;
                break;
            }
        }
        Task task;
        {
            std::lock_guard<Mutex> lk(mu);
            if (q.empty())
                break;
            task = std::move(q.front());
            q.pop_front();
        }
        if (task.fn)
            task.fn();
    }
    exit_guard.finish();
    return ran;
}

} // namespace sk
