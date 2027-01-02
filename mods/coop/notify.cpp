#include "notify.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <deque>
#include <map>
#include <mutex>
#include <string_view>
#include <vector>

#include "hud_dock.h"
#include "notify_text.h"
#include "sui.h"
#include "ui_layout.h"

namespace notify {

static const SkHost* H;
static std::function<uint32_t()> g_font;
static std::function<int()> g_glass_opacity;
static std::mutex g_mu;
static QueueState g_pending; // waiting toasts, duplicate refreshes, and recent dedup table
static bool g_build_queued, g_anim_queued, g_dismiss_pending, g_hud_queued;
static hud_dock::HudSnapshot g_hud_want;
static bool g_hud_dirty = false;
// UI is touched only while frames run (not under a modal game box). BUG-1023: written by tick (main thread), read by
// show() from any caller: atomic, not "under g_mu by contract"
static std::atomic<double> g_last_frame{0};
// BUG-1023: set by shutdown (the mod's unload): a build / animate task queued before it does nothing
static std::atomic<bool> g_closed{false};
static std::atomic<bool> g_can_answer{false};
static std::atomic<bool> g_enabled{true};
static unsigned g_shown, g_failed;

struct Toast {
    sui::Win w = nullptr;
    std::vector<sui::Win> labels; // ours (sui::label keeps one reference for the mod: BUG-1025)
    std::string text, kind, group;
    uint64_t seq = 0;
    ToastTiming timing;
    float y = -1;                  // current top (slides when panels above go away)
    float h = 36.f;                // adaptive height (36/52/68 px for 1/2/3 lines)
};
static std::vector<Toast> g_toasts; // oldest first (top of the stack)
static sui::Win g_root;             // the main window the panels live in
static double g_last_anim_at = 0;   // BUG-1694: detect long load/freeze stalls and snap cards to x_in

// Unified right-side Cosmic Glass HUD card (rebuilt once per root, updated in-place only on change).
struct HudPlayerWidgets {
    sui::Win dot = nullptr;
    sui::Win name = nullptr;
    sui::Win stage = nullptr;
};
struct HudUi {
    sui::Win root = nullptr; // transparent container (AlwaysInFront, IgnoreMouse)
    sui::Win bg = nullptr;   // 9-slice Cosmic Glass card backdrop (modulated by Menu glass opacity)
    sui::Win status_dot = nullptr;
    sui::Win title = nullptr;
    sui::Win hint = nullptr;
    sui::Win div_top = nullptr;
    HudPlayerWidgets players[hud_dock::kMaxPlayers]{};
    sui::Win div_foot = nullptr;
    sui::Win footer[hud_dock::kMaxFooterLines]{};
    bool is_host_bg = true;
    uint32_t font_used = 0;
    hud_dock::HudSnapshot applied;
    float last_sw = 0.f;
};
static HudUi g_hud;

struct DockAssets {
    void* hud_host = nullptr;
    void* hud_guest = nullptr;
    void* dot = nullptr;
    void* div = nullptr;
    std::map<std::string, void*> toast_bg;
    std::map<std::string, void*> toast_icon;
};
static DockAssets g_assets;

using notify_text::kind_of;
using notify_text::lines_of;

// The dialog font (0x015A5D11): measured per-glyph pixel advances (tooltip_wrap.h) plus 30 px label borders,
// matching coop_ui.cpp so wide uppercase and Cyrillic text never overflows the toast card.
constexpr uint32_t kDialogFont = 0x015A5D11; // the co-op window text font (logged by coop_ui)

// the co-op status block's bottom (coop.cpp, 0 = none): the panels dock directly below it (BUG-0155)
static std::atomic<float> g_top_min{0.f};
void set_top_min(float y) { g_top_min = y; }
// Last effective UTFWin viewport width reconciled with backbuffer (shared with coop.cpp layout).
static std::atomic<float> g_screen_w{0.f};
float screen_width_or(float fallback)
{
    const float w = g_screen_w.load(std::memory_order_relaxed);
    return w >= 100.f ? w : fallback;
}
// BUG-1693: right-edge inset (e.g. 88 px in Civ to stay clear of the right-side vehicle rail)
static std::atomic<float> g_right_inset{0.f};
void set_right_inset(float px) { g_right_inset = px; }
// BUG-1885 (Pandize BUG-9322 / BUG-9365): while Spore Guide or History covers the screen, shift
// always-in-front toast panels off the right edge and freeze their lifetime timers; slide back in when uncovered.
static CoverClock g_cover;
static float g_cover_slide = 1.f;
static unsigned g_covered_frames = 0;
void set_covered(bool covered)
{
    std::lock_guard<std::mutex> lk(g_mu);
    g_cover.set(covered, H ? H->time_seconds() : 0.0);
}
static std::pair<bool, double> cover_snapshot(double now)
{
    std::lock_guard<std::mutex> lk(g_mu);
    return {g_cover.covered, g_cover.total_covered(now)};
}

static int opacity_level()
{
    return g_glass_opacity ? std::clamp(g_glass_opacity(), 0, 2) : 1;
}

static uint32_t active_font()
{
    return (g_font && g_font()) ? g_font() : kDialogFont;
}

static float card_width(float sw)
{
    return hud_dock::dock_width(sw, g_right_inset.load());
}

// BUG-1694 / BUG-0113: reconcile UTFWin root real_area() with backbuffer screen_size() by taking
// the smaller valid dimension so toasts never clip when virtual UI is narrower OR when
// Renderer_SetVideoMode shrinks the resolution before UTFWin refreshes real_area().
static void screen(float& sw, float& sh, sui::Win root = nullptr)
{
    if (!root)
        root = g_root;
    int bw = 0, bh = 0;
    if (H)
        H->screen_size(&bw, &bh);
    float rw = 0.f, rh = 0.f;
    if (root) {
        sui::Rect r = sui::real_area(root);
        if (r.w() < 100.f || r.h() < 100.f)
            r = sui::area(root);
        if (r.w() >= 100.f && r.h() >= 100.f) {
            rw = r.w();
            rh = r.h();
        }
    }
    if (rw >= 100.f && rh >= 100.f && bw >= 100 && bh >= 100) {
        sw = std::min(rw, (float)bw);
        sh = std::min(rh, (float)bh);
        g_screen_w.store(sw, std::memory_order_relaxed);
        return;
    }
    if (rw >= 100.f && rh >= 100.f) {
        sw = rw;
        sh = rh;
        g_screen_w.store(sw, std::memory_order_relaxed);
        return;
    }
    sw = bw > 0 ? (float)bw : 1440.f;
    sh = bh > 0 ? (float)bh : 1080.f;
    g_screen_w.store(sw, std::memory_order_relaxed);
}

static float top_of(size_t i, float /*sh*/)
{
    const float top_min = g_top_min.load();
    float y = top_min > 0.f ? top_min : hud_dock::kTopY;
    for (size_t j = 0; j < i && j < g_toasts.size(); j++)
        y += g_toasts[j].h + hud_dock::kDockGap;
    return y;
}

// ---- Lazy Cosmic Glass drawable cache (holds 1 strong ref each; freed cleanly on shutdown) ----
static void* load_9slice_drawable(const char* name)
{
    void* img = sui::image(sui::fnv(name), 0x2F7D0004u, sui::fnv("sporecoop"));
    if (!img)
        return nullptr;
    void* drw = sui::std_drawable_9slice_states(img, img, img, img, 0.25f, 0.25f);
    if (drw)
        sui::add_ref(drw); // StdDrawable ctor starts at refcount 0: hold cache's own reference
    if (sui::g_release_fix)
        sui::release(img);
    return drw;
}

static void* load_stretch_drawable(const char* name)
{
    void* img = sui::image(sui::fnv(name), 0x2F7D0004u, sui::fnv("sporecoop"));
    if (!img)
        return nullptr;
    void* drw = sui::std_drawable_stretch(img);
    if (drw)
        sui::add_ref(drw); // StdDrawable ctor starts at refcount 0: hold cache's own reference
    if (sui::g_release_fix)
        sui::release(img);
    return drw;
}

static void ensure_hud_assets()
{
    if (!g_assets.hud_host)
        g_assets.hud_host = load_9slice_drawable("hud_dock_host");
    if (!g_assets.hud_guest)
        g_assets.hud_guest = load_9slice_drawable("hud_dock_guest");
    if (!g_assets.dot)
        g_assets.dot = load_stretch_drawable("hud_dot");
    if (!g_assets.div)
        g_assets.div = load_stretch_drawable("glass_divider");
}

static std::string asset_kind(const std::string& kind)
{
    return kind == "social_prompt" ? std::string("info") : kind;
}

static void* toast_bg_drawable(const std::string& kind)
{
    std::string k = asset_kind(kind);
    auto it = g_assets.toast_bg.find(k);
    if (it != g_assets.toast_bg.end())
        return it->second;
    char name[48];
    snprintf(name, sizeof name, "toast_%s", k.c_str());
    void* drw = load_9slice_drawable(name);
    if (!drw && k != "info") {
        drw = toast_bg_drawable("info");
        return drw;
    }
    if (drw)
        g_assets.toast_bg[k] = drw;
    return drw;
}

static void* toast_icon_drawable(const std::string& kind)
{
    std::string k = asset_kind(kind);
    auto it = g_assets.toast_icon.find(k);
    if (it != g_assets.toast_icon.end())
        return it->second;
    char name[48];
    snprintf(name, sizeof name, "toast_icon_%s", k.c_str());
    void* drw = load_stretch_drawable(name);
    if (!drw && k != "info") {
        drw = toast_icon_drawable("info");
        return drw;
    }
    if (drw)
        g_assets.toast_icon[k] = drw;
    return drw;
}

static void release_assets()
{
    auto drop = [](void*& d) {
        if (d) {
            if (sui::g_release_fix)
                sui::release(d);
            d = nullptr;
        }
    };
    drop(g_assets.hud_host);
    drop(g_assets.hud_guest);
    drop(g_assets.dot);
    drop(g_assets.div);
    for (auto& [_, d] : g_assets.toast_bg)
        if (d && sui::g_release_fix)
            sui::release(d);
    g_assets.toast_bg.clear();
    for (auto& [_, d] : g_assets.toast_icon)
        if (d && sui::g_release_fix)
            sui::release(d);
    g_assets.toast_icon.clear();
}

// ---- Unified HUD card widget lifecycle (outside the frame only) ----
static void release_owned_win(sui::Win& w)
{
    if (w) {
        if (sui::g_release_fix)
            sui::release(w);
        w = nullptr;
    }
}

static void drop_orphan_toasts()
{
    for (auto& t : g_toasts) {
        if (sui::g_release_fix) {
            for (sui::Win l : t.labels)
                sui::release(l);
        }
        t.labels.clear();
        t.w = nullptr;
    }
    g_toasts.clear();
    g_last_anim_at = 0.0;
}

static void destroy_hud(bool detach)
{
    release_owned_win(g_hud.bg);
    release_owned_win(g_hud.status_dot);
    release_owned_win(g_hud.title);
    release_owned_win(g_hud.hint);
    release_owned_win(g_hud.div_top);
    for (auto& pr : g_hud.players) {
        release_owned_win(pr.dot);
        release_owned_win(pr.name);
        release_owned_win(pr.stage);
    }
    release_owned_win(g_hud.div_foot);
    for (auto& f : g_hud.footer)
        release_owned_win(f);
    if (g_hud.root) {
        sui::Win r = g_hud.root;
        g_hud.root = nullptr;
        // Detach from parent BEFORE releasing our own reference so `r` stays alive during RemoveWindow.
        if (detach && g_root)
            sui::remove_child(g_root, r);
        if (sui::g_release_fix)
            sui::release(r);
    }
    g_hud.applied = {};
    g_hud.last_sw = 0.f;
    g_hud.font_used = 0;
}

static std::string fit_text(const std::string& s, float room)
{
    return tooltip_wrap::measure(s) > room ? tooltip_wrap::fit_ellipsis(s, room) : s;
}

static void fit_left_label(sui::Win w, float x1, float y1, float max_x2, float y2, const std::string& text)
{
    if (!w)
        return;
    const float tw = notify_text::text_width_px(text);
    const float x2 = std::min(max_x2, x1 + tw);
    sui::set_area(w, {x1, y1, std::max(x1 + 8.f, x2), y2});
    sui::set_caption(w, text);
}

static void fit_right_label(sui::Win w, float min_x1, float y1, float x2, float y2, const std::string& text)
{
    if (!w)
        return;
    const float tw = notify_text::text_width_px(text);
    const float x1 = std::max(min_x1, x2 - tw);
    sui::set_area(w, {x1, y1, x2, y2});
    sui::set_caption(w, text);
}

static bool ensure_hud_widgets(sui::Win root, float card_w, bool is_host)
{
    if (g_hud.root)
        return true;
    ensure_hud_assets();
    void* bg_drw = is_host ? g_assets.hud_host : g_assets.hud_guest;
    if (!bg_drw)
        bg_drw = g_assets.hud_host ? g_assets.hud_host : g_assets.hud_guest;
    const uint32_t font = active_font();
    g_hud.root = sui::panel(root, {0.f, hud_dock::kTopY, card_w, hud_dock::kTopY + 56.f}, nullptr, true);
    if (!g_hud.root)
        return false;
    sui::set_flag(g_hud.root, sui::kFlagIgnoreMouse, true);
    sui::set_flag(g_hud.root, sui::kFlagAlwaysInFront, true);
    g_hud.bg = sui::panel(g_hud.root, {0.f, 0.f, card_w, 56.f}, bg_drw, true);
    g_hud.is_host_bg = is_host;
    g_hud.font_used = font;
    g_hud.status_dot = sui::panel(g_hud.root, {12.f, 8.f, 23.f, 19.f}, g_assets.dot, true);
    g_hud.title = sui::label(g_hud.root, {26.f, 3.f, card_w - 52.f, 25.f}, "", font, 0xFFFFDA78u, sui::kAlignLeft);
    g_hud.hint = sui::label(g_hud.root, {card_w - 54.f, 3.f, card_w - 10.f, 25.f}, "", font, 0xFF9AC0E4u, sui::kAlignRight);
    g_hud.div_top = sui::panel(g_hud.root, {12.f, 26.f, card_w - 12.f, 29.f}, g_assets.div, true);
    if (g_hud.div_top)
        sui::set_shade_color(g_hud.div_top, 0x90FFFFFFu);
    for (size_t i = 0; i < hud_dock::kMaxPlayers; ++i) {
        auto& pr = g_hud.players[i];
        pr.dot = sui::panel(g_hud.root, {12.f, 34.f, 23.f, 45.f}, g_assets.dot, true);
        pr.name = sui::label(g_hud.root, {26.f, 30.f, card_w - 130.f, 50.f}, "", font, 0xFFF4FAFFu, sui::kAlignLeft);
        pr.stage = sui::label(g_hud.root, {card_w - 150.f, 30.f, card_w - 10.f, 50.f}, "", font, 0xFF95BADBu, sui::kAlignRight);
        if (pr.dot)
            sui::set_visible(pr.dot, false);
        if (pr.name)
            sui::set_visible(pr.name, false);
        if (pr.stage)
            sui::set_visible(pr.stage, false);
    }
    g_hud.div_foot = sui::panel(g_hud.root, {12.f, 52.f, card_w - 12.f, 55.f}, g_assets.div, true);
    if (g_hud.div_foot) {
        sui::set_shade_color(g_hud.div_foot, 0x58FFFFFFu);
        sui::set_visible(g_hud.div_foot, false);
    }
    for (size_t i = 0; i < hud_dock::kMaxFooterLines; ++i) {
        g_hud.footer[i] = sui::label(g_hud.root, {14.f, 56.f, card_w - 12.f, 75.f}, "", font, 0xFF8CE8B8u, sui::kAlignLeft);
        if (g_hud.footer[i])
            sui::set_visible(g_hud.footer[i], false);
    }
    return true;
}

static bool frames_running() { return H->time_seconds() - g_last_frame < 0.25; }

static void sync_hud_task(void*)
{
    hud_dock::HudSnapshot snap;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_hud_queued = false;
        if (g_closed)
            return;
        if (!frames_running())
            return;
        snap = g_hud_want;
    }
    auto keep_dirty = [&] {
        std::lock_guard<std::mutex> lk(g_mu);
        g_hud_dirty = true;
    };
    sui::Win root = sui::main_window();
    if (root != g_root) {
        destroy_hud(false);
        drop_orphan_toasts();
        g_root = root;
    }
    if (!root) {
        keep_dirty();
        return;
    }
    if (!snap.visible || snap.title.empty()) {
        if (g_hud.root && sui::visible(g_hud.root))
            sui::set_visible(g_hud.root, false);
        g_hud.applied = snap;
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_hud_want == snap)
            g_hud_dirty = false;
        return;
    }
    float sw = 0.f, sh = 0.f;
    screen(sw, sh, root);
    const hud_dock::HudRect hr = hud_dock::compute_rect(snap, sw);
    if (hr.w <= 0.f || hr.h <= 0.f) {
        keep_dirty();
        return;
    }
    if (!ensure_hud_widgets(root, hr.w, snap.is_host)) {
        keep_dirty();
        return;
    }

    const uint32_t font = active_font();
    if (font && font != g_hud.font_used) {
        g_hud.font_used = font;
        if (g_hud.title)
            sui::set_font(g_hud.title, font);
        if (g_hud.hint)
            sui::set_font(g_hud.hint, font);
        for (auto& pr : g_hud.players) {
            if (pr.name)
                sui::set_font(pr.name, font);
            if (pr.stage)
                sui::set_font(pr.stage, font);
        }
        for (auto& f : g_hud.footer)
            if (f)
                sui::set_font(f, font);
    }

    if (g_hud.bg && g_hud.is_host_bg != snap.is_host) {
        void* bg_drw = snap.is_host ? g_assets.hud_host : g_assets.hud_guest;
        if (bg_drw)
            sui::set_drawable(g_hud.bg, bg_drw);
        g_hud.is_host_bg = snap.is_host;
    }

    sui::set_area(g_hud.root, {hr.x, hr.y, hr.right(), hr.bottom()});
    if (g_hud.bg) {
        sui::set_area(g_hud.bg, {0.f, 0.f, hr.w, hr.h});
        sui::set_shade_color(g_hud.bg, ui_layout::hud_shade(snap.glass_opacity));
    }
    if (g_hud.status_dot) {
        sui::set_area(g_hud.status_dot, {10.f, 7.f, 22.f, 19.f});
        sui::set_shade_color(g_hud.status_dot, snap.status_dot);
    }
    const float hint_w = snap.hint.empty() ? 0.f : std::min(64.f, notify_text::text_width_px(snap.hint));
    const float title_max_x2 = hr.w - 14.f - (hint_w > 0.f ? hint_w + 4.f : 0.f);
    fit_left_label(g_hud.title, 26.f, 3.f, title_max_x2, 25.f,
                   fit_text(snap.title, std::max(80.f, title_max_x2 - 26.f - 28.f)));
    if (g_hud.hint) {
        sui::set_visible(g_hud.hint, !snap.hint.empty());
        if (!snap.hint.empty())
            fit_right_label(g_hud.hint, hr.w - 72.f, 3.f, hr.w - 10.f, 25.f, snap.hint);
    }
    if (g_hud.div_top)
        sui::set_area(g_hud.div_top, {12.f, 26.f, hr.w - 12.f, 29.f});

    float ry = hud_dock::kHeaderH + 4.f;
    const size_t n_players = std::min(snap.players.size(), hud_dock::kMaxPlayers);
    for (size_t i = 0; i < hud_dock::kMaxPlayers; ++i) {
        auto& pr = g_hud.players[i];
        const bool vis = i < n_players;
        if (pr.dot)
            sui::set_visible(pr.dot, vis);
        if (pr.name)
            sui::set_visible(pr.name, vis);
        if (pr.stage)
            sui::set_visible(pr.stage, vis && !snap.players[i].stage.empty());
        if (!vis)
            continue;
        const auto& p = snap.players[i];
        if (pr.dot) {
            sui::set_area(pr.dot, {10.f, ry + 4.f, 22.f, ry + 16.f});
            sui::set_shade_color(pr.dot, p.dot_color);
        }
        float name_room = 0.f, stage_room = 0.f;
        hud_dock::row_budgets(hr.w, tooltip_wrap::measure(p.name),
                              p.stage.empty() ? 0.f : tooltip_wrap::measure(p.stage), name_room, stage_room);
        float stage_box_w = 0.f;
        if (pr.stage && !p.stage.empty()) {
            std::string st = fit_text(p.stage, stage_room);
            stage_box_w = notify_text::text_width_px(st);
            sui::set_label_color(pr.stage, p.highlight_stage ? 0xFFF5C86Au : 0xFFC3DBF4u);
            fit_right_label(pr.stage, std::max(26.f, hr.w - stage_box_w - 8.f), ry - 1.f, hr.w - 8.f,
                            ry + hud_dock::kRowH + 1.f, st);
        }
        const float name_max_x2 = std::max(80.f, hr.w - 8.f - (stage_box_w > 0.f ? stage_box_w : 0.f));
        std::string nm = fit_text(p.name, name_room);
        if (pr.name) {
            // Warm champagne-gold white highlights the local player at a glance vs cool silver-white partners.
            sui::set_label_color(pr.name, p.me ? 0xFFFFEBAAu : 0xFFC8DCF0u);
            fit_left_label(pr.name, 26.f, ry - 1.f, name_max_x2, ry + hud_dock::kRowH + 1.f, nm);
        }
        ry += hud_dock::kRowH;
    }

    const size_t n_footer = std::min(snap.footer.size(), hud_dock::kMaxFooterLines);
    if (g_hud.div_foot) {
        sui::set_visible(g_hud.div_foot, n_footer > 0);
        if (n_footer > 0)
            sui::set_area(g_hud.div_foot, {12.f, ry + 1.f, hr.w - 12.f, ry + 4.f});
    }
    if (n_footer > 0)
        ry += 5.f;
    for (size_t i = 0; i < hud_dock::kMaxFooterLines; ++i) {
        sui::Win fw = g_hud.footer[i];
        const bool vis = i < n_footer;
        if (fw)
            sui::set_visible(fw, vis);
        if (!vis || !fw)
            continue;
        const auto& fl = snap.footer[i];
        // Align Pack/footer text on the exact same left text axis (lx1 = 26) and right margin (hr.w - 12)
        // as CO-OP header, player names, and docked toast notifications.
        const float foot_room = std::max(80.f, hr.w - 58.f);
        std::string ft = fit_text(fl.text, foot_room);
        sui::set_label_color(fw, fl.color);
        fit_left_label(fw, 26.f, ry - 1.f, hr.w - 12.f, ry + hud_dock::kFooterH + 1.f, ft);
        ry += hud_dock::kFooterH;
    }

    if (!sui::visible(g_hud.root))
        sui::set_visible(g_hud.root, true);
    sui::bring_to_front(root, g_hud.root);
    g_hud.applied = snap;
    g_hud.last_sw = sw;
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_hud_want == snap)
        g_hud_dirty = false;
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

