// Portable host unit tests for F9 locked UI input fallback dispatch, typing isolation,
// and dynamic row identity (BUG-2235, BUG-2236, BUG-2234).
#define COOP_UI_PURE_HELPERS_ONLY
#include "coop_ui.h"
#undef COOP_UI_PURE_HELPERS_ONLY

#include <cstdio>
#include <deque>
#include <functional>
#include <map>
#include <string>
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

struct FakeWidget {
    coop_ui::LockedClickRect box;
    std::string caption;
    bool visible = true;
    bool enabled = true;
};

struct FakeClickEnv {
    coop_ui::LockedClickController* ctl = nullptr;
    bool m_mouse_fix = true;
    bool m_dialog_open = true;
    bool m_root_visible = true;
    bool m_clicks_locked = true;
    bool m_dd_open = false;
    bool m_dd_close_requested = false;
    bool m_modal_occludes = false;
    int click_x = 0, click_y = 0;

    std::vector<FakeWidget*> buttons;
    std::map<void*, std::function<void()>> actions;
    std::map<void*, double> native_at;
    std::map<void*, bool> vote_btns;
    std::map<void*, bool> recipient_btns;
    std::deque<std::function<void()>> outside_queue;

    void add_button(FakeWidget* w, std::function<void()> fn, bool is_vote = false, bool is_recipient = false)
    {
        buttons.push_back(w);
        actions[w] = std::move(fn);
        vote_btns[w] = is_vote;
        recipient_btns[w] = is_recipient;
    }

    void remove_button(FakeWidget* w)
    {
        actions.erase(w);
        vote_btns.erase(w);
        recipient_btns.erase(w);
        native_at.erase(w);
    }

    void flush_outside()
    {
        while (!outside_queue.empty()) {
            auto fn = std::move(outside_queue.front());
            outside_queue.pop_front();
            fn();
        }
    }

    // Env concept for coop_ui::LockedClickController
    bool mouse_fix() const { return m_mouse_fix; }
    bool dialog_open() const { return m_dialog_open; }
    bool root_visible() const { return m_root_visible; }
    bool clicks_locked() const { return m_clicks_locked; }
    bool dropdown_open() const { return m_dd_open; }
    void last_click(int& cx, int& cy) const { cx = click_x; cy = click_y; }
    bool modal_occludes(int, int) const { return m_modal_occludes; }
    void* hit_dropdown_option(int, int) const { return nullptr; }
    bool dropdown_bg_contains(int, int) const { return false; }
    void request_close_dropdown() { m_dd_close_requested = true; }

    bool has_button(void* w) const { return actions.find(w) != actions.end(); }
    std::function<void()> button_action(void* w) const
    {
        auto it = actions.find(w);
        return it != actions.end() ? it->second : std::function<void()>{};
    }
    double native_click_at(void* w) const
    {
        auto it = native_at.find(w);
        return it != native_at.end() ? it->second : -1.0;
    }
    bool widget_visible(void* w) const { return w && static_cast<FakeWidget*>(w)->visible; }
    bool widget_enabled(void* w) const { return w && static_cast<FakeWidget*>(w)->enabled; }
    std::string widget_caption(void* w) const { return w ? static_cast<FakeWidget*>(w)->caption : std::string{}; }
    bool is_vote_button(void* w) const
    {
        auto it = vote_btns.find(w);
        return it != vote_btns.end() && it->second;
    }
    bool is_recipient_button(void* w) const
    {
        auto it = recipient_btns.find(w);
        return it != recipient_btns.end() && it->second;
    }
    void on_fallback_log(void*) const {}
    bool post_click_request(coop_ui::LockedClickRequest req)
    {
        outside_queue.push_back([this, req = std::move(req)]() mutable {
            ctl->execute(req, *this);
        });
        return true;
    }
    void* hit_button(int cx, int cy, bool vote_stale) const
    {
        for (FakeWidget* w : buttons) {
            if (!has_button(w))
                continue;
            if (is_vote_button(w) && vote_stale)
                continue;
            if (!w->visible || !w->enabled)
                continue;
            if (w->box.contains(cx, cy))
                return w;
        }
        return nullptr;
    }
};

