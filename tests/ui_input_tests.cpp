// Portable host unit tests for F9 locked UI input fallback dispatch, typing isolation,
// dynamic row identity, vote/notify dismissal, player label dedup, and modal/History yield
// (BUG-2235, BUG-2236, BUG-2234, BUG-2240, BUG-2260, BUG-2261, BUG-2262).
#define COOP_UI_PURE_HELPERS_ONLY
#include "coop_ui.h"
#include "ui_layout.h"
#include "chat_state.h"
#undef COOP_UI_PURE_HELPERS_ONLY
#include "net/utf8.h"
#define NOTIFY_PORTABLE_ONLY
#include "notify.h"
#undef NOTIFY_PORTABLE_ONLY
#define VOTE_PURE_ONLY
#include "vote.cpp"
#undef VOTE_PURE_ONLY
#define PFIND_PORTABLE_ONLY
#include "find.h"
#undef PFIND_PORTABLE_ONLY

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

struct FakeEditWidget {
    coop_ui::LockedClickRect box;
    std::string value;
    int max_len = 24;
    bool visible = true;
    bool enabled = true;
};

struct FakeEditEnv {
    coop_ui::LockedEditController* ctl = nullptr;
    bool m_mouse_fix = true;
    bool m_dialog_open = true;
    bool m_root_visible = true;
    bool m_root_up = true;
    bool m_clicks_locked = true;
    bool m_dd_open = false;
    bool m_modal_focused = false;
    bool m_modal_occludes = false;
    bool m_last_click_own = false;
    int click_x = 0, click_y = 0;
    std::u16string next_chars;
    std::u16string next_after;
    bool use_explicit_after = false;

    std::vector<FakeEditWidget*> edits;
    std::map<void*, int> edit_max;
    FakeEditWidget* chat_edit = nullptr;
    std::vector<std::string> sent_chats;
    std::deque<std::function<void()>> outside_queue;

    void add_edit(FakeEditWidget* w, int max_len = 24)
    {
        w->max_len = max_len;
        edits.push_back(w);
        edit_max[w] = max_len;
    }

    void remove_edit(FakeEditWidget* w)
    {
        edit_max.erase(w);
        for (auto it = edits.begin(); it != edits.end(); ++it)
            if (*it == w) {
                edits.erase(it);
                break;
            }
    }

    void set_typed(std::u16string chars)
    {
        next_chars = std::move(chars);
        use_explicit_after = false;
    }

    void set_typed_split(std::u16string all_chars, std::u16string after_click)
    {
        next_chars = std::move(all_chars);
        next_after = std::move(after_click);
        use_explicit_after = true;
    }

    void flush_outside()
    {
        while (!outside_queue.empty()) {
            auto fn = std::move(outside_queue.front());
            outside_queue.pop_front();
            fn();
        }
    }

    // Env concept for coop_ui::LockedEditController
    std::u16string take_chars(std::u16string* after)
    {
        std::u16string out;
        out.swap(next_chars);
        if (after) {
            if (use_explicit_after) {
                after->swap(next_after);
                next_after.clear();
            } else {
                *after = out;
            }
        }
        use_explicit_after = false;
        return out;
    }
    bool native_modal_holds_focus() const { return m_modal_focused; }
    bool last_click_own() const { return m_last_click_own; }
    bool mouse_fix() const { return m_mouse_fix; }
    bool dialog_open() const { return m_dialog_open; }
    bool dropdown_open() const { return m_dd_open; }
    bool root_visible() const { return m_root_visible; }
    bool root_up() const { return m_root_up; }
    bool clicks_locked() const { return m_clicks_locked; }
    void last_click(int& cx, int& cy) const { cx = click_x; cy = click_y; }
    bool modal_occludes(int, int) const { return m_modal_occludes; }
    void* hit_edit(int cx, int cy) const
    {
        for (FakeEditWidget* w : edits) {
            if (!has_edit(w) || !w->visible || !w->enabled)
                continue;
            if (w->box.contains(cx, cy))
                return w;
        }
        return nullptr;
    }
    bool has_edit(void* w) const { return edit_max.find(w) != edit_max.end(); }
    bool edit_visible(void* w) const { return has_edit(w) && static_cast<FakeEditWidget*>(w)->visible; }
    bool edit_enabled(void* w) const { return has_edit(w) && static_cast<FakeEditWidget*>(w)->enabled; }
    int edit_max_len(void* w) const
    {
        auto it = edit_max.find(w);
        return it != edit_max.end() ? it->second : 120;
    }
    std::string edit_text(void* w) const { return static_cast<FakeEditWidget*>(w)->value; }
    void set_edit_text(void* w, const std::string& t) { static_cast<FakeEditWidget*>(w)->value = t; }
    bool is_chat_edit(void* w) const { return w == chat_edit; }
    void on_edit_enter(void* w)
    {
        if (w == chat_edit) {
            sent_chats.push_back(chat_edit->value);
            chat_edit->value.clear();
        }
    }
    void on_edit_focus_log(void*) const {}
    bool post_edit_batch(uint64_t id, uint64_t gen)
    {
        outside_queue.push_back([this, id, gen]() { ctl->apply_batch(id, gen, *this); });
        return true;
    }
};

static void test_bug2236_queued_typing_isolation()
{
    printf("BUG-2236: queued F9 typing stays bound to its edit target and dialog lifetime\n");

    // 1. Control: immediate drain between clicking Edit 1 + 'A' and Edit 2 + 'B'.
    {
        FakeEditEnv env;
        coop_ui::LockedEditController ctl;
        env.ctl = &ctl;
        FakeEditWidget e1{{0, 0, 20, 20}}, e2{{30, 0, 50, 20}};
        env.add_edit(&e1);
        env.add_edit(&e2);

        env.click_x = 10; env.click_y = 10;
        env.set_typed(u"A");
        ctl.tick(true, env);
        env.flush_outside();

        env.click_x = 40; env.click_y = 10;
        env.set_typed(u"B");
        ctl.tick(true, env);
        env.flush_outside();

        CHECK(e1.value == "A");
        CHECK(e2.value == "B");
        CHECK(ctl.locked_typed == 2);
    }

    // 2. Regression: delayed drain across focus switch must keep A in e1 and B in e2 (never AB in e2).
    {
        FakeEditEnv env;
        coop_ui::LockedEditController ctl;
        env.ctl = &ctl;
        FakeEditWidget e1{{0, 0, 20, 20}}, e2{{30, 0, 50, 20}};
        env.add_edit(&e1);
        env.add_edit(&e2);

        env.click_x = 10; env.click_y = 10;
        env.set_typed(u"A");
        ctl.tick(true, env);

        env.click_x = 40; env.click_y = 10;
        env.set_typed(u"B");
        ctl.tick(true, env);

        env.flush_outside();
        CHECK(e1.value == "A");
        CHECK(e2.value == "B");
        CHECK(ctl.locked_typed == 2);
    }

    // 3. Coalesce adjacent input for the same target, but isolate a different target.
    {
        FakeEditEnv env;
        coop_ui::LockedEditController ctl;
        env.ctl = &ctl;
        FakeEditWidget e1{{0, 0, 20, 20}}, e2{{30, 0, 50, 20}};
        env.add_edit(&e1);
        env.add_edit(&e2);

        env.click_x = 10; env.click_y = 10;
        env.set_typed(u"A");
        ctl.tick(true, env);
        env.set_typed(u"bc");
        ctl.tick(false, env);
        CHECK(env.outside_queue.size() == 1);

        env.click_x = 40; env.click_y = 10;
        env.set_typed(u"X");
        ctl.tick(true, env);
        CHECK(env.outside_queue.size() == 2);

        env.flush_outside();
        CHECK(e1.value == "Abc");
        CHECK(e2.value == "X");
    }

    // 4. Focus return before drain (E1 -> E2 -> E1) matches immediate drain.
    {
        FakeEditEnv env;
        coop_ui::LockedEditController ctl;
        env.ctl = &ctl;
        FakeEditWidget e1{{0, 0, 20, 20}}, e2{{30, 0, 50, 20}};
        env.add_edit(&e1);
        env.add_edit(&e2);

        env.click_x = 10; env.click_y = 10;
        env.set_typed(u"A");
        ctl.tick(true, env);

        env.click_x = 40; env.click_y = 10;
        env.set_typed(u"B");
        ctl.tick(true, env);

        env.click_x = 10; env.click_y = 10;
        env.set_typed(u"C");
        ctl.tick(true, env);

        env.flush_outside();
        CHECK(e1.value == "AC");
        CHECK(e2.value == "B");
    }

    // 5. Dialog closure and immediate reopen before drain cancels stale queued typing.
    {
        FakeEditEnv env;
        coop_ui::LockedEditController ctl;
        env.ctl = &ctl;
        FakeEditWidget e1{{0, 0, 20, 20}};
        env.add_edit(&e1);

        env.click_x = 10; env.click_y = 10;
        env.set_typed(u"A");
        ctl.tick(true, env);

        ctl.cancel_dialog();
        env.flush_outside();
        CHECK(e1.value.empty());
        CHECK(ctl.locked_typed == 0);
    }

    // 6. Widget destruction before drain (ASan UAF test): freed heap edit must never be touched.
    {
        FakeEditEnv env;
        coop_ui::LockedEditController ctl;
        env.ctl = &ctl;
        auto* e1 = new FakeEditWidget{{0, 0, 20, 20}};
        env.add_edit(e1);

        env.click_x = 10; env.click_y = 10;
        env.set_typed(u"A");
        ctl.tick(true, env);

        env.remove_edit(e1);
        delete e1; // ASan catches any dereference during flush!
        env.flush_outside();
        CHECK(ctl.locked_typed == 0);
    }

    // 7. Native takeover on E1 drops only E1's pending typing without dropping E2.
    {
        FakeEditEnv env;
        coop_ui::LockedEditController ctl;
        env.ctl = &ctl;
        FakeEditWidget e1{{0, 0, 20, 20}}, e2{{30, 0, 50, 20}};
        env.add_edit(&e1);
        env.add_edit(&e2);

        env.click_x = 10; env.click_y = 10;
        env.set_typed(u"A");
        ctl.tick(true, env);

        // Game natively types into E1 before drain.
        e1.value = "native";

        env.click_x = 40; env.click_y = 10;
        env.set_typed(u"B");
        ctl.tick(true, env);

        env.flush_outside();
        CHECK(e1.value == "native");
        CHECK(e2.value == "B");
    }

    // 8. Enter in chat_edit followed by next-frame typing before drain does not drop post-Enter chars.
    {
        FakeEditEnv env;
        coop_ui::LockedEditController ctl;
        env.ctl = &ctl;
        FakeEditWidget chat{{0, 0, 20, 20}};
        env.add_edit(&chat);
        env.chat_edit = &chat;

        env.click_x = 10; env.click_y = 10;
        env.set_typed(u"hi\r");
        ctl.tick(true, env);
        env.set_typed(u"yo");
        ctl.tick(false, env);

        env.flush_outside();
        CHECK(env.sent_chats.size() == 1 && env.sent_chats[0] == "hi");
        CHECK(chat.value == "yo");
    }

    // 9. Focus loss (click outside any edit) preserves E1's queued batch and drops subsequent typing.
    {
        FakeEditEnv env;
        coop_ui::LockedEditController ctl;
        env.ctl = &ctl;
        FakeEditWidget e1{{0, 0, 20, 20}};
        env.add_edit(&e1);

        env.click_x = 10; env.click_y = 10;
        env.set_typed(u"A");
        ctl.tick(true, env);

        // Click outside any edit, then type 'Z' (must not enter e1).
        env.click_x = 200; env.click_y = 200;
        env.set_typed(u"Z");
        ctl.tick(true, env);
        env.set_typed(u"Q");
        ctl.tick(false, env);

        env.flush_outside();
        CHECK(e1.value == "A");
        CHECK(ctl.locked_typed == 1);
    }

    // 10. Stalled low-FPS frame: chars before click stay on E1, chars after click go to E2.
    {
        FakeEditEnv env;
        coop_ui::LockedEditController ctl;
        env.ctl = &ctl;
        FakeEditWidget e1{{0, 0, 20, 20}}, e2{{30, 0, 50, 20}};
        env.add_edit(&e1);
        env.add_edit(&e2);

        env.click_x = 10; env.click_y = 10;
        env.set_typed(u"A");
        ctl.tick(true, env);

        // Frame 2: '1' typed before clicking E2, 'B' typed after clicking E2.
        env.click_x = 40; env.click_y = 10;
        env.set_typed_split(u"1B", u"B");
        ctl.tick(true, env);

        env.flush_outside();
        CHECK(e1.value == "A1");
        CHECK(e2.value == "B");
    }

    // 11. Hidden widget before drain cancels its pending typing cleanly.
    {
        FakeEditEnv env;
        coop_ui::LockedEditController ctl;
        env.ctl = &ctl;
        FakeEditWidget e1{{0, 0, 20, 20}};
        env.add_edit(&e1);

        env.click_x = 10; env.click_y = 10;
        env.set_typed(u"A");
        ctl.tick(true, env);

        e1.visible = false;
        env.flush_outside();
        CHECK(e1.value.empty());
        CHECK(ctl.locked_typed == 0);
    }
}