static bool toast_dismissed(const std::map<std::string, uint64_t>& dismiss_snap, const std::string& kind,
                            uint64_t seq)
{
    auto it = dismiss_snap.find(kind);
    return it != dismiss_snap.end() && seq <= it->second;
}

static void purge_dismissed_toasts(const std::map<std::string, uint64_t>& dismiss_snap)
{
    if (dismiss_snap.empty())
        return;
    for (size_t i = 0; i < g_toasts.size();) {
        if (toast_dismissed(dismiss_snap, g_toasts[i].kind, g_toasts[i].seq)) {
            remove(g_toasts[i]);
            g_toasts.erase(g_toasts.begin() + i);
        } else {
            i++;
        }
    }
    if (g_toasts.empty())
        g_last_anim_at = 0.0;
}

static sui::Win create_toast_panel(sui::Win root, const std::string& kind, float x, float y, float card_w, float card_h,
                                   const std::vector<std::string>& lines, float label_max, uint32_t font,
                                   std::vector<sui::Win>& out_labels)
{
    sui::Win w = nullptr;
    if (void* bg_drw = toast_bg_drawable(kind)) {
        w = sui::panel(root, {x, y, x + card_w, y + card_h}, bg_drw, true);
        if (w)
            sui::release(w); // root owns the sole reference (BUG-1025 panel_refs == 1)
    }
    if (!w) {
        char name[32];
        snprintf(name, sizeof name, "toast_%s", asset_kind(kind).c_str());
        w = sui::image_window(root, sui::fnv(name), sui::fnv("sporecoop"), x, y);
        if (w)
            sui::set_area(w, {x, y, x + card_w, y + card_h});
    }
    if (!w)
        return nullptr;
    sui::set_flag(w, sui::kFlagIgnoreMouse, true);
    sui::set_flag(w, sui::kFlagAlwaysInFront, true);
    if (void* ic_drw = toast_icon_drawable(kind)) {
        const float iy = std::floor((card_h - 20.f) * 0.5f);
        if (sui::Win ic = sui::panel(w, {10.f, iy, 30.f, iy + 20.f}, ic_drw, true))
            sui::release(ic); // owned solely by panel w
    }
    const uint32_t txt_col = kind == "danger" ? 0xFFFFECECu : 0xFFF4FAFFu;
    for (size_t li = 0; li < lines.size(); li++) {
        float y0 = lines.size() == 1 ? 0.f : (lines.size() == 2 ? (li == 0 ? 5.f : 26.f) : (4.f + (float)li * 20.f));
        float h = lines.size() == 1 ? card_h : (lines.size() == 2 ? 22.f : 22.f);
        // Align toast text on the exact same visual left rail (~41 px) as HUD header & player names:
        // UTFWin adds ~14 px internal left margin inside fitted label rects (BUG-0905), so lx1 = 26 matches HUD x1 = 26.
        const float lx1 = 26.f;
        const float max_x2 = card_w - 8.f;
        const float max_w = std::max(80.f, max_x2 - lx1);
        const float lw = std::min(max_w, std::max(24.f, notify_text::text_width_px(lines[li])));
        sui::Rect lr{lx1, y0, std::min(max_x2, lx1 + lw), y0 + h};
        if (sui::Win l = sui::label(w, lr, lines[li], font, txt_col, sui::kAlignLeft)) {
            sui::set_flag(l, sui::kFlagIgnoreMouse, true);
            out_labels.push_back(l);
        }
    }
    sui::bring_to_front(root, w);
    return w;
}

