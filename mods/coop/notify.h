// Co-op notifications: small native panels (the game's own UI system) that slide in on the right
// side of the screen, stack, and slide out after a few seconds. The kind (join, knocked out,
// revived, vote, chat ...), given by the caller or guessed from a system text, picks the panel colour and icon (data/ui/toast_<kind>.png, drawn by
// tools/make_icons.py). Works the same in every stage and in the menus; the full history stays in
// the co-op window (F9).
#pragma once

#include <algorithm>
#include <deque>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "notify_text.h"

namespace notify {

constexpr double kIn = 0.25, kOut = 0.35, kDedupWindow = 2.5;
constexpr size_t kMaxVisible = 5, kMaxRecent = 32;

struct Pending {
    std::string text;
    std::string kind; // empty => infer via notify_text::kind_of(text)
};

struct RecentEntry {
    std::string text;
    double shown_at = 0.0;
    std::string kind;
};

struct QueueState {
    std::deque<Pending> queue;
    std::deque<Pending> refresh;
    std::vector<RecentEntry> recent;

    void clear()
    {
        queue.clear();
        refresh.clear();
        recent.clear();
    }

    bool has_work() const { return !queue.empty() || !refresh.empty(); }

    bool enqueue(const std::string& text, const char* kind, double now)
    {
        const bool is_prompt = kind && std::string_view(kind) == "social_prompt";
        const std::string given = (kind && notify_text::g_fix) ? std::string(kind) : std::string();
        for (const auto& item : queue) {
            if (item.text == text)
                return false;
        }
        recent.erase(std::remove_if(recent.begin(), recent.end(),
                                    [now](const RecentEntry& e) {
                                        return now - e.shown_at >= kDedupWindow || now < e.shown_at;
                                    }),
                     recent.end());
        if (!is_prompt) {
            for (auto& e : recent) {
                if (e.text == text) {
                    e.shown_at = now;
                    if (!given.empty())
                        e.kind = given;
                    const std::string& eff_kind = !given.empty() ? given : e.kind;
                    auto it = std::find_if(refresh.begin(), refresh.end(),
                                           [&](const Pending& p) { return p.text == text; });
                    if (it != refresh.end()) {
                        it->kind = eff_kind;
                    } else {
                        refresh.push_back({text, eff_kind});
                        while (refresh.size() > kMaxVisible)
                            refresh.pop_front();
                    }
                    return true;
                }
            }
            if (recent.size() >= kMaxRecent)
                recent.erase(recent.begin());
            recent.push_back({text, now, given});
        }
        queue.push_back({text, given});
        while (queue.size() > kMaxVisible)
            queue.pop_front();
        return true;
    }

    void take(std::deque<Pending>& out_q, std::deque<Pending>& out_refresh)
    {
        out_q.swap(queue);
        out_refresh.swap(refresh);
    }
};

// Resolve swapped-out build queues against currently visible cards.
template <typename RefreshLiveFn>
inline std::deque<Pending> resolve_build_batch(std::deque<Pending>& q, const std::deque<Pending>& refresh,
                                               bool can_answer, RefreshLiveFn&& refresh_live)
{
    for (const auto& r : refresh) {
        if (notify_text::expired(r.kind, can_answer))
            continue;
        if (refresh_live(r.text))
            continue;
        const bool already_queued = std::any_of(q.begin(), q.end(), [&](const Pending& p) { return p.text == r.text; });
        if (!already_queued) {
            q.push_back(r);
            while (q.size() > kMaxVisible)
                q.pop_front();
        }
    }
    std::deque<Pending> to_build;
    for (auto& item : q) {
        if (notify_text::expired(item.kind, can_answer))
            continue;
        if (refresh_live(item.text))
            continue;
        to_build.push_back(std::move(item));
    }
    return to_build;
}

} // namespace notify

#ifndef NOTIFY_PORTABLE_ONLY
#include "sporekit.h"

namespace notify {

// font: the dialog text font of the co-op window (0 until it is known)
void init(const SkHost* host, SkMod* mod, std::function<uint32_t()> font);
// queue a notification (any thread, inside or outside the frame); kind: "chat", "join", "leave",
// "danger", "good", "vote", "info", "social_prompt", or null: guessed from the (English, system) text
void show(const std::string& text, const char* kind = nullptr);
// every frame: slide panels in / out
void tick(double now, bool can_answer);
// remove every panel (session end is not needed: they expire; unload is)
void shutdown();
// the panels start at this screen y or lower (the co-op status block's bottom; 0 = no block)
void set_top_min(float y);
// extra right-edge margin (e.g. 88 px in Civ so toasts never cover the right-side vehicle rail; BUG-1693)
void set_right_inset(float px);
// BUG-1885 (Pandize BUG-9322 / BUG-9365): shift active toasts off the right edge and pause their
// lifetime timers while a full-screen game overlay (Spore Guide, History timeline) covers the screen.
void set_covered(bool covered);
std::string status();

} // namespace notify
#endif