static void test_bug2234_reassigned_dynamic_row_click()
{
    printf("BUG-2234: F9 fallback click invalidates when a dynamic row is reassigned during wait\n");

    struct FakeSpaceRow {
        std::string text;
        std::string button;
        std::function<void()> on_click;
    };

    // Helper matching coop_ui.cpp's Space button binding (captures slot index i, reads current space_action[i]).
    auto run_scenario = [](int scenario) -> std::string {
        FakeClickEnv env;
        coop_ui::LockedClickController ctl;
        env.ctl = &ctl;

        FakeWidget sbtn0{{0, 0, 165, 27}, ""};
        std::function<void()> space_action0;
        std::string executed;

        env.add_button(&sbtn0, [&] {
            if (!space_action0)
                return;
            env.outside_queue.push_back(std::function<void()>(space_action0));
        });

        auto refresh = [&](const FakeSpaceRow* r) {
            std::vector<coop_ui::RowIdentityInput> ids_in;
            if (r)
                ids_in.push_back({r->text, r->button, {}, !r->button.empty() && static_cast<bool>(r->on_click)});
            auto ids = coop_ui::compute_row_identities("space", 0, 0, ids_in);
            space_action0 = r ? r->on_click : nullptr;
            sbtn0.visible = (r != nullptr && !r->button.empty() && static_cast<bool>(r->on_click));
            sbtn0.caption = r ? r->button : "";
            ctl.set_binding(&sbtn0, r ? ids[0] : std::string{});
        };

        FakeSpaceRow rowA{"group A", "Choose", [&] { executed += "A"; }};
        FakeSpaceRow rowB{"group B", "Choose", [&] { executed += "B"; }};

        refresh(&rowA);
        env.click_x = 10; env.click_y = 10;
        ctl.tick(true, 1.00, env);
        CHECK(ctl.has_pending());

        if (scenario == 0) {
            // Unchanged redraw at 1.25 s.
            refresh(&rowA);
        } else if (scenario == 1) {
            // Reassigned to row B (same widget, same button caption "Choose") at 1.25 s.
            refresh(&rowB);
        } else if (scenario == 2) {
            // Removed at 1.25 s.
            refresh(nullptr);
        } else if (scenario == 3) {
            // Replaced with row B at 1.25 s, then switched back to row A at 1.40 s (ABA).
            refresh(&rowB);
            refresh(&rowA);
        } else if (scenario == 4) {
            // Unchanged at 1.25 s -> scheduled at 1.51 s -> replaced with row B at 1.52 s BEFORE drain!
            refresh(&rowA);
            ctl.tick(false, 1.51, env);
            refresh(&rowB);
            env.flush_outside();
            return executed;
        } else if (scenario == 5) {
            // Reassigned to row B at 1.25 s (cancels stale A), then user deliberately clicks row B at 1.30 s.
            refresh(&rowB);
            CHECK(!ctl.has_pending());
            ctl.tick(true, 1.30, env);
            CHECK(ctl.has_pending());
            ctl.tick(false, 1.81, env);
            env.flush_outside();
            return executed;
        }

        ctl.tick(false, 1.51, env);
        env.flush_outside();
        return executed;
    };

    // 1. Control: unchanged row A across 0.25 s refresh executes A once.
    CHECK(run_scenario(0) == "A");
    // 2. Regression: reassigned row A -> B (same caption "Choose") must NOT invoke B (or A).
    CHECK(run_scenario(1).empty());
    // 3. Control: removed row A cancels cleanly.
    CHECK(run_scenario(2).empty());
    // 4. ABA: A -> B -> A during 0.5 s wait still cancels stale click.
    CHECK(run_scenario(3).empty());
    // 5. Post-schedule replacement: A -> B after 1.51 s schedule but before drain must NOT invoke B.
    CHECK(run_scenario(4).empty());
    // 6. Deliberate new click on replacement row B after stale A was cancelled executes B once.
    CHECK(run_scenario(5) == "B");

    // 7. Indented child rows (Space offer Decline, Rivals NPC Turn) inherit enclosing parent identity:
    // even when both row text and button caption stay identical, replacing the parent invalidates the click.
    {
        FakeClickEnv env;
        coop_ui::LockedClickController ctl;
        env.ctl = &ctl;

        FakeWidget btn_decline{{0, 30, 165, 57}, "Decline"};
        std::function<void()> action_decline;
        std::string executed;
        env.add_button(&btn_decline, [&] {
            if (action_decline)
                env.outside_queue.push_back(std::function<void()>(action_decline));
        });

        auto refresh_offer = [&](const std::string& header, std::function<void()> decline_fn) {
            std::vector<coop_ui::RowIdentityInput> rows = {
                {header, "Accept", {}, true},
                {"  (declined by itself after 2 minutes)", "Decline", {}, true},
            };
            auto ids = coop_ui::compute_row_identities("space", 0, 0, rows);
            action_decline = std::move(decline_fn);
            btn_decline.visible = true;
            btn_decline.caption = "Decline";
            ctl.set_binding(&btn_decline, ids[1]);
        };

        refresh_offer("Alice offers 10 Red Spice $100", [&] { executed += "Alice"; });
        env.click_x = 10; env.click_y = 40;
        ctl.tick(true, 1.00, env);
        CHECK(ctl.has_pending());

        // Alice's offer expires and Bob's offer shifts into the same row pair at 1.25 s.
        refresh_offer("Bob offers 5 Blue Spice $50", [&] { executed += "Bob"; });
        ctl.tick(false, 1.51, env);
        env.flush_outside();
        CHECK(executed.empty());
    }

    // 8. Contract countdown ", MM:SS" ticking by 1 second on the SAME row does not spuriously cancel click.
    {
        FakeClickEnv env;
        coop_ui::LockedClickController ctl;
        env.ctl = &ctl;

        FakeWidget sbtn0{{0, 0, 165, 27}, "Jump there"};
        std::function<void()> act;
        std::string executed;
        env.add_button(&sbtn0, [&] {
            if (act)
                env.outside_queue.push_back(std::function<void()>(act));
        });

        auto refresh_armada = [&](const std::string& text, std::function<void()> fn) {
            std::vector<coop_ui::RowIdentityInput> rows = {{text, "Jump there", {}, true}};
            auto ids = coop_ui::compute_row_identities("space", 0, 0, rows);
            act = std::move(fn);
            ctl.set_binding(&sbtn0, ids[0]);
        };

        refresh_armada("Armada at Sol: wave 1/3, 5 ships, 01:59", [&] { executed += "Sol"; });
        env.click_x = 10; env.click_y = 10;
        ctl.tick(true, 1.00, env);
        refresh_armada("Armada at Sol: wave 1/3, 5 ships, 01:58", [&] { executed += "Sol"; });
        ctl.tick(false, 1.51, env);
        env.flush_outside();
        CHECK(executed == "Sol");

        // Changing the planet (different armada) DOES invalidate even with same countdown format and button caption.
        executed.clear();
        refresh_armada("Armada at Sol: wave 1/3, 5 ships, 01:58", [&] { executed += "Sol"; });
        ctl.tick(true, 2.00, env);
        refresh_armada("Armada at Vega: wave 1/3, 5 ships, 01:58", [&] { executed += "Vega"; });
        ctl.tick(false, 2.51, env);
        env.flush_outside();
        CHECK(executed.empty());
    }
}

