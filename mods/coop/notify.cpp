#include "notify.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <deque>
#include <mutex>
#include <string_view>
#include <vector>

#include "notify_text.h"
#include "sui.h"

namespace notify {

static const SkHost* H;
static std::function<uint32_t()> g_font;
static std::mutex g_mu;
static std::deque<std::pair<std::string, std::string>> g_queue; // (text, kind) waiting to be built (outside the frame)
static std::vector<std::string> g_refresh;                      // duplicate toast texts whose visible timer should reset
static std::vector<std::pair<std::string, double>> g_recent;    // (text, shown_at) for duplicate toast suppression
static bool g_build_queued, g_anim_queued;
// UI is touched only while frames run (not under a modal game box). BUG-1023: written by tick (main thread), read by
// show() from any caller: atomic, not "under g_mu by contract"
static std::atomic<double> g_last_frame{0};
// BUG-1023: set by shutdown (the mod's unload): a build / animate task queued before it does nothing
static std::atomic<bool> g_closed{false};
static std::atomic<bool> g_can_answer{false};
static unsigned g_shown, g_failed;

constexpr float kW = 560, kH = 58, kGap = 8, kMargin = 24;
constexpr double kIn = 0.25, kOut = 0.35, kDedupWindow = 2.5;
constexpr size_t kMaxVisible = 5, kMaxRecent = 32;

struct Toast {
    sui::Win w = nullptr;
    std::vector<sui::Win> labels; // ours (sui::label keeps one reference for the mod: BUG-1025)
    std::string text, kind;
    double t0 = 0, life = 6;
    float y = -1; // current top (slides when panels above go away)
    float h = kH; // adaptive height (58 px for 1-2 lines, 78 px for 3 lines; BUG-1694)
    bool slid_in = false;
};
static std::vector<Toast> g_toasts; // oldest first (top of the stack)
static sui::Win g_root;             // the main window the panels live in
static double g_last_anim_at = 0;   // BUG-1694: detect long load/freeze stalls and snap cards to x_in

using notify_text::kind_of;
using notify_text::lines_of;

// The dialog font (0x015A5D11): measured per-glyph pixel advances (tooltip_wrap.h) plus 30 px label borders,
// matching coop_ui.cpp so wide uppercase and Cyrillic text never overflows the toast card.
constexpr uint32_t kDialogFont = 0x015A5D11; // the co-op window text font (logged by coop_ui)

// the co-op status block's bottom (coop.cpp, 0 = none): the panels start below it (BUG-0155)
static std::atomic<float> g_top_min{0.f};
void set_top_min(float y) { g_top_min = y; }
// BUG-1693: right-edge inset (e.g. 88 px in Civ to stay clear of the right-side vehicle rail)
static std::atomic<float> g_right_inset{0.f};
void set_right_inset(float px) { g_right_inset = px; }
// BUG-1885 (Pandize BUG-9322 / BUG-9365): while Spore Guide or History covers the screen, shift
// always-in-front toast panels off the right edge and freeze their lifetime timers; slide back in when uncovered.
static std::atomic<bool> g_covered{false};
static float g_cover_slide = 1.f;
static unsigned g_covered_frames = 0;
void set_covered(bool covered) { g_covered = covered; }

static float right_margin_px() { return kMargin + std::max(0.f, g_right_inset.load()); }

static float text_w(const std::string& s)
{
    return notify_text::text_width_px(s);
}

static float card_width(float sw)
{
    return std::min(kW, std::max(240.f, sw - kMargin - right_margin_px()));
}

// BUG-1694: prefer UTFWin's real_area() on the root window (falling back to area() then backbuffer size)
// so toasts never clip off the right edge when virtual UI width differs from backbuffer width.
static void screen(float& sw, float& sh, sui::Win root = nullptr)
{
    if (!root)
        root = g_root;
    if (root) {
        sui::Rect r = sui::real_area(root);
        if (r.w() < 100.f || r.h() < 100.f)
            r = sui::area(root);
        if (r.w() >= 100.f && r.h() >= 100.f) {
            sw = r.w();
            sh = r.h();
            return;
        }
    }
    int w = 0, h = 0;
    H->screen_size(&w, &h);
    sw = w > 0 ? (float)w : 1440.f;
    sh = h > 0 ? (float)h : 1080.f;
}

static float top_of(size_t i, float sh)
{
    float y = std::max(sh * 0.15f, g_top_min.load());
    for (size_t j = 0; j < i && j < g_toasts.size(); j++)
        y += g_toasts[j].h + kGap;
    return y;
}

// BUG-1025 (tests, `coop.notify` status): what is left of the dropped panels, from the game's reference counts read
// while the windows are alive (never after: a window the game frees may be gone). panel_refs: the panel's count
// before it is taken out of the main window (1 = only the main window's: freed with it); label_refs: a label's count
// before (ours + the panel's); kept: labels with a reference left once the panel is freed (leaked)
static unsigned g_dropped, g_labels_freed, g_labels_kept;
static int g_panel_refs = -1, g_label_refs = -1;

// outside the frame (build, animate, shutdown at the unload)
static void remove(Toast& t)
{
    if (t.w && g_root) {
        g_panel_refs = sui::refs(t.w);
        for (sui::Win l : t.labels) {
            int n = g_label_refs = sui::refs(l);
            if (sui::g_release_fix) { // ours back while the panel still holds it: the panel's release frees it
                sui::release(l);
                n--;
            }
            (n <= 1 && g_panel_refs == 1 ? g_labels_freed : g_labels_kept)++; // (1: the panel's)
        }
        sui::remove_child(g_root, t.w);
        g_dropped++;
    }
    t.labels.clear();
    t.w = nullptr;
}

static bool frames_running() { return H->time_seconds() - g_last_frame < 0.25; }

// outside the frame: build the queued panels
static void build(void*)
{
    std::deque<std::pair<std::string, std::string>> q;
    std::vector<std::string> refresh;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_build_queued = false;
        if (g_closed)
            return;
        if (!frames_running()) // a modal box (e.g. "game saved") holds the frames: later (tick)
            return;
        q.swap(g_queue);
        refresh.swap(g_refresh);
    }
    sui::Win root = sui::main_window();
    if (root != g_root) { // another main window (should not happen): forget the old panels
        g_toasts.clear();
        g_last_anim_at = 0.0;
        g_root = root;
    }
    if (!root)
        return;
    double now = H->time_seconds();
    auto refresh_visible = [&](const std::string& text) -> bool {
        for (auto& t : g_toasts) {
            if (t.text == text && now - t.t0 < t.life) {
                t.t0 = std::max(t.t0, now - kIn);
                return true;
            }
        }
        return false;
    };
    for (const auto& rtext : refresh)
        refresh_visible(rtext);
    if (q.empty())
        return;
    float sw, sh;
    screen(sw, sh, root);
    float card_w = card_width(sw);
    float label_max = std::max(120.f, card_w - 80.f);
    // BUG-2020: reserve extra wrap headroom so wide Cyrillic/uppercase lines never clip at the right edge
    float wrap_px = std::max(90.f, label_max - 48.f);
    for (auto& [text, given] : q) {
        if (notify_text::expired(given, g_can_answer.load()))
            continue;
        if (refresh_visible(text))
            continue;
        while (g_toasts.size() >= kMaxVisible) {
            remove(g_toasts.front());
            g_toasts.erase(g_toasts.begin());
        }
        std::string kind = given.empty() ? kind_of(text) : given;
        char name[32];
        snprintf(name, sizeof name, "toast_%s", kind == "social_prompt" ? "info" : kind.c_str());
        uint32_t font = g_font && g_font() ? g_font() : kDialogFont;
        auto lines = lines_of(text, wrap_px);
        float card_h = notify_text::card_height_px(lines.size());
        float y = top_of(g_toasts.size(), sh);
        sui::Win w = sui::image_window(root, sui::fnv(name), sui::fnv("sporecoop"), sw + 10.f, y);
        if (!w) {
            g_failed++;
            continue;
        }
        if (card_w != kW || card_h != kH)
            sui::set_area(w, {sw + 10.f, y, sw + 10.f + card_w, y + card_h});
        sui::set_flag(w, sui::kFlagIgnoreMouse, true);
        sui::set_flag(w, sui::kFlagAlwaysInFront, true);
        std::vector<sui::Win> labels;
        for (size_t li = 0; li < lines.size(); li++) {
            float y0 = lines.size() == 1 ? 0.f : (lines.size() == 2 ? (li == 0 ? 5.f : 27.f) : (5.f + (float)li * 23.f));
            float h = lines.size() == 1 ? card_h : (lines.size() == 2 ? 26.f : 24.f);
            // BUG-2020: give left-aligned toast labels the full card label width instead of tight estimated text_w
            sui::Rect lr{68.f, y0, 68.f + label_max, y0 + h};
            if (sui::Win l = sui::label(w, lr, lines[li], font, 0xFFFFFFFF, sui::kAlignLeft)) {
                sui::set_flag(l, sui::kFlagIgnoreMouse, true);
                labels.push_back(l);
            }
        }
        sui::bring_to_front(root, w);
        Toast t;
        t.w = w;
        t.labels = std::move(labels);
        t.text = text;
        t.kind = kind;
        t.t0 = H->time_seconds();
        t.life = notify_text::life_of(kind);
        t.y = y;
        t.h = card_h;
        t.slid_in = false;
        g_toasts.push_back(t);
        g_shown++;
    }
}