// outside the frame: build the queued panels
static void build(void*)
{
    std::deque<Pending> q;
    std::deque<Pending> refresh;
    std::map<std::string, uint64_t> dismiss_snap;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_build_queued = false;
        if (g_closed)
            return;
        if (!frames_running()) // a modal box (e.g. "game saved") holds the frames: later (tick)
            return;
        g_pending.take(q, refresh);
        dismiss_snap = g_pending.dismiss_seq;
        g_dismiss_pending = false;
    }
    sui::Win root = sui::main_window();
    if (root != g_root) { // another main window (should not happen): forget the old panels cleanly
        destroy_hud(false);
        drop_orphan_toasts();
        g_root = root;
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_hud_want.visible)
            g_hud_dirty = true;
    }
    if (!root)
        return;
    purge_dismissed_toasts(dismiss_snap);
    const double now = H->time_seconds();
    const bool can_answer = g_can_answer.load();
    const double total_cov = cover_snapshot(now).second;
    auto refresh_visible = [&](const std::string& text) -> bool {
        for (auto& t : g_toasts) {
            if (t.text == text && !toast_dismissed(dismiss_snap, t.kind, t.seq) &&
                t.timing.age(now, total_cov) < t.timing.life && !notify_text::expired(t.kind, can_answer)) {
                t.timing.refresh_live(now, total_cov);
                return true;
            }
        }
        return false;
    };
    auto to_build = resolve_build_batch(q, refresh, can_answer, refresh_visible);
    if (to_build.empty())
        return;
    float sw, sh;
    screen(sw, sh, root);
    const float card_w = card_width(sw);
    const float x_in = hud_dock::dock_x(sw, card_w, g_right_inset.load());
    const float label_max = std::max(120.f, card_w - 48.f);
    // Reserve UTFWin label border slack so wide Cyrillic/uppercase lines never clip at the right edge (BUG-2020)
    const float wrap_px = std::min(notify_text::kLinePx, std::max(90.f, label_max - 22.f));
    const int op = opacity_level();
    const bool covered_now = cover_snapshot(now).first;
    for (auto& item : to_build) {
        const std::string& text = item.text;
        const std::string& given = item.kind;
        std::string kind = given.empty() ? kind_of(text) : given;
        if (toast_dismissed(dismiss_snap, kind, item.seq))
            continue;
        if (notify_text::expired(given, can_answer))
            continue;
        if (refresh_visible(text))
            continue;
        const std::string grp = notify_text::replace_group(text, kind);
        size_t replace_idx = g_toasts.size();
        if (!grp.empty()) {
            for (size_t i = 0; i < g_toasts.size(); ++i) {
                if (g_toasts[i].group == grp) {
                    replace_idx = i;
                    break;
                }
            }
        }
        const uint32_t font = active_font();
        auto lines = lines_of(text, wrap_px);
        const float card_h = notify_text::card_height_px(lines.size());
        const double life_s = notify_text::life_of(kind, grp);
        if (replace_idx < g_toasts.size()) {
            const float keep_y = g_toasts[replace_idx].y;
            const float start_x = covered_now ? (sw + 10.f) : x_in;
            std::vector<sui::Win> labels;
            sui::Win w = create_toast_panel(root, kind, start_x, keep_y, card_w, card_h, lines, label_max, font, labels);
            if (!w) {
                g_failed++;
                continue;
            }
            sui::set_shade_color(w, ui_layout::toast_shade(op, covered_now ? 0.f : 1.f));
            remove(g_toasts[replace_idx]);
            Toast t;
            t.w = w;
            t.labels = std::move(labels);
            t.text = text;
            t.kind = kind;
            t.group = grp;
            t.seq = item.seq;
            const double created_at = H->time_seconds();
            t.timing.init(created_at - kIn, life_s, cover_snapshot(created_at).second);
            t.timing.slid_in = true;
            t.y = keep_y;
            t.h = card_h;
            g_toasts[replace_idx] = std::move(t);
            g_shown++;
            continue;
        }
        const size_t cap = max_visible_for_height(sh, is_urgent_kind(kind));
        while (g_toasts.size() >= cap) {
            // Prefer evicting the oldest routine card so active danger/vote/social_prompt alerts survive bursts.
            size_t victim = 0;
            for (size_t i = 0; i < g_toasts.size(); ++i) {
                if (!is_urgent_kind(g_toasts[i].kind)) {
                    victim = i;
                    break;
                }
            }
            remove(g_toasts[victim]);
            g_toasts.erase(g_toasts.begin() + victim);
        }
        const float y = top_of(g_toasts.size(), sh);
        const float start_x = covered_now ? (sw + 10.f) : (x_in + 36.f);
        std::vector<sui::Win> labels;
        sui::Win w = create_toast_panel(root, kind, start_x, y, card_w, card_h, lines, label_max, font, labels);
        if (!w) {
            g_failed++;
            continue;
        }
        sui::set_shade_color(w, ui_layout::toast_shade(op, 0.f));
        Toast t;
        t.w = w;
        t.labels = std::move(labels);
        t.text = text;
        t.kind = kind;
        t.group = grp;
        t.seq = item.seq;
        const double created_at = H->time_seconds();
        t.timing.init(created_at, life_s, cover_snapshot(created_at).second);
        t.y = y;
        t.h = card_h;
        g_toasts.push_back(std::move(t));
        g_shown++;
    }
}