static void test_bug2235_two_queued_fallback_clicks()
{
    printf("BUG-2235: two queued F9 fallback clicks own distinct immutable requests\n");

    // 1. Control: immediate drain between clicks A (1.00 s) and B (1.60 s) -> AB.
    {
        FakeClickEnv env;
        coop_ui::LockedClickController ctl;
        env.ctl = &ctl;
        FakeWidget a{{0, 0, 20, 20}, "A"}, b{{30, 0, 50, 20}, "B"};
        std::string out;
        env.add_button(&a, [&] { out += "A"; });
        env.add_button(&b, [&] { out += "B"; });

        env.click_x = 10; env.click_y = 10;
        ctl.tick(true, 1.00, env);
        CHECK(ctl.has_pending());
        ctl.tick(false, 1.51, env);
        env.flush_outside();

        env.click_x = 40; env.click_y = 10;
        ctl.tick(true, 1.60, env);
        ctl.tick(false, 2.11, env);
        env.flush_outside();

        CHECK(out == "AB");
        CHECK(ctl.locked_clicks == 2);
        CHECK(ctl.locked_native == 0);
    }

    // 2. Regression: both fallbacks queued BEFORE outside-frame drains -> must still be AB, not BB.
    {
        FakeClickEnv env;
        coop_ui::LockedClickController ctl;
        env.ctl = &ctl;
        FakeWidget a{{0, 0, 20, 20}, "A"}, b{{30, 0, 50, 20}, "B"};
        std::string out;
        env.add_button(&a, [&] { out += "A"; });
        env.add_button(&b, [&] { out += "B"; });

        env.click_x = 10; env.click_y = 10;
        ctl.tick(true, 1.00, env);
        ctl.tick(false, 1.51, env);
        CHECK(env.outside_queue.size() == 1);

        env.click_x = 40; env.click_y = 10;
        ctl.tick(true, 1.60, env);
        ctl.tick(false, 2.11, env);
        CHECK(env.outside_queue.size() == 2);

        env.flush_outside();
        CHECK(out == "AB");
        CHECK(ctl.locked_clicks == 2);
        CHECK(ctl.locked_native == 0);
    }

    // 3. Per-request vote generation: stale vote click A queued under gen 0, vote changes to gen 1,
    // click B queued under gen 1; draining both skips A and runs B once.
    {
        FakeClickEnv env;
        coop_ui::LockedClickController ctl;
        env.ctl = &ctl;
        FakeWidget a{{0, 0, 20, 20}, "Ready"}, b{{30, 0, 50, 20}, "Leave"};
        std::string out;
        env.add_button(&a, [&] { out += "A"; }, /*is_vote=*/true);
        env.add_button(&b, [&] { out += "B"; }, /*is_vote=*/false);

        env.click_x = 10; env.click_y = 10;
        ctl.tick(true, 1.00, env);
        ctl.tick(false, 1.51, env);

        ctl.on_vote_changed([&](void* w) { return env.is_vote_button(w); });
        ctl.mark_vote_shown();

        env.click_x = 40; env.click_y = 10;
        ctl.tick(true, 1.60, env);
        ctl.tick(false, 2.11, env);

        env.flush_outside();
        CHECK(out == "B");
        CHECK(ctl.locked_clicks == 1);
    }

    // 4. Adjacent control: native delivery during wait suppresses duplicate fallback.
    {
        FakeClickEnv env;
        coop_ui::LockedClickController ctl;
        env.ctl = &ctl;
        FakeWidget a{{0, 0, 20, 20}, "A"};
        std::string out;
        env.add_button(&a, [&] { out += "A"; });

        env.click_x = 10; env.click_y = 10;
        ctl.tick(true, 1.00, env);
        // Game delivers the click natively before the 0.5 s wait expires.
        env.native_at[&a] = 1.12;
        out += "N";
        ctl.tick(false, 1.51, env);
        env.flush_outside();

        CHECK(out == "N");
        CHECK(ctl.locked_native == 1);
        CHECK(ctl.locked_clicks == 0);
    }

    // 5. Late native delivery AFTER fallback was queued (before outside-frame drains) also suppresses duplicate.
    {
        FakeClickEnv env;
        coop_ui::LockedClickController ctl;
        env.ctl = &ctl;
        FakeWidget a{{0, 0, 20, 20}, "A"};
        std::string out;
        env.add_button(&a, [&] { out += "A"; });

        env.click_x = 10; env.click_y = 10;
        ctl.tick(true, 1.00, env);
        ctl.tick(false, 1.51, env);
        CHECK(env.outside_queue.size() == 1);
        // Native click arrives before outside-frame task drains.
        env.native_at[&a] = 1.53;
        out += "N";
        env.flush_outside();

        CHECK(out == "N");
        CHECK(ctl.locked_native == 1);
        CHECK(ctl.locked_clicks == 0);
    }

    // 6. Dialog close / rebuild retires queued requests even if reopened before drain.
    {
        FakeClickEnv env;
        coop_ui::LockedClickController ctl;
        env.ctl = &ctl;
        FakeWidget a{{0, 0, 20, 20}, "A"};
        std::string out;
        env.add_button(&a, [&] { out += "A"; });

        env.click_x = 10; env.click_y = 10;
        ctl.tick(true, 1.00, env);
        ctl.tick(false, 1.51, env);
        CHECK(env.outside_queue.size() == 1);

        // Dialog closes and immediately reopens before the queued callback runs.
        ctl.cancel_dialog();
        env.flush_outside();

        CHECK(out.empty());
        CHECK(ctl.locked_clicks == 0);
    }

    // 7. Action A closes the dialog while action B is already queued behind it -> A runs once, B retires.
    {
        FakeClickEnv env;
        coop_ui::LockedClickController ctl;
        env.ctl = &ctl;
        FakeWidget a{{0, 0, 20, 20}, "Close"}, b{{30, 0, 50, 20}, "Second"};
        std::string out;
        env.add_button(&a, [&] {
            out += "A";
            env.m_dialog_open = false;
            ctl.cancel_dialog();
        });
        env.add_button(&b, [&] { out += "B"; });

        env.click_x = 10; env.click_y = 10;
        ctl.tick(true, 1.00, env);
        ctl.tick(false, 1.51, env);

        env.click_x = 40; env.click_y = 10;
        ctl.tick(true, 1.60, env);
        ctl.tick(false, 2.11, env);
        CHECK(env.outside_queue.size() == 2);

        env.flush_outside();
        CHECK(out == "A");
        CHECK(ctl.locked_clicks == 1);
    }
}

} // namespace

int main()
{
    test_bug2235_two_queued_fallback_clicks();
    printf("%s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