// outside the frame: move the panels
static void animate(void*)
{
    g_anim_queued = false;
    if (g_closed || !g_root || g_toasts.empty() || !frames_running()) {
        if (g_toasts.empty())
            g_last_anim_at = 0.0;
        return;
    }
    float sw, sh;
    screen(sw, sh, g_root);
    double now = H->time_seconds();
    // BUG-1694 / BUG-1759: after a long load/freeze stall while toasts were already active, snap cards whose slide-in
    // window elapsed instead of sliding sluggishly or dying off-screen. Standalone toasts after idle reset g_last_anim_at.
    const double step = g_last_anim_at > 0.0 ? std::clamp(now - g_last_anim_at, 0.0, 1.0) : 0.0;
    const bool covered = g_covered.load();
    bool after_stall = !covered && g_last_anim_at > 0.0 && (now - g_last_anim_at) > 1.0;
    g_last_anim_at = now;
    if (covered) {
        g_covered_frames++;
        g_cover_slide = 0.f;
    } else if (g_cover_slide < 1.f) {
        g_cover_slide = std::min(1.f, g_cover_slide + (float)(step / kIn));
    }
    const float cover_ease = covered ? 0.f : (1.f - (float)std::pow(1.f - g_cover_slide, 3));
    float card_w = card_width(sw);
    float x_in = std::max(kMargin, sw - card_w - right_margin_px()), x_out = sw + 10.f;
    for (size_t i = 0; i < g_toasts.size();) {
        Toast& t = g_toasts[i];
        if (covered) // BUG-1885: pause toast lifetime while Spore Guide / History covers the screen
            t.t0 += step;
        bool snapped = false;
        if (after_stall && !t.slid_in && (now - t.t0) > kIn) {
            t.t0 = now - kIn;
            snapped = true;
        }
        double age = now - t.t0;
        if (notify_text::expired(t.kind, g_can_answer.load(), age, t.life + kOut)) {
            remove(t);
            g_toasts.erase(g_toasts.begin() + i);
            continue;
        }
        float k; // 0 = out of the screen, 1 = in place (ease out / ease in)
        if (age < kIn) {
            k = snapped ? 1.f : (1.f - (float)std::pow(1.0 - std::max(0.0, age) / kIn, 3));
        } else if (age > t.life) {
            k = 1.f - (float)std::pow((age - t.life) / kOut, 2);
        } else {
            k = 1.f;
            t.slid_in = true;
        }
        if (k >= 0.99f)
            t.slid_in = true;
        float want_y = top_of(i, sh);
        if (after_stall) {
            t.y = want_y;
        } else {
            t.y += (want_y - t.y) * 0.25f; // close the gap of a panel that went away
            if (std::fabs(want_y - t.y) < 0.5f)
                t.y = want_y;
        }
        float x = covered ? x_out : (x_out + (x_in - x_out) * (k * cover_ease));
        sui::set_area(t.w, {x, t.y, x + card_w, t.y + t.h});
        i++;
    }
    if (g_toasts.empty())
        g_last_anim_at = 0.0;
}