// outside the frame: move and fade the panels smoothly
static void animate(void*)
{
    std::map<std::string, uint64_t> dismiss_snap;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_anim_queued = false;
        g_dismiss_pending = false;
        dismiss_snap = g_pending.dismiss_seq;
    }
    if (g_closed || !g_root || g_toasts.empty() || !frames_running()) {
        if (g_toasts.empty())
            g_last_anim_at = 0.0;
        return;
    }
    purge_dismissed_toasts(dismiss_snap);
    if (g_toasts.empty())
        return;
    float sw, sh;
    screen(sw, sh, g_root);
    double now = H->time_seconds();
    // BUG-1694 / BUG-1759: after a long load/freeze stall while toasts were already active, snap cards whose slide-in
    // window elapsed instead of sliding sluggishly or dying off-screen. Standalone toasts after idle reset g_last_anim_at.
    const double step = g_last_anim_at > 0.0 ? std::clamp(now - g_last_anim_at, 0.0, 1.0) : 0.0;
    const auto [covered, total_cov] = cover_snapshot(now);
    bool after_stall = !covered && g_last_anim_at > 0.0 && (now - g_last_anim_at) > 1.0;
    g_last_anim_at = now;
    if (covered) {
        g_covered_frames++;
        g_cover_slide = 0.f;
    } else if (g_cover_slide < 1.f) {
        g_cover_slide = std::min(1.f, g_cover_slide + (float)(step / kIn));
    }
    const float cover_ease = covered ? 0.f : (1.f - (float)std::pow(1.f - g_cover_slide, 3));
    const float card_w = card_width(sw);
    const float x_in = hud_dock::dock_x(sw, card_w, g_right_inset.load());
    const float x_out = sw + 10.f;
    const int op = opacity_level();
    for (size_t i = 0; i < g_toasts.size();) {
        Toast& t = g_toasts[i];
        const bool snapped = t.timing.apply_stall_snap(after_stall, now, total_cov);
        const double age = t.timing.age(now, total_cov);
        if (notify_text::expired(t.kind, g_can_answer.load(), age, t.timing.life + kOut)) {
            remove(t);
            g_toasts.erase(g_toasts.begin() + i);
            continue;
        }
        float k; // 0 = out/transparent, 1 = seated/visible (ease out / ease in)
        if (age < kIn) {
            k = snapped ? 1.f : (1.f - (float)std::pow(1.0 - std::max(0.0, age) / kIn, 3));
        } else if (age > t.timing.life) {
            k = 1.f - (float)std::pow(std::min(1.0, (age - t.timing.life) / kOut), 2);
        } else {
            k = 1.f;
            t.timing.slid_in = true;
        }
        if (k >= 0.99f)
            t.timing.slid_in = true;
        float want_y = top_of(i, sh);
        if (after_stall || want_y > t.y) {
            // Snap downward immediately when the HUD grows so cards never briefly overlap the HUD bottom.
            t.y = want_y;
        } else {
            t.y += (want_y - t.y) * 0.28f; // smoothly slide upward when a card above expires
            if (std::fabs(want_y - t.y) < 0.5f)
                t.y = want_y;
        }
        const float vis = std::clamp(k * cover_ease, 0.f, 1.f);
        const float x = covered ? x_out : (x_in + (1.f - vis) * 32.f);
        sui::set_area(t.w, {x, t.y, x + card_w, t.y + t.h});
        sui::set_shade_color(t.w, ui_layout::toast_shade(op, covered ? 0.f : vis));
        i++;
    }
    if (g_toasts.empty())
        g_last_anim_at = 0.0;
}