static void test_bug2240_ignoremouse_modal_occlusion()
{
    printf("BUG-2240: IgnoreMouse full-screen caption modal does not occlude F9 locked clicks\n");

    // 1. Regression: full-screen CRG_ClaimNest caption wrapper (fl=0x53, IgnoreMouse set) must not occlude.
    {
        FakeClickEnv env;
        coop_ui::LockedClickController ctl;
        env.ctl = &ctl;
        FakeWidget ready{{500, 400, 620, 430}, "I'm ready"};
        int clicks = 0;
        env.add_button(&ready, [&] { clicks++; }, /*is_vote=*/true);

        env.click_x = 560; env.click_y = 415;
        env.m_modal_occludes = coop_ui::modal_window_occludes_point(
            env.click_x, env.click_y, 0x53u, 0.f, 0.f, 1440.f, 1080.f);
        CHECK(!env.m_modal_occludes);
        ctl.tick(true, 1.00, env);
        CHECK(ctl.has_pending());
        ctl.tick(false, 1.51, env);
        env.flush_outside();
        CHECK(clicks == 1);
        CHECK(ctl.locked_clicks == 1);
    }

    // 2. Control: real visible non-IgnoreMouse modal ("game saved" fl=0x43) covering click point DOES occlude.
    {
        FakeClickEnv env;
        coop_ui::LockedClickController ctl;
        env.ctl = &ctl;
        FakeWidget ready{{500, 520, 620, 550}, "I'm ready"};
        int clicks = 0;
        env.add_button(&ready, [&] { clicks++; }, /*is_vote=*/true);

        env.click_x = 560; env.click_y = 540;
        env.m_modal_occludes = coop_ui::modal_window_occludes_point(
            env.click_x, env.click_y, 0x43u, 530.f, 532.f, 909.f, 548.f);
        CHECK(env.m_modal_occludes);
        ctl.tick(true, 1.00, env);
        CHECK(!ctl.has_pending());
        ctl.tick(false, 1.51, env);
        env.flush_outside();
        CHECK(clicks == 0);
        CHECK(ctl.locked_clicks == 0);
    }
}

static void test_cosmic_glass_layout_and_gallery()
{
    printf("Cosmic Glass: responsive shell geometry, fade anim, gallery filter/paging, presets\n");

    // 1. Responsive shell across all standard resolutions (800x600 through 4K): strictly inside viewport, zero overlap
    const std::pair<int, int> kRes[] = {
        {800, 600}, {1024, 768}, {1280, 720}, {1440, 1080}, {1920, 1080}, {2560, 1440}, {3840, 2160},
    };
    for (const auto& res : kRes) {
        int sw = res.first, sh = res.second;
        auto m = ui_layout::compute_shell(sw, sh);
        CHECK(m.shell.x1 >= 0.f && m.shell.y1 >= 0.f);
        CHECK(m.shell.x2 <= (float)sw && m.shell.y2 <= (float)sh);
        CHECK(m.shell.w() >= 760.f && m.shell.w() <= 1320.f);
        CHECK(m.shell.h() >= 576.f && m.shell.h() <= 860.f);
        CHECK(m.header.y2 < m.body.y1 && m.body.y2 < m.footer.y1);
        CHECK(m.header.x1 >= m.shell.x1 && m.header.x2 <= m.shell.x2);
        CHECK(m.footer.x1 >= m.shell.x1 && m.footer.x2 <= m.shell.x2);
        if (m.two_col) {
            CHECK(m.lobby_left.x2 < m.lobby_right.x1);
            CHECK(m.lobby_left.w() > 400.f && m.lobby_right.w() > 300.f);
        }
        CHECK(m.gal_per_page == m.gal_cols * m.gal_rows);
        CHECK(m.gal_per_page >= 4 && m.gal_per_page <= 12);
    }
    CHECK(!ui_layout::compute_shell(800, 600).two_col);
    CHECK(ui_layout::compute_shell(800, 600).compact);
    // 1280x720 unlocks 2-column Lobby + visible Lobby header tab + Host Rule Presets!
    CHECK(ui_layout::compute_shell(1280, 720).two_col);
    CHECK(!ui_layout::compute_shell(1280, 720).compact);
    CHECK(ui_layout::compute_shell(1440, 1080).two_col);
    CHECK(!ui_layout::compute_shell(1440, 1080).compact);
    CHECK(ui_layout::compute_shell(1440, 1080).gal_per_page == 12);

    // 1b. Settings filter tabs: ZERO mid-word wraps across 800x600..1440x1080 and all 5 languages!
    {
        static constexpr const char* kSetTabs[ui_layout::kSetTabCount] = {
            "All", "Gameplay", "Stages", "Display & UI", "Network & Library"};
        const i18n::Lang kLangs[5] = {
            i18n::Lang::En, i18n::Lang::Ru, i18n::Lang::Hu, i18n::Lang::Es, i18n::Lang::Zh};
        for (const auto& res : kRes) {
            const auto sh = ui_layout::compute_shell(res.first, res.second);
            const float sx1 = sh.body.x1 + 18.f, sx2 = sh.body.x2 - 18.f;
            for (i18n::Lang l : kLangs) {
                float cap_w[ui_layout::kSetTabCount];
                for (int i = 0; i < ui_layout::kSetTabCount; ++i)
                    cap_w[i] = tooltip_wrap::measure(i18n::tr_lang(l, kSetTabs[i]));
                const auto lo = ui_layout::compute_settings_tabs_layout(
                    sx1, sx2, sh.body.y1 + 10.f, 28.f, cap_w, 180.f, l == i18n::Lang::En ? 48.f : 52.f, 46.f, 6.f);
                for (int i = 0; i < ui_layout::kSetTabCount; ++i) {
                    const auto& r = lo.tab_rects[i];
                    CHECK(r.w() + 0.01f >= cap_w[i] + 46.f); // BUTTON_PAD=46 strictly respected (no Gamepla/y wrap!)
                    if (i > 0)
                        CHECK(lo.tab_rects[i - 1].x2 <= r.x1 + 0.01f); // zero overlap between adjacent tabs
                }
                if (!lo.two_rows)
                    CHECK(lo.title_rect.x2 <= lo.tab_rects[0].x1 + 0.01f);
                if (res.first == 1280 && res.second == 720 && l == i18n::Lang::En)
                    CHECK(!lo.two_rows); // 1280x720 EN fits cleanly on 1 row
            }
        }
    }

    // 1c. 800x600 compact Lobby creation row & chat_down vs cup_next: ZERO overlap in EN and RU!
    {
        const auto sh800 = ui_layout::compute_shell(800, 600);
        const float px1 = sh800.body.x1 + 12.f, px2 = sh800.body.x2 - 12.f;
        const float sby = sh800.body.y1 + 300.f;
        for (i18n::Lang l : {i18n::Lang::En, i18n::Lang::Ru, i18n::Lang::Hu, i18n::Lang::Es, i18n::Lang::Zh}) {
            const float bw_cap = tooltip_wrap::measure(i18n::tr_lang(l, "Browse Models"));
            const auto crl = ui_layout::compute_compact_creation_row(px1, px2, sby, 28.f, bw_cap, true, true);
            CHECK(crl.browse_rect.w() + 0.01f >= bw_cap + 46.f); // RU 'Выбрать модель' fits single line!
            CHECK(crl.label_rect.x2 + 7.5f <= crl.prev_rect.x1); // zero creature / '<' overlap!
            CHECK(crl.prev_rect.x2 < crl.next_rect.x1 && crl.next_rect.x2 < crl.browse_rect.x1);
            CHECK(crl.browse_rect.x2 <= px2 + 0.01f);
        }
        // chat_down vs cup_next (cup_next sits at body.y1 + 274..298 when two_rows is true)
        const float down_y1 = ui_layout::compact_chat_down_y1(sh800.body.y1, true);
        const float down_y2 = down_y1 + 26.f;
        const float cup_y1 = sh800.body.y1 + 274.f;
        CHECK(down_y2 + 5.5f <= cup_y1); // >= 6 px separation!
    }

    // 1d. Adaptive gallery rows: 8 cards in 4x3 grid -> 2x4 larger portraits
    CHECK(ui_layout::adaptive_gallery_rows(8, 4, 3) == 2);
    CHECK(ui_layout::adaptive_gallery_rows(12, 4, 3) == 3);
    CHECK(ui_layout::adaptive_gallery_rows(20, 4, 3) == 3);
    CHECK(ui_layout::adaptive_gallery_rows(1, 4, 3) == 2);

    // 2. Gallery card grid: strictly inside grid box with non-overlapping cells
    {
        ui_layout::Box grid{100.f, 200.f, 1300.f, 760.f};
        std::vector<ui_layout::Box> rects;
        for (int i = 0; i < 12; i++) {
            auto r = ui_layout::gallery_card_rect(grid, 4, 3, i, 12.f);
            CHECK(r.x1 >= grid.x1 && r.x2 <= grid.x2 + 1.f);
            CHECK(r.y1 >= grid.y1 && r.y2 <= grid.y2 + 1.f);
            CHECK(r.w() > 150.f && r.h() > 120.f);
            for (const auto& prev : rects) {
                bool ov = r.x1 < prev.x2 && prev.x1 < r.x2 && r.y1 < prev.y2 && prev.y1 < r.y2;
                CHECK(!ov);
            }
            rects.push_back(r);
        }
    }

    // 3. Glass opacity shades increase monotonically from Light -> Medium -> Deep and fade cleanly
    {
        uint32_t s0 = ui_layout::scrim_shade(0, 1.f) >> 24;
        uint32_t s1 = ui_layout::scrim_shade(1, 1.f) >> 24;
        uint32_t s2 = ui_layout::scrim_shade(2, 1.f) >> 24;
        CHECK(s0 < s1 && s1 < s2);
        CHECK((ui_layout::scrim_shade(1, 0.f) >> 24) == 0u);
        uint32_t h0 = ui_layout::shell_shade(0, 1.f) >> 24;
        uint32_t h1 = ui_layout::shell_shade(1, 1.f) >> 24;
        uint32_t h2 = ui_layout::shell_shade(2, 1.f) >> 24;
        CHECK(h0 < h1 && h1 < h2);
    }

    // 4. Cubic ease-out FadeAnim: instant when disabled or snapped, monotonic [0..1] when enabled
    {
        ui_layout::FadeAnim f;
        f.start(10.0, false);
        CHECK(!f.active && f.progress(10.0) == 1.f);
        f.start(10.0, true);
        CHECK(f.active);
        float p0 = f.progress(10.0);
        float pmid = f.progress(10.08);
        float pend = f.progress(10.20);
        CHECK(p0 >= 0.f && p0 < 0.05f);
        CHECK(pmid > 0.7f && pmid < 0.99f);
        CHECK(pend == 1.f && !f.active);
        f.start(20.0, true);
        f.snap();
        CHECK(!f.active && f.progress(20.0) == 1.f);
    }

    // 5. Default gallery category auto-selection per Spore stage
    {
        int sub = -1;
        CHECK(ui_layout::default_gallery_cat(0x1654C00u, sub) == 0 && sub == 0);
        CHECK(ui_layout::default_gallery_cat(0x1654C01u, sub) == 1 && sub == 0);
        CHECK(ui_layout::default_gallery_cat(0x1654C02u, sub) == 4 && sub == 0);
        CHECK(ui_layout::default_gallery_cat(0x1654C04u, sub) == 3 && sub == 0);
        CHECK(ui_layout::default_gallery_cat(0x1654C05u, sub) == 2 && sub == 0);
        CHECK(ui_layout::default_gallery_cat(0x1654C06u, sub) == 4 && sub == 1);
    }

    // 6. Case-insensitive model filtering and safe page clamping
    {
        struct Dummy {
            std::string name;
        };
        std::vector<Dummy> items = {{"Kirgle"}, {"StarCruiser"}, {"Iron Tank"}, {"stardust"}};
        auto all = ui_layout::filter_model_indices(items, "");
        CHECK(all.size() == 4);
        auto star = ui_layout::filter_model_indices(items, "STAR");
        CHECK(star.size() == 2 && star[0] == 1 && star[1] == 3);
        CHECK(ui_layout::clamp_page_first(-5, 25, 12) == 0);
        CHECK(ui_layout::clamp_page_first(12, 25, 12) == 12);
        CHECK(ui_layout::clamp_page_first(36, 25, 12) == 24);
        CHECK(ui_layout::clamp_page_first(12, 0, 12) == 0);
    }

    // 7. All 13 Civ slot labels non-empty and all 4 Rule Presets strictly within settings::kDefs bounds
    {
        for (int s = 0; s < 13; s++)
            CHECK(ui_layout::civ_slot_label(s)[0] != '\0');
        for (int p = 0; p < ui_layout::kPresetCount; p++) {
            auto chg = ui_layout::preset_changes((ui_layout::RulePresetId)p);
            CHECK((int)chg.size() == settings::kCount);
            for (const auto& c : chg) {
                const auto& d = settings::kDefs[(int)c.id];
                CHECK(c.value >= d.min && c.value <= d.max);
            }
        }
        auto hc = ui_layout::preset_changes(ui_layout::kPresetHardcore);
        auto cas = ui_layout::preset_changes(ui_layout::kPresetCasual);
        CHECK(hc[settings::kFriendlyFire].value == 1 && hc[settings::kRevive].value == 0);
        CHECK(cas[settings::kFriendlyFire].value == 0 && cas[settings::kRevive].value == 1);
    }
}

