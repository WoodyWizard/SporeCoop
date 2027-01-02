// Co-op notifications: small native panels (the game's own UI system) that slide in on the right
// side of the screen, stack, and slide out after a few seconds. The kind (join, knocked out,
// revived, vote, chat ...), given by the caller or guessed from a system text, picks the panel colour and icon (data/ui/toast_<kind>.png, drawn by
// tools/make_icons.py). Works the same in every stage and in the menus; the full history stays in
// the co-op window (F9).
#pragma once

#include <algorithm>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "hud_dock.h"
#include "notify_text.h"

namespace notify {

constexpr double kIn = 0.25, kOut = 0.35, kDedupWindow = 2.5;
constexpr size_t kMaxVisible = 4, kMaxRecent = 32;

// Cap normal stacked toasts cleanly at 3 on 720p/600p displays so the right HUD dock stays sleek,
// while preserving the 4th slot for urgent danger/vote/social_prompt alerts or 1080p+ displays.
inline bool is_urgent_kind(std::string_view kind)
{
    return kind == "danger" || kind == "vote" || kind == "social_prompt";
}

inline size_t max_visible_for_height(float screen_h, bool incoming_urgent = false)
{
    if (screen_h > 0.f && screen_h <= 760.f && !incoming_urgent)
        return 3u;
    return kMaxVisible;
}

struct Pending {
    std::string text;
    std::string kind; // empty => infer via notify_text::kind_of(text)
    uint64_t seq = 0; // monotonic enqueue sequence for kind-scoped dismissal (BUG-2260)
};

struct RecentEntry {
    std::string text;
    double shown_at = 0.0;
    std::string kind;
    uint64_t seq = 0;
};

struct QueueState {
    std::deque<Pending> queue;
    std::deque<Pending> refresh;
    std::vector<RecentEntry> recent;
    uint64_t next_seq = 1;
    std::map<std::string, uint64_t> dismiss_seq;

    static std::string effective_kind(const std::string& text, const std::string& given)
    {
        return !given.empty() ? given : std::string(notify_text::kind_of(text));
    }

    void clear()
    {
        queue.clear();
        refresh.clear();
        recent.clear();
        dismiss_seq.clear();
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
        const uint64_t seq = next_seq++;
        const std::string eff_kind = effective_kind(text, given);
        const std::string grp = notify_text::replace_group(text, eff_kind);
        recent.erase(std::remove_if(recent.begin(), recent.end(),
                                    [now](const RecentEntry& e) {
                                        return now - e.shown_at >= kDedupWindow || now < e.shown_at;
                                    }),
                     recent.end());
        if (!is_prompt) {
            for (auto& e : recent) {
                if (e.text == text) {
                    e.shown_at = now;
                    e.seq = seq;
                    if (!given.empty())
                        e.kind = given;
                    const std::string& ref_kind = !given.empty() ? given : e.kind;
                    auto it = std::find_if(refresh.begin(), refresh.end(),
                                           [&](const Pending& p) { return p.text == text; });
                    if (it != refresh.end()) {
                        it->kind = ref_kind;
                        it->seq = seq;
                    } else {
                        refresh.push_back({text, ref_kind, seq});
                        while (refresh.size() > kMaxVisible)
                            refresh.pop_front();
                    }
                    return true;
                }
            }
            if (recent.size() >= kMaxRecent)
                recent.erase(recent.begin());
            recent.push_back({text, now, given, seq});
        }
        // Coalesce transient routine notices of the same logical group in-place instead of stacking.
        if (!grp.empty()) {
            for (auto& item : queue) {
                if (notify_text::replace_group(item.text, effective_kind(item.text, item.kind)) == grp) {
                    item.text = text;
                    item.kind = given;
                    item.seq = seq;
                    return true;
                }
            }
        }
        queue.push_back({text, given, seq});
        while (queue.size() > kMaxVisible)
            queue.pop_front();
        return true;
    }