void init(const SkHost* host, SkMod*, std::function<uint32_t()> font)
{
    H = host;
    g_font = std::move(font);
    g_closed = false;
    g_covered = false;
    g_cover_slide = 1.f;
    g_covered_frames = 0;
}

void show(const std::string& text, const char* kind)
{
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_closed || !H)
        return;
    for (const auto& item : g_queue) {
        if (item.first == text)
            return;
    }
    double now = H->time_seconds();
    g_recent.erase(std::remove_if(g_recent.begin(), g_recent.end(),
                                  [now](const auto& e) { return now - e.second >= kDedupWindow || now < e.second; }),
                   g_recent.end());
    for (auto& e : g_recent) {
        if (e.first == text) {
            e.second = now;
            if (std::find(g_refresh.begin(), g_refresh.end(), text) == g_refresh.end())
                g_refresh.push_back(text);
            if (!g_build_queued && frames_running()) {
                g_build_queued = true;
                H->run_outside_frame(build, nullptr);
            }
            return;
        }
    }
    // A prompt may have been dismissed by a world load before the dedup window ends.
    // Let build() refresh a still visible one or recreate it for the next encounter.
    if (!kind || std::string_view(kind) != "social_prompt") {
        if (g_recent.size() >= kMaxRecent)
            g_recent.erase(g_recent.begin());
        g_recent.emplace_back(text, now);
    }
    g_queue.emplace_back(text, kind && notify_text::g_fix ? kind : "");
    while (g_queue.size() > kMaxVisible)
        g_queue.pop_front();
    if (!g_build_queued && frames_running()) {
        g_build_queued = true;
        H->run_outside_frame(build, nullptr); // UI windows are never built inside Present
    }
}