void init(const SkHost* host, SkMod*, std::function<uint32_t()> font, std::function<int()> glass_opacity)
{
    H = host;
    g_font = std::move(font);
    g_glass_opacity = std::move(glass_opacity);
    g_closed = false;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_cover.reset();
        g_hud_want = {};
        g_hud_dirty = false;
        g_hud_queued = false;
    }
    g_cover_slide = 1.f;
    g_covered_frames = 0;
}

void set_hud(const hud_dock::HudSnapshot& snap)
{
    bool post_hud = false;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_closed || !H)
            return;
        if (snap == g_hud_want)
            return;
        g_hud_want = snap;
        g_hud_dirty = true;
        if (!g_hud_queued && frames_running()) {
            g_hud_queued = true;
            post_hud = true;
        }
    }
    if (post_hud)
        H->run_outside_frame(sync_hud_task, nullptr);
}

bool enabled() { return g_enabled.load(std::memory_order_acquire); }

void set_enabled(bool on)
{
    g_enabled.store(on, std::memory_order_release);
}

void show(const std::string& text, const char* kind)
{
    bool post_build = false;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_closed || !H)
            return;
        const bool keep_critical = kind && (std::string_view(kind) == "vote" || std::string_view(kind) == "social_prompt");
        if (!g_enabled.load(std::memory_order_acquire) && !keep_critical)
            return;
        if (!g_pending.enqueue(text, kind, H->time_seconds()))
            return;
        if (!g_build_queued && frames_running()) {
            g_build_queued = true;
            post_build = true;
        }
    }
    if (post_build)
        H->run_outside_frame(build, nullptr); // UI windows are never built inside Present
}

