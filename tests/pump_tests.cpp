// Portable host unit tests for SporeKit main/outside task queues and owned task lifetime
// (BUG-2221, BUG-2225, BUG-2219).
#include "../sdk/include/sporekit.h"
#include "../sporekit/task_queue_logic.h"

#include <cstdint>
#include <cstdio>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <vector>

static int g_fail = 0;
#define CHECK(c)                                                         \
    do {                                                                 \
        if (!(c)) {                                                      \
            printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);        \
            g_fail++;                                                    \
        }                                                                \
    } while (0)

namespace {

// Non-recursive probe mutex that counts self-lock attempts (deadlock detector, BUG-0860 / BUG-2221).
struct ProbeMutex {
    bool held = false;
    int self_locks = 0;
    void lock()
    {
        if (held)
            self_locks++;
        held = true;
    }
    void unlock() { held = false; }
};

struct OwnedHarness {
    ProbeMutex mu;
    std::deque<sk::Task> main_q;
    std::deque<sk::Task> out_q;
    SkTaskFn last_fn = nullptr;
    SkTaskDestroyFn last_destroy = nullptr;
    bool mod_mapped = true;
    int unmapped_calls = 0;
    int destroy_under_lock = 0;

    static inline OwnedHarness* active = nullptr;

    static void h_run_outside(SkTaskFn fn, void* user)
    {
        auto* self = active;
        self->last_fn = fn;
        std::lock_guard<ProbeMutex> lk(self->mu);
        self->out_q.emplace_back([fn, user] { fn(user); }, (const void*)fn, false);
    }

    static void h_run_outside_owned(SkTaskFn fn, SkTaskDestroyFn destroy, void* user)
    {
        auto* self = active;
        self->last_fn = fn;
        self->last_destroy = destroy;
        if (!fn && !destroy)
            return;
        std::lock_guard<ProbeMutex> lk(self->mu);
        self->out_q.push_back(sk::make_owned_task(fn, destroy, user));
    }

    SkHost make_host(uint32_t sz = sizeof(SkHost), bool with_owned = true, bool with_legacy = true)
    {
        SkHost h{};
        h.abi_version = SK_ABI_VERSION;
        h.size = sz;
        if (with_legacy)
            h.run_outside_frame = &h_run_outside;
        if (with_owned)
            h.run_outside_frame_owned = &h_run_outside_owned;
        return h;
    }

    size_t drop_range(uintptr_t lo, uintptr_t hi, bool outside = true)
    {
        return sk::drop_tasks(
            mu, {&main_q, &out_q},
            [&](const sk::Task& t) { return sk::task_in_range(t, lo, hi); }, outside);
    }