static void test_bug2260_vote_notices_and_dismiss_kind()
{
    printf("BUG-2260: quiet landfall arrival wait, initiator vote split, and notify::dismiss_kind\n");

    // 1. Normal vote splits initiator ("waiting for other players...") vs peer ("press I'm ready (F9)") and opens F9.
    {
        i18n::set_lang(i18n::Lang::En);
        auto n = coop_core::make_vote_start_notices("Alice wants to evolve (Creature)", false, true);
        CHECK(n.open_ui);
        CHECK(n.initiator_msg == "Alice wants to evolve (Creature) (waiting for other players...)");
        CHECK(n.peer_msg == "Alice wants to evolve (Creature): press I'm ready (F9)");
        CHECK(n.initiator_msg.find("press I'm ready") == std::string::npos);

        // Russian localization
        i18n::set_lang(i18n::Lang::Ru);
        auto n_ru = coop_core::make_vote_start_notices(
            std::string("Alice") + i18n::tr(" wants to evolve (") + i18n::tr("Creature") + ")", false, true);
        CHECK(n_ru.open_ui);
        CHECK(n_ru.initiator_msg.find("Существо") != std::string::npos);
        CHECK(n_ru.initiator_msg.find("ждём остальных игроков") != std::string::npos);
        CHECK(n_ru.peer_msg.find("нажмите «Я готов»") != std::string::npos);
        CHECK(std::string(notify_text::kind_of(n_ru.initiator_msg)) == "vote");
        CHECK(std::string(notify_text::kind_of(n_ru.peer_msg)) == "vote");
        i18n::set_lang(i18n::Lang::En);
    }

    // 2. Post-Cell landfall arrival wait (vote.arrival_quiet ON vs OFF).
    {
        i18n::set_lang(i18n::Lang::En);
        auto quiet = coop_core::make_vote_start_notices("Alice wants to evolve (Creature)", true, true);
        CHECK(!quiet.open_ui);
        CHECK(quiet.initiator_msg == "Waiting for teammates to arrive in Creature...");
        CHECK(quiet.peer_msg == quiet.initiator_msg);
        CHECK(quiet.peer_msg.find("press I'm ready") == std::string::npos);
        CHECK(std::string(notify_text::kind_of(quiet.initiator_msg)) == "vote");

        // Off switch restores legacy forced popup + second-vote prompt
        auto legacy = coop_core::make_vote_start_notices("Alice wants to evolve (Creature)", true, false);
        CHECK(legacy.open_ui);
        CHECK(legacy.peer_msg.find("press I'm ready") != std::string::npos);

        // All 5 locales classify arrival wait and "Vote for this stage is already running" as "vote"
        const i18n::Lang langs[5] = {
            i18n::Lang::En, i18n::Lang::Ru, i18n::Lang::Hu, i18n::Lang::Es, i18n::Lang::Zh
        };
        for (i18n::Lang l : langs) {
            CHECK(std::string(notify_text::kind_of(i18n::tr_lang(l, "Waiting for teammates to arrive in Creature..."))) == "vote");
            CHECK(std::string(notify_text::kind_of(i18n::tr_lang(l, "Vote for this stage is already running"))) == "vote");
            CHECK(std::string(notify_text::kind_of(std::string("P1") + i18n::tr_lang(l, " (waiting for other players...)"))) == "vote");
        }
    }

    // 3. notify::QueueState::dismiss_kind drops queued/recent vote notices and stamps sequence cutoff
    //    without dismissing unrelated kinds or newer completion notices posted right after.
    {
        notify::QueueState qs;
        CHECK(qs.enqueue("Alice wants to evolve (Creature): press I'm ready (F9)", nullptr, 10.0));
        CHECK(qs.enqueue("Bob joined", "join", 10.1));
        CHECK(qs.enqueue("Vote for this stage is already running", "vote", 10.2));
        const uint64_t stale_vote_seq = qs.queue.front().seq;
        const uint64_t join_seq = qs.queue[1].seq;

        size_t dropped = qs.dismiss_kind("vote");
        CHECK(dropped == 2);
        CHECK(qs.queue.size() == 1);
        CHECK(qs.queue.front().text == "Bob joined");
        CHECK(qs.is_dismissed("vote", stale_vote_seq));
        CHECK(!qs.is_dismissed("join", join_seq));

        // Completion notice posted right after dismiss_kind("vote") has kind_of == "vote" (contains "ready"),
        // yet MUST NOT be dismissed because its seq is strictly greater than the cutoff.
        CHECK(qs.enqueue("Evolution starts (everybody is ready)", nullptr, 10.3));
        CHECK(qs.queue.size() == 2);
        const uint64_t done_seq = qs.queue.back().seq;
        CHECK(!qs.is_dismissed("vote", done_seq));
    }
}

static void test_bug2261_no_double_player_label()
{
    printf("BUG-2261: strict 1:1 mutual exclusion between off-screen player arrows and world nametags\n");

    const int sw = 1440, sh = 1080;

    // 1. Off-screen left and bottom edge players get ONLY an arrow (never both arrow + clamped nametag).
    {
        pfind::PlayerLabelDeduper d;
        d.begin_frame();
        // Player 1 off-screen left (sx = -35, sy = 500): arrow queued
        d.note_arrow(1);
        CHECK(d.has_arrow(1));
        CHECK(!d.allow_world_tag("player", 1, -35.f, 500.f, sw, sh, true));
        // Even if head projection (p.y + h) lands slightly on-screen while body p got an arrow: still suppressed!
        CHECK(!d.allow_world_tag("player", 1, 8.f, 500.f, sw, sh, true));

        // Player 2 off-screen bottom (sx = 640, sy = 1095): arrow queued, head projects at sy = 1070
        d.note_arrow(2);
        CHECK(!d.allow_world_tag("player", 2, 640.f, 1095.f, sw, sh, true));
        CHECK(!d.allow_world_tag("player", 2, 640.f, 1070.f, sw, sh, true));

        // Player 3 off-screen left with arrows disabled (no note_arrow): off-screen tag STILL rejected!
        CHECK(!d.allow_world_tag("player", 3, -12.f, 400.f, sw, sh, true));
        CHECK(!d.allow_world_tag("player", 3, 1440.f, 400.f, sw, sh, true));
        CHECK(!d.allow_world_tag("player", 3, 500.f, -1.f, sw, sh, true));
        CHECK(!d.allow_world_tag("player", 3, 500.f, 1080.f, sw, sh, true));

        // With fix disabled, legacy behavior allows the off-screen tag (twin verification)
        CHECK(d.allow_world_tag("player", 1, -35.f, 500.f, sw, sh, false));
    }

    // 2. On-screen player (including near-edge inside [0, sw) x [0, sh)) gets ONLY a nametag.
    {
        pfind::PlayerLabelDeduper d;
        d.begin_frame();
        CHECK(!d.has_arrow(4));
        CHECK(d.allow_world_tag("player", 4, 720.f, 540.f, sw, sh, true));
        CHECK(d.allow_world_tag("player", 4, 0.f, 0.f, sw, sh, true));
        CHECK(d.allow_world_tag("player", 4, 1439.f, 1079.f, sw, sh, true));
        // Non-"player" labels (e.g. Tribe "chief" / Civ "city") remain unaffected by player arrow dedup.
        d.note_arrow(4);
        CHECK(!d.allow_world_tag("player", 4, 720.f, 540.f, sw, sh, true));
        CHECK(d.allow_world_tag("chief", 4, 720.f, 540.f, sw, sh, true));
        CHECK(d.allow_world_tag("city", 4, 720.f, 540.f, sw, sh, true));

        // Next frame resets per-frame arrow state cleanly
        d.begin_frame();
        CHECK(!d.has_arrow(4));
        CHECK(d.allow_world_tag("player", 4, 720.f, 540.f, sw, sh, true));
    }
}