void dismiss_kind(const char* kind)
{
    bool post_anim = false;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_closed || !H || !kind || !*kind)
            return;
        g_pending.dismiss_kind(kind);
        g_dismiss_pending = true;
        if (!g_anim_queued && frames_running()) {
            g_anim_queued = true;
            post_anim = true;
        }
    }
    if (post_anim)
        H->run_outside_frame(animate, nullptr);
}

void tick(double now, bool can_answer)
{
    g_can_answer = can_answer;
    g_last_frame = now;
    bool post_build = false, post_anim = false, post_hud = false;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_pending.has_work() && !g_build_queued) {
            g_build_queued = true;
            post_build = true;
        }
        if ((!g_toasts.empty() || g_dismiss_pending) && !g_anim_queued) {
            g_anim_queued = true;
            post_anim = true;
        }
        if (g_hud_dirty && !g_hud_queued) {
            g_hud_queued = true;
            post_hud = true;
        }
    }
    if (post_hud)
        H->run_outside_frame(sync_hud_task, nullptr);
    if (post_build)
        H->run_outside_frame(build, nullptr);
    if (post_anim)
        H->run_outside_frame(animate, nullptr);
}

void shutdown()
{
    {
        // BUG-1023: the waiting texts and the queued-task flags went on living: a build queued before the unload
        // rebuilt panels after it
        std::lock_guard<std::mutex> lk(g_mu);
        g_closed = true;
        g_pending.clear();
        g_cover.reset();
        g_hud_want = {};
        g_hud_dirty = false;
        g_build_queued = g_anim_queued = g_dismiss_pending = g_hud_queued = false;
    }
    for (auto& t : g_toasts)
        remove(t);
    g_toasts.clear();
    destroy_hud(true);
    release_assets();
    g_root = nullptr;
    g_screen_w.store(0.f, std::memory_order_relaxed);
    g_last_anim_at = 0.0;
    g_cover_slide = 1.f;
}

std::string status()
{
    bool covered_now = false;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        covered_now = g_cover.covered;
    }
    char b[160];
    snprintf(b, sizeof b, "notify: shown=%u failed=%u visible=%u covered=%d covered_frames=%u\n", g_shown, g_failed,
             (unsigned)g_toasts.size(), (int)covered_now, g_covered_frames);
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
