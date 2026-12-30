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

} // namespace

int main()
{
    test_bug2235_two_queued_fallback_clicks();
    test_bug2236_queued_typing_isolation();
    test_bug2234_reassigned_dynamic_row_click();
    test_bug2240_ignoremouse_modal_occlusion();
    printf("%s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