void tick(double now, bool can_answer)
{
    g_can_answer = can_answer;
    g_last_frame = now;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if ((!g_queue.empty() || !g_refresh.empty()) && !g_build_queued) {
            g_build_queued = true;
            H->run_outside_frame(build, nullptr);
        }
    }
    if (!g_toasts.empty() && !g_anim_queued) {
        g_anim_queued = true;
        H->run_outside_frame(animate, nullptr);
    }
}

void shutdown()
{
    {
        // BUG-1023: the waiting texts and the queued-task flags went on living: a build queued before the unload
        // rebuilt panels after it
        std::lock_guard<std::mutex> lk(g_mu);
        g_closed = true;
        g_queue.clear();
        g_refresh.clear();
        g_recent.clear();
        g_build_queued = g_anim_queued = false;
    }
    for (auto& t : g_toasts)
        remove(t);
    g_toasts.clear();
    g_last_anim_at = 0.0;
    g_covered = false;
    g_cover_slide = 1.f;
}

std::string status()
{
    char b[160];
    snprintf(b, sizeof b, "notify: shown=%u failed=%u visible=%u covered=%d covered_frames=%u\n", g_shown, g_failed,
             (unsigned)g_toasts.size(), (int)g_covered.load(), g_covered_frames);
    std::string s = b;
    snprintf(b, sizeof b, "notify dropped=%u labels_freed=%u labels_kept=%u panel_refs=%d label_refs=%d release=%d\n",
             g_dropped, g_labels_freed, g_labels_kept, g_panel_refs, g_label_refs, (int)sui::g_release_fix);
    s += b;
    for (auto& t : g_toasts) {
        sui::Rect r = sui::area(t.w);
        snprintf(b, sizeof b, "toast %s (%.0f %.0f %.0f %.0f) ", t.kind.c_str(), r.x1, r.y1, r.x2, r.y2);
        s += b + ("'" + t.text + "'"); // whole (a fixed buffer cut long texts)
        for (auto& l : lines_of(t.text))
            s += " | " + l;
        s += "\n";
    }
    return s;
}

} // namespace notify