static void test_bug2262_modal_history_yield_and_editor_labels()
{
    printf("BUG-2262: auto-F9 modal yield, History edge close, stage-specific editor labels, and RU i18n contracts\n");

    // 1. Interactive native modal detection (W1B1-16): visible + !IgnoreMouse + non-empty rect only.
    CHECK(coop_ui::modal_window_is_interactive(0x43u, 530.f, 532.f, 909.f, 548.f));  // "game saved" box
    CHECK(!coop_ui::modal_window_is_interactive(0x53u, 0.f, 0.f, 1440.f, 1080.f));   // CRG_ClaimNest IgnoreMouse
    CHECK(!coop_ui::modal_window_is_interactive(0x42u, 530.f, 532.f, 909.f, 548.f)); // hidden (!kFlagVisible)
    CHECK(!coop_ui::modal_window_is_interactive(0x43u, 530.f, 532.f, 530.f, 548.f)); // zero-width rect

    // 2. Smart Option B modal yield: yields auto-opened F9 (vote_auto), keeps manual F9 usable for
    //    chat_modal / chat_pause / ui_modal_tribe, and respects ui.modal_yield switch.
    CHECK(coop_ui::should_yield_to_native_modal(true, true, true, true));
    CHECK(!coop_ui::should_yield_to_native_modal(true, false, true, true));  // manual F9 stays visible
    CHECK(!coop_ui::should_yield_to_native_modal(true, true, false, true));  // no interactive modal (or CRG_ClaimNest)
    CHECK(!coop_ui::should_yield_to_native_modal(false, true, true, true));  // dialog closed
    CHECK(!coop_ui::should_yield_to_native_modal(true, true, true, false));  // fix off (twin)

    // 3. History yield (W1B1-14): closes F9 on false -> true edge only; explicit F9 while History stays up works.
    {
        coop_ui::HistoryYieldState hs;
        CHECK(!hs.should_close_dialog(false, true, true));  // History closed
        CHECK(hs.should_close_dialog(true, true, true));    // false -> true while F9 open: close F9!
        CHECK(!hs.should_close_dialog(true, true, true));   // user manually toggled F9 back open while History stays up
        CHECK(!hs.should_close_dialog(false, true, true));  // History closes
        CHECK(hs.should_close_dialog(true, true, true));    // next History open closes F9 again
        CHECK(!hs.should_close_dialog(true, false, true));  // already closed -> no-op
        hs.reset();
        CHECK(!hs.should_close_dialog(true, true, false));  // fix off -> does not close
    }

    // 4. Stage-specific Editor labels (W1B1-13)
    CHECK(std::string(coop_ui::hud_mode_label_key(0x00DBDBA1u, 0x1654C00u)) == "Cell Editor");
    CHECK(std::string(coop_ui::hud_mode_label_key(0x1654C06u, 0x1654C01u)) == "Creature Editor");
    CHECK(std::string(coop_ui::hud_mode_label_key(0x00DBDBA1u, 0x1654C02u)) == "Tribe Editor");
    CHECK(std::string(coop_ui::hud_mode_label_key(0x00DBDBA1u, 0x1654C04u)) == "Civ Editor");
    CHECK(std::string(coop_ui::hud_mode_label_key(0x00DBDBA1u, 0x1654C05u)) == "Space Editor");
    CHECK(std::string(coop_ui::hud_mode_label_key(0x00DBDBA1u, 0x1654C10u)) == "Adventure Editor");
    CHECK(std::string(coop_ui::hud_mode_label_key(0x00DBDBA1u, 0u)) == "Editor");
    CHECK(std::string(coop_ui::hud_mode_label_key(0x00DBDBA1u, 0x2CCD1D2u)) == "Editor");

    // 5. RU fixes & Subagent 2/3 i18n contracts across all 5 languages
    CHECK(std::string(i18n::tr_lang(i18n::Lang::Ru, "%s is down! Stand next to them within %d s to revive them.")) ==
          "%s в нокауте! Успейте постоять рядом за %d с, чтобы оживить.");
    CHECK(std::string(i18n::tr_lang(i18n::Lang::Ru, " (autosave on)")) == " (автосохр. вкл.)");
    CHECK(std::string(i18n::tr_lang(i18n::Lang::Ru, "Revive CD: ")) == "Перезарядка оживления: ");
    CHECK(std::string(i18n::tr_lang(i18n::Lang::Ru, "Revive CD: %d s")) == "Перезарядка оживления: %d с");
    CHECK(std::string(i18n::tr_lang(
              i18n::Lang::Ru,
              "Pack: %s  |  rescue %s  |  joint hits %u, rescues %u  |  hits host %u, partners %u")) ==
          "Стая: %s  |  защита %s  |  совм. удары %u, спасения %u  |  удары хост %u, союзн. %u");
    CHECK(std::string(i18n::tr_lang(i18n::Lang::Ru, "Stage Modes")) == "Режимы этапов");
    CHECK(std::string(i18n::tr_lang(i18n::Lang::Ru, "no partner")) == "нет напарника");

    const char* const kNewKeys[] = {
        "no partner",
        "+%d food (+%d DNA) from %s's meals",
        "+%d food (+%d DNA) from your partners' meals",
        "+%d food from %s's meals",
        "+%d food from your partners' meals",
        "Stage Modes",
        "Cell Editor",
        "Creature Editor",
        "Tribe Editor",
        "Civ Editor",
        "Space Editor",
        "Adventure Editor",
        "Transition Editor",
        " (waiting for other players...)",
        "Waiting for teammates to arrive in Creature...",
        "Vote for this stage is already running",
        "Queued DNA credited: +",
        " (added to your DNA)",
        " (shared pool)",
        "Revive CD: %d s",
    };
    const i18n::Lang langs[5] = {
        i18n::Lang::En, i18n::Lang::Ru, i18n::Lang::Hu, i18n::Lang::Es, i18n::Lang::Zh
    };
    for (const char* key : kNewKeys) {
        CHECK(i18n::string_map().count(key) == 1);
        for (i18n::Lang l : langs) {
            const char* tr = i18n::tr_lang(l, key);
            CHECK(tr && *tr);
            if (l != i18n::Lang::En)
                CHECK(std::string(tr) != key);
        }
    }
}

static void test_unified_hud_dock_and_coalescing()
{
    printf("unified Cosmic Glass HUD dock geometry, shade presets, and toast coalescing\n");
    // 1. Solo HUD card is compact (<= 60 px tall), stays <= y 120, and leaves room for docked toasts.
    {
        hud_dock::HudSnapshot s;
        s.visible = true;
        s.is_host = true;
        s.title = "CO-OP - Host 1/4";
        s.hint = "F9";
        s.players.push_back({0, "BoBoSpore", "Creature", 0xFFFF5FC8u, true, false});
        auto r1440 = hud_dock::compute_rect(s, 1440.f);
        CHECK(r1440.w == hud_dock::kDockW);
        CHECK(r1440.y == hud_dock::kTopY && r1440.y <= 120.f);
        CHECK(r1440.h > 40.f && r1440.h <= 60.f);
        CHECK(r1440.right() <= 1440.f - hud_dock::kRightMargin + 0.5f);

        // At 1280x720 (coop_window_layout), HUD bottom > 720 * 0.15 (108) so --old overlaps, while docked toast clears it.
        auto r720 = hud_dock::compute_rect(s, 1280.f);
        CHECK(r720.bottom() > 108.f);
        CHECK(r720.bottom() + hud_dock::kDockGap > r720.bottom());
    }

    // 2. 2-player Creature HUD with Pack footer: height > 60 (coop_status_edge), y0 <= 120, docked toast > 120 (coop_find_layout).
    {
        hud_dock::HudSnapshot s;
        s.visible = true;
        s.is_host = true;
        s.title = "CO-OP - Host 2/4";
        s.hint = "F9";
        s.players.push_back({0, "Alice", "Creature", 0xFFFF5FC8u, true, false});
        s.players.push_back({1, "Bob", "Creature", 0xFF5CE05Cu, false, false});
        s.footer.push_back({"Pack: Bob close (regen) | rescue ready", 0xFF8CE8B8u});
        auto r = hud_dock::compute_rect(s, 1440.f);
        CHECK(r.h > 60.f && r.h < 130.f);
        CHECK(r.y <= 120.f);
        CHECK(r.bottom() + hud_dock::kDockGap > 120.f);
        CHECK(r.bottom() + hud_dock::kDockGap < 300.f);
        CHECK(r.w > 300.f && r.right() <= 1440.f);

        // Civ vehicle rail right inset shifts the entire unified dock cleanly left.
        s.right_inset = 88.f;
        auto rciv = hud_dock::compute_rect(s, 1440.f);
        CHECK(rciv.right() <= 1440.f - 88.f - hud_dock::kRightMargin + 0.5f);
        CHECK(rciv.w == hud_dock::kDockW);
    }

    // 3. Cosmic Glass HUD & toast opacity presets scale monotonically (Light < Medium < Deep).
    {
        uint32_t hl = ui_layout::hud_shade(0, 1.f) >> 24;
        uint32_t hm = ui_layout::hud_shade(1, 1.f) >> 24;
        uint32_t hd = ui_layout::hud_shade(2, 1.f) >> 24;
        CHECK(hl < hm && hm < hd);
        CHECK((ui_layout::hud_shade(1, 0.f) >> 24) == 0);
        uint32_t tl = ui_layout::toast_shade(0, 1.f) >> 24;
        uint32_t tm = ui_layout::toast_shade(1, 1.f) >> 24;
        uint32_t td = ui_layout::toast_shade(2, 1.f) >> 24;
        CHECK(tl < tm && tm < td);
        CHECK((ui_layout::toast_shade(1, 0.f) >> 24) == 0);
    }

    // 4. Routine notice coalescing groups (EN/RU) & critical non-coalescing guarantees.
    {
        CHECK(notify_text::replace_group("Autosave completed", "info") == "autosave");
        CHECK(notify_text::replace_group("Автосохранение выполнено", "info") == "autosave");
        CHECK(notify_text::replace_group("+12 DNA from Bob's hunt", "good") == "dna");
        CHECK(notify_text::replace_group("+10 еды (+5 ДНК) от трапезы Bob", "good") == "dna");
        CHECK(notify_text::replace_group("Alice earned 250 money (shared)", "info") == "resource");
        CHECK(notify_text::replace_group("Alice (host) is back", "info") == "host_busy");
        CHECK(notify_text::replace_group("Alice (хост) вернулся", "info") == "host_busy");
        CHECK(notify_text::replace_group("Alice's game stands: yours waits until Alice goes on", "info") == "host_busy");
        CHECK(notify_text::replace_group("pincer attack: +50% damage", "info") == "combat_tip");
        CHECK(notify_text::replace_group("Bob unlocked part: Claw", "info") == "parts");
        CHECK(notify_text::replace_group("Your partner found 2 new cell parts", "info") == "parts");
        CHECK(notify_text::replace_group("Bob found 3 new parts (in the editor)", "info") == "parts");
        CHECK(notify_text::replace_group("Your evolution bar is full.", "info") == "own_progress");
        // Joins, revives, chat, danger, vote, social_prompt NEVER coalesce.
        CHECK(notify_text::replace_group("Bob joined the pack", "join").empty());
        CHECK(notify_text::replace_group("Alice revived Bob", "good").empty());
        CHECK(notify_text::replace_group("<Bob> +12 DNA", "chat").empty());
        CHECK(notify_text::replace_group("Autosave completed", "danger").empty());
        CHECK(notify_text::replace_group("Autosave completed", "vote").empty());
        CHECK(notify_text::replace_group("Move closer to socialize", "social_prompt").empty());
        CHECK(notify_text::life_of("info", "autosave") < notify_text::life_of("info"));
        CHECK(notify_text::life_of("danger") == 10.0);
        CHECK(notify_text::life_of("vote") == 10.0);
        // 720p caps normal stacked toasts at 3 while preserving 4th slot for urgent alerts and 1080p+.
        CHECK(notify::max_visible_for_height(720.f, false) == 3u);
        CHECK(notify::max_visible_for_height(720.f, true) == 4u);
        CHECK(notify::max_visible_for_height(1080.f, false) == 4u);
    }

    // 5. Dynamic row width allocation preserves ", other world" and long localized editor/connecting tags untruncated.
    {
        for (const char* stage : {"Creature, other world", "Civilization, other world", "Существо, другой мир",
                                  "Цивилизация, другой мир", "Редактор приключений", "Civilización, otro mundo"}) {
            float name_room = 0.f, stage_room = 0.f;
            const float n_px = tooltip_wrap::measure("Bob");
            const float s_px = tooltip_wrap::measure(stage);
            hud_dock::row_budgets(hud_dock::kDockW, n_px, s_px, name_room, stage_room);
            CHECK(name_room >= n_px);
            CHECK(stage_room >= s_px);
        }
        // Compact HUD headers fit comfortably inside title budget in all 5 languages (zero truncation).
        const i18n::Lang langs[5] = {
            i18n::Lang::En, i18n::Lang::Ru, i18n::Lang::Hu, i18n::Lang::Es, i18n::Lang::Zh
        };
        for (const char* key : {"CO-OP - Host", "CO-OP - Guest", "CO-OP - connecting...", "Pack: %s | rescue %s"}) {
            CHECK(i18n::string_map().count(key) == 1);
            for (i18n::Lang l : langs) {
                const char* tr = i18n::tr_lang(l, key);
                CHECK(tr && *tr);
                if (l != i18n::Lang::En)
                    CHECK(std::string(tr) != key);
                if (std::string(key).rfind("CO-OP - ", 0) == 0)
                    CHECK(tooltip_wrap::measure(std::string(tr) + " 4/4") <= 270.f);
            }
        }
    }
}