    // BUG-2260: dismiss queued/recent notices matching `kind` and stamp a sequence cutoff so
    // already-visible panels of that kind are purged without suppressing newer notices posted after.
    size_t dismiss_kind(const char* kind)
    {
        if (!kind || !*kind)
            return 0;
        const std::string target(kind);
        dismiss_seq[target] = next_seq++;
        size_t removed = 0;
        auto match_p = [&](const Pending& p) { return effective_kind(p.text, p.kind) == target; };
        auto match_r = [&](const RecentEntry& e) { return effective_kind(e.text, e.kind) == target; };
        auto it_q = std::remove_if(queue.begin(), queue.end(), match_p);
        removed += (size_t)std::distance(it_q, queue.end());
        queue.erase(it_q, queue.end());
        auto it_rf = std::remove_if(refresh.begin(), refresh.end(), match_p);
        removed += (size_t)std::distance(it_rf, refresh.end());
        refresh.erase(it_rf, refresh.end());
        recent.erase(std::remove_if(recent.begin(), recent.end(), match_r), recent.end());
        return removed;
    }

    bool is_dismissed(const std::string& kind, uint64_t seq) const
    {
        auto it = dismiss_seq.find(kind);
        return it != dismiss_seq.end() && seq <= it->second;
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

// BUG-2195: tracks total covered duration independently of capped animation deltas so a long gap
// between frames while covered pauses toast lifetime by the actual covered interval in which each
// card existed, without affecting social_prompt invalidation.
struct CoverClock {
    bool covered = false;
    double covered_since = 0.0;
    double accumulated = 0.0;

    void reset()
    {
        covered = false;
        covered_since = 0.0;
        accumulated = 0.0;
    }

    void set(bool next, double now)
    {
        if (next == covered)
            return;
        if (next) {
            covered = true;
            covered_since = now;
        } else {
            if (now > covered_since)
                accumulated += now - covered_since;
            covered = false;
        }
    }

    double total_covered(double now) const
    {
        if (!covered)
            return accumulated;
        return accumulated + std::max(0.0, now - covered_since);
    }
};

struct ToastTiming {
    double t0 = 0.0;
    double covered_base = 0.0;
    double life = 6.0;
    bool slid_in = false;

    void init(double now, double life_s, double total_cov)
    {
        t0 = now;
        covered_base = total_cov;
        life = life_s;
        slid_in = false;
    }

    double age(double now, double total_cov) const
    {
        return (now - t0) - std::max(0.0, total_cov - covered_base);
    }

    void refresh_live(double now, double total_cov)
    {
        if (age(now, total_cov) > kIn) {
            t0 = now - kIn;
            covered_base = total_cov;
        }
    }

    bool apply_stall_snap(bool after_stall, double now, double total_cov)
    {
        if (after_stall && !slid_in && age(now, total_cov) > kIn) {
            t0 = now - kIn;
            covered_base = total_cov;
            return true;
        }
        return false;
    }
};

} // namespace notify

#ifndef NOTIFY_PORTABLE_ONLY
#include "sporekit.h"

namespace notify {

// font: the dialog text font of the co-op window (0 until it is known)
// glass_opacity: optional callback returning 0=Light, 1=Medium, 2=Deep (defaults to 1=Medium)
void init(const SkHost* host, SkMod* mod, std::function<uint32_t()> font,
          std::function<int()> glass_opacity = {});
// update the unified top-right Cosmic Glass Co-op HUD card (rendered outside-frame only on change)
void set_hud(const hud_dock::HudSnapshot& snap);
// last effective UTFWin viewport width reconciled with backbuffer (falls back to `fallback` until known)
float screen_width_or(float fallback);
// queue a notification (any thread, inside or outside the frame); kind: "chat", "join", "leave",
// "danger", "good", "vote", "info", "social_prompt", or null: guessed from the (English, system) text
void show(const std::string& text, const char* kind = nullptr);
// BUG-2260: immediately drop queued/visible toasts matching `kind` (effective kind_of or explicit kind);
// newer notices posted after this call are unaffected.
void dismiss_kind(const char* kind);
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
bool enabled();
void set_enabled(bool on);
std::string status();

} // namespace notify
#endif