    void pump_one_out()
    {
        sk::Task task;
        {
            std::lock_guard<ProbeMutex> lk(mu);
            if (out_q.empty())
                return;
            task = std::move(out_q.front());
            out_q.pop_front();
        }
        if (task.fn)
            task.fn();
    }
};

// BUG-2221: owned outside-frame task runs destroy(user) exactly once outside the queue mutex
// both after normal execution and when dropped at mod unload (before on_unload, after on_unload,
// with keep_image, with chained requeue, and on older sporekit.dll via the module-local fallback).
static void test_bug2221_owned_outside_tasks()
{
    printf("BUG-2221: owned outside-frame task cleanup on dispatch and unload\n");
    OwnedHarness env;
    OwnedHarness::active = &env;
    SkHost host = env.make_host();
    CHECK(sk_host_has(&host, run_outside_frame));
    CHECK(sk_host_has(&host, run_outside_frame_owned));
    CHECK(sk_can_run_outside_frame(&host));

    // 1. Normal F9 Space / Rivals action dispatch: runs once, destroys once outside lock, 0 leaks.
    {
        int calls = 0;
        auto token = std::make_shared<int>(42);
        std::weak_ptr<int> probe = token;
        std::function<void()> space_action = [token, &calls] { calls++; };
        CHECK(sk_post_outside_frame(&host, std::function<void()>(space_action)));
        space_action = {};
        token.reset();
        CHECK(!probe.expired());
        CHECK(SkOwnedTaskRegistry::instance().pending_count() == 0);
        env.pump_one_out();
        CHECK(calls == 1);
        CHECK(probe.expired());
        CHECK(env.out_q.empty());
        CHECK(env.mu.self_locks == 0);
    }

    // 2. Unload drops queued F9 Space action before on_unload (while DLL is still mapped):
    // 0 action calls, capture released exactly once outside lock, 0 retained owners.
    {
        int calls = 0;
        int destroyed = 0;
        struct Capture {
            OwnedHarness* env;
            int* destroyed;
            std::shared_ptr<int> tok;
            ~Capture()
            {
                if (env->mu.held)
                    env->destroy_under_lock++;
                if (!env->mod_mapped)
                    env->unmapped_calls++;
                (*destroyed)++;
            }
        };
        auto token = std::make_shared<int>(99);
        std::weak_ptr<int> probe = token;
        auto cap = std::shared_ptr<Capture>(new Capture{&env, &destroyed, token});
        std::function<void()> action = [cap, &calls] { calls++; };
        CHECK(sk_post_outside_frame(&host, std::function<void()>(action)));
        action = {};
        cap.reset();
        token.reset();
        CHECK(!probe.expired());

        uintptr_t lo = std::min((uintptr_t)env.last_fn, (uintptr_t)env.last_destroy);
        uintptr_t hi = std::max((uintptr_t)env.last_fn, (uintptr_t)env.last_destroy) + 1;
        size_t dropped = env.drop_range(lo, hi);
        env.mod_mapped = false; // simulated FreeLibrary happens AFTER drop_tasks_in
        CHECK(dropped == 1);
        CHECK(env.out_q.empty());
        CHECK(calls == 0);
        CHECK(destroyed == 1);
        CHECK(probe.expired());
        CHECK(env.destroy_under_lock == 0);
        CHECK(env.unmapped_calls == 0);
        CHECK(env.mu.self_locks == 0);
        env.mod_mapped = true;
    }

    // 3. keep_image == true (on_unload skipped, FreeLibrary skipped): drop_tasks_in still cleans up.
    {
        int calls = 0;
        auto token = std::make_shared<int>(7);
        std::weak_ptr<int> probe = token;
        CHECK(sk_post_outside_frame(&host, [token, &calls] { calls++; }));
        token.reset();
        uintptr_t lo = std::min((uintptr_t)env.last_fn, (uintptr_t)env.last_destroy);
        uintptr_t hi = std::max((uintptr_t)env.last_fn, (uintptr_t)env.last_destroy) + 1;
        size_t dropped = env.drop_range(lo, hi);
        // No on_unload() called at all (keep_image == true path in sporekit/mods.cpp).
        CHECK(dropped == 1 && calls == 0 && probe.expired());
    }

    // 4. Task posted during on_unload() is caught by the post-on_unload drop_tasks_in pass.
    {
        int calls = 0;
        auto token = std::make_shared<int>(11);
        std::weak_ptr<int> probe = token;
        auto simulated_on_unload = [&] {
            CHECK(sk_post_outside_frame(&host, [token, &calls] { calls++; }));
        };
        simulated_on_unload();
        token.reset();
        uintptr_t lo = std::min((uintptr_t)env.last_fn, (uintptr_t)env.last_destroy);
        uintptr_t hi = std::max((uintptr_t)env.last_fn, (uintptr_t)env.last_destroy) + 1;
        size_t dropped = env.drop_range(lo, hi);
        CHECK(dropped == 1 && calls == 0 && probe.expired());
    }

    // 5. Destroy callback that queues another owned task of the same unloading mod does not deadlock
    // and the chained task is also dropped and destroyed outside the lock before FreeLibrary.
    {
        static int d1 = 0, d2 = 0, fn_calls = 0;
        static SkHost* s_host = nullptr;
        d1 = d2 = fn_calls = 0;
        s_host = &host;
        static SkTaskFn chained_fn = [](void*) { fn_calls++; };
        static SkTaskDestroyFn chained_destroy = [](void*) { d2++; };
        SkTaskFn first_fn = [](void*) { fn_calls++; };
        SkTaskDestroyFn first_destroy = [](void* p) {
            auto* h = static_cast<OwnedHarness*>(p);
            if (h->mu.held)
                h->destroy_under_lock++;
            d1++;
            // Re-lock queue mutex to post another task from the same mod during drop.
            s_host->run_outside_frame_owned(chained_fn, chained_destroy, nullptr);
        };
        host.run_outside_frame_owned(first_fn, first_destroy, &env);
        uintptr_t addrs[4] = {
            (uintptr_t)(void*)first_fn,
            (uintptr_t)(void*)first_destroy,
            (uintptr_t)(void*)chained_fn,
            (uintptr_t)(void*)chained_destroy,
        };
        uintptr_t lo = addrs[0], hi = addrs[0];
        for (uintptr_t a : addrs) {
            lo = std::min(lo, a);
            hi = std::max(hi, a);
        }
        size_t dropped = env.drop_range(lo, hi + 1);
        CHECK(dropped == 2);
        CHECK(d1 == 1 && d2 == 1 && fn_calls == 0);
        CHECK(env.out_q.empty());
        CHECK(env.mu.self_locks == 0);
        CHECK(env.destroy_under_lock == 0);
    }

    // 6. Borrowed-pointer & generation-token run_outside_frame calls remain untouched.
    {
        static int borrowed_ran = 0;
        borrowed_ran = 0;
        SkTaskFn token_fn = [](void* u) {
            if ((uintptr_t)u == 0x12345u)
                borrowed_ran++;
        };
        // Normal run with non-pointer generation token.
        host.run_outside_frame(token_fn, (void*)(uintptr_t)0x12345u);
        env.pump_one_out();
        CHECK(borrowed_ran == 1);

        // Drop with non-pointer generation token: no destroy called, no crash.
        host.run_outside_frame(token_fn, (void*)(uintptr_t)0xDEADBEEFu);
        uintptr_t lo = (uintptr_t)(void*)token_fn;
        size_t dropped = env.drop_range(lo, lo + 1);
        CHECK(dropped == 1 && env.out_q.empty() && borrowed_ran == 1);
    }

    // 7. Destroy-only task (fn == nullptr, destroy != nullptr) runs destroy once on pump or drop.
    {
        static int d_only = 0;
        d_only = 0;
        SkTaskDestroyFn destroy_only = [](void*) { d_only++; };
        CHECK(sk_run_outside_frame_owned(&host, nullptr, destroy_only, nullptr));
        env.pump_one_out();
        CHECK(d_only == 1);

        CHECK(sk_run_outside_frame_owned(&host, nullptr, destroy_only, nullptr));
        uintptr_t lo = (uintptr_t)(void*)destroy_only;
        CHECK(env.drop_range(lo, lo + 1) == 1);
        CHECK(d_only == 2);
    }

    // 8. Older sporekit.dll ABI prefix (size stops before run_outside_frame_owned):
    // falls back to module-local registry, releases once on normal dispatch and once on on_unload drain.
    {
        SkHost old_host = env.make_host((uint32_t)offsetof(SkHost, run_outside_frame_owned), true, true);
        CHECK(!sk_host_has(&old_host, run_outside_frame_owned));
        CHECK(sk_host_has(&old_host, run_outside_frame));
        CHECK(sk_can_run_outside_frame(&old_host));

        // 8a. Normal execution on older host.
        int calls = 0;
        auto tok1 = std::make_shared<int>(101);
        std::weak_ptr<int> p1 = tok1;
        CHECK(sk_post_outside_frame(&old_host, [tok1, &calls] { calls++; }));
        tok1.reset();
        CHECK(!p1.expired());
        CHECK(SkOwnedTaskRegistry::instance().pending_count() == 1);
        env.pump_one_out();
        CHECK(calls == 1 && p1.expired());
        CHECK(SkOwnedTaskRegistry::instance().pending_count() == 0);
        CHECK(sk_drain_owned_outside_tasks() == 0);

        // 8b. Unload on older host: drop_tasks_in drops host wrapper, on_unload drains fallback registry.
        auto tok2 = std::make_shared<int>(202);
        std::weak_ptr<int> p2 = tok2;
        int calls2 = 0;
        CHECK(sk_post_outside_frame(&old_host, [tok2, &calls2] { calls2++; }));
        tok2.reset();
        CHECK(!p2.expired());
        uintptr_t lo = (uintptr_t)(void*)env.last_fn;
        CHECK(env.drop_range(lo, lo + 1) == 1);
        CHECK(env.out_q.empty());
        CHECK(!p2.expired()); // host had no destroy hook; module fallback holds ownership
        CHECK(sk_drain_owned_outside_tasks() == 1);
        CHECK(p2.expired() && calls2 == 0);
        CHECK(SkOwnedTaskRegistry::instance().pending_count() == 0);

        // 8c. Reentrant enqueue inside fallback destroy during drain: no deadlock, drained cleanly.
        int calls3 = 0;
        auto tok3 = std::make_shared<int>(303);
        std::weak_ptr<int> p3 = tok3;
        struct RequeueOnDestroy {
            const SkHost* h;
            std::shared_ptr<int> t;
            int* calls;
            ~RequeueOnDestroy()
            {
                if (t) {
                    auto copy = t;
                    int* c = calls;
                    sk_post_outside_frame(h, [copy, c] { (*c)++; });
                }
            }
        };
        auto rq = std::shared_ptr<RequeueOnDestroy>(new RequeueOnDestroy{&old_host, tok3, &calls3});
        CHECK(sk_post_outside_frame(&old_host, [rq] {}));
        rq.reset();
        tok3.reset();
        CHECK(!p3.expired());
        CHECK(sk_drain_owned_outside_tasks() == 2); // first + chained task both drained outside lock
        CHECK(p3.expired() && calls3 == 0);
        // If stale host wrappers somehow pump later, fallback dispatch safely ignores already-drained ids.
        while (!env.out_q.empty())
            env.pump_one_out();
        CHECK(calls3 == 0);
    }

    // 9. Very old host without run_outside_frame at all: sk_post_outside_frame returns false without moving/leaking.
    {
        SkHost tiny_host = env.make_host((uint32_t)offsetof(SkHost, run_outside_frame), false, false);
        CHECK(!sk_can_run_outside_frame(&tiny_host));
        auto tok = std::make_shared<int>(55);
        int calls = 0;
        auto fn = [tok, &calls] { calls++; };
        CHECK(!sk_post_outside_frame(&tiny_host, std::move(fn)));
        CHECK(tok.use_count() == 2); // callable intact
        fn();
        CHECK(calls == 1);
    }

    // 10. Normal execution when fn throws a C++ exception still destroys user once outside lock.
    {
        static int d_exc = 0;
        d_exc = 0;
        host.run_outside_frame_owned([](void*) { throw std::runtime_error("boom"); }, [](void*) { d_exc++; }, nullptr);
        bool caught = false;
        try {
            env.pump_one_out();
        } catch (const std::runtime_error&) {
            caught = true;
        }
        CHECK(caught && d_exc == 1 && !env.mu.held);
    }

    OwnedHarness::active = nullptr;
}

// BUG-2225: a frame_only test task at the front of g_tasks must not block unrelated ordinary
// main-thread tasks in loop frame mode or WndProc (where in_frame() is false), while still
// keeping frame_only tasks waiting in FIFO order until Present returns (in_frame() is true).
static void test_bug2225_main_queue_frame_only()
{
    printf("BUG-2225: frame_only head does not stall ordinary main-thread tasks\n");
    auto pump_main = [](std::deque<sk::Task>& q, bool in_present) {
        for (int guard = 0; guard < 256; guard++) {
            sk::Task task;
            if (!sk::pop_next_main_task(q, in_present, task))
                return;
            if (task.fn)
                task.fn();
        }
    };

    // Control 1: Present mode (in_frame() == true) runs both frame_only and ordinary in exact FIFO order.
    {
        std::deque<sk::Task> q;
        std::vector<int> order;
        q.emplace_back([&] { order.push_back(1); }, nullptr, true);
        q.emplace_back([&] { order.push_back(2); }, nullptr, false);
        q.emplace_back([&] { order.push_back(3); }, nullptr, true);
        q.emplace_back([&] { order.push_back(4); }, nullptr, false);
        pump_main(q, true);
        CHECK(q.empty());
        CHECK(order == (std::vector<int>{1, 2, 3, 4}));
    }

    // Control 2: loop mode (in_frame() == false) without any frame_only head runs ordinary tasks immediately.
    {
        std::deque<sk::Task> q;
        int regular = 0;
        q.emplace_back([&] { regular++; }, nullptr, false);
        for (int f = 0; f < 60; f++)
            pump_main(q, false);
        CHECK(regular == 1 && q.empty());
    }

    // Bug case: frame_only tasks at head across 60 loop frames + WndProc WM_SK_PUMP; ordinary tasks
    // must advance in FIFO order, frame_only tasks must NOT run in loop mode or WndProc, and once
    // Present returns (in_frame() == true), frame_only tasks run once in FIFO order.
    {
        std::deque<sk::Task> q;
        std::vector<int> regular_order;
        std::vector<int> frame_order;
        q.emplace_back([&] { frame_order.push_back(10); }, nullptr, true);
        q.emplace_back([&] { regular_order.push_back(1); }, nullptr, false);
        q.emplace_back([&] { frame_order.push_back(20); }, nullptr, true);
        q.emplace_back([&] { regular_order.push_back(2); }, nullptr, false);

        for (int f = 0; f < 60; f++)
            pump_main(q, false); // game-loop frame mode (in_frame() == false)
        CHECK(regular_order == (std::vector<int>{1, 2}));
        CHECK(frame_order.empty());
        CHECK(q.size() == 2);

        // Simulated WndProc WM_SK_PUMP (in_frame() == false): new ordinary task still advances,
        // frame_only tasks still never gain frame privileges in WndProc.
        q.emplace_back([&] { regular_order.push_back(3); }, nullptr, false);
        pump_main(q, false);
        CHECK(regular_order == (std::vector<int>{1, 2, 3}));
        CHECK(frame_order.empty());
        CHECK(q.size() == 2);

        // Present returns (in_frame() == true): queued frame_only tasks drain once in FIFO order.
        pump_main(q, true);
        CHECK(frame_order == (std::vector<int>{10, 20}));
        CHECK(q.empty());
    }
}

} // namespace

int main()
{
    test_bug2221_owned_outside_tasks();
    test_bug2225_main_queue_frame_only();
    printf("pump_tests: %s (%d failure(s))\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