static void test_mods_tab_i18n_and_locked_click_integration()
{
    printf("Mods tab: 5-language i18n completeness, real-locale fit, and ModsViewState + LockedClickController\n");

    using namespace coop_ui::mods_layout;
    constexpr i18n::Lang kLangs[5] = {
        i18n::Lang::En, i18n::Lang::Ru, i18n::Lang::Hu, i18n::Lang::Es, i18n::Lang::Zh};

    // 1. Every Mods tab i18n key exists in kStrings[], is valid UTF-8 across all 5 locales, and has zero U+2014.
    static constexpr const char* kModsKeys[] = {
        "Mods",
        "Mods (%d)",
        "Mods (%d!)",
        "CO-OP: MODS",
        "Co-op SDK",
        "Packages",
        "External",
        "Issues",
        "Issues (%d)",
        "Search:",
        "Search mods...",
        "Active",
        "Synced",
        "Pending",
        "OK",
        "Missing",
        "Extra",
        "Hash mismatch",
        "Disabled",
        "Client-Only",
        "Restart req.",
        "Mismatch",
        "Conflict",
        "Error",
        "Info",
        "Options",
        "Details",
        "< List",
        "Host",
        "Local",
        "Range:",
        "Choices:",
        "Controlled by the host",
        "by",
        "Peers: ",
        "Hash: ",
        "Policy: Warn",
        "Policy: Strict",
        "Policy: Allow",
        "Rescan",
        "Folder",
        "RAM",
        "GB",
        "4GB OK",
        "NO 4GB PATCH!",
        "LOW RAM",
        "CRITICAL RAM!",
        "32-bit Virtual Memory",
        "Used: %d / %d MB | Free: %d MB",
        "Largest block: %d MB",
        "Install the 4GB (LAA) patch to prevent crashes with mods.",
        "No mods installed yet",
        "Place SDK mods in mods/coop_mods/ or add .package files",
        "No mods match the current filter or search",
        "Mod Inspector",
        "Select a mod to view details",
        "Select a mod to inspect sync & options",
        "Co-op SDK: native DLLs (options & RPC)",
        "Packages: .package files hashed for peers",
        "External: detected loaders (read-only)",
        "Peer Sync Status",
        "Mod Options",
        "No configurable options",
        "Join or host a session to compare mods",
        "Waiting for peer manifest...",
        "Package",
        "Optional",
        "Required",
        "Conflict: ",
        "Claims: ",
        "Requires: ",
        "Mod list copied to clipboard",
        "Mod list rescanned",
        "Opened mods folder",
        "Could not toggle mod",
        "Could not change policy",
        "Could not update mod option",
        "Inspect and manage installed mods, .package packs, and peer compatibility",
        "Host mismatch policy: Warn (notify), Strict (require matching synced mods), or Allow",
        "Rescan mods/coop_mods/ and Spore Data folders for installed mods",
        "Copy the installed mod list to your clipboard to share with friends",
        "Open the SporeCoop mods folder (mods/coop_mods/)",
        "Open inspector & options for the selected mod",
        "Return to the mod list",
        "Previous options page",
        "Next options page",
        "Previous mods page",
        "Next mods page",
        "Show all installed mods",
        "Show Co-op SDK mods",
        "Show DBPF .package mods",
        "Show external mod loaders",
        "Show mod mismatches and issues",
        "32-bit VA",
        "LOW VA",
        "CRITICAL VA!",
        "External mod",
        "Host mod (not installed locally)",
        "Required by host (missing locally)",
        "Installed on host (missing locally)",
        "%s is missing %s.",
        "%s has a mismatched version of %s.",
        "Warn mode allows joining.",
        "Strict mode requires matching mods.",
        "Allow mode permits joining.",
        "No third-party mods installed",
        "SporeCoop works cleanly with vanilla Spore.",
        "Could not copy mod list to clipboard",
        "%d models found (%d available, %d locked)",
        "Higher tier",
        "< Prev (%d/%d)",
        "Next (%d/%d) >",
        "Mods folder: SporebinEP1\\mods\\coop_mods",
    };

    for (const char* key : kModsKeys) {
        CHECK(i18n::string_map().count(key) == 1);
        for (i18n::Lang l : kLangs) {
            const char* tr = i18n::tr_lang(l, key);
            CHECK(tr != nullptr && *tr != '\0');
            if (!tr)
                continue;
            std::string s(tr);
            CHECK(utf8::valid(s));
            CHECK(s.find("\xE2\x80\x94") == std::string::npos); // zero U+2014 em dashes
        }
    }
    // Verify RU policy & 4GB spacing fixes (Visual P1-6 + P2-4)
    CHECK(std::string(i18n::tr_lang(i18n::Lang::Ru, "Policy: Warn")) == "Проверка: Предупр.");
    CHECK(std::string(i18n::tr_lang(i18n::Lang::Ru, "Policy: Strict")) == "Проверка: Строгая");
    CHECK(std::string(i18n::tr_lang(i18n::Lang::Ru, "Policy: Allow")) == "Проверка: Свободн.");
    CHECK(std::string(i18n::tr_lang(i18n::Lang::Ru, "4GB OK")) == "4 ГБ ОК");
    CHECK(std::string(i18n::tr_lang(i18n::Lang::Ru, "NO 4GB PATCH!")) == "НЕТ ПАТЧА 4 ГБ!");

    // Verify printf specifier parity and actual non-English localization.
    for (i18n::Lang l : kLangs) {
        CHECK(std::string(i18n::tr_lang(l, "Mods (%d)")).find("%d") != std::string::npos);
        CHECK(std::string(i18n::tr_lang(l, "Mods (%d!)")).find("%d") != std::string::npos);
        CHECK(std::string(i18n::tr_lang(l, "Issues (%d)")).find("%d") != std::string::npos);
        if (l != i18n::Lang::En) {
            CHECK(std::string(i18n::tr_lang(l, "Packages")) != "Packages");
            CHECK(std::string(i18n::tr_lang(l, "Issues")) != "Issues");
            CHECK(std::string(i18n::tr_lang(l, "Policy: Warn")) != "Policy: Warn");
            CHECK(std::string(i18n::tr_lang(l, "Rescan")) != "Rescan");
            CHECK(std::string(i18n::tr_lang(l, "Folder")) != "Folder");
            CHECK(std::string(i18n::tr_lang(l, "Peer Sync Status")) != "Peer Sync Status");
            CHECK(std::string(i18n::tr_lang(l, "Missing")) != "Missing");
        }
    }

    // 2. Real localized strings from i18n.cpp satisfy compute_mods_layout + verify_header_tabs_fit across
    //    800x600, 1024x768, 1280x720, and 1440x1080 in ALL 5 languages with BUTTON_PAD=46 and zero overlap!
    const std::pair<int, int> kRes[] = {{800, 600}, {1024, 768}, {1280, 720}, {1440, 1080}};
    auto pick_widest = [](std::initializer_list<std::string> items) {
        std::string best;
        float best_w = -1.f;
        for (const auto& s : items) {
            float w = caption_width(s);
            if (w > best_w) {
                best_w = w;
                best = s;
            }
        }
        return best;
    };
    for (const auto& res : kRes) {
        const auto sh = ui_layout::compute_shell(res.first, res.second);
        for (i18n::Lang l : kLangs) {
            const int hdr_pad = (l == i18n::Lang::En) ? 52 : 56;
            const int body_pad = (l == i18n::Lang::En) ? 50 : 52;
            char mods_b[64], mods_alert_b[64], set_b[64], issues_b[64];
            std::snprintf(mods_b, sizeof mods_b, i18n::tr_lang(l, "Mods (%d)"), 9);
            std::snprintf(mods_alert_b, sizeof mods_alert_b, i18n::tr_lang(l, "Mods (%d!)"), 1);
            std::snprintf(set_b, sizeof set_b, i18n::tr_lang(l, "Settings (%d)"), 12);
            std::snprintf(issues_b, sizeof issues_b, i18n::tr_lang(l, "Issues (%d)"), 1);

            std::array<std::string, kHeaderTabCount> hcaps = {
                i18n::tr_lang(l, "Lobby"),
                i18n::tr_lang(l, "Creations"),
                mods_b,
                set_b,
                i18n::tr_lang(l, "Rivals"),
                i18n::tr_lang(l, "Space"),
            };
            auto hfit = verify_header_tabs_fit(sh, hcaps, hdr_pad, {true, true, true, true, true, true}, true);
            CHECK(hfit.ok);
            hcaps[2] = mods_alert_b;
            auto hfit_alert = verify_header_tabs_fit(sh, hcaps, hdr_pad, {true, true, true, true, true, true}, true);
            CHECK(hfit_alert.ok);
            // Pre-session Connect screen 1-tab Mods entry fits with subtitle visible even at 800x600.
            auto cfit = verify_header_tabs_fit(sh, hcaps, hdr_pad, {false, false, true, false, false, false}, true);
            CHECK(cfit.ok && cfit.subtitle_visible);

            std::array<std::string, kFilterCount> filters = {
                i18n::tr_lang(l, "All"),
                i18n::tr_lang(l, "Co-op SDK"),
                i18n::tr_lang(l, "Packages"),
                i18n::tr_lang(l, "External"),
                issues_b,
            };
            ModsButtonCaptions caps;
            caps.back = pick_widest({i18n::tr_lang(l, "< Back"), i18n::tr_lang(l, "< Lobby")});
            caps.search_lbl = i18n::tr_lang(l, "Search:");
            caps.row_action = pick_widest({i18n::tr_lang(l, "On"), i18n::tr_lang(l, "Off"),
                                           i18n::tr_lang(l, "Info"), i18n::tr_lang(l, "Disabled")});
            caps.policy = pick_widest({i18n::tr_lang(l, "Policy: Warn"), i18n::tr_lang(l, "Policy: Strict"),
                                       i18n::tr_lang(l, "Policy: Allow")});
            caps.rescan = i18n::tr_lang(l, "Rescan");
            caps.copy = i18n::tr_lang(l, "Copy");
            caps.folder = i18n::tr_lang(l, "Folder");
            caps.prev = "<";
            caps.next = ">";
            caps.opt_action = "< 0 / 50 >";
            caps.options = pick_widest({i18n::tr_lang(l, "Options"), i18n::tr_lang(l, "Details"),
                                        i18n::tr_lang(l, "< List")});

            const ModsLayout lo = compute_mods_layout(sh, filters, body_pad, caps);
            if (res.first == 1280 && res.second == 720)
                CHECK(lo.two_col);
            if (res.first == 800 && res.second == 600) {
                CHECK(!lo.two_col);
                CHECK(rect_inside(lo.compact_opts_btn, lo.detail_card));
                CHECK(button_fits_caption(lo.compact_opts_btn, caps.options, kButtonPad));
            }
            CHECK(rect_inside(lo.back_btn, sh.body) && button_fits_caption(lo.back_btn, caps.back, kButtonPad));
            for (int i = 0; i < kFilterCount; ++i)
                CHECK(rect_inside(lo.filter_pills[i], sh.body) &&
                      button_fits_caption(lo.filter_pills[i], filters[i], kButtonPad));
            CHECK(button_fits_caption(lo.policy_btn, i18n::tr_lang(l, "Policy: Warn"), kButtonPad));
            CHECK(button_fits_caption(lo.policy_btn, i18n::tr_lang(l, "Policy: Strict"), kButtonPad));
            CHECK(button_fits_caption(lo.policy_btn, i18n::tr_lang(l, "Policy: Allow"), kButtonPad));
            CHECK(button_fits_caption(lo.rescan_btn, caps.rescan, kButtonPad));
            CHECK(button_fits_caption(lo.copy_btn, caps.copy, kButtonPad));
            CHECK(button_fits_caption(lo.folder_btn, caps.folder, kButtonPad));
            CHECK(button_fits_caption(lo.rows[0].action_btn, caps.row_action, kButtonPad));
            CHECK(lo.rows[0].action_btn.h() <= 28.01f);
            // Visual P0-4: empty subtitle fits on a single line in all 5 locales without breaking ".package"
            const std::string empty_sub =
                i18n::tr_lang(l, "Place SDK mods in mods/coop_mods/ or add .package files");
            CHECK(tooltip_wrap::measure(empty_sub) <= lo.empty_sub.w() + 0.01f);
            std::string mem_warn = format_mem_health(
                make_mem_health(1638, 2048, 410, 180, false), i18n::tr_lang(l, "32-bit VA"), i18n::tr_lang(l, "GB"),
                i18n::tr_lang(l, "4GB OK"), i18n::tr_lang(l, "NO 4GB PATCH!"), i18n::tr_lang(l, "LOW VA"),
                i18n::tr_lang(l, "CRITICAL VA!"));
            CHECK(text_width(mem_warn) <= lo.mem_lbl.w() + 0.01f);
        }
    }

    // 3. ModsViewState + LockedClickController + LockedEditController integration (BUG-2234 / BUG-2236)
    std::vector<ModUiEntry> mods(4);
    mods[0].id = "example.alpha";
    mods[0].name = "Alpha SDK";
    mods[0].version = "1.0.0";
    mods[0].kind = kModKindSdk;
    mods[0].status = ModRowStatus::Active;
    mods[0].enabled = true;
    mods[1].id = "example.beta";
    mods[1].name = "Beta Conflict";
    mods[1].version = "1.1.0";
    mods[1].kind = kModKindSdk;
    mods[1].status = ModRowStatus::Mismatch;
    mods[1].enabled = true;
    mods[2].id = "pkg.gamma";
    mods[2].name = "Gamma Pack";
    mods[2].version = "2.0.0";
    mods[2].kind = kModKindPackage;
    mods[2].status = ModRowStatus::Active;
    mods[2].enabled = true;
    mods[3].id = "ext.delta";
    mods[3].name = "Delta Loader";
    mods[3].version = "0.5.0";
    mods[3].kind = kModKindExternal;
    mods[3].status = ModRowStatus::ExternalInfo;
    mods[3].enabled = true;
    mods[3].toggleable = false;

    auto run_mods_click_scenario = [&](int scenario) -> std::string {
        FakeClickEnv env;
        coop_ui::LockedClickController ctl;
        env.ctl = &ctl;

        ModsViewState view;
        FakeWidget row_btn0{{0.f, 0.f, 120.f, 30.f}, "On"};
        std::string bound_id;
        std::string toggled;

        env.add_button(&row_btn0, [&] {
            if (!bound_id.empty())
                toggled += bound_id;
        });

        auto refresh = [&] {
            auto sl = view.reconcile(mods, /*per_page=*/2, /*sort_rows=*/true);
            std::vector<std::string> toks, caps;
            std::vector<bool> clickables;
            for (int i = 0; i < sl.visible_count; ++i) {
                const auto& e = mods[(size_t)sl.filtered[(size_t)(sl.first_idx + i)]];
                toks.push_back(make_mod_row_id_token(e));
                caps.push_back(e.toggleable ? (e.enabled ? "On" : "Off") : "Info");
                clickables.push_back(true);
            }
            auto ids_in = build_row_identity_input<coop_ui::RowIdentityInput>(
                sl.first_idx, view.filter, view.search, toks, caps, clickables);
            auto ids = coop_ui::compute_row_identities("mods", sl.first_idx, (int)view.filter, ids_in);
            if (sl.visible_count > 0) {
                const auto& e0 = mods[(size_t)sl.filtered[(size_t)sl.first_idx]];
                bound_id = e0.id;
                row_btn0.visible = true;
                row_btn0.caption = caps[0];
                ctl.set_binding(&row_btn0, ids[0]);
            } else {
                bound_id.clear();
                row_btn0.visible = false;
                ctl.set_binding(&row_btn0, "");
            }
        };

        refresh(); // Sorted order: [0]=example.beta (Mismatch), [1]=example.alpha (SDK), [2]=pkg.gamma, [3]=ext.delta
        CHECK(bound_id == "example.beta");
        env.click_x = 40;
        env.click_y = 15;
        ctl.tick(true, 1.00, env);
        CHECK(ctl.has_pending());

        if (scenario == 0) {
            // Unchanged redraw during 0.5 s wait -> executes click on example.beta.
            refresh();
        } else if (scenario == 1) {
            // Category filter changed to Packages during wait -> row 0 becomes pkg.gamma -> click invalidated!
            view.set_filter(ModFilterCat::Packages);
            refresh();
        } else if (scenario == 2) {
            // Search query changed during wait -> row 0 becomes example.alpha -> click invalidated!
            view.set_search("alpha");
            refresh();
        } else if (scenario == 3) {
            // Mouse wheel scrolled to page 2 during wait -> row 0 becomes pkg.gamma -> click invalidated!
            view.wheel(-120, (int)mods.size(), 2);
            refresh();
        }

        ctl.tick(false, 1.51, env);
        env.flush_outside();
        return toggled;
    };

    CHECK(run_mods_click_scenario(0) == "example.beta");
    CHECK(run_mods_click_scenario(1).empty());
    CHECK(run_mods_click_scenario(2).empty());
    CHECK(run_mods_click_scenario(3).empty());

    // 4. LockedEditController typing into modssearch filters ModsViewState cleanly under input lock.
    {
        FakeEditEnv env;
        coop_ui::LockedEditController edit_ctl;
        env.ctl = &edit_ctl;
        FakeEditWidget mods_search{{10.f, 10.f, 210.f, 38.f}, "", 48};
        env.add_edit(&mods_search, 48);

        env.click_x = 50;
        env.click_y = 24;
        env.set_typed(u"gamma");
        edit_ctl.tick(true, env);
        env.flush_outside();
        CHECK(mods_search.value == "gamma");

        ModsViewState view;
        view.set_search(mods_search.value);
        auto sl = view.reconcile(mods, 9, true);
        CHECK(sl.filtered.size() == 1);
        CHECK(mods[(size_t)sl.filtered[0]].id == "pkg.gamma");
        CHECK(view.selected_id == "pkg.gamma");
    }

    // 5. Wave 6D invariants: REA-A-01 gallery header 5-locale fit, REA-B-04 whole-endpoint formatting,
    //    REA-B-05 live system chat re-localization, and REA-B-02 delayed independent '<'/'>' stepper clicks.
    {
        // REA-A-01: All 5 Creations Gallery category tabs >= caption_width + 46 px across 5 locales x 5 resolutions.
        static const char* const kGalCats[5] = {"Cells", "Creatures", "Spaceships", "Civ Models", "Outfits & Captains"};
        static const std::pair<int, int> kGalRes[] = {{800, 600}, {1024, 768}, {1280, 720}, {1440, 900}, {1920, 1080}};
        for (const auto& r : kGalRes) {
            const auto sh = ui_layout::compute_shell(r.first, r.second);
            const float gx1 = sh.body.x1 + 16.f;
            const float gx2 = sh.body.x2 - 16.f;
            const float gy1 = sh.body.y1 + 12.f;
            const float tab_h = sh.compact ? 28.f : 32.f;
            for (int li = 0; li < 5; ++li) {
                const i18n::Lang l = (i18n::Lang)li;
                float cw[5] = {};
                for (int i = 0; i < 5; ++i)
                    cw[i] = caption_width(i18n::tr_lang(l, kGalCats[i]));
                const float slw = std::max(54.f, std::round(text_width(i18n::tr_lang(l, "Search:")) + 12.f));
                const auto gl = ui_layout::compute_gallery_header_layout(
                    gx1, gx2, gy1, tab_h, cw, slw, sh.compact ? 148.f : 168.f, l == i18n::Lang::En ? 48.f : 52.f);
                if (r.first >= 1280) {
                    CHECK(!gl.tabs_two_rows);
                    CHECK(gl.search_on_row2);
                    // V3-A-01: Civ Models longest slot label + short model count fit cleanly without clipping "(1/13)"!
                    const std::string slot_lbl = std::string(i18n::tr_lang(l, "Slot: ")) +
                                                 i18n::tr_lang(l, "Religious Land") + " (1/13)";
                    const float max_lbl = std::max(150.f, std::min(360.f, (gl.status_max_x2 - gx1) - 160.f));
                    const float lbl_w = std::min(max_lbl, std::max(150.f, std::round(text_width(slot_lbl) + 8.f)));
                    CHECK(caption_width(slot_lbl) + 30.f <= lbl_w + 18.f);
                    const float st_room = gl.status_max_x2 - (gx1 + 98.f + lbl_w);
                    char mb[64];
                    snprintf(mb, sizeof mb, i18n::tr_lang(l, "%d models"), 7);
                    CHECK(caption_width(mb) + 30.f <= st_room);
                }
                for (int i = 0; i < 5; ++i) {
                    CHECK(gl.tab_rects[i].w() >= std::ceil(cw[i] + 46.f) - 0.01f);
                    CHECK(gl.tab_rects[i].x1 >= gx1 - 0.01f && gl.tab_rects[i].x2 <= gx2 + 0.01f);
                    for (int j = i + 1; j < 5; ++j)
                        CHECK(!rects_overlap({gl.tab_rects[i].x1, gl.tab_rects[i].y1, gl.tab_rects[i].x2, gl.tab_rects[i].y2},
                                             {gl.tab_rects[j].x1, gl.tab_rects[j].y1, gl.tab_rects[j].x2, gl.tab_rects[j].y2}));
                    CHECK(!rects_overlap({gl.tab_rects[i].x1, gl.tab_rects[i].y1, gl.tab_rects[i].x2, gl.tab_rects[i].y2},
                                         {gl.search_lbl_rect.x1, gl.search_lbl_rect.y1, gl.search_lbl_rect.x2, gl.search_lbl_rect.y2}));
                    CHECK(!rects_overlap({gl.tab_rects[i].x1, gl.tab_rects[i].y1, gl.tab_rects[i].x2, gl.tab_rects[i].y2},
                                         {gl.search_box_rect.x1, gl.search_box_rect.y1, gl.search_box_rect.x2, gl.search_box_rect.y2}));
                }
                CHECK(!rects_overlap({gl.search_lbl_rect.x1, gl.search_lbl_rect.y1, gl.search_lbl_rect.x2, gl.search_lbl_rect.y2},
                                     {gl.search_box_rect.x1, gl.search_box_rect.y1, gl.search_box_rect.x2, gl.search_box_rect.y2}));
                CHECK(gl.search_box_rect.x2 <= gx2 + 0.01f && gl.grid_top_y > gl.status_y);
            }
        }

        // REA-B-04: RU 2-col host address keeps BOTH full IP:port endpoints untruncated and overflows whole endpoints.
        {
            const std::string ru_long = i18n::tr_lang(i18n::Lang::Ru, "Friends connect to: ");
            const std::string ru_short = i18n::tr_lang(i18n::Lang::Ru, "Connect: ");
            const std::string two_eps = "25.0.247.220:47812,  192.168.1.113:47812";
            const std::string fitted = ui_layout::format_whole_endpoints_line(
                ru_long, ru_short, two_eps, 540.f, [](const std::string& s) { return text_width(s); });
            CHECK(fitted.find("25.0.247.220:47812") != std::string::npos);
            CHECK(fitted.find("192.168.1.113:47812") != std::string::npos);
            CHECK(fitted.find("...") == std::string::npos);
            CHECK(text_width(fitted) <= 540.f);

            const std::string many_eps = "25.0.247.220:47812, 192.168.1.113:47812, 10.0.0.42:47812, 172.16.0.9:47812";
            const std::string overflow = ui_layout::format_whole_endpoints_line(
                ru_long, ru_short, many_eps, 420.f, [](const std::string& s) { return text_width(s); });
            CHECK(overflow.find("25.0.247.220:47812") != std::string::npos);
            CHECK(overflow.find("(+") != std::string::npos);
            CHECK(overflow.find("...") == std::string::npos);
        }

        // REA-B-05: System chat events re-translate on live language change while Player messages remain verbatim.
        {
            ChatState cs;
            CHECK(cs.push("* hosting on UDP port 47812", 0, 0xFF, 1.0, MessageType::System,
                          SystemEvent::HostingPort, "47812"));
            CHECK(cs.push("* Bob joined", 0, 0xFF, 2.0, MessageType::System, SystemEvent::PlayerJoined, "Bob"));
            CHECK(cs.push("* Alice made a new outfit for its tribe", 0, 0xFF, 2.5, MessageType::System,
                          SystemEvent::OutfitOwnTribe, "Alice"));
            CHECK(cs.push("* Alice updated a design", 0, 0xFF, 2.7, MessageType::System,
                          SystemEvent::UpdatedDesign, "Alice"));
            CHECK(cs.push("Bob: hello there", 0xFF88CCFFu, 1, 3.0, MessageType::Player));
            ChatWrapCache cache;
            auto render_lang = [&](i18n::Lang l) {
                return cache.sync_localized(
                    cs.revision, true, (int)l, cs.messages, 0xFFFFFFFFu,
                    [l](const ChatMessage& m) -> std::string {
                        if (m.sys_event == SystemEvent::HostingPort)
                            return std::string("* ") + i18n::tr_lang(l, "hosting on UDP port ") + m.sys_arg;
                        if (m.sys_event == SystemEvent::PlayerJoined)
                            return "* " + m.sys_arg + i18n::tr_lang(l, " joined");
                        if (m.sys_event == SystemEvent::OutfitOwnTribe)
                            return "* " + m.sys_arg + i18n::tr_lang(l, " made a new outfit for its tribe");
                        if (m.sys_event == SystemEvent::UpdatedDesign)
                            return "* " + m.sys_arg + i18n::tr_lang(l, " updated a design");
                        return m.text;
                    },
                    [](const std::string& s) { return std::vector<std::string>{s}; });
            };
            const auto en_lines = render_lang(i18n::Lang::En);
            CHECK(en_lines.size() == 5 && en_lines[0].text == "* hosting on UDP port 47812" &&
                  en_lines[1].text == "* Bob joined" &&
                  en_lines[2].text == "* Alice made a new outfit for its tribe" &&
                  en_lines[3].text == "* Alice updated a design" &&
                  en_lines[4].text == "Bob: hello there");
            const auto ru_lines = render_lang(i18n::Lang::Ru);
            CHECK(ru_lines.size() == 5);
            CHECK(ru_lines[0].text != en_lines[0].text && ru_lines[0].text.find("47812") != std::string::npos);
            CHECK(ru_lines[1].text != en_lines[1].text && ru_lines[1].text.find("Bob") != std::string::npos);
            CHECK(ru_lines[2].text != en_lines[2].text && ru_lines[2].text.find("Alice") != std::string::npos);
            CHECK(ru_lines[3].text != en_lines[3].text && ru_lines[3].text.find("Alice") != std::string::npos);
            CHECK(ru_lines[4].text == "Bob: hello there"); // Player-authored text stays verbatim!
        }

        // V3-B-01 + REA-B-02: Post-resize HWND-to-UTFWin scaling + delayed 0.5 s LockedClickController dispatch
        // on separate '<' and '>' stepper widgets ALWAYS hits the exact intended button!
        {
            // Astra V3-B-01 exact repro: UTFWin root 1280x720, resized HWND client 1152x720.
            // Clicking '>' at UTFWin (1150, 469) arrives as HWND client (1035, 469), which unscaled would hit '<'!
            int sx = 1035, sy = 469;
            coop_ui::scale_client_to_utfwin(sx, sy, 1152, 720, 1280.f, 720.f);
            CHECK(sx == 1150 && sy == 469);

            // Second scaling check: 1440x900 UTFWin root vs 800x600 HWND client.
            int sx2 = 400, sy2 = 300;
            coop_ui::scale_client_to_utfwin(sx2, sy2, 800, 600, 1440.f, 900.f);
            CHECK(sx2 == 720 && sy2 == 450);

            FakeClickEnv env;
            coop_ui::LockedClickController ctl;
            env.ctl = &ctl;
            FakeWidget dec_btn{{1029.f, 456.f, 1055.f, 482.f}, "<"};
            FakeWidget inc_btn{{1136.f, 456.f, 1162.f, 482.f}, ">"};
            int bonus_dna = 0;
            env.add_button(&dec_btn, [&] { bonus_dna = step_int_option(bonus_dna, 0, 50, -1); });
            env.add_button(&inc_btn, [&] { bonus_dna = step_int_option(bonus_dna, 0, 50, +1); });
            ctl.set_binding(&dec_btn, "modoptdec:hello:bonus_dna:0");
            ctl.set_binding(&inc_btn, "modoptinc:hello:bonus_dna:0");

            // Post-resize click on '>' arrives as HWND (1035, 469) -> scaled to UTFWin (1150, 469) -> increments 0 -> 1!
            int rx = 1035, ry = 469;
            coop_ui::scale_client_to_utfwin(rx, ry, 1152, 720, 1280.f, 720.f);
            env.click_x = rx;
            env.click_y = ry;
            ctl.tick(true, 10.00, env);
            CHECK(ctl.has_pending());
            // Move click coordinates elsewhere before fallback fires (simulates cursor drift during 0.5 s wait).
            env.click_x = 1035;
            env.click_y = 469;
            ctl.tick(false, 10.55, env);
            env.flush_outside();
            CHECK(bonus_dna == 1);

            // Post-resize click on '<' at UTFWin (1042, 469) arrives as HWND (938, 469) -> scaled to 1042 -> decrements 1 -> 0!
            ctl.set_binding(&dec_btn, "modoptdec:hello:bonus_dna:1");
            ctl.set_binding(&inc_btn, "modoptinc:hello:bonus_dna:1");
            int lx = 938, ly = 469;
            coop_ui::scale_client_to_utfwin(lx, ly, 1152, 720, 1280.f, 720.f);
            env.click_x = lx;
            env.click_y = ly;
            ctl.tick(true, 11.00, env);
            ctl.tick(false, 11.55, env);
            env.flush_outside();
            CHECK(bonus_dna == 0);
        }
    }
}

} // namespace

int main()
{
    test_bug2235_two_queued_fallback_clicks();
    test_bug2236_queued_typing_isolation();
    test_bug2234_reassigned_dynamic_row_click();
    test_bug2240_ignoremouse_modal_occlusion();
    test_cosmic_glass_layout_and_gallery();
    test_bug2260_vote_notices_and_dismiss_kind();
    test_bug2261_no_double_player_label();
    test_bug2262_modal_history_yield_and_editor_labels();
    test_unified_hud_dock_and_coalescing();
    test_mods_tab_i18n_and_locked_click_integration();
    printf("%s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
