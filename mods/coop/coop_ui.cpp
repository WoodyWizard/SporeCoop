#include "coop_ui.h"
#include "diag_coop.h"
#include "trace.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <cstdio>
#include <map>

#include "adapters.h"
#include "adventure.h"
#include "modes.h"
#include "mouse.h"
#include "net/fixes.h"
#include "notify.h"
#include "net/protocol.h"
#include "net/udp.h"
#include "net/utf8.h"
#include "notify_text.h"
#include "sreport.h"
#include "space_ext.h"
#include "history.h"
#include "history_logic.h"
#include "civ_rivals.h"
#include "civ_wallet.h"
#include "creations.h"
#include "gamefixes.h"
#include "i18n.h"
#include "rivals.h"
#include "role_logic.h"
#include "settings.h"
#include "sporekit_game.hpp"
#include "sui.h"
#include "tooltip_wrap.h"
#include "typed_text.h"
#include "ui_layout.h"
#include "ui_theme.h"
#include "world.h"
#include "fixes.h"
#include "../../sporekit/display_logic.h"

namespace creations {
bool choice_starter_blocked(Kind k, int* out_cost = nullptr, int* out_max_abil = nullptr, bool* out_outfit = nullptr);
}

namespace coop_ui {

static uint32_t g_text_font;

using sui::Rect;
using sui::Win;

static const SkHost* H;
static SkMod* M;
static Api A;
static bool g_ok;      // Spore UI available
static uint32_t g_lang_rev = 0, g_lang_applied_rev = 0; // BUG-1575: live UI refresh on language change
// BUG-1572: mask host/peer IP addresses during vote auto-open and when streamer mode (Hide IP) is enabled
static bool g_hide_ip_fix = true;
COOP_FIX("ui.hide_ip", "BUG-1572", g_hide_ip_fix,
         "ui: mask host/peer IP addresses during vote auto-open and when streamer mode (Hide IP) is enabled");
static bool g_hide_ip = false;
static bool g_pending, g_dirty = true;
static double g_last_refresh;
static std::string g_status;
static uint32_t g_status_color = 0xFFFFD866;
static double g_status_until; // the status goes away then (0 = stays until the next session event)
bool g_status_fix = true;     // BUG-0104 (`coop.fix core.ui_status off`: the status of the last button stays)
COOP_FIX("core.ui_status", "BUG-0104", g_status_fix, "ui: the co-op window shows the session's status, not the last button's");
// BUG-0597: "Send my world" pressed in the main menu (no world loaded) or with nobody joined did nothing while
// the window said "Sending the world to everyone...": players read it as "solo does not start". The button is
// greyed out then and the lobby says why (a host can start or load a game alone, friends join any time and get
// the world by themselves).
// BUG-0598: a guest without own creations of the stage's kind saw "My cell: the world's own" with no arrows and
// no hint, and could not tell that a choice exists (a player asked where to pick the own creation). The row says
// whose it is ("the host's species") and how to get a choice (make one in an editor).
// BUG-1062: "Give 10 to <player>" (Space) and "Give to <player>" kept a fixed width (150 / 170 px): a caption wraps
// when it needs more than the width minus ~30 px (docs/08-ui.md#ui-text-width), so "Give 10 to Carol" showed on two
// lines cut by the button's frame. Now the give button (and in Space the jump button left of it) is as wide as its
// caption needs, growing to the left (BUG-1062).
// UIFX-8 (BUG-1518): BUG-1062's fit had no lower bound: a long partner name (24 wide letters) made the give button
// start left of the creation label's text, and a long star name pushed the jump button toward the window's left edge.
// On: the give button starts at kGiveMinX1 at the most, the jump button at kJumpMinX1, and a caption too wide for that
// is cut with "..." (the name part). Off (`coop.fix core.ui_give_clamp off`): 0.7.16.1
static bool g_give_clamp_fix = true;
COOP_FIX("core.ui_give_clamp", "BUG-1518", g_give_clamp_fix,
         "ui: the give and jump buttons keep clear of the creation label with long names (the name is cut with ...)");
static bool g_wallet_pick_fix = true;
COOP_FIX("civ.wallet_picker", "BUG-1970", g_wallet_pick_fix, "civ: keep the recipient picker usable on a walletless guest");
static bool g_cargo_amount_fix = true;
COOP_FIX("core.ui_cargo_amount", "BUG-1947", g_cargo_amount_fix, "ui: show the actual amount of spice on the Give button");
// BUG-2262 (W1B1-16, W1B1-14): yield auto-opened F9 behind interactive native modals and close F9 when History opens.
static bool g_modal_yield_fix = true;
COOP_FIX("ui.modal_yield", "BUG-2262", g_modal_yield_fix,
         "ui: yield auto-opened F9 behind interactive native modals and close F9 when Spore History opens");
static HistoryYieldState g_history_yield;
static bool g_f9_down;
static bool g_esc_close_fix = true;
COOP_FIX("core.ui_esc_close", "BUG-1591", g_esc_close_fix,
         "ui: Escape closes the open F9 co-op window without opening Spore's pause menu");
static volatile bool g_esc_close_pending;
static bool g_lb_down;      // the left mouse button in the last frame (the Co-op item during the menu intro)
static uint32_t g_lb_seen;  // mouse::clicks() handled (BUG-0145)
static double g_skip_since; // the Co-op item was clicked during the menu intro: open once it is over
static double g_intro_over; // when that intro was over
static bool g_f9_stage_reraise_fix = true;
COOP_FIX("ui.f9_stage_reraise", "BUG-2051", g_f9_stage_reraise_fix,
         "ui: re-raise open F9 co-op window to front across stage transitions");
bool g_log_msgs; // debug: log UI messages that reach our handlers

constexpr uint32_t kIdMenuButton = 0xC00F0001, kIdDialog = 0xC00F0100;
constexpr uint32_t kIdMainMenu = 0x0615A5FF, kIdShare = 0x0615B616;
constexpr uint32_t kDialogLayout = 0x34A6339E; // the game's account dialog (frame, logo, close)
constexpr uint32_t kGold = 0xFFFFCC4D, kWhite = 0xFFFFFFFF, kDim = 0xFF9DB8CC, kGreen = 0xFF8CF08C,
                   kCyan = 0xFF7AD4FF, kRed = 0xFFFF7A6A, kYellow = 0xFFFFD866, kOrange = 0xFFFF9A3C;
constexpr int kSpaceRows = 12;
constexpr int kRivalsRows = 12;
constexpr int kMaxChatLines = 7;
constexpr int kGalMaxCards = 12;
static bool g_space_page;     // the lobby shows the Space page instead
static bool g_rivals_page;    // the lobby shows the Rivals / Race page instead
static bool g_creations_page; // the lobby shows the visual Creations & Models Gallery instead
static bool g_mods_page;      // Cosmic Glass F9 Mods Manager page (accessible on Connect & Lobby)
static mods_layout::ModsViewState g_mods_view;
static mods_layout::ModsSnapshot g_mods_snap;
static mods_layout::ModsLayout g_mods_lo;
static int g_mods_total = 0;
static int g_mods_per_page = mods_layout::kMinRows;
static std::string g_mods_row_id[mods_layout::kMaxRows];
static std::string g_mods_row_name[mods_layout::kMaxRows];
static std::string g_mods_row_tip[mods_layout::kMaxRows];
static bool g_mods_row_enabled[mods_layout::kMaxRows];
static bool g_mods_row_toggleable[mods_layout::kMaxRows];
static int g_mods_row_status[mods_layout::kMaxRows];
static std::string g_mods_sel_id;
static std::vector<mods_layout::ModUiOption> g_mods_sel_opts;
static int g_mods_opt_page = 0;
static std::string g_mods_opt_page_mod_id;
static bool g_mods_compact_opts = false;
static std::string g_mods_status;
static uint32_t g_mods_status_color = kGreen;
static double g_mods_status_until = 0.0;
static double g_mods_snap_at = -10.0;
static bool g_mods_snap_have = false;
static Win g_hidden_menu_notice = nullptr; // Visual P0-1: hides OK-only offline notice on Galaxy menu while F9 is open
static uintptr_t g_hidden_menu_notice_vt = 0;
static uintptr_t g_menu_main_head = 0;
static uintptr_t g_menu_main_tail = 0;
static void* g_last_raised_modal = nullptr;
static void invalidate_mods_snap()
{
    g_mods_snap_have = false;
    g_mods_snap_at = -10.0;
}
static int g_gal_cat = 1;     // 0=Cells, 1=Creatures, 2=Spaceships, 3=Civ Models, 4=Outfits & Captains
static int g_gal_sub = 0;     // Civ design slot (0..12) or Outfit/Captain (0..1)
static int g_gal_first = 0;   // first card index on current Gallery page
static int g_gal_total = 0;   // filtered model count for safe paging
static std::string g_gal_status;
static uint32_t g_gal_status_color = kDim;
static int g_set_tab = ui_layout::kSetTabAll; // Settings category filter (default All)
static int g_glass_opacity = 1;               // 0=Light, 1=Medium, 2=Deep
static bool g_ui_anim = true;                 // smooth open fade animation
static ui_layout::FadeAnim g_fade;
static volatile int g_wheel_accum = 0;
static ui_layout::ShellMetrics g_shell = ui_layout::compute_shell(1440, 1080);
static uint8_t g_civ_reclaim_role = 0;  // BUG-2164: host-verified prior role reclaimable from None
static uint8_t g_civ_rejected_mask = 0; // BUG-2164: legacy-host rejected-role bitmask from None
static int g_lan_first;    // the first game on the network listed (pages of three, BUG-0183)
static int g_rec_first;    // BUG-0867: the first recent server listed (pages of three)
static bool g_host_pw_show, g_join_pw_show; // BUG-0867: password mask toggle on Host / Join steps
bool g_lan_pages_fix = true; // `coop.fix core.lan_pages off`: only the first three games, no "More" (BUG-0183)
COOP_FIX("core.lan_pages", "BUG-0183", g_lan_pages_fix, "ui: every network game is listed, with More pages");
// BUG-0874: native Spore-style tooltips on co-op window buttons after 0.8 s mouse rest
static bool g_tooltips_fix = true;
COOP_FIX("ui.tooltips", "BUG-0874", g_tooltips_fix, "ui: show Spore-style hover tooltips on co-op window buttons after 0.8 s rest");
// BUG-1584: whole-row hover and multi-line wrapped detailed tooltips for every setting row (0.35 s delay)
static bool g_settings_tooltips_fix = true;
COOP_FIX("ui.settings_tooltips", "BUG-1584", g_settings_tooltips_fix,
         "ui: whole-row hover and multi-line wrapped detailed tooltips for every setting row");
static constexpr double kTooltipDelay = 0.8;
static constexpr double kSettingTooltipDelay = 0.35;
static constexpr int kTipMaxLines = 8;
static bool is_setting_tip(const std::string& name)
{
    return name.rfind("set", 0) == 0 && name.size() > 3 && std::isdigit((unsigned char)name[3]);
}
static bool is_rivals_tip(const std::string& name)
{
    return (name.rfind("rrow", 0) == 0 && name.size() > 4 && std::isdigit((unsigned char)name[4])) ||
           (name.rfind("rbtn", 0) == 0 && name.size() > 4 && std::isdigit((unsigned char)name[4]));
}
static bool is_mods_row_tip(const std::string& name)
{
    return (name.rfind("modsel", 0) == 0 && name.size() > 6 && std::isdigit((unsigned char)name[6])) ||
           (name.rfind("modbtn", 0) == 0 && name.size() > 6 && std::isdigit((unsigned char)name[6]));
}
static bool is_mods_opt_tip(const std::string& name)
{
    return (name.rfind("modopt", 0) == 0 && name.size() > 6 && std::isdigit((unsigned char)name[6])) ||
           (name.rfind("modoptdec", 0) == 0 && name.size() > 9 && std::isdigit((unsigned char)name[9]));
}
static inline Rect to_sui_rect(const ui_layout::Box& b)
{
    return Rect{b.x1, b.y1, b.x2, b.y2};
}
static int g_tip_mx = -99999, g_tip_my = -99999;
static double g_tip_rest_since = 0;
static std::string g_tip_hover_btn, g_tip_shown_btn, g_tip_shown_text;
static bool g_tip_clicked = false;
static int g_space_first;  // the first row shown (pages of kSpaceRows rows)
static int g_space_total;  // cached row count for safe pager clamping
static int g_rivals_first; // the first row shown on the Rivals / Race page
static int g_rivals_total; // cached row count for safe pager clamping (BUG-1694)
static int g_rivals_last_stage = -1;
static int g_set_total;    // cached settings entry count for safe pager clamping

static const char* T(const char* en, const char* ru = nullptr) { return i18n::tr(en, ru); }

// ---------------- widgets with cached state ----------------
struct Cache {
    std::string text;
    uint32_t color = 0;
    int vis = -1;
    bool left = false; // left aligned label: the box is sized to the text (labels center their text)
    Rect box;
    int enabled = -1;
};
static std::map<Win, Cache> g_cache;
static int g_chat_scroll;            // chat lines scrolled up from the newest (BUG-0129)
static ChatWrapCache g_chat_wrap;    // BUG-2002: cached wrapped lines keyed by ChatState::revision + layout_fix
constexpr size_t kChatCols = 70;     // letter cells of a chat line (680 px)

// BUG-0904, BUG-0905, BUG-0908: labels center their text in their box (docs/08-ui.md), so a left-aligned label's box
// is fitted to the text's width; with one average glyph width the rows of a column started up to ~8 px apart, a
// caption overflowed its button and the lobby's Stage column touched the colour button. On: the advance of each glyph
// (each glyph's advance measured in game, docs/08-ui.md#ui-text-width), the short settings caption and a
// wider colour column. Off: the 0.7.12 pre-release layout.
static bool g_layout_fix = true;
COOP_FIX("core.ui_layout", "BUG-0905", g_layout_fix, "ui: labels fitted by the glyphs' widths, short Settings caption, room for the colour button");

// width of a text in the dialog font (+30: the box's margins), measured at 1080p
static float text_width(const std::string& t)
{
    if (!g_layout_fix) { // one average glyph width
        int n = 0;
        for (unsigned char ch : t)
            n += (ch & 0xC0) != 0x80;
        return n * 9.3f + 30;
    }
    return tooltip_wrap::measure(t) + 30.f;
}
float caption_width(const std::string& t) { return text_width(t) - 30; }

// BUG-1518: prefix + name, the name cut by whole UTF-8 code points and "..." added until the caption needs at most
// `room` px (its button's text borders included: +48). Strips trailing '.'/spaces so filenames never show "....".
static std::string cut_caption(const std::string& prefix, std::string name, float room)
{
    if (std::round(caption_width(prefix + name)) + 48 <= room)
        return prefix + name;
    while (!name.empty()) {
        size_t n = name.size() - 1;
        while (n > 0 && ((unsigned char)name[n] & 0xC0) == 0x80)
            n--; // the start of the last code point
        name.resize(n);
        std::string cand = name;
        mods_layout::strip_trailing_ellipsis_chars(cand);
        if (std::round(caption_width(prefix + cand + "...")) + 48 <= room) {
            name = std::move(cand);
            break;
        }
    }
    mods_layout::strip_trailing_ellipsis_chars(name);
    return prefix + name + "...";
}

// README pictures (coop.uistate demo <address> <real port> <shown port>): the window shows a documentation address
// instead of the PC's own and the default port instead of a test lane's; nothing else changes
static std::string g_demo_addr, g_demo_from, g_demo_to;

std::string demo_text(std::string t)
{
    if (g_demo_from.empty() || g_demo_from == g_demo_to)
        return t;
    for (const char* pre : {"port ", ":", "порт "}) {
        std::string a = pre + g_demo_from, b = pre + g_demo_to;
        for (size_t at = t.find(a); at != std::string::npos; at = t.find(a, at + b.size()))
            if (at + a.size() == t.size() || !isdigit((unsigned char)t[at + a.size()]))
                t.replace(at, a.size(), b);
    }
    return t;
}

// Visual P1-5: Spore's dialog font draws '|' at ~12 px advance vs 5 px in tooltip_wrap's ASCII table;
// calibrating fit() keeps pipe-separated metadata aligned on the exact same left axis as plain labels.
static float fit_width(const std::string& t)
{
    float w = text_width(t);
    if (g_layout_fix) {
        for (char ch : t)
            if (ch == '|')
                w += 7.f;
    }
    return w;
}

// Visual V2-P1-2: trim a left-aligned label so fit_width(s) <= box_w, preserving fit()'s 30 px centering
// margin so clamped labels never jut left past sibling lines or wrap/clip borders.
static std::string trim_left_label(std::string s, float box_w)
{
    if (fit_width(s) <= box_w)
        return s;
    while (!s.empty()) {
        size_t n = s.size() - 1;
        while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80)
            n--;
        s.resize(n);
        std::string cand = s;
        mods_layout::strip_trailing_ellipsis_chars(cand);
        if (fit_width(cand + "...") <= box_w) {
            s = std::move(cand);
            break;
        }
    }
    mods_layout::strip_trailing_ellipsis_chars(s);
    return s + "...";
}

static void fit(Win w, const Cache& c)
{
    Rect r = c.box;
    r.x2 = std::min(r.x2, r.x1 + fit_width(c.text));
    sui::set_area(w, r);
}

static void text(Win w, const std::string& t0)
{
    if (!w)
        return;
    const std::string t = demo_text(t0);
    auto& c = g_cache[w];
    if (c.text != t) {
        c.text = t;
        sui::set_caption(w, t);
        if (c.left)
            fit(w, c);
    }
}
static void color(Win w, uint32_t argb)
{
    if (!w)
        return;
    auto& c = g_cache[w];
    if (c.color != argb) {
        c.color = argb;
        sui::set_label_color(w, argb);
    }
}
static void enable(Win w, bool on)
{
    if (!w)
        return;
    auto& c = g_cache[w];
    if (c.enabled != (int)on) {
        c.enabled = on;
        sui::set_enabled(w, on);
    }
}
static void show(Win w, bool on)
{
    if (!w)
        return;
    auto& c = g_cache[w];
    if (c.vis != (int)on) {
        c.vis = on;
        sui::set_visible(w, on);
    }
}

// ---------------- main menu item ----------------
static Win g_menu_btn, g_menu_parent;
// BUG-0163: the item is a child of the galaxy menu window, which the game frees when it leaves the
// menu; the pointer was dropped only by the next refresh (up to 1 s later), and a click meanwhile
// made a virtual call on the freed item. It goes as soon as the mode is not the menu.
// `coop.fix core.menu_drop off` = the old behaviour (tests).
bool g_menu_drop_fix = true;
bool g_recenter_fix = true;
COOP_FIX_UNSAFE("core.menu_drop", "BUG-0163", g_menu_drop_fix, "ui: the galaxy menu's Co-op item pointer goes with the menu");
COOP_FIX("core.window_recenter", "BUG-0113", g_recenter_fix, "ui: the co-op window is placed again after a resolution change");

// The window is centred on the screen it opens on (BUG-0113: it is kept for the whole run, and was
// centred once; after a smaller resolution in the options its bottom row was off the screen).
// BUG-1759: prefer UTFWin's real_area(main_window()) and compact the footer when viewport height < kH (e.g. 800x600).
static int g_placed_w = -1, g_placed_h = -1;
static bool g_compact_footer = false;
static void apply_shell_layout();
static void apply_fade_shade(double now);
static void place_window(Win root)
{
    int iw = 0, ih = 0;
    if (H)
        H->screen_size(&iw, &ih);
    float sw_f = 0.f, sh_f = 0.f;
    if (Win main = sui::main_window()) {
        Rect mr = sui::real_area(main);
        if (mr.w() < 100.f || mr.h() < 100.f)
            mr = sui::area(main);
        if (mr.w() >= 100.f && mr.h() >= 100.f) {
            sw_f = mr.w();
            sh_f = mr.h();
        }
    }
    if (sw_f >= 100.f && sh_f >= 100.f && iw >= 100 && ih >= 100) {
        // BUG-0113 / BUG-1759: honor whichever is smaller so both virtual-UI narrow views and
        // Renderer_SetVideoMode downscales (where UTFWin real_area lags behind) fit inside the screen.
        sw_f = std::min(sw_f, (float)iw);
        sh_f = std::min(sh_f, (float)ih);
    } else if (sw_f < 100.f || sh_f < 100.f) {
        sw_f = (float)iw;
        sh_f = (float)ih;
    }
    int sw = (int)std::round(sw_f), sh = (int)std::round(sh_f);
    if (sw <= 0 || sh <= 0 || (sw == g_placed_w && sh == g_placed_h))
        return;
    g_placed_w = sw;
    g_placed_h = sh;
    g_shell = ui_layout::compute_shell(sw, sh);
    g_compact_footer = g_shell.compact;
    // Visual P1-10: snap scrim/shell fade to 100% on resolution switches so backdrop never lags mid-fade.
    g_fade.snap();
    // Fullscreen overlay root: scrim covers entire viewport, Cosmic Glass shell floats centered inside it.
    sui::set_area(root, Rect{0.f, 0.f, (float)sw, (float)sh});
    apply_shell_layout();
    apply_fade_shade(H ? H->time_seconds() : 0.0);
    g_dirty = true;
}
static bool in_menu() { return A.mode && A.mode() == modes::kMenu; }
static void* g_menu_drawable;
static Win g_menu_drawable_for; // the menu window the drawable was made for

static void on_menu_click() { open(true); }

static void ensure_menu_button()
{
    Win root = sui::main_window();
    Win menu = A.mode && A.mode() == modes::kMenu ? sui::find(root, kIdMainMenu) : nullptr;
    if (!menu) {
        g_menu_btn = g_menu_parent = nullptr;
        return;
    }
    if (g_menu_btn && g_menu_parent == menu)
        return;
    Win share = sui::find(menu, kIdShare);
    if (!share)
        return;
    // a stale item from before a hot reload: remove it, a fresh one gets our handler
    if (Win old = sui::find(menu, kIdMenuButton))
        sui::remove_child(menu, old);
    Rect a = sui::area(share);
    float dy = 95; // below "Galactic Adventures"
    Rect r{a.x1, a.y1 + dy, a.x2, a.y2 + dy};
    // built detached and added to the menu last: changing the drawable of a window that is already
    // in the galaxy menu made the game render its planet view synchronously from here (outside the
    // frame), and DXVK deadlocked the main thread right after a stage was left (frames stopped)
    Win b = sui::button_like(nullptr, share, r, T("Co-op"));
    if (!b)
        return;
    sui::set_ids(b, kIdMenuButton, kIdMenuButton);
    // a fresh drawable for every galaxy menu: it is a copy of the "Share" button's drawable (its
    // images and current state), and the copy from an earlier menu, set on the new button after a
    // few stage switches, hung the main thread inside SetDrawable (a render from the planet view
    // waiting in DXVK, docs/known-issues.md history). The old one stays with the old button.
    if (g_menu_drawable_for != menu) {
        g_menu_drawable = nullptr;
        g_menu_drawable_for = menu;
    }
    if (!g_menu_drawable) {
        void* icon = sui::image(sui::fnv("coop_icon"), 0x2F7D0004, sui::fnv("sporecoop"));
        g_menu_drawable = sui::std_drawable_with_icon(sui::drawable(share), icon);
        if (!icon)
            H->log(M, SK_WARN, "ui: coop_icon not found (Data/SporeCoop.package missing?)");
        else if (sui::g_release_fix)
            sui::release(icon); // BUG-1025: GetImage's reference is ours; the drawable's slots took their own
    }
    if (g_menu_drawable) {
        sui::set_drawable(b, g_menu_drawable);
        if (sui::g_release_fix && sui::refs(g_menu_drawable) >= 2)
            sui::release(g_menu_drawable); // BUG-1759: b holds its own ref; release ours if ctor started at >= 1
        g_menu_drawable = nullptr;
    }
    sui::add_child(menu, b);
    if (sui::g_release_fix)
        sui::release(b); // BUG-1759: menu holds its own ref (add_child); release ours from button_like()
    sui::add_handler(b, [](Win, const sui::Msg& m) {
        if (g_log_msgs && m.type != 8 && m.type != 0xC && m.type != 0xD)
            H->log(M, SK_DEBUG, "ui msg 0x%X src=%p %08X %08X %08X %08X", m.type, m.source, m.a, m.b, m.c, m.d);
        if (sui::is_click(m)) {
            on_menu_click();
            return true;
        }
        return false;
    });
    g_menu_btn = b;
    g_menu_parent = menu;
    // the version under the item: a player's screenshot of the menu tells which SporeCoop runs
    if (Win old = sui::find(menu, kIdMenuButton + 1))
        sui::remove_child(menu, old);
    if (A.version_line) {
        std::string v = A.version_line();
        v = v.substr(0, v.find("  -  "));
        if (Win l = sui::label(menu, {r.x1 + 6, r.y2 - 4, r.x2 + 90, r.y2 + 14}, v, sui::font(share), kDim,
                               sui::kAlignLeft)) {
            sui::set_ids(l, kIdMenuButton + 1, 0);
            if (sui::g_release_fix)
                sui::release(l); // BUG-1025: the menu holds it, the mod keeps no pointer (found by its id next time)
        }
    }
    H->log(M, SK_INFO, "ui: co-op item added to the main menu");
}

// ---------------- dialog ----------------
// The connect steps (0.7.12 F1, docs/08-ui.md#ui-window-steps): the name (first start only), Host or Join, then
// the Host page or the Join page. The lobby replaces them while a session runs (role != 0); a session that ends
// leaves the window on the page of its role (a guest: Join, a host: Host).
enum Step { kStepName, kStepChoose, kStepHost, kStepJoin };
static int g_step = kStepChoose;
static bool g_settings_page;  // the lobby shows the session settings instead
static uint32_t g_test_color;  // tests / layout shots (coop.uistate color <argb>): the colour of rows without one
static int g_set_first;       // the first settings entry shown (pages of kSetRows)
static std::string g_set_line; // the settings page's answer line (a refused change, a setting's help)
static uint32_t g_set_line_color = kDim;
// BUG-0765: the first start asks for the player's name (owner 2026-11-08: typed, no Steam / GOG name); off: the
// window opens on the Host / Join step with "Player"
static bool g_name_first_fix = true;
COOP_FIX("core.ui_name_first", "BUG-0765", g_name_first_fix, "ui: the first start of the co-op window asks for the player's name");
constexpr int kSetRows = 13;

struct Dialog {
    Win root = nullptr, layer = nullptr;
    uint32_t font_body = 0, font_button = 0;
    Win like_button = nullptr; // borrowed only for text borders / button template
    // Cosmic Glass chrome panels (NOT in g_cache so widgets_state() checks real controls only)
    Win bg_scrim = nullptr, bg_shell = nullptr, bg_hdr_div = nullptr, bg_foot_div = nullptr;
    Win bg_connect_card = nullptr, bg_players_card = nullptr, bg_chat_card = nullptr;
    Win bg_creation_card = nullptr, bg_spot_frame = nullptr, bg_actions_card = nullptr;
    Win bg_gal_card = nullptr, bg_set_card = nullptr, bg_space_card = nullptr, bg_rivals_card = nullptr;
    Win bg_mods_card = nullptr, bg_mods_search = nullptr, bg_mods_detail = nullptr, bg_mods_opts_div = nullptr;
    Win bg_name_input = nullptr, bg_port_input = nullptr, bg_hostpw_input = nullptr;
    Win bg_addr_input = nullptr, bg_joinpw_input = nullptr, bg_chat_input = nullptr, bg_gal_search = nullptr;
    Win close_btn = nullptr;
    Win tab_lobby = nullptr, creations_btn = nullptr, mods_tab = nullptr; // top navigation bar tabs (paired with settings/rivals/space)
    Win subtitle = nullptr;
    Win version = nullptr, report_btn = nullptr; // every page: the version line, "Report a problem"
    // connect steps: every widget belongs to one step (status / update / back are shared, shown by refresh)
    std::vector<Win> page_name, page_choose, page_host, page_join;
    Win name_hdr = nullptr, name_desc1 = nullptr, name_desc2 = nullptr, name_lbl = nullptr;
    Win choose_hdr = nullptr, rename_btn = nullptr, gohost_btn = nullptr, gojoin_btn = nullptr;
    Win choose_host_sub = nullptr, choose_join_sub = nullptr, choose_req = nullptr;
    Win host_title = nullptr, port_lbl = nullptr, port_hint = nullptr, host_net1 = nullptr, host_net2 = nullptr;
    Win join_title = nullptr, join_or_lbl = nullptr, addr_lbl = nullptr, join_ip_hint = nullptr;
    Win name_edit = nullptr, name_ok = nullptr, me_line = nullptr, back_btn = nullptr, saves_btn = nullptr;
    Win addr_edit = nullptr, port_edit = nullptr, join_btn = nullptr, host_btn = nullptr;
    Win host_pw_lbl = nullptr, host_pw_edit = nullptr, host_pw_eye = nullptr; // BUG-0867
    Win join_pw_lbl = nullptr, join_pw_edit = nullptr, join_pw_eye = nullptr; // BUG-0867
    Win lan_hdr = nullptr, host_lan_note = nullptr, host_hint = nullptr, status = nullptr, update_btn = nullptr;
    Win lan_rows[3] = {};
    std::string lan_addr[3];
    bool lan_locked[3] = {}; // BUG-0867
    Win lan_more = nullptr; // BUG-0183: the next three games on the network
    Win rec_hdr = nullptr, rec_more = nullptr; // BUG-0867: persisted recent servers list
    Win rec_rows[3] = {};
    std::string rec_addr[3];
    Win tip_bg = nullptr;        // opaque dark backing inset inside tip_win so underlying rows/buttons never bleed through
    Win tip_win = nullptr;       // BUG-0874: native Spore-style hover tooltip overlay
    Win tip_lines[kTipMaxLines] = {}; // BUG-1584: child line labels for multi-line wrapped tooltips
    void* tip_drawable = nullptr;
    // lobby page
    std::vector<Win> page_lobby;
    Win session = nullptr, address = nullptr, world = nullptr, chat_edit = nullptr, send_btn = nullptr;
    Win col_player_hdr = nullptr, col_color_hdr = nullptr, col_ping_hdr = nullptr, col_ready_hdr = nullptr;
    Win chat_hdr = nullptr, spot_hdr = nullptr;
    Win spot_thumb = nullptr;
    void* spot_thumb_drw = nullptr;
    Win browse_models_btn = nullptr;
    Win ready_btn = nullptr, vote_reject_btn = nullptr, share_btn = nullptr, share_more = nullptr, leave_btn = nullptr,
        ask_btn = nullptr, settings_btn = nullptr;
    Win civ_send_btn = nullptr, civ_send_next = nullptr; // GD-39: Civ Together own-money $500 transfer
    Win rask = nullptr, rsend = nullptr, rnosend = nullptr; // a guest asked for its report (F4, BUG-0767)
    Win rline = nullptr;                                     // the host: the answers while a round runs
    Win row_name[4] = {}, row_color[4] = {}, row_swatch[4] = {}, row_stage[4] = {}, row_ping[4] = {}, row_ready[4] = {};
    Win color_btn = nullptr; // F2: ">" next to the own colour: the next colour
    Win stage_hdr = nullptr;  // the Stage column's header (moved with the column, BUG-0908)
    Win chat_lines[kMaxChatLines] = {};
    Win chat_up = nullptr, chat_down = nullptr;
    Win creation = nullptr, creation_prev = nullptr, creation_next = nullptr, give_btn = nullptr, give_next = nullptr, jump_btn = nullptr;
    Win creation_up = nullptr, cup_prev = nullptr, cup_next = nullptr; // BUG-1403: the creature row above the role row
    Win space_btn = nullptr;   // lobby -> the Space page (Space stage only)
    Win rivals_btn = nullptr;  // lobby -> the Rivals / Race page (WP-R1, BUG-0794)
    Win vote_mode_btn = nullptr; // stage transition vote: next stage Together/Rivals toggle (host)
    Win lineage_btn = nullptr; // BUG-1477: a guest's consent box "my old cells as wild species" (Cell, setting on)
    // Visual Creations & Models Gallery page
    std::vector<Win> page_creations;
    Win gal_cat_btn[5] = {};
    Win gal_search_lbl = nullptr, gal_search = nullptr;
    Win gal_sub_prev = nullptr, gal_sub_lbl = nullptr, gal_sub_next = nullptr, gal_status = nullptr, gal_empty = nullptr;
    Win gal_card[kGalMaxCards] = {};
    Win gal_thumb[kGalMaxCards] = {};
    void* gal_thumb_drw[kGalMaxCards] = {};
    Win gal_name[kGalMaxCards] = {};
    Win gal_badge[kGalMaxCards] = {};
    ModelEntry gal_slot_item[kGalMaxCards];
    bool gal_slot_valid[kGalMaxCards] = {};
    Win gal_back = nullptr, gal_prev = nullptr, gal_pageno = nullptr, gal_next = nullptr;
    // settings page: group headers and the rows of settings_core.h kDefs, a value button and a scope tag each
    std::vector<Win> page_settings;
    Win set_title = nullptr, set_note = nullptr, set_line = nullptr, set_back = nullptr, set_prev = nullptr,
        set_next = nullptr, set_pageno = nullptr;
    Win set_tab_btn[ui_layout::kSetTabCount] = {};
    Win preset_lbl = nullptr;
    Win preset_btn[ui_layout::kPresetCount] = {};
    Win preset_reset_btn = nullptr;
    Win set_label[kSetRows] = {}, set_btn[kSetRows] = {}, set_tag[kSetRows] = {};
    int set_id[kSetRows] = {}; // the setting of each row now (-1: a group header or nothing)
    // Settings / Co-op Saved Worlds / Mod Options dropdown overlay (GitHub #227 & saved slot picker)
    static constexpr int kDropdownMax = 10;
    Win dd_catch = nullptr, dd_bg = nullptr;
    Win dd_opt[kDropdownMax] = {};
    int dd_vals[kDropdownMax] = {};
    uint8_t dd_adv_sources[kDropdownMax] = {};
    std::vector<SavedWorld> dd_worlds;
    std::string dd_mod_id, dd_mod_opt_key;
    mods_layout::ModUiOption dd_mod_opt_snap;
    Win dd_mod_opt_anchor = nullptr;
    int dd_mod_opt_page = 0;
    int dd_game0_idx = -1;
    int dd_count = 0;
    // Cosmic Glass Mods Manager page (mods/coop/ui_mods_layout.h)
    std::vector<Win> page_mods;
    Win mods_back = nullptr, mods_search_lbl = nullptr, mods_search = nullptr, mods_search_ph = nullptr;
    Win mods_filter[mods_layout::kFilterCount] = {};
    Win mods_empty_title = nullptr, mods_empty_sub = nullptr;
    Win mods_row_btn[mods_layout::kMaxRows] = {};
    Win mods_name[mods_layout::kMaxRows] = {};
    Win mods_badge[mods_layout::kMaxRows] = {};
    Win mods_act_btn[mods_layout::kMaxRows] = {};
    Win mods_detail_title = nullptr, mods_detail_meta = nullptr, mods_detail_meta_sub = nullptr;
    Win mods_detail_desc_lines[mods_layout::kMaxDescLines] = {};
    Win mods_peers_hdr = nullptr;
    Win mods_peers[mods_layout::kMaxDetailPeers] = {};
    Win mods_opts_hdr = nullptr, mods_opt_prev = nullptr, mods_opt_page = nullptr, mods_opt_next = nullptr;
    Win mods_opt_lbl[mods_layout::kMaxDetailOpts] = {};
    Win mods_opt_dec[mods_layout::kMaxDetailOpts] = {};
    Win mods_opt_val[mods_layout::kMaxDetailOpts] = {};
    Win mods_opt_btn[mods_layout::kMaxDetailOpts] = {};
    Win mods_compact_opts = nullptr;
    Win mods_mem_lbl = nullptr, mods_status_lbl = nullptr, mods_policy_btn = nullptr, mods_rescan_btn = nullptr,
        mods_copy_btn = nullptr, mods_folder_btn = nullptr;
    Win mods_prev = nullptr, mods_pageno = nullptr, mods_next = nullptr;
    // Space page: the rows of the space features (space_ext.h)
    std::vector<Win> page_space;
    Win space_title = nullptr, space_back = nullptr, space_prev = nullptr, space_next = nullptr, space_pageno = nullptr;
    Win space_text[kSpaceRows] = {}, space_button[kSpaceRows] = {};
    std::function<void()> space_action[kSpaceRows];
    // Rivals / Race page: stage modes, relations, influence, race progress, draft, chronicle (rivals.h, BUG-0794)
    std::vector<Win> page_rivals;
    Win rivals_title = nullptr, rivals_back = nullptr, rivals_prev = nullptr, rivals_next = nullptr, rivals_pageno = nullptr;
    Win rivals_text[kRivalsRows] = {}, rivals_button[kRivalsRows] = {};
    history::StartingPathPicker path_picker;
    std::function<void()> rivals_action[kRivalsRows];
    std::string rivals_tip[kRivalsRows]; // BUG-1694: whole-row tooltips for both Host and Guest
    // Cached dynamic layout coordinates computed from g_shell in apply_shell_layout()
    Rect bg_connect_rects[4] = {};
    Rect back_btn_rects[4] = {};
    float lob_players_w = 680.f;
    float lob_color_x1 = 280.f, lob_color_btn_x1 = 318.f, lob_stage_x1 = 362.f;
    float lob_row_y0 = 166.f, lob_row_pitch = 28.f;
    float lob_chat_wrap_w = 630.f;
    float lob_chat_x1 = 40.f, lob_chat_x2 = 680.f, lob_chat_ey1 = 466.f, lob_chat_ey2 = 498.f,
          lob_send_by1 = 462.f, lob_send_by2 = 502.f;
    int lob_chat_max_lines = 4;
    float lob_spot_x1 = 40.f, lob_spot_x2 = 720.f, lob_spot_by = 430.f, lob_spot_bh = 30.f;
    float lob_act_x1 = 40.f, lob_act_x2 = 720.f;
    float lob_act_row1_y = 510.f, lob_act_row2_y = 510.f, lob_act_ctx1_y = 558.f, lob_act_ctx2_y = 558.f,
          lob_act_leave_y = 510.f, lob_act_bh = 36.f;
    float lob_compact_by1 = 0.f;
    float set_hdr_x1 = 40.f, set_label_x1 = 56.f, set_btn_x2 = 584.f, set_top_y = 104.f, set_note_y = 136.f;
    float set_rows_bot = 520.f;
    bool set_tabs_two_rows = false;
    float sr_x1 = 40.f, sr_x2 = 720.f;
    // BUG-1760: static labels & Lobby column headers refreshed on live language switch
    struct StaticLabel {
        Win w = nullptr;
        std::function<std::string()> text_fn;
    };
    std::vector<StaticLabel> static_labels;
};
static Dialog D;
static DialogState g_dialog{[] {
    if (D.root)
        sui::set_edit_text(D.name_edit, A.name());
}};
enum class ShareBtnMode { SendWorld, JoinAdventure, StartNow, ContinueWorld };
static ShareBtnMode g_share_mode = ShareBtnMode::SendWorld;

static void set_rect(Win w, const Rect& r)
{
    if (!w)
        return;
    Rect cur = sui::area(w);
    if (std::abs(cur.x1 - r.x1) > 0.5f || std::abs(cur.y1 - r.y1) > 0.5f ||
        std::abs(cur.x2 - r.x2) > 0.5f || std::abs(cur.y2 - r.y2) > 0.5f)
        sui::set_area(w, r);
    auto it = g_cache.find(w);
    if (it != g_cache.end()) {
        it->second.box = r;
        if (it->second.left)
            fit(w, it->second);
    }
}

static void set_panel_rect(Win w, const Rect& r)
{
    if (!w)
        return;
    Rect cur = sui::area(w);
    if (std::abs(cur.x1 - r.x1) > 0.5f || std::abs(cur.y1 - r.y1) > 0.5f ||
        std::abs(cur.x2 - r.x2) > 0.5f || std::abs(cur.y2 - r.y2) > 0.5f)
        sui::set_area(w, r);
}

static void show_panel(Win w, bool on)
{
    if (w && sui::visible(w) != on)
        sui::set_visible(w, on);
}

static void apply_fade_shade(double now)
{
    if (!D.root)
        return;
    const float p = g_fade.progress(now);
    if (D.bg_scrim)
        sui::set_shade_color(D.bg_scrim, ui_layout::scrim_shade(g_glass_opacity, p));
    if (D.bg_shell)
        sui::set_shade_color(D.bg_shell, ui_layout::shell_shade(g_glass_opacity, p));
}

static void layout_chat_send_row()
{
    if (!D.send_btn || !D.chat_edit)
        return;
    const float send_w = std::min(196.f, std::max(122.f, std::round(caption_width(T("Send")) + 62.f)));
    const float sx1 = D.lob_chat_x2 - send_w;
    const float pad = g_shell.two_col ? 4.f : 3.f;
    const float gap = g_shell.two_col ? 12.f : 9.f;
    Rect cer{D.lob_chat_x1 + pad, D.lob_chat_ey1, sx1 - gap, D.lob_chat_ey2};
    set_panel_rect(D.bg_chat_input, {cer.x1 - pad, cer.y1 - (g_shell.two_col ? 3.f : 2.f),
                                     cer.x2 + pad, cer.y2 + (g_shell.two_col ? 3.f : 2.f)});
    set_rect(D.chat_edit, cer);
    set_rect(D.send_btn, {sx1, D.lob_send_by1, D.lob_chat_x2, D.lob_send_by2});
}

static void apply_shell_layout()
{
    if (!D.root)
        return;
    const auto& sh = g_shell;
    const bool c = sh.compact;
    const float bx1 = sh.body.x1, by1 = sh.body.y1, bx2 = sh.body.x2, by2 = sh.body.y2;

    // Chrome panels
    set_panel_rect(D.bg_scrim, {0.f, 0.f, sh.sw, sh.sh});
    set_panel_rect(D.bg_shell, {sh.shell.x1, sh.shell.y1, sh.shell.x2, sh.shell.y2});
    set_panel_rect(D.bg_hdr_div, {sh.header.x1, sh.header.y2 + 2.f, sh.header.x2, sh.header.y2 + 5.f});
    set_panel_rect(D.bg_foot_div, {sh.footer.x1, sh.footer.y1 - 5.f, sh.footer.x2, sh.footer.y1 - 2.f});

    // Header
    const float close_sz = c ? 30.f : 34.f;
    const float hy_mid = sh.header.y1 + sh.header.h() * 0.5f;
    set_rect(D.close_btn, {sh.header.x2 - close_sz, std::floor(hy_mid - close_sz * 0.5f),
                           sh.header.x2, std::floor(hy_mid + close_sz * 0.5f)});
    set_rect(D.subtitle, {sh.header.x1, std::floor(hy_mid - 14.f), sh.header.x2 - close_sz - 10.f,
                          std::floor(hy_mid + 14.f)});

    // Footer (report_btn width is refreshed in refresh_static_labels to preserve EN 210px / RU widened contract)
    const float fy_mid = sh.footer.y1 + sh.footer.h() * 0.5f;
    const float rep_h = c ? 30.f : 34.f;
    float rep_w = 210.f;
    if (D.report_btn) {
        Rect cur = sui::area(D.report_btn);
        if (cur.w() >= 200.f)
            rep_w = cur.w();
    }
    set_rect(D.report_btn, {sh.footer.x2 - rep_w, std::floor(fy_mid - rep_h * 0.5f),
                            sh.footer.x2, std::floor(fy_mid + rep_h * 0.5f)});
    set_rect(D.version, {sh.footer.x1, std::floor(fy_mid - 11.f), sh.footer.x2 - rep_w - 12.f,
                         std::floor(fy_mid + 11.f)});

    // ---- Connect Steps (snug vertically-centered Cosmic Glass cards per step) ----
    const float cw = std::min(sh.body.w(), 820.f);
    const float cx1 = std::floor(bx1 + (sh.body.w() - cw) * 0.5f);
    const float cx2 = cx1 + cw;
    const float cy1 = by1;
    const float cy2 = by2 - (c ? 36.f : 42.f);
    const float avail_ch = cy2 - cy1;
    const float cpad = c ? 18.f : 28.f;
    const float ix1 = cx1 + cpad, ix2 = cx2 - cpad, iw = ix2 - ix1;
    auto centered_card = [&](float want_h) -> Rect {
        float h = std::min(avail_ch, want_h);
        float y1 = std::floor(cy1 + (avail_ch - h) * 0.46f);
        return {cx1, y1, cx2, y1 + h};
    };
    D.bg_connect_rects[0] = centered_card(c ? 204.f : 238.f); // kStepName
    D.bg_connect_rects[1] = centered_card(c ? 330.f : 352.f); // kStepChoose
    D.bg_connect_rects[2] = centered_card(c ? 316.f : 348.f); // kStepHost
    D.bg_connect_rects[3] = {cx1, cy1, cx2, cy2};             // kStepJoin (full height for LAN + recent lists)
    set_panel_rect(D.bg_connect_card, D.bg_connect_rects[g_step]);
    set_rect(D.status, {cx1 + 4.f, cy2 + 6.f, cx2 - 170.f, by2});
    set_rect(D.update_btn, {cx2 - 160.f, cy2 + 4.f, cx2, by2});
    for (int s = 0; s < 4; s++)
        D.back_btn_rects[s] = {ix1, D.bg_connect_rects[s].y1 + 14.f, ix1 + 144.f, D.bg_connect_rects[s].y1 + 46.f};
    set_rect(D.back_btn, D.back_btn_rects[g_step]);

    // Step 1: Name
    {
        const float y0 = D.bg_connect_rects[0].y1 + (c ? 22.f : 36.f);
        set_rect(D.name_hdr, {ix1, y0, ix2, y0 + 28.f});
        set_rect(D.name_desc1, {ix1, y0 + 38.f, ix2, y0 + 64.f});
        set_rect(D.name_desc2, {ix1, y0 + 66.f, ix2, y0 + 92.f});
        set_rect(D.name_lbl, {ix1, y0 + 118.f, ix1 + 185.f, y0 + 146.f});
        Rect er{ix1 + 190.f, y0 + 114.f, ix2 - 196.f, y0 + 146.f};
        set_panel_rect(D.bg_name_input, {er.x1 - 4.f, er.y1 - 3.f, er.x2 + 4.f, er.y2 + 3.f});
        set_rect(D.name_edit, er);
        set_rect(D.name_ok, {ix2 - 180.f, y0 + 110.f, ix2, y0 + 150.f});
    }
    // Step 2: Choose
    {
        const float y0 = D.bg_connect_rects[1].y1 + (c ? 18.f : 28.f);
        set_rect(D.me_line, {ix1, y0 + 4.f, ix2 - 202.f, y0 + 32.f});
        set_rect(D.rename_btn, {ix2 - 192.f, y0, ix2, y0 + 36.f});
        set_rect(D.choose_hdr, {ix1, y0 + 64.f, ix2, y0 + 92.f});
        const float half = std::floor((iw - 24.f) * 0.5f);
        set_rect(D.gohost_btn, {ix1, y0 + 104.f, ix1 + half, y0 + 158.f});
        set_rect(D.gojoin_btn, {ix2 - half, y0 + 104.f, ix2, y0 + 158.f});
        set_rect(D.choose_host_sub, {ix1, y0 + 168.f, ix1 + half, y0 + 194.f});
        set_rect(D.choose_join_sub, {ix2 - half, y0 + 168.f, ix2, y0 + 194.f});
        set_rect(D.choose_req, {ix1, y0 + 220.f, ix2, y0 + 246.f});
        set_rect(D.saves_btn, {ix1, y0 + 260.f, std::min(ix2, ix1 + 440.f), y0 + 298.f});
    }
    // Step 3a: Host (primary Host CTA aligned on Row 1 matching Join, Show below beside Password)
    {
        const float hy1 = D.bg_connect_rects[2].y1;
        set_rect(D.host_title, {ix1 + 160.f, hy1 + 18.f, ix2, hy1 + 44.f});
        const float y0 = hy1 + (c ? 58.f : 68.f);
        set_rect(D.port_lbl, {ix1, y0 + 4.f, ix1 + 185.f, y0 + 32.f});
        Rect pr{ix1 + 190.f, y0, ix1 + 300.f, y0 + 32.f};
        set_panel_rect(D.bg_port_input, {pr.x1 - 4.f, pr.y1 - 3.f, pr.x2 + 4.f, pr.y2 + 3.f});
        set_rect(D.port_edit, pr);
        set_rect(D.port_hint, {ix1 + 314.f, y0 + 4.f, ix2 - 190.f, y0 + 32.f});
        set_rect(D.host_btn, {ix2 - 180.f, y0 - 2.f, ix2, y0 + 36.f});
        set_rect(D.host_pw_lbl, {ix1, y0 + 50.f, ix1 + 185.f, y0 + 78.f});
        Rect pwr{ix1 + 190.f, y0 + 46.f, ix2 - 196.f, y0 + 78.f};
        set_panel_rect(D.bg_hostpw_input, {pwr.x1 - 4.f, pwr.y1 - 3.f, pwr.x2 + 4.f, pwr.y2 + 3.f});
        set_rect(D.host_pw_edit, pwr);
        set_rect(D.host_pw_eye, {ix2 - 180.f, y0 + 44.f, ix2, y0 + 80.f});
        set_rect(D.host_lan_note, {ix1, y0 + 106.f, ix2, y0 + 132.f});
        set_rect(D.host_net1, {ix1, y0 + 136.f, ix2, y0 + 162.f});
        set_rect(D.host_net2, {ix1, y0 + 164.f, ix2, y0 + 190.f});
        set_rect(D.host_hint, {ix1, y0 + 204.f, ix2, y0 + 230.f});
    }
    // Step 3b: Join (generous vertical rhythm between Address/Password, IP hint, and Recent servers)
    {
        const bool cj = c || (avail_ch < 540.f);
        const float jy1 = D.bg_connect_rects[3].y1;
        set_rect(D.join_title, {ix1 + 160.f, jy1 + 18.f, ix2, jy1 + 44.f});
        const float y0 = jy1 + (cj ? 54.f : 64.f);
        const float lan_step = cj ? 32.f : 38.f;
        const float lan_h = cj ? 28.f : 33.f;
        set_rect(D.lan_hdr, {ix1, y0 + 2.f, ix2 - 134.f, y0 + 26.f});
        set_rect(D.lan_more, {ix2 - 124.f, y0 - 2.f, ix2, y0 + 28.f});
        for (int i = 0; i < 3; i++)
            set_rect(D.lan_rows[i], {ix1, y0 + 34.f + i * lan_step, ix2, y0 + 34.f + i * lan_step + lan_h});
        const float y_or = y0 + 34.f + 3.f * lan_step + (cj ? 8.f : 18.f);
        set_rect(D.join_or_lbl, {ix1, y_or, ix2, y_or + 24.f});
        set_rect(D.addr_lbl, {ix1, y_or + 32.f, ix1 + 185.f, y_or + 60.f});
        Rect ar{ix1 + 190.f, y_or + 28.f, ix2 - 196.f, y_or + 60.f};
        set_panel_rect(D.bg_addr_input, {ar.x1 - 4.f, ar.y1 - 3.f, ar.x2 + 4.f, ar.y2 + 3.f});
        set_rect(D.addr_edit, ar);
        set_rect(D.join_btn, {ix2 - 180.f, y_or + 26.f, ix2, y_or + 62.f});
        set_rect(D.join_pw_lbl, {ix1, y_or + 76.f, ix1 + 185.f, y_or + 104.f});
        Rect jpr{ix1 + 190.f, y_or + 72.f, ix2 - 196.f, y_or + 104.f};
        set_panel_rect(D.bg_joinpw_input, {jpr.x1 - 4.f, jpr.y1 - 3.f, jpr.x2 + 4.f, jpr.y2 + 3.f});
        set_rect(D.join_pw_edit, jpr);
        set_rect(D.join_pw_eye, {ix2 - 180.f, y_or + 70.f, ix2, y_or + 106.f});
        set_rect(D.join_ip_hint, {ix1, y_or + 118.f, ix2, y_or + 142.f});
        const float y_rec = y_or + (cj ? 142.f : 158.f);
        const float rec_step = cj ? 26.f : 35.f;
        const float rec_h = cj ? 24.f : 30.f;
        set_rect(D.rec_hdr, {ix1, y_rec + 2.f, ix2 - 134.f, y_rec + 26.f});
        set_rect(D.rec_more, {ix2 - 124.f, y_rec - 2.f, ix2, y_rec + 28.f});
        for (int i = 0; i < 3; i++)
            set_rect(D.rec_rows[i], {ix1, y_rec + 34.f + i * rec_step, ix2, y_rec + 34.f + i * rec_step + rec_h});
    }

    // ---- Lobby Page (2-column dashboard at >=960x620 including 1280x720, compact single-column at 800x600) ----
    if (sh.two_col) {
        const auto& L = sh.lobby_left;
        const auto& R = sh.lobby_right;
        const bool tall = sh.body.h() >= 540.f;
        // Exact shared top-row card height (286 px on 1080p+, 272 px on 720p) so left and right seams align cleanly!
        const float pcard_h = tall ? 286.f : 272.f;
        set_panel_rect(D.bg_players_card, {L.x1, L.y1, L.x2, L.y1 + pcard_h});
        const float px1 = L.x1 + 16.f, px2 = L.x2 - 16.f, pw = px2 - px1;
        D.lob_players_w = pw;
        set_rect(D.session, {px1, L.y1 + (tall ? 14.f : 10.f), px2, L.y1 + (tall ? 38.f : 32.f)});
        set_rect(D.address, {px1, L.y1 + (tall ? 40.f : 34.f), px2, L.y1 + (tall ? 62.f : 54.f)});
        const float col_name_w = std::floor(pw * 0.34f);
        const float c_col = px1 + col_name_w;
        const float c_cbtn = c_col + 36.f;
        const float c_stage = c_col + (g_layout_fix ? 76.f : 64.f);
        // Reserve >= 80 px for Ping column so "22 ms" / "120 ms" aligns flush with "Ping" header without clamping.
        const float c_ready = px2 - 88.f;
        const float c_ping = px2 - 172.f;
        D.lob_color_x1 = c_col;
        D.lob_color_btn_x1 = c_cbtn;
        D.lob_stage_x1 = c_stage;
        D.lob_row_y0 = L.y1 + (tall ? 98.f : 86.f);
        D.lob_row_pitch = tall ? 34.f : 32.f;
        const float hdr_y1 = L.y1 + (tall ? 70.f : 60.f);
        set_rect(D.col_player_hdr, {px1, hdr_y1, c_col - 6.f, hdr_y1 + 22.f});
        set_rect(D.col_color_hdr, {c_col, hdr_y1, c_stage - 6.f, hdr_y1 + 22.f});
        set_rect(D.stage_hdr, {c_stage, hdr_y1, c_ping - 6.f, hdr_y1 + 22.f});
        set_rect(D.col_ping_hdr, {c_ping, hdr_y1, c_ready - 6.f, hdr_y1 + 22.f});
        set_rect(D.col_ready_hdr, {c_ready, hdr_y1, px2, hdr_y1 + 22.f});
        for (int i = 0; i < 4; i++) {
            const float ry = D.lob_row_y0 + (float)i * D.lob_row_pitch;
            set_rect(D.row_name[i], {px1, ry, c_col - 6.f, ry + 26.f});
            set_rect(D.row_color[i], {c_col, ry, c_cbtn - 2.f, ry + 26.f});
            set_panel_rect(D.row_swatch[i], {c_col + 2.f, ry + 5.f, c_col + 32.f, ry + 21.f});
            set_rect(D.row_stage[i], {c_stage, ry, c_ping - 6.f, ry + 26.f});
            set_rect(D.row_ping[i], {c_ping, ry, c_ready - 6.f, ry + 26.f});
            set_rect(D.row_ready[i], {c_ready, ry, px2, ry + 26.f});
        }
        set_rect(D.color_btn, {c_cbtn, D.lob_row_y0 + 1.f, c_cbtn + 30.f, D.lob_row_y0 + 25.f});
        set_rect(D.world, {px1, L.y1 + pcard_h - 38.f, px2, L.y1 + pcard_h - 10.f});

        // Chat Card
        const float ch_y1 = L.y1 + pcard_h + 14.f;
        set_panel_rect(D.bg_chat_card, {L.x1, ch_y1, L.x2, L.y2});
        const float chx1 = L.x1 + 16.f, chx2 = L.x2 - 16.f;
        set_rect(D.chat_hdr, {chx1, ch_y1 + (tall ? 10.f : 8.f), chx2 - 60.f, ch_y1 + (tall ? 32.f : 28.f)});
        D.lob_chat_x1 = chx1;
        D.lob_chat_x2 = chx2;
        D.lob_chat_ey1 = L.y2 - (tall ? 46.f : 42.f);
        D.lob_chat_ey2 = L.y2 - (tall ? 14.f : 12.f);
        D.lob_send_by1 = L.y2 - (tall ? 48.f : 44.f);
        D.lob_send_by2 = L.y2 - (tall ? 12.f : 10.f);
        layout_chat_send_row();
        const float cl_top = ch_y1 + (tall ? 38.f : 32.f);
        const float cl_bot = L.y2 - (tall ? 58.f : 50.f);
        const float line_pitch = tall ? 24.f : 22.f;
        D.lob_chat_max_lines = std::clamp((int)std::floor((cl_bot - cl_top) / line_pitch), 3, kMaxChatLines);
        D.lob_chat_wrap_w = std::max(280.f, (chx2 - 42.f) - chx1 - 24.f);
        for (int i = 0; i < kMaxChatLines; i++) {
            const float ly = cl_top + (float)i * line_pitch;
            set_rect(D.chat_lines[i], {chx1, ly, chx2 - 38.f, ly + 21.f});
        }
        set_rect(D.chat_up, {chx2 - 32.f, cl_top, chx2, cl_top + 28.f});
        set_rect(D.chat_down, {chx2 - 32.f, cl_bot - 28.f, chx2, cl_bot});

        // Right Column Top: Creation & Stage Spotlight Card (exact same height as Players card!)
        const float split_y = R.y1 + pcard_h;
        set_panel_rect(D.bg_creation_card, {R.x1, R.y1, R.x2, split_y});
        const float rx1 = R.x1 + 16.f, rx2 = R.x2 - 16.f;
        D.lob_spot_x1 = rx1;
        D.lob_spot_x2 = rx2;
        set_rect(D.spot_hdr, {rx1, R.y1 + (tall ? 10.f : 8.f), rx2, R.y1 + (tall ? 32.f : 28.f)});
        const float frame_sz = tall ? 100.f : 90.f;
        const float fx1 = std::floor(rx1 + (rx2 - rx1 - frame_sz) * 0.5f);
        const float fy1 = R.y1 + (tall ? 36.f : 32.f);
        set_panel_rect(D.bg_spot_frame, {fx1, fy1, fx1 + frame_sz, fy1 + frame_sz});
        set_panel_rect(D.spot_thumb, {fx1 + 7.f, fy1 + 7.f, fx1 + frame_sz - 7.f, fy1 + frame_sz - 7.f});
        const float ty = fy1 + frame_sz + (tall ? 8.f : 6.f);
        set_rect(D.creation_up, {rx1, ty, rx2 - 96.f, ty + 20.f});
        set_rect(D.cup_prev, {rx2 - 88.f, ty - 1.f, rx2 - 48.f, ty + 23.f});
        set_rect(D.cup_next, {rx2 - 42.f, ty - 1.f, rx2, ty + 23.f});
        // 42..46 px tall 2-line wrapping label so long creation/explain hints never clip ("make one in an editor")!
        set_rect(D.creation, {rx1, ty + 22.f, rx2, ty + (tall ? 68.f : 64.f)});
        const float spot_bh = 34.f;
        const float spot_by = split_y - (tall ? 48.f : 44.f);
        D.lob_spot_by = spot_by;
        D.lob_spot_bh = spot_bh;
        set_rect(D.creation_prev, {rx1, spot_by, rx1 + 46.f, spot_by + spot_bh});
        set_rect(D.creation_next, {rx1 + 52.f, spot_by, rx1 + 98.f, spot_by + spot_bh});
        set_rect(D.browse_models_btn, {rx1 + 106.f, spot_by, rx2, spot_by + spot_bh});
        set_rect(D.give_btn, {rx2 - 170.f, spot_by, rx2, spot_by + spot_bh});
        set_rect(D.give_next, {rx2 - 216.f, spot_by, rx2 - 176.f, spot_by + spot_bh});
        set_rect(D.jump_btn, {rx1, spot_by, rx1 + 160.f, spot_by + spot_bh});

        // Right Column Bottom: Session Actions Card (fits all 5 stacked rows cleanly at both 720p and 1080p!)
        const float ay1 = split_y + 14.f;
        set_panel_rect(D.bg_actions_card, {R.x1, ay1, R.x2, R.y2});
        const float ax1 = R.x1 + 16.f, ax2 = R.x2 - 16.f;
        const float apad = tall ? 16.f : 12.f;
        const float inner_top = ay1 + apad, inner_bot = R.y2 - apad, ah = inner_bot - inner_top;
        const float abh = ah >= 260.f ? 38.f : (ah >= 210.f ? 32.f : 30.f);
        const float agap = ah >= 260.f ? 12.f : 6.f;
        D.lob_act_x1 = ax1;
        D.lob_act_x2 = ax2;
        D.lob_act_bh = abh;
        D.lob_act_row1_y = inner_top;
        D.lob_act_row2_y = inner_top + abh + agap;
        D.lob_act_ctx1_y = inner_top + 2.f * (abh + agap);
        D.lob_act_ctx2_y = inner_top + 3.f * (abh + agap);
        D.lob_act_leave_y = inner_bot - abh;
        set_rect(D.ready_btn, {ax1, D.lob_act_row1_y, ax2, D.lob_act_row1_y + abh});
        set_rect(D.vote_reject_btn, {ax1, D.lob_act_row1_y, ax2, D.lob_act_row1_y + abh});
        set_rect(D.share_btn, {ax1, D.lob_act_row2_y, ax2, D.lob_act_row2_y + abh});
        set_rect(D.share_more, {ax2 - 38.f, D.lob_act_row2_y, ax2, D.lob_act_row2_y + abh});
        set_rect(D.ask_btn, {ax1, D.lob_act_ctx1_y, ax2, D.lob_act_ctx1_y + abh});
        set_rect(D.lineage_btn, {ax1, D.lob_act_ctx1_y, ax2, D.lob_act_ctx1_y + abh});
        set_rect(D.rask, {ax1, D.lob_act_ctx1_y, ax2, D.lob_act_ctx1_y + 24.f});
        const float half_r = std::floor((ax2 - ax1 - 10.f) * 0.5f);
        set_rect(D.rsend, {ax1, D.lob_act_ctx2_y, ax1 + half_r, D.lob_act_ctx2_y + abh});
        set_rect(D.rnosend, {ax2 - half_r, D.lob_act_ctx2_y, ax2, D.lob_act_ctx2_y + abh});
        set_rect(D.rline, {ax1, D.lob_act_ctx2_y + 4.f, ax2, D.lob_act_ctx2_y + 28.f});
        set_rect(D.vote_mode_btn, {ax1, D.lob_act_ctx2_y, ax2, D.lob_act_ctx2_y + abh});
        set_rect(D.civ_send_btn, {ax1, D.lob_act_ctx2_y, ax2 - 44.f, D.lob_act_ctx2_y + abh});
        set_rect(D.civ_send_next, {ax2 - 40.f, D.lob_act_ctx2_y, ax2, D.lob_act_ctx2_y + abh});
        set_rect(D.leave_btn, {ax1, D.lob_act_leave_y, ax2, D.lob_act_leave_y + abh});
    } else {
        // Compact single-column fallback (800x600 / 1024x768)
        D.lob_compact_by1 = by1;
        set_panel_rect(D.bg_players_card, {bx1, by1, bx2, by1 + 196.f});
        set_panel_rect(D.bg_chat_card, {bx1, by1 + 204.f, bx2, by1 + 372.f});
        set_panel_rect(D.bg_actions_card, {bx1, by1 + 378.f, bx2, by2});
        const float px1 = bx1 + 12.f, px2 = bx2 - 12.f, pw = px2 - px1;
        D.lob_players_w = pw;
        set_rect(D.session, {px1, by1 + 6.f, px2, by1 + 28.f});
        const float c_col = px1 + 235.f;
        const float c_cbtn = c_col + 36.f;
        const float c_stage = c_col + (g_layout_fix ? 76.f : 62.f);
        // Reserve 80 px for Ping column so "21 ms" / "20 мс" aligns cleanly with "Ping" header.
        const float c_ready = px2 - 82.f;
        const float c_ping = px2 - 166.f;
        D.lob_color_x1 = c_col;
        D.lob_color_btn_x1 = c_cbtn;
        D.lob_stage_x1 = c_stage;
        D.lob_row_y0 = by1 + 54.f;
        D.lob_row_pitch = 24.f;
        set_rect(D.col_player_hdr, {px1, by1 + 32.f, c_col - 4.f, by1 + 52.f});
        set_rect(D.col_color_hdr, {c_col, by1 + 32.f, c_stage - 4.f, by1 + 52.f});
        set_rect(D.stage_hdr, {c_stage, by1 + 32.f, c_ping - 4.f, by1 + 52.f});
        set_rect(D.col_ping_hdr, {c_ping, by1 + 32.f, c_ready - 4.f, by1 + 52.f});
        set_rect(D.col_ready_hdr, {c_ready, by1 + 32.f, px2, by1 + 52.f});
        for (int i = 0; i < 4; i++) {
            const float ry = D.lob_row_y0 + (float)i * D.lob_row_pitch;
            set_rect(D.row_name[i], {px1, ry, c_col - 4.f, ry + 22.f});
            set_rect(D.row_color[i], {c_col, ry, c_cbtn - 2.f, ry + 22.f});
            set_panel_rect(D.row_swatch[i], {c_col + 2.f, ry + 4.f, c_col + 30.f, ry + 18.f});
            set_rect(D.row_stage[i], {c_stage, ry, c_ping - 4.f, ry + 22.f});
            set_rect(D.row_ping[i], {c_ping, ry, c_ready - 4.f, ry + 22.f});
            set_rect(D.row_ready[i], {c_ready, ry, px2, ry + 22.f});
        }
        set_rect(D.color_btn, {c_cbtn, D.lob_row_y0, c_cbtn + 30.f, D.lob_row_y0 + 23.f});
        set_rect(D.address, {px1, by1 + 150.f, px2, by1 + 170.f});
        set_rect(D.world, {px1, by1 + 172.f, px2, by1 + 194.f});

        // Compact Chat + Creation row
        D.lob_chat_max_lines = 4;
        D.lob_chat_wrap_w = std::max(280.f, (px2 - 40.f) - px1 - 24.f);
        for (int i = 0; i < kMaxChatLines; i++) {
            const float ly = by1 + 210.f + (float)i * 21.f;
            set_rect(D.chat_lines[i], {px1, ly, px2 - 36.f, ly + 20.f});
        }
        set_rect(D.chat_up, {px2 - 32.f, by1 + 210.f, px2, by1 + 236.f});
        set_rect(D.chat_down, {px2 - 32.f, by1 + 266.f, px2, by1 + 292.f});
        D.lob_spot_x1 = px1;
        D.lob_spot_x2 = px2;
        D.lob_spot_by = by1 + 300.f;
        D.lob_spot_bh = 28.f;
        set_rect(D.creation_up, {px1, by1 + 274.f, px2 - 148.f, by1 + 298.f});
        set_rect(D.cup_prev, {px2 - 140.f, by1 + 274.f, px2 - 74.f, by1 + 298.f});
        set_rect(D.cup_next, {px2 - 68.f, by1 + 274.f, px2, by1 + 298.f});
        set_rect(D.creation, {px1, by1 + 302.f, px2 - 268.f, by1 + 328.f});
        set_rect(D.creation_prev, {px2 - 260.f, by1 + 300.f, px2 - 226.f, by1 + 328.f});
        set_rect(D.creation_next, {px2 - 220.f, by1 + 300.f, px2 - 186.f, by1 + 328.f});
        set_rect(D.browse_models_btn, {px2 - 180.f, by1 + 300.f, px2, by1 + 328.f});
        set_rect(D.give_btn, {px2 - 150.f, by1 + 300.f, px2, by1 + 328.f});
        set_rect(D.give_next, {px2 - 194.f, by1 + 300.f, px2 - 156.f, by1 + 328.f});
        set_rect(D.jump_btn, {px2 - 330.f, by1 + 300.f, px2 - 200.f, by1 + 328.f});
        D.lob_chat_x1 = px1;
        D.lob_chat_x2 = px2;
        D.lob_chat_ey1 = by1 + 336.f;
        D.lob_chat_ey2 = by1 + 366.f;
        D.lob_send_by1 = by1 + 334.f;
        D.lob_send_by2 = by1 + 368.f;
        layout_chat_send_row();

        // Compact Actions (keep >= 6 px bottom margin inside bg_actions_card at 800x600!)
        const float act_y1 = by1 + 384.f;
        const float act_y2 = by1 + 420.f;
        D.lob_act_x1 = px1;
        D.lob_act_x2 = px2;
        D.lob_act_bh = 30.f;
        D.lob_act_row1_y = act_y1;
        D.lob_act_row2_y = act_y1;
        D.lob_act_leave_y = act_y1;
        D.lob_act_ctx1_y = act_y2;
        D.lob_act_ctx2_y = act_y2;
        set_rect(D.ready_btn, {px1, act_y1, px1 + 200.f, act_y1 + 30.f});
        set_rect(D.vote_reject_btn, {px1 + 210.f, act_y1, px1 + 430.f, act_y1 + 30.f});
        set_rect(D.share_btn, {px1 + 210.f, act_y1, px1 + 430.f, act_y1 + 30.f});
        set_rect(D.share_more, {px1 + 396.f, act_y1, px1 + 430.f, act_y1 + 30.f});
        set_rect(D.leave_btn, {px2 - 200.f, act_y1, px2, act_y1 + 30.f});
        set_rect(D.ask_btn, {px1, act_y2, px1 + 380.f, act_y2 + 28.f});
        set_rect(D.lineage_btn, {px1 + 220.f, act_y2, px2, act_y2 + 28.f});
        set_rect(D.rask, {px1, act_y2 + 2.f, px1 + 360.f, act_y2 + 26.f});
        set_rect(D.rsend, {px1 + 370.f, act_y2, px1 + 520.f, act_y2 + 28.f});
        set_rect(D.rnosend, {px1 + 530.f, act_y2, px2, act_y2 + 28.f});
        set_rect(D.rline, {px1 + 390.f, act_y2 + 2.f, px2, act_y2 + 26.f});
        set_rect(D.vote_mode_btn, {px1 + 390.f, act_y2, px2, act_y2 + 28.f});
        set_rect(D.civ_send_btn, {px1 + 390.f, act_y2, px2 - 44.f, act_y2 + 28.f});
        set_rect(D.civ_send_next, {px2 - 40.f, act_y2, px2, act_y2 + 28.f});
    }

    // ---- Creations & Models Gallery Page ----
    {
        set_panel_rect(D.bg_gal_card, {bx1, by1, bx2, by2});
        const float gx1 = bx1 + 16.f, gx2 = bx2 - 16.f;
        const float gy1 = by1 + 12.f;
        const float search_w = c ? 148.f : 216.f;
        Rect sr{gx2 - search_w, gy1 + 2.f, gx2, gy1 + 32.f};
        set_panel_rect(D.bg_gal_search, {sr.x1 - 4.f, sr.y1 - 3.f, sr.x2 + 4.f, sr.y2 + 3.f});
        set_rect(D.gal_search, sr);
        const float sy = gy1 + 40.f;
        set_rect(D.gal_sub_prev, {gx1, sy, gx1 + 36.f, sy + 28.f});
        set_rect(D.gal_sub_lbl, {gx1 + 44.f, sy + 2.f, gx1 + 310.f, sy + 26.f});
        set_rect(D.gal_sub_next, {gx1 + 316.f, sy, gx1 + 352.f, sy + 28.f});
        set_rect(D.gal_status, {gx1 + 364.f, sy + 2.f, gx2, sy + 26.f});
        const ui_layout::Box grid{gx1, sy + 36.f, gx2, by2 - (c ? 46.f : 52.f)};
        const float gap = c ? 8.f : 12.f;
        const float empty_ymid = std::floor(grid.y1 + grid.h() * 0.44f);
        set_rect(D.gal_empty, {gx1 + 24.f, empty_ymid - 18.f, gx2 - 24.f, empty_ymid + 18.f});
        for (int i = 0; i < kGalMaxCards; i++) {
            if (i < sh.gal_per_page) {
                ui_layout::Box cr = ui_layout::gallery_card_rect(grid, sh.gal_cols, sh.gal_rows, i, gap);
                set_rect(D.gal_card[i], {cr.x1, cr.y1, cr.x2, cr.y2});
                const float thumb_sz = std::min(106.f, std::min(cr.w() - 28.f, std::max(44.f, cr.h() - 68.f)));
                const float tx1 = std::floor(cr.x1 + (cr.w() - thumb_sz) * 0.5f);
                const float ty1 = cr.y1 + std::floor(std::max(6.f, (cr.h() - 60.f - thumb_sz) * 0.5f));
                set_panel_rect(D.gal_thumb[i], {tx1, ty1, tx1 + thumb_sz, ty1 + thumb_sz});
                set_rect(D.gal_name[i], {cr.x1 + 8.f, cr.y2 - 52.f, cr.x2 - 8.f, cr.y2 - 30.f});
                set_rect(D.gal_badge[i], {cr.x1 + 8.f, cr.y2 - 30.f, cr.x2 - 8.f, cr.y2 - 10.f});
            }
        }
        const float py = by2 - (c ? 38.f : 44.f);
        const float ph = c ? 30.f : 36.f;
        set_rect(D.gal_back, {gx1, py, gx1 + 176.f, py + ph});
        set_rect(D.gal_prev, {gx2 - 208.f, py, gx2 - 144.f, py + ph});
        set_rect(D.gal_pageno, {gx2 - 140.f, py + 4.f, gx2 - 68.f, py + ph - 4.f});
        set_rect(D.gal_next, {gx2 - 64.f, py, gx2, py + ph});
    }

    // ---- Settings Page ----
    {
        set_panel_rect(D.bg_set_card, {bx1, by1, bx2, by2});
        const float sx1 = bx1 + 18.f, sx2 = bx2 - 18.f;
        const bool snug = c || sh.body.h() < 560.f;
        const float sy1 = by1 + (snug ? 8.f : 12.f);
        D.set_top_y = sy1;
        D.set_note_y = sy1 + (snug ? 32.f : 36.f);
        set_rect(D.set_title, {sx1, sy1 + 2.f, sx1 + 280.f, sy1 + 28.f});
        set_rect(D.set_note, {sx1, D.set_note_y + 2.f, sx2, D.set_note_y + 24.f});
        const float rows_top = sy1 + (snug ? 62.f : 72.f);
        const float rows_bot = by2 - (snug ? 64.f : 78.f);
        D.set_rows_bot = rows_bot;
        D.set_tabs_two_rows = false;
        const float pitch = std::floor((rows_bot - rows_top) / (float)kSetRows);
        const float rh = std::max(21.f, std::min(30.f, pitch - 4.f));
        const float tag_x2 = sx2 - 4.f;
        const float tag_x1 = tag_x2 - 166.f;
        const float btn_x2 = tag_x1 - 10.f;
        D.set_hdr_x1 = sx1 + 10.f;
        D.set_label_x1 = sx1 + 26.f; // >= 44 px inside bg_set_card left rim (BUG-0905 label_starts safety)
        D.set_btn_x2 = btn_x2;
        for (int i = 0; i < kSetRows; i++) {
            const float y = rows_top + (float)i * pitch;
            set_rect(D.set_label[i], {D.set_label_x1, y + 1.f, btn_x2 - 164.f, y + rh});
            set_rect(D.set_btn[i], {btn_x2 - 156.f, y, btn_x2, y + rh});
            set_rect(D.set_tag[i], {tag_x1, y + 1.f, tag_x2, y + rh});
        }
        set_rect(D.set_line, {sx1, rows_bot + 4.f, sx2, rows_bot + 26.f});
        const float py = by2 - (snug ? 36.f : 44.f);
        const float ph = snug ? 30.f : 36.f;
        set_rect(D.set_back, {sx1, py, sx1 + 180.f, py + ph});
        set_rect(D.set_prev, {sx2 - 208.f, py, sx2 - 144.f, py + ph});
        set_rect(D.set_pageno, {sx2 - 140.f, py + 4.f, sx2 - 68.f, py + ph - 4.f});
        set_rect(D.set_next, {sx2 - 64.f, py, sx2, py + ph});
    }

    // ---- Space & Rivals Pages ----
    {
        set_panel_rect(D.bg_space_card, {bx1, by1, bx2, by2});
        set_panel_rect(D.bg_rivals_card, {bx1, by1, bx2, by2});
        const float sx1 = bx1 + 18.f, sx2 = bx2 - 18.f;
        D.sr_x1 = sx1;
        D.sr_x2 = sx2;
        set_rect(D.space_title, {sx1, by1 + 12.f, sx2, by1 + 38.f});
        set_rect(D.rivals_title, {sx1, by1 + 12.f, sx2, by1 + 38.f});
        const float rows_top = by1 + 44.f;
        const float rows_bot = by2 - (c ? 44.f : 54.f);
        const float pitch = std::floor((rows_bot - rows_top) / (float)kSpaceRows);
        const float rh = std::max(22.f, std::min(32.f, pitch - 5.f));
        for (int i = 0; i < kSpaceRows; i++) {
            const float y = rows_top + (float)i * pitch;
            set_rect(D.space_text[i], {sx1, y + 2.f, sx2 - 178.f, y + rh});
            set_rect(D.space_button[i], {sx2 - 168.f, y, sx2, y + rh});
        }
        for (int i = 0; i < kRivalsRows; i++) {
            const float y = rows_top + (float)i * pitch;
            set_rect(D.rivals_text[i], {sx1, y + 2.f, sx2 - 178.f, y + rh});
            set_rect(D.rivals_button[i], {sx2 - 168.f, y, sx2, y + rh});
        }
        const float py = by2 - (c ? 36.f : 44.f);
        const float ph = c ? 30.f : 36.f;
        for (Win w : {D.space_back, D.rivals_back})
            set_rect(w, {sx1, py, sx1 + 180.f, py + ph});
        for (Win w : {D.space_prev, D.rivals_prev})
            set_rect(w, {sx2 - 208.f, py, sx2 - 144.f, py + ph});
        for (Win w : {D.space_pageno, D.rivals_pageno})
            set_rect(w, {sx2 - 140.f, py + 4.f, sx2 - 68.f, py + ph - 4.f});
        for (Win w : {D.space_next, D.rivals_next})
            set_rect(w, {sx2 - 64.f, py, sx2, py + ph});
    }
}
static bool g_dd_open = false;
static bool g_dd_want_close = false;
static int g_dd_mode = 0; // 0 none, 1 setting, 2 saved co-op worlds, 3 adventure invitations, 4 mod choice option
static int g_dd_row = -1;
static int g_dd_id = -1;
static void open_worlds_dropdown(Win anchor, const std::vector<SavedWorld>& worlds, const std::string& non_default_slot);
static void open_adv_invites_dropdown(Win anchor, const std::vector<adventure::InviteChoice>& offers);
static void open_mod_option_dropdown(Win anchor, const std::string& mod_id, const mods_layout::ModUiOption& opt,
                                     int page = 0);
static void do_mod_select_row(int row);
static void do_mod_row_action(int row);
static void do_mod_opt_click(int slot, int delta = 1);
static void do_mod_policy_click();
static void do_mod_rescan();
static void do_mod_copy();
static void do_mod_folder();
static std::map<std::string, Win> g_named; // for tests (coop.uistate)
static bool g_row_creation; // BUG-1289: the row shows the creature choice (in Civ too, where the arrows pick a role)
static bool g_creation_starter_warn = false; // BUG-2021: Guest picked an over-tier creature/cell in Lobby
static int g_creation_warn_cost = 0, g_creation_warn_abil = 0;
static bool g_creation_warn_outfit = false;

static Win add_label(std::vector<Win>& page, const Rect& r, const std::string& t, uint32_t argb,
                     int align = sui::kAlignLeft)
{
    Win w = sui::label(D.root, r, t, D.font_body, argb, align);
    if (!w)
        return nullptr;
    page.push_back(w);
    Cache c{t, argb, 1, align == sui::kAlignLeft, r};
    if (c.left)
        fit(w, c);
    g_cache[w] = c;
    return w;
}

static Win add_static_label(std::vector<Win>& page, const Rect& r, const char* en, const char* ru, uint32_t argb,
                            int align = sui::kAlignLeft)
{
    Win w = add_label(page, r, T(en, ru), argb, align);
    if (w)
        D.static_labels.push_back({w, [en, ru]() -> std::string { return T(en, ru); }});
    return w;
}

static Win add_static_label_fn(std::vector<Win>& page, const Rect& r, std::function<std::string()> fn, uint32_t argb,
                               int align = sui::kAlignLeft)
{
    Win w = add_label(page, r, fn(), argb, align);
    if (w)
        D.static_labels.push_back({w, std::move(fn)});
    return w;
}

// BUG-0273: while a cinematic or a caption plays, the game holds its input lock
// (cGameInputManager +0x110 above 0) and drops every click on the UI, also on our window: a
// guest's "I'm ready" during the brain-upgrade captions of a vote did nothing, the vote ran out of
// time. The click is taken from the window's messages instead (mouse.h) and given to the button
// under it, unless the game delivered it itself within kLockedClickWait.
static std::map<Win, std::function<void()>> g_btn_fn; // every button of the window and its action
static std::map<Win, double> g_btn_native;            // when the game last delivered a click to it
static std::map<Win, int> g_edit_max;                 // every text line of the window and its length (BUG-0482)
static LockedClickController g_locked_click;          // BUG-0273, BUG-1962, BUG-1965, BUG-2235
static bool g_vote_click_fix = true;
COOP_FIX("core.ui_vote_click", "BUG-1962", g_vote_click_fix, "ui: drop a delayed vote click when its question changes");

static bool vote_button(Win w)
{
    return w && (w == D.ready_btn || w == D.vote_reject_btn || w == D.share_btn || w == D.vote_mode_btn);
}

void vote_changed()
{
    if (!g_vote_click_fix)
        return;
    g_lb_seen = mouse::clicks(); // the previous frame may already have received a click
    g_locked_click.on_vote_changed([](void* w) { return vote_button((Win)w); });
}

void set_civ_role_reclaim(uint8_t reclaim_role, uint8_t rejected_from_none_mask)
{
    const uint8_t rr = reclaim_role < 4 ? reclaim_role : (uint8_t)0;
    const uint8_t rm = (uint8_t)(rejected_from_none_mask & 0x0Eu);
    if (g_civ_reclaim_role != rr || g_civ_rejected_mask != rm) {
        g_civ_reclaim_role = rr;
        g_civ_rejected_mask = rm;
        g_dirty = true;
    }
}

static int input_lock()
{
    uintptr_t get = H ? H->sym("Simulator::cGameInputManager::Get") : 0;
    using Get_t = uint8_t*(__cdecl*)();
    uint8_t* im = get ? ((Get_t)get)() : nullptr;
    return im && !IsBadReadPtr(im + 0x110, 4) ? *(int*)(im + 0x110) : 0;
}

// BUG-0482 follow-up: a modal box of the game (the "game saved" box, the window manager's modal window
// cWindowManager +0x82C, PushModal; gamefixes.cpp BUG-0270) takes the clicks like the input lock does: a
// chat line clicked while the host's "game saved" box was up never took the typing (play_creature, rel/0.7.4
// out/lab/20261103-224540). The locked paths (buttons, text lines) take any such box too.
static unsigned g_modal_seen; // tests: frames with a modal box of the game seen under a click

static uint8_t* window_manager_raw()
{
    uintptr_t get = H ? H->sym("UTFWin::IWindowManager::Get") : 0;
    using Get_t = uint8_t*(__cdecl*)();
    return get ? ((Get_t)get)() : nullptr;
}

static bool window_in_subtree(Win w, Win root)
{
    if (!w || !root)
        return false;
    for (int guard = 0; w && guard < 64; guard++) {
        if (w == root)
            return true;
        if (!gamefixes::modal_alive(w))
            return false;
        w = sui::parent(w);
    }
    return false;
}

static void* game_modal()
{
    uint8_t* wm = window_manager_raw();
    void* m = wm && !IsBadReadPtr(wm + 0x82C, 4) ? *(void**)(wm + 0x82C) : nullptr;
    if (!m || !gamefixes::modal_alive(m))
        return nullptr;
    for (int guard = 0; guard < 64; guard++) {
        // Walk checked inside window_in_subtree; never invoke sui::parent on an unvalidated window.
        if (D.root && window_in_subtree((Win)m, D.root))
            return nullptr;
        break;
    }
    return m;
}

// BUG-2240: A click-through modal container (kFlagIgnoreMouse, e.g. full-screen CRG_ClaimNest caption wrapper
// fl=0x53 covering 0..1440 x 0..1080) does not itself intercept clicks on F9; still check visible interactive
// descendants so real native dialog boxes inside a click-through modal wrapper remain protected.
static bool modal_occludes_tree(Win w, int cx, int cy, int depth, int& budget)
{
    if (!w || w == D.root || depth >= 16 || budget <= 0 || !gamefixes::modal_alive(w))
        return false;
    budget--;
    const uint32_t fl = sui::flags(w);
    if ((fl & sui::kFlagVisible) == 0)
        return false;
    if ((fl & sui::kFlagIgnoreMouse) == 0) {
        Rect mr = sui::screen_rect(w);
        if (modal_window_occludes_point(cx, cy, fl, mr.x1, mr.y1, mr.x2, mr.y2))
            return true;
    }
    for (Win c : sui::children(w)) {
        if (budget <= 0)
            break;
        if (modal_occludes_tree(c, cx, cy, depth + 1, budget))
            return true;
    }
    return false;
}

static bool modal_occludes_point(Win modal, int cx, int cy)
{
    int budget = 128;
    return modal_occludes_tree(modal, cx, cy, 0, budget);
}

static bool modal_tree_is_interactive(Win w, int depth, int& budget)
{
    if (!w || w == D.root || depth >= 16 || budget <= 0 || !gamefixes::modal_alive(w))
        return false;
    budget--;
    const uint32_t fl = sui::flags(w);
    if ((fl & sui::kFlagVisible) == 0)
        return false;
    if ((fl & sui::kFlagIgnoreMouse) == 0) {
        Rect mr = sui::screen_rect(w);
        if (modal_window_is_interactive(fl, mr.x1, mr.y1, mr.x2, mr.y2))
            return true;
    }
    for (Win c : sui::children(w)) {
        if (budget <= 0)
            break;
        if (modal_tree_is_interactive(c, depth + 1, budget))
            return true;
    }
    return false;
}

constexpr uint32_t kNativeConfirmBoxId = 0x06318E78u; // Spore native OK / Yes-No confirm box ("is saved.", "Do you want to save?")
constexpr uint32_t kNativeConfirmOkId = 0xFFFFFFF1u;  // Green checkmark OK button inside 0x06318E78
constexpr uint32_t kNativeConfirmTextId = 0x01510D08u; // Message text child inside 0x06318E78 ("Network play disabled")

static bool visible_id_in_tree(Win w, uint32_t id, int depth, int& budget)
{
    if (!w || depth >= 16 || budget <= 0 || !gamefixes::modal_alive(w))
        return false;
    budget--;
    if ((sui::flags(w) & sui::kFlagVisible) == 0)
        return false;
    if (sui::control_id(w) == id)
        return true;
    for (Win c : sui::children(w)) {
        if (budget <= 0)
            break;
        if (visible_id_in_tree(c, id, depth + 1, budget))
            return true;
    }
    return false;
}

static Win find_menu_offline_notice_rec(Win w, int depth, int& budget)
{
    if (!w || w == D.root || depth >= 16 || budget <= 0 || !gamefixes::modal_alive(w))
        return nullptr;
    budget--;
    if ((sui::flags(w) & sui::kFlagVisible) == 0)
        return nullptr;
    if (sui::control_id(w) == kNativeConfirmBoxId) {
        int b1 = 64, b_txt = 64;
        if (visible_id_in_tree(w, kNativeConfirmOkId, 0, b1) &&
            visible_id_in_tree(w, kNativeConfirmTextId, 0, b_txt)) {
            bool has_choice = false;
            for (uint32_t cid = 0x05107B17u; cid <= 0x05107B1Au; ++cid) {
                int b2 = 64;
                if (visible_id_in_tree(w, cid, 0, b2)) {
                    has_choice = true;
                    break;
                }
            }
            if (!has_choice)
                return w;
        }
        return nullptr;
    }
    for (Win c : sui::children(w)) {
        if (budget <= 0)
            break;
        if (Win f = find_menu_offline_notice_rec(c, depth + 1, budget))
            return f;
    }
    return nullptr;
}

// Visual P0-1: On GalaxyGameEntry, Spore's offline "Network play disabled" OK box (0x06318E78)
// draws its 0xFFFFFFF1 green checkmark above F9 even with kFlagAlwaysInFront (docs/08-ui.md BUG-0599),
// and if re-shown after F9 closes it covers the planet Play button in the Galaxy menu.
// Hide that non-modal OK-only offline notice when F9 opens on GalaxyGameEntry and keep it dismissed
// (never touches Yes/No prompts or in-stage "game saved" boxes).
static void restore_hidden_menu_notice()
{
    g_hidden_menu_notice = nullptr;
    g_hidden_menu_notice_vt = 0;
    g_menu_main_head = 0;
    g_menu_main_tail = 0;
}

static void sync_menu_offline_notice(bool f9_vis)
{
    if (!in_menu()) {
        restore_hidden_menu_notice();
        return;
    }
    if (!f9_vis)
        return;
    Win main = sui::main_window();
    if (!main)
        return;
    if (g_hidden_menu_notice) {
        if (!window_in_subtree(g_hidden_menu_notice, main) ||
            sui::control_id(g_hidden_menu_notice) != kNativeConfirmBoxId) {
            g_hidden_menu_notice = nullptr;
            g_hidden_menu_notice_vt = 0;
        } else if (sui::visible(g_hidden_menu_notice)) {
            sui::set_visible(g_hidden_menu_notice, false);
        }
    }
    if (!g_hidden_menu_notice) {
        int budget = 192;
        if (Win box = find_menu_offline_notice_rec(main, 0, budget)) {
            sui::set_visible(box, false);
            g_hidden_menu_notice = box;
            g_hidden_menu_notice_vt = skg::readable(box, 4) ? *(const uintptr_t*)box : 0u;
        }
    }
    if (skg::readable(main, 0x40)) {
        g_menu_main_head = skg::field<uintptr_t>(main, 0x38);
        g_menu_main_tail = skg::field<uintptr_t>(main, 0x3C);
    }
}

static bool modal_tree_has_confirm_box(Win w, int depth, int& budget)
{
    if (!w || w == D.root || depth >= 16 || budget <= 0 || !gamefixes::modal_alive(w))
        return false;
    budget--;
    const uint32_t fl = sui::flags(w);
    if ((fl & sui::kFlagVisible) == 0)
        return false;
    if (sui::control_id(w) == kNativeConfirmBoxId) {
        int inner = 64;
        return modal_tree_is_interactive(w, 0, inner);
    }
    for (Win c : sui::children(w)) {
        if (budget <= 0)
            break;
        if (modal_tree_has_confirm_box(c, depth + 1, budget))
            return true;
    }
    return false;
}

static bool interactive_native_modal_up()
{
    Win modal = (Win)game_modal();
    if (!modal)
        return false;
    int budget = 128;
    // Narrow yield to native OK/Yes-No confirm boxes (0x06318E78, e.g. "is saved." / "Do you want to save?")
    // so stage-complete / brain-upgrade celebration modals never hide an auto-opened stage-end vote (stage_end_vote).
    return modal_tree_has_confirm_box(modal, 0, budget);
}

// Verified EP1 cWindowManager vtable 0x01440868 slot 0x48 (0x00957D10): IWindow* GetFocus(int context) ret 4.
// CORE-05: Context 0 holds keyboard focus (BeginModal sets GetFocus(0) = modal; clicks set GetFocus(0) = child);
// context 1 holds mouse hover focus (UpdateCursorWindow forces GetFocus(1) into modal's subtree every frame).
// Return true ONLY when GetFocus(0) is a live native UTFWin::ITextEdit (0xCF428691) inside modal's subtree so
// non-overlapping OK-only modals (e.g. "Game saved", BUG-0482/BUG-0551) never suppress F9 typing.
static bool native_modal_holds_focus(Win modal)
{
    if (!modal || !gamefixes::modal_alive(modal))
        return false;
    uint8_t* wm = window_manager_raw();
    if (!wm || !skg::readable(wm, 4) || !skg::readable(*(void**)wm, 0x4C))
        return false;
    Win kb_focus = skg::vcall<Win>(wm, 0x48 / 4, 0);
    if (kb_focus && window_in_subtree(kb_focus, modal)) {
        if (gamefixes::modal_alive(kb_focus) && skg::readable(*(void**)kb_focus, 0x10) &&
            skg::vcall<void*>(kb_focus, 0x0C / 4, 0xCF428691u) != nullptr)
            return true;
    }
    return false;
}

// BUG-0599: the window steps aside (hidden for a moment) while the mod clicks the game's "game saved" box under it
static double g_aside_until;
static bool root_up() { return D.root && (sui::visible(D.root) || (H && H->time_seconds() < g_aside_until)); }

// clicks on our window are dropped now: the input lock (a caption) or a modal box of the game
static bool clicks_locked()
{
    if (input_lock() > 0)
        return true;
    if (game_modal()) {
        g_modal_seen++;
        return true;
    }
    return false;
}

static Win add_button(std::vector<Win>& page, const char* name, const Rect& r, const std::string& t,
                      std::function<void()> fn, ui_theme::BtnStyle style = ui_theme::BtnStyle::Blue)
{
    Win w = sui::button_like(D.root, D.like_button, r, t);
    if (!w)
        return nullptr;
    sui::set_font(w, D.font_body); // the dialog text font reads better than the small button font
    ui_theme::style_button(w, style);
    page.push_back(w);
    g_named[name] = w;
    g_cache[w] = Cache{t, 0, 1};
    sui::add_handler(w, [fn, w, name = std::string(name)](Win, const sui::Msg& m) {
        if (g_log_msgs && m.type != 8 && m.type != 0xC && m.type != 0xD)
            H->log(M, SK_DEBUG, "ui msg %s 0x%X src=%p %08X %08X %08X", name.c_str(), m.type, m.source, m.a, m.b, m.c);
        if (sui::is_click(m)) {
            if (vote_button(w) && g_locked_click.vote_generation != g_locked_click.shown_vote_generation)
                return true;
            trace::line("ui", "click %s", name.c_str());
            g_btn_native[w] = H->time_seconds();
            fn();
            return true;
        }
        return false;
    });
    g_btn_fn[w] = fn;
    return w;
}

// V3-B-01 / REA-B-02: Convert HWND client click coordinates into UTFWin root coordinates so post-resize
// fallback clicks under input lock hit the exact target widget (including split '<' / '>' integer steppers).
static void last_click_utfwin(int& cx, int& cy)
{
    mouse::last_click(cx, cy);
    int cw = 0, ch = 0;
    if (!mouse::client_size(cw, ch) && H)
        H->screen_size(&cw, &ch);
    Win root = sui::main_window();
    Rect rr = root ? sui::real_area(root) : (D.root ? sui::real_area(D.root) : Rect{});
    scale_client_to_utfwin(cx, cy, cw, ch, rr.w(), rr.h());
}

// Adapter connecting LockedClickController to the live F9 UTFWin dialog (BUG-0273, BUG-2235).
struct LockedClickEnv {
    bool mouse_fix() const { return mouse::g_fix; }
    bool dialog_open() const { return g_dialog.open; }
    bool root_visible() const { return D.root && sui::visible(D.root); }
    bool clicks_locked() const { return ::coop_ui::clicks_locked(); }
    bool dropdown_open() const { return g_dd_open; }
    void last_click(int& cx, int& cy) const { last_click_utfwin(cx, cy); }
    bool modal_occludes(int cx, int cy) const
    {
        Win modal = (Win)game_modal();
        return modal && modal_occludes_point(modal, cx, cy);
    }
    void* hit_dropdown_option(int cx, int cy) const
    {
        for (int i = 0; i < D.dd_count && i < Dialog::kDropdownMax; i++) {
            Win w = D.dd_opt[i];
            if (!w || !sui::visible(w) || !(sui::flags(w) & sui::kFlagEnabled))
                continue;
            Rect r = sui::screen_rect(w);
            if (cx >= r.x1 && cx < r.x2 && cy >= r.y1 && cy < r.y2)
                return w;
        }
        return nullptr;
    }
    bool dropdown_bg_contains(int cx, int cy) const
    {
        if (!D.dd_bg)
            return false;
        Rect bg = sui::screen_rect(D.dd_bg);
        return cx >= bg.x1 && cx < bg.x2 && cy >= bg.y1 && cy < bg.y2;
    }
    void request_close_dropdown() const
    {
        g_dd_want_close = true;
        g_dirty = true;
    }
    bool has_button(void* w) const { return g_btn_fn.find((Win)w) != g_btn_fn.end(); }
    std::function<void()> button_action(void* w) const
    {
        auto it = g_btn_fn.find((Win)w);
        return it != g_btn_fn.end() ? it->second : std::function<void()>{};
    }
    double native_click_at(void* w) const
    {
        auto it = g_btn_native.find((Win)w);
        return it != g_btn_native.end() ? it->second : -1.0;
    }
    bool widget_visible(void* w) const { return w && sui::visible((Win)w); }
    bool widget_enabled(void* w) const { return w && (sui::flags((Win)w) & sui::kFlagEnabled) != 0; }
    std::string widget_caption(void* w) const
    {
        auto it = g_cache.find((Win)w);
        return it != g_cache.end() ? it->second.text : std::string{};
    }
    bool is_vote_button(void* w) const { return vote_button((Win)w); }
    bool is_recipient_button(void* w) const
    {
        return w && ((Win)w == D.give_btn || (Win)w == D.jump_btn || (Win)w == D.civ_send_btn);
    }
    void on_fallback_log(void* w) const
    {
        std::string nm;
        for (auto& [n, win] : g_named)
            if (win == (Win)w)
                nm = n;
        H->log(M, SK_INFO, "ui: a click on the co-op window while the game's input is locked (a caption): pressed %s",
               nm.c_str());
    }
    void* hit_button(int cx, int cy, bool vote_stale) const
    {
        for (auto& [w, fn] : g_btn_fn) {
            if (vote_button(w) && vote_stale)
                continue;
            if (!sui::visible(w) || !(sui::flags(w) & sui::kFlagEnabled))
                continue;
            Rect r = sui::screen_rect(w);
            if (cx >= r.x1 && cx < r.x2 && cy >= r.y1 && cy < r.y2)
                return w;
        }
        return nullptr;
    }
    bool post_click_request(LockedClickRequest req) const
    {
        return sk_post_outside_frame(H, [req = std::move(req)]() mutable {
            LockedClickEnv exec_env;
            g_locked_click.execute(req, exec_env);
        });
    }
};

// a click under the game's input lock on one of our visible buttons (BUG-0273, BUG-2235); main thread
static void locked_click_tick(bool clicked)
{
    LockedClickEnv env;
    g_locked_click.tick(clicked, H->time_seconds(), env);
}

static Win add_edit(std::vector<Win>& page, const char* name, const Rect& r, const std::string& t, int max_len)
{
    Win w = sui::text_edit(D.root, r, t, D.font_body, max_len);
    if (w) {
        page.push_back(w);
        g_named[name] = w;
        g_edit_max[w] = max_len;
    }
    return w;
}

// BUG-0482: a click on one of our text lines under the game's input lock (a caption: a part found, the
// death, a nest claimed) is dropped like every click (BUG-0273), so the line never takes the focus and
// what the player types next goes nowhere (play_creature lost a chat line typed while the "new part"
// caption was up). The mod then takes the typing itself: the characters the game window takes from its
// queue (mouse::take_chars) go into that line, Backspace erases, Enter does what Enter in the line does
// (the chat: send). It stops at the next click anywhere else, when the window closes, or as soon as the
// game changes the line's text itself (it has the focus after all: never typed twice).
static void do_send_chat();
static void do_host();
static void do_join(const std::string& address);
COOP_FIX("core.ui_locked_edit_utf16", "BUG-1027", typed_text::g_utf16_fix, "ui: a line typed under the input lock counts characters (not UTF-8 bytes) against its limit, drops DEL, keeps emoji whole");
static LockedEditController g_locked_edit_ctl; // BUG-0482, BUG-0551, BUG-1027, BUG-2236

struct LockedEditEnv {
    Win cached_modal = nullptr;
    bool modal_queried = false;

    Win modal_now()
    {
        if (!modal_queried) {
            cached_modal = (Win)game_modal();
            modal_queried = true;
        }
        return cached_modal;
    }
    std::u16string take_chars(std::u16string* after) const { return mouse::take_chars(after); }
    bool native_modal_holds_focus() { return ::coop_ui::native_modal_holds_focus(modal_now()); }
    bool last_click_own() const { return mouse::last_click_own(); }
    bool mouse_fix() const { return mouse::g_fix; }
    bool dialog_open() const { return g_dialog.open; }
    bool dropdown_open() const { return g_dd_open; }
    bool root_visible() const { return D.root && sui::visible(D.root); }
    bool root_up() const { return ::coop_ui::root_up(); }
    bool clicks_locked() const { return ::coop_ui::clicks_locked(); }
    void last_click(int& cx, int& cy) const { last_click_utfwin(cx, cy); }
    bool modal_occludes(int cx, int cy)
    {
        Win m = modal_now();
        return m && modal_occludes_point(m, cx, cy);
    }
    void* hit_edit(int cx, int cy) const
    {
        for (auto& [w, n] : g_edit_max) {
            if (!sui::visible(w) || !(sui::flags(w) & sui::kFlagEnabled))
                continue;
            Rect r = sui::screen_rect(w);
            if (cx >= r.x1 && cx < r.x2 && cy >= r.y1 && cy < r.y2)
                return w;
        }
        return nullptr;
    }
    bool has_edit(void* w) const { return g_edit_max.find((Win)w) != g_edit_max.end(); }
    bool edit_visible(void* w) const { return w && sui::visible((Win)w); }
    bool edit_enabled(void* w) const { return w && (sui::flags((Win)w) & sui::kFlagEnabled) != 0; }
    int edit_max_len(void* w) const
    {
        auto it = g_edit_max.find((Win)w);
        return it != g_edit_max.end() ? it->second : 120;
    }
    std::string edit_text(void* w) const { return sui::edit_text((Win)w); }
    void set_edit_text(void* w, const std::string& t) const { sui::set_edit_text((Win)w, t); }
    bool is_chat_edit(void* w) const { return (Win)w == D.chat_edit; }
    void on_edit_enter(void* w) const
    {
        if ((Win)w == D.chat_edit)
            do_send_chat();
        else if ((Win)w == D.host_pw_edit)
            do_host();
        else if ((Win)w == D.join_pw_edit)
            do_join(sui::edit_text(D.addr_edit));
        else if ((Win)w == D.mods_search)
            g_dirty = true;
    }
    void on_edit_focus_log(void*) const
    {
        H->log(M, SK_INFO, "ui: a click on a co-op text line while the game's input is locked (a caption): "
                           "the mod takes the typing");
    }
    bool post_edit_batch(uint64_t id, uint64_t gen) const
    {
        return sk_post_outside_frame(H, [id, gen]() {
            LockedEditEnv exec_env;
            g_locked_edit_ctl.apply_batch(id, gen, exec_env);
        });
    }
};

// every frame (main thread): a click under the lock on a line starts the mod's typing, any other click ends it
// BUG-0551: a chat line typed while the host was paused saving the world for a returning guest was lost
// (play_creature, out/lab/20261104-135838): the mod took the typing (the "game saved" box is a modal window)
// and two things ended it: the mod's own click on the box's OK button (world.cpp box_task) counted as "a click
// anywhere else", and a frame held by the save took the click and the keys after it at once, and the keys of
// the frame of a click were dropped. The mod's own click no longer ends the typing, and the keys that came
// after the click in its frame go into the line.
static void locked_edit_tick(bool clicked)
{
    LockedEditEnv env;
    g_locked_edit_ctl.tick(clicked, env);
}

// ttl: seconds the text stays (0: until the session event that ends it, session_event)
static void set_status(const std::string& s, uint32_t c, double ttl = 0)
{
    g_status = s;
    g_status_color = c;
    g_status_until = ttl > 0 ? H->time_seconds() + ttl : 0;
    g_dirty = true;
}

// BUG-0104: "Connecting to ..." stayed for the whole session (the lobby showed it as the world line)
// and hid the update line on the connect page for good; the end of the join or of the session now
// replaces it
static std::string g_join_addr; // BUG-1760: last typed join address for streamer-mode redaction

void session_event(bool connected, const std::string& why)
{
    if (!g_status_fix || !g_ok)
        return;
    if (connected)
        set_status("", kYellow);
    else {
        std::string shown = mask_ip_now() ? i18n::redact_ip_error(why, g_join_addr) : why;
        set_status(std::string(T("Disconnected: ")) + shown, kRed, 30);
    }
}

void flash_status(const std::string& text, bool error, double ttl)
{
    if (!g_status_fix || !g_ok || text.empty())
        return;
    set_status(text, error ? kRed : kYellow, ttl);
}

// REA-B-20: Keep Mods-page inline status isolated from unrelated Connect/Join errors while updating g_status
// for test observability (coop.uistate status line).
static void flash_mods_status(const std::string& text, bool error, double ttl)
{
    if (text.empty())
        return;
    g_mods_status = text;
    g_mods_status_color = error ? kRed : kGreen;
    g_mods_status_until = (ttl > 0 && H) ? (H->time_seconds() + ttl) : 0.0;
    flash_status(text, error, ttl);
}

static void save_str(const char* section, const char* key, const std::string& v)
{
    // BUG-0245: SporeKit refuses a value that is not ASCII when the file could not be made Unicode
    // (it became "????" before): say so instead of losing the typed text silently at the next start
    if (H->config_set_str && H->config_set_str(M, section, key, v.c_str()) != 0)
        notify::show(std::string(T("Could not save setting: ")) + key +
                         T(", try again"),
                     "danger");
}
static std::string load_str(const char* section, const char* key, const char* def)
{
    char b[256];
    H->config_str(M, section, key, def, b, sizeof b);
    return b;
}

// the name step's Continue (and Enter in its field): the name is saved, the next start goes to Host / Join
static void do_name_ok()
{
    std::string n = sui::edit_text(D.name_edit);
    while (!n.empty() && n.back() == ' ')
        n.pop_back();
    while (!n.empty() && n.front() == ' ')
        n.erase(0, 1);
    if (n.empty()) {
        set_status(T("Type the name the other players will see"), kRed, 8);
        return;
    }
    if (A.role() != 0) { // (the name step is not shown in a session; a console join meanwhile)
        set_status(T("Leave the session to change your name"), kRed, 8);
        return;
    }
    if (n != A.name())
        A.set_name(n);
    save_str("coop", "name", A.name());
    save_str("ui", "name_chosen", "1");
    g_step = kStepChoose;
    set_status("", kYellow);
}

static std::string g_join_line; // tests: the status line of the last join (a failed name lookup replaces it at once)

static std::string mask_addr_text(const std::string& raw)
{
    // BUG-1692: unify ALL IP display masking through mask_ip_now() (covers both hide_ip and vote auto-open)
    return mask_ip_now() ? i18n::mask_ip_address(raw) : raw;
}

static bool parse_port_strict(const std::string& raw, uint16_t& out)
{
    size_t a = 0, b = raw.size();
    while (a < b && std::isspace((unsigned char)raw[a]))
        a++;
    while (b > a && std::isspace((unsigned char)raw[b - 1]))
        b--;
    if (a == b)
        return false;
    for (size_t i = a; i < b; i++)
        if (!std::isdigit((unsigned char)raw[i]))
            return false;
    std::string s = raw.substr(a, b - a);
    char* end = nullptr;
    errno = 0;
    unsigned long v = std::strtoul(s.c_str(), &end, 10);
    if (errno == ERANGE || !end || *end != '\0' || v < 1ul || v > 65535ul)
        return false;
    out = (uint16_t)v;
    return true;
}

static std::string format_address_line(bool host, const std::string& raw, float max_w = 680.f)
{
    if (raw.empty())
        return {};
    std::string addr = mask_addr_text(raw);
    const float budget = std::max(260.f, max_w - 30.f);
    std::string long_pfx = host ? T("Friends connect to: ") : T("Host address: ");
    std::string short_pfx = host ? T("Connect: ") : T("Host: ");
    // REA-B-04 / Gemini P1-1: never slice an IP:port endpoint mid-address; shorten prefix first and render whole endpoints.
    std::string line = ui_layout::format_whole_endpoints_line(
        long_pfx, short_pfx, addr, budget, [](const std::string& s) { return text_width(s); });
    // BUG-1853 / BUG-2018: when hosting on private RFC1918 LAN IPs only (no VPN/public IP),
    // avoid misleading "LAN only" wording so port-forwarded custom-port hosts see accurate public IP / VPN guidance.
    if (host && !mask_ip_now() && g_demo_addr.empty() && adapters::only_private_lan()) {
        size_t comma = addr.find(',');
        std::string first = comma == std::string::npos ? addr : addr.substr(0, comma);
        while (!first.empty() && std::isspace((unsigned char)first.back()))
            first.pop_back();
        std::string port_suf;
        size_t colon = first.rfind(':');
        if (colon != std::string::npos) {
            uint16_t parsed = 0;
            if (parse_port_strict(first.substr(colon + 1), parsed))
                port_suf = ":" + std::to_string(parsed);
        }
        std::string lan_pfx = "LAN: ";
        std::string hint = std::string(T(" (internet: public IP")) + port_suf + T(" or VPN)");
        std::string clean_addr = ui_layout::format_whole_endpoints_line(
            "", "", addr, budget, [](const std::string& s) { return text_width(s); });
        std::string full = lan_pfx + clean_addr + hint;
        if (text_width(full) <= budget) {
            line = full;
        } else {
            std::string one = lan_pfx + first + hint;
            if (text_width(one) <= budget) {
                line = one;
            } else {
                std::string shint = T(" (internet: public IP/VPN)");
                line = text_width(lan_pfx + first + shint) <= budget ? (lan_pfx + first + shint) : (lan_pfx + first);
            }
        }
    }
    return line;
}

static void do_join(const std::string& address)
{
    std::string addr = address;
    if (net::g_fix.addr_check) // BUG-0138: a leading space or the whole pasted hint line
        addr = net::Endpoint::clean(addr);
    while (!addr.empty() && addr.back() == ' ')
        addr.pop_back();
    if (addr.empty()) {
        set_status(T("Type the host's address, e.g. 192.168.1.5 or sporecoop.local"),
                   kRed);
        return;
    }
    if (net::g_fix.session_password && A.set_password && D.join_pw_edit)
        A.set_password(sui::edit_text(D.join_pw_edit));
    g_join_addr = addr;
    std::string err;
    if (!A.join(addr, err)) {
        std::string shown_err = mask_ip_now() ? i18n::redact_ip_error(err, addr) : err;
        set_status(std::string(T("Cannot join: ")) + shown_err, kRed, g_status_fix ? 30 : 0);
        return;
    }
    save_str("ui", "last_address", addr);
    // a name or an address without a port: the session uses the default port (net::kDefaultPort)
    bool port = addr.find(':') != std::string::npos;
    g_join_line = std::string(T("Connecting to ")) + mask_addr_text(addr) +
                  (port ? "" : ":" + std::to_string(net::kDefaultPort)) + "...";
    set_status(g_join_line, kYellow);
}

static void do_host()
{
    uint16_t port = A.default_port;
    if (D.port_edit && !parse_port_strict(sui::edit_text(D.port_edit), port)) {
        set_status(T("Invalid UDP port: enter a number from 1 to 65535"),
                   kRed);
        return;
    }
    if (net::g_fix.session_password && A.set_password && D.host_pw_edit)
        A.set_password(sui::edit_text(D.host_pw_edit));
    std::string err;
    if (!A.host(port, err)) {
        set_status(std::string(T("Cannot host: ")) + err, kRed);
        return;
    }
    save_str("ui", "host_port", std::to_string(port));
    set_status("", kYellow);
}

// "Report a problem": SporeKit writes mods\logs\SporeCoop-report-<time>.zip (environment, co-op state,
// the logs, faults, the screenshots of the marks); the folder opens with the file selected so the
// player can attach it. A screenshot of the screen at the click goes in first: SporeKit takes it at
// the next frame, the archive is written once it is there (at most kReportShotWait s later).
static constexpr double kReportShotWait = 4.0;
static double g_report_wait_until;  // > 0: the report waits for its screenshot
static bool g_report_queued;        // finish_report is queued outside the frame
static int g_report_shot;           // what report_shot answered (1 requested, 0 not, -1 off)

// BUG-1528 (the tearing report, out/research/dc-report-tearing-20261116.md): "Report a problem" opened Explorer with the
// archive selected; in exclusive full screen Explorer took the foreground and the game minimized itself (its own focus
// pause): the report's own log then showed a 20-30 s "freeze", and the player had to Alt+Tab back. On: while the game
// window fills its monitor (exclusive or borderless full screen) the folder is not opened; the status names it. Off
// (`coop.fix core.report_no_explorer off`): Explorer opens in every mode (0.7.16.1). tests: `coop.uistate fullscreen
// 1|0|auto` forces the answer (the lab plays windowed)
static bool g_report_fs_fix = true;
COOP_FIX("core.report_no_explorer", "BUG-1528", g_report_fs_fix,
         "ui: Report a problem does not open Explorer while the game fills the screen (it minimized the game)");

// BUG-1541: hide the co-op lobby window for one clean rendered frame when taking a Report a problem or /bug
// screenshot so the dialog does not obscure the center of the captured game scene.
static bool g_shot_hide_fix = true;
COOP_FIX("ui.report_shot_hide", "BUG-1541", g_shot_hide_fix,
         "ui: temporarily hide the co-op lobby window for one frame when taking a Report a problem or /bug screenshot");
static bool g_shot_hide;
static bool g_shot_hidden_applied;
static std::string g_shot_tag;
static std::string g_shot_caption;
static int g_shot_wait_frames;
static int g_shot_restore_frames;
static double g_shot_hide_until;

bool defer_report_shot(const char* tag, const std::string& caption)
{
    if (!g_shot_hide_fix || !g_ok || !g_dialog.open || !D.root || !sui::visible(D.root))
        return false;
    if (!tag || !*tag)
        return false;
    if (!g_shot_tag.empty())
        return true;
    g_shot_tag = tag;
    g_shot_caption = caption;
    g_shot_hide = true;
    g_shot_hidden_applied = false;
    g_shot_wait_frames = 1;
    g_shot_restore_frames = 0;
    g_shot_hide_until = H->time_seconds() + 1.5;
    g_dirty = true;
    return true;
}

bool report_shot_deferred() { return !g_shot_tag.empty(); }

static void shot_hide_tick(double now)
{
    if (!g_shot_hide)
        return;
    if (!g_shot_tag.empty()) {
        if (!g_shot_hidden_applied) {
            g_dirty = true;
            if (now >= g_shot_hide_until) {
                // Fallback if refresh could not run (never leave a report shot stuck)
                std::string tag = std::move(g_shot_tag);
                std::string cap = std::move(g_shot_caption);
                g_shot_tag.clear();
                g_shot_caption.clear();
                g_shot_hide = false;
                support::report_shot_now(tag.c_str(), cap);
                g_dirty = true;
            }
            return;
        }
        if (g_shot_wait_frames > 0) {
            g_shot_wait_frames--;
            return;
        }
        // A full frame has now rendered with D.root hidden, and we are inside Present before report_shot_on_present().
        std::string tag = std::move(g_shot_tag);
        std::string cap = std::move(g_shot_caption);
        g_shot_tag.clear();
        g_shot_caption.clear();
        int r = support::report_shot_now(tag.c_str(), cap);
        if (r > 0) {
            g_shot_restore_frames = 1;
        } else {
            g_shot_hide = false;
            g_shot_hidden_applied = false;
            g_dirty = true;
        }
        return;
    }
    if (g_shot_restore_frames > 0) {
        g_shot_restore_frames--;
        if (g_shot_restore_frames == 0) {
            g_shot_hide = false;
            g_shot_hidden_applied = false;
            g_dirty = true;
        }
        return;
    }
    if (now >= g_shot_hide_until) {
        g_shot_hide = false;
        g_shot_hidden_applied = false;
        g_dirty = true;
    }
}
static int g_test_fullscreen = -1; // tests: 1 / 0 forces the answer, -1 the game window decides
static bool game_fills_screen()
{
    if (g_test_fullscreen >= 0)
        return g_test_fullscreen == 1;
    HWND w = H->game_window ? (HWND)H->game_window() : nullptr;
    if (!w || IsIconic(w))
        return false;
    MONITORINFO mi{};
    mi.cbSize = sizeof mi;
    RECT r;
    if (!GetWindowRect(w, &r) || !GetMonitorInfoW(MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST), &mi))
        return false;
    bool caption = (GetWindowLongW(w, GWL_STYLE) & WS_CAPTION) == WS_CAPTION;
    return !caption && r.left <= mi.rcMonitor.left && r.top <= mi.rcMonitor.top && r.right >= mi.rcMonitor.right &&
           r.bottom >= mi.rcMonitor.bottom;
}
void set_test_fullscreen(int v) { g_test_fullscreen = v; }

static void finish_report(void*)
{
    g_report_queued = false;
    bool shot = g_report_shot > 0 && A.report_shot_state && A.report_shot_state() == 0;
    std::string p = A.report ? A.report() : "";
    if (p.empty()) {
        set_status(T("This SporeKit cannot write reports (update SporeCoop)"),
                   kRed);
        return;
    }
    bool round = A.report_round && A.report_round(); // F4: the host's report asked every guest for its report too
    set_status(std::string(T("Report saved: ")) + p.substr(p.find_last_of("\\/") + 1) +
                   (round ? T(" - asking the players for theirs: the session report follows")
                          : T(" - attach it to an issue on GitHub; the other players should send theirs too")) +
                   (shot ? T(". A screenshot of the game is included (coop.ini [report] screenshot=0 turns it off)")
                         : ""),
               kGreen);
    if (!g_dialog.open) // the pause menu's item: the window is closed, a panel says where the report is
        notify::show(std::string(T("Report saved: ")) + p.substr(p.find_last_of("\\/") + 1));
    std::wstring w(p.begin(), p.end()); // the path is ASCII-safe enough for /select; UTF-8 below if not
    int n = MultiByteToWideChar(CP_UTF8, 0, p.c_str(), -1, nullptr, 0);
    if (n > 0) {
        w.resize(n);
        MultiByteToWideChar(CP_UTF8, 0, p.c_str(), -1, w.data(), n);
        w.resize(n - 1);
    }
    if (g_report_fs_fix && game_fills_screen()) { // BUG-1528: Explorer would minimize the game
        H->log(M, SK_INFO, "ui: report: the folder is not opened: the game fills the screen (BUG-1528)");
        set_status(std::string(T("Report saved in SporebinEP1\\mods\\logs: ")) +
                       p.substr(p.find_last_of("\\/") + 1) +
                       T(" (the folder is not opened while the game is in full screen)"),
                   kGreen);
        return;
    }
    H->log(M, SK_INFO, "ui: report: the folder opens in Explorer");
    std::wstring args = L"/select,\"" + w + L"\"";
    ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
}

static void do_report()
{
    if (g_report_wait_until > 0 || g_report_queued)
        return; // one is being made
    g_report_shot = A.report_shot ? A.report_shot() : 0;
    if (g_report_shot > 0) {
        H->log(M, SK_INFO, "ui: report: waiting for its screenshot");
        g_report_wait_until = H->time_seconds() + kReportShotWait;
        set_status(T("Making the report..."), kYellow);
        return;
    }
    finish_report(nullptr);
}

// tick: the report's screenshot is written (or failed, or did not come): the archive, outside the frame
static void report_tick(double now)
{
    if (g_report_wait_until <= 0 || g_report_queued)
        return;
    if (A.report_shot_state && A.report_shot_state() == 1 && now < g_report_wait_until)
        return;
    g_report_wait_until = 0;
    g_report_queued = true;
    H->run_outside_frame(finish_report, nullptr);
}

// BUG-0597: why "Send my world" sends nothing now (0: it sends; 1 no world loaded; 2 nobody joined)
static int share_blocked()
{
    if (A.role() != 1 || (A.vote_active && A.vote_active()) || !A.share_state)
        return 0; // (during a vote the button is "Start now")
    return A.share_state();
}

static void do_send_chat()
{
    std::string t = sui::edit_text(D.chat_edit);
    if (t.empty())
        return;
    A.say(t);
    sui::set_edit_text(D.chat_edit, "");
    g_dirty = true;
}

static void do_set_click(int row);
static void tooltip_clear();
static void close_dropdown();
static void do_dropdown_pick(int idx);
static std::string g_report_seen; // the last session report line put into the status (F4)

static std::string format_footer_version(std::string s)
{
    // Shorten verbose Steam/GOG build tag so the footer stays on a single line next to widened localized Report button
    static const std::string kLong = "Steam (the GOG 2024 code)";
    size_t pos = s.find(kLong);
    if (pos != std::string::npos)
        s.replace(pos, kLong.size(), "Steam (GOG 2024)");
    if (D.version) {
        auto it = g_cache.find(D.version);
        if (it != g_cache.end()) {
            float max_w = it->second.box.x2 - it->second.box.x1;
            if (max_w > 120.f && text_width(s) > max_w) {
                size_t sep = s.find("  -  ");
                if (sep != std::string::npos)
                    s.replace(sep, 5, " - ");
            }
            if (max_w > 120.f && text_width(s) > max_w)
                s = cut_caption("", s, max_w + 18.f);
        }
    }
    return s;
}

// BUG-1797 (DESIGN-12) / GD-65 / GD-69 (BUG-1818): off_in_rivals settings (e.g. creature.pack_heal) are forced Off during an active Rivals stage.
static bool setting_masked_by_rivals(int id)
{
    if (id < 0 || id >= settings::kCount || !settings::kDefs[id].off_in_rivals)
        return false;
    if (settings::suppressed_in_rivals((settings::Id)id))
        return true;
    bool sp_riv = A.mode && A.mode() == modes::kSpace && spaceext::rivals();
    return sp_riv || rivals::active_in_stage();
}

// GD-69 (BUG-1818): in Galaxy Menu / another stage, detect when this off_in_rivals setting's stage is configured as Rivals
// so the Settings row displays "(off in Rivals)" instead of a misleading plain "On".
static bool setting_stage_is_rivals(int id)
{
    if (id < 0 || id >= settings::kCount || !settings::kDefs[id].off_in_rivals || !rivals::enabled())
        return false;
    const char* g = settings::kDefs[id].group;
    if (!strcmp(g, "Cell"))
        return rivals::stage_is_rivals(rivals::Stage::Cell);
    if (!strcmp(g, "Creature"))
        return rivals::stage_is_rivals(rivals::Stage::Creature);
    if (!strcmp(g, "Tribe"))
        return rivals::stage_is_rivals(rivals::Stage::Tribe);
    if (!strcmp(g, "Civilization"))
        return rivals::stage_is_rivals(rivals::Stage::Civ);
    if (!strcmp(g, "Space"))
        return rivals::stage_is_rivals(rivals::Stage::Space);
    if (!strcmp(g, "All stages"))
        return rivals::config().preset() == rivals::Preset::AllRivals;
    return false;
}

// BUG-1797 (DESIGN-15): Determine whether the active Settings baseline is Rivals or Together.
// In Custom mixed Rivals, compare against whichever preset base matches the current preset-managed values
// so toggling 1..4 stages individually never inflates the modified badge to Settings (26).
static bool active_base_is_rivals()
{
    if (!rivals::enabled())
        return false;
    rivals::Preset p = rivals::config().preset();
    if (p == rivals::Preset::AllRivals)
        return true;
    if (p == rivals::Preset::AllTogether)
        return false;
    int diff_together = 0, diff_rivals = 0;
    for (int i = 0; i < settings::kCount; i++) {
        int rv = settings::rivals_preset_value((settings::Id)i);
        if (rv < 0 || setting_masked_by_rivals(i))
            continue;
        int cur = settings::get((settings::Id)i);
        diff_together += (cur != settings::kDefs[i].def);
        diff_rivals += (cur != settings::clamp_value(i, rv));
    }
    return diff_rivals < diff_together;
}

static int active_setting_default(int id, bool rivals_base)
{
    if (rivals_base) {
        int rv = settings::rivals_preset_value((settings::Id)id);
        if (rv >= 0)
            return settings::clamp_value(id, rv);
    }
    return settings::kDefs[id].def;
}

static float tip_text_width(const std::string& s)
{
    // Cyrillic glyphs render slightly wider than the base measured advance table in Spore's dialog font
    float w = tooltip_wrap::measure(s);
    return i18n::lang() == i18n::Lang::Ru ? std::round(w * 1.08f) : w;
}

static void do_gal_pick(int slot);
static void apply_rule_preset(int preset_id);
static void open_creations_gallery();

static void release_dialog_thumbs()
{
    ui_theme::release_thumb_drawable(D.spot_thumb_drw);
    for (int i = 0; i < kGalMaxCards; i++)
        ui_theme::release_thumb_drawable(D.gal_thumb_drw[i]);
}

static void build_dialog()
{
    release_dialog_thumbs();
    Win root = sui::find(sui::main_window(), kIdDialog);
    if (root) { // left over from before a hot reload: its handlers are dead
        if (Win p = sui::parent(root))
            sui::remove_child(p, root);
    }
    root = sui::load_layout(kDialogLayout);
    if (!root) {
        H->log(M, SK_ERROR, "ui: cannot load the dialog layout %08X", kDialogLayout);
        return;
    }
    D = Dialog{};
    g_named.clear();
    g_btn_fn.clear();
    g_edit_max.clear();
    g_locked_edit_ctl.cancel_dialog();
    g_btn_native.clear();
    g_locked_click.reset_bindings();
    D.root = root;
    D.layer = sui::parent(root);
    sui::add_ref(root); // ours: the window survives mode changes that clear the layer
    sui::set_ids(root, kIdDialog, 0);
    Win text_win = sui::find(root, 0x0451D381), login = sui::find(root, 0x0519E168);
    D.font_body = sui::font(text_win);
    g_text_font = D.font_body;
    H->log(M, SK_DEBUG, "ui: dialog font %08X", D.font_body);
    D.like_button = login;
    D.font_button = sui::font(login);
    // Strip the legacy 760x660 account dialog chrome: hide all original children and clear root drawable.
    for (Win child : sui::children(root))
        sui::set_visible(child, false);
    sui::set_drawable(root, nullptr);

    const ui_theme::Chrome& ch = ui_theme::ensure();

    // ---- Cosmic Glass background & section card layers (back-to-front, NOT in g_cache) ----
    D.bg_scrim = sui::panel(root, {0, 0, g_shell.sw, g_shell.sh}, ch.scrim, false);
    if (D.bg_scrim) {
        sui::add_handler(D.bg_scrim, [](Win, const sui::Msg& m) {
            if (sui::is_click(m)) {
                if (g_dd_open) {
                    close_dropdown();
                    g_dirty = true;
                }
                return true; // absorb clicks on translucent backdrop so 3D world does not react
            }
            return false;
        });
    }
    D.bg_shell = sui::panel(root, {0, 0, 760, 660}, ch.shell, true);
    D.bg_hdr_div = sui::panel(root, {0, 0, 700, 3}, ch.divider, true);
    D.bg_foot_div = sui::panel(root, {0, 0, 700, 3}, ch.divider, true);
    D.bg_connect_card = sui::panel(root, {0, 0, 700, 400}, ch.card, true);
    D.bg_players_card = sui::panel(root, {0, 0, 600, 260}, ch.card, true);
    D.bg_chat_card = sui::panel(root, {0, 0, 600, 360}, ch.card, true);
    D.bg_creation_card = sui::panel(root, {0, 0, 440, 320}, ch.card, true);
    D.bg_spot_frame = sui::panel(root, {0, 0, 120, 120}, ch.card_gold, true);
    D.bg_actions_card = sui::panel(root, {0, 0, 440, 300}, ch.card, true);
    D.bg_gal_card = sui::panel(root, {0, 0, 1000, 600}, ch.card, true);
    D.bg_set_card = sui::panel(root, {0, 0, 1000, 600}, ch.card, true);
    D.bg_space_card = sui::panel(root, {0, 0, 1000, 600}, ch.card, true);
    D.bg_rivals_card = sui::panel(root, {0, 0, 1000, 600}, ch.card, true);
    D.bg_mods_card = sui::panel(root, {0, 0, 1000, 600}, ch.card, true);
    D.bg_mods_detail = sui::panel(root, {0, 0, 420, 480}, ch.card, true);
    D.bg_mods_opts_div = sui::panel(root, {0, 0, 400, 2}, ch.divider, true);

    // Recessed Cosmic Glass input field backings (drawn behind each ITextEdit)
    D.bg_name_input = sui::panel(root, {0, 0, 200, 36}, ch.input, true);
    D.bg_port_input = sui::panel(root, {0, 0, 120, 36}, ch.input, true);
    D.bg_hostpw_input = sui::panel(root, {0, 0, 200, 36}, ch.input, true);
    D.bg_addr_input = sui::panel(root, {0, 0, 200, 36}, ch.input, true);
    D.bg_joinpw_input = sui::panel(root, {0, 0, 200, 36}, ch.input, true);
    D.bg_chat_input = sui::panel(root, {0, 0, 300, 36}, ch.input, true);
    D.bg_gal_search = sui::panel(root, {0, 0, 200, 34}, ch.input, true);
    D.bg_mods_search = sui::panel(root, {0, 0, 200, 32}, ch.input, true);

    // ---- Common header & footer chrome ----
    std::vector<Win> common;
    D.subtitle = add_label(common, {40, 20, 400, 48}, T("CO-OP"), kGold, sui::kAlignLeft);
    D.close_btn = add_button(common, "close", {700, 18, 734, 52}, "", [] { open(false); }, ui_theme::BtnStyle::Close);
    if (D.close_btn)
        sui::set_button_borders(D.close_btn, 0.f, 0.f, 0.f, 0.f);
    D.version = add_label(common, {40, 608, 500, 630}, A.version_line ? format_footer_version(A.version_line()) : "", kDim);
    D.report_btn = add_button(common, "report", {510, 602, 720, 634}, T("Report a problem"), do_report,
                              ui_theme::BtnStyle::Blue);

    // Top navigation bar tabs (visible while in a session across Lobby / Creations / Mods / Settings / Rivals / Space;
    // Mods tab also remains accessible on pre-session Connect steps per U1)
    std::vector<Win> nav_tabs;
    D.tab_lobby = add_button(nav_tabs, "tablobby", {200, 18, 300, 50}, T("Lobby"), [] {
        tooltip_clear();
        close_dropdown();
        g_creations_page = g_mods_page = g_settings_page = g_space_page = g_rivals_page = false;
        g_dirty = true;
    }, ui_theme::BtnStyle::TabOn);
    D.creations_btn = add_button(nav_tabs, "creations", {306, 18, 430, 50}, T("Creations"), [] {
        open_creations_gallery();
    }, ui_theme::BtnStyle::TabOff);
    D.mods_tab = add_button(nav_tabs, "mods", {436, 18, 520, 50}, T("Mods"), [] {
        tooltip_clear();
        close_dropdown();
        g_mods_page = true;
        g_creations_page = g_settings_page = g_space_page = g_rivals_page = false;
        g_dirty = true;
    }, ui_theme::BtnStyle::TabOff);
    D.settings_btn = add_button(nav_tabs, "settings", {526, 18, 650, 50}, T("Settings"), [] {
        tooltip_clear();
        close_dropdown();
        g_settings_page = true;
        g_creations_page = g_mods_page = g_space_page = g_rivals_page = false;
        g_set_line.clear();
        g_dirty = true;
    }, ui_theme::BtnStyle::TabOff);
    D.rivals_btn = add_button(nav_tabs, "rivals", {656, 18, 770, 50}, T("Rivals"), [] {
        tooltip_clear();
        close_dropdown();
        g_rivals_page = true;
        D.path_picker = {};
        g_creations_page = g_mods_page = g_space_page = g_settings_page = false;
        g_dirty = true;
    }, ui_theme::BtnStyle::TabOff);
    D.space_btn = add_button(nav_tabs, "space", {776, 18, 880, 50}, T("Space"), [] {
        tooltip_clear();
        close_dropdown();
        g_space_page = true;
        g_creations_page = g_mods_page = g_rivals_page = g_settings_page = false;
        g_dirty = true;
    }, ui_theme::BtnStyle::TabOff);

    // ---- step 1: the name (first start) ----
    auto& N = D.page_name;
    D.name_hdr = add_static_label(N, {40, 116, 720, 144}, "Welcome to SporeCoop!", "Добро пожаловать в SporeCoop!", kGold);
    D.name_desc1 = add_static_label(N, {40, 156, 720, 182}, "Choose the name the other players will see.",
                                    "Выберите имя, которое увидят другие игроки.", kWhite);
    D.name_desc2 = add_static_label(N, {40, 184, 720, 210}, "You can change it later.", "Его можно сменить позже.", kDim);
    D.name_lbl = add_static_label(N, {40, 240, 225, 268}, "Your name", "Ваше имя", kWhite);
    D.name_edit = add_edit(N, "name", {230, 236, 520, 268}, A.name(), 24);
    D.name_ok = add_button(N, "nameok", {540, 232, 720, 272}, T("Continue"), do_name_ok, ui_theme::BtnStyle::Gold);

    // ---- step 2: Host or Join ----
    auto& C = D.page_choose;
    D.me_line = add_label(C, {40, 112, 520, 140}, "", kWhite);
    D.rename_btn = add_button(C, "rename", {540, 106, 720, 142}, T("Change name"), [] {
        g_step = kStepName;
        sui::set_edit_text(D.name_edit, A.name());
        set_status("", kYellow);
    }, ui_theme::BtnStyle::Blue);
    D.choose_hdr = add_static_label(C, {40, 176, 720, 204}, "What would you like to do?", "Что вы хотите сделать?", kGold);
    D.gohost_btn = add_button(C, "gohost", {40, 214, 360, 264}, T("Host a game"), [] {
        g_step = kStepHost;
        set_status("", kYellow);
    }, ui_theme::BtnStyle::Gold);
    D.gojoin_btn = add_button(C, "gojoin", {400, 214, 720, 264}, T("Join a game"), [] {
        g_step = kStepJoin;
        g_lan_first = 0;
        set_status("", kYellow);
    }, ui_theme::BtnStyle::Blue);
    D.choose_host_sub = add_static_label(C, {40, 272, 360, 296}, "Play your world, friends join you",
                                         "Ваш мир, друзья входят к вам", kDim, sui::kAlignCenter);
    D.choose_join_sub = add_static_label(C, {400, 272, 720, 296}, "Play in a friend's world",
                                         "Игра в мире друга", kDim, sui::kAlignCenter);
    D.choose_req = add_static_label(C, {40, 330, 720, 354},
                                    "Everyone needs SporeCoop and Spore with Galactic Adventures.",
                                    "Всем нужны SporeCoop и Spore с Galactic Adventures.", kDim);
    // Saved co-op worlds in Game1..GameN (or return to Game0): shown on Choose only when non-Game0 saves exist
    {
        std::vector<Win> saves_dyn;
        D.saves_btn = add_button(saves_dyn, "coopsaves", {40, 376, 460, 412}, "", [] {
            auto worlds = A.coop_worlds ? A.coop_worlds() : std::vector<SavedWorld>{};
            std::string cur_slot;
            bool non_def = A.non_default_slot && A.non_default_slot(cur_slot);
            if (worlds.size() == 1 && !non_def && A.resume_pick) {
                std::string said;
                bool ok = A.resume_pick(worlds[0].slot, worlds[0].planet, said);
                set_status(ok ? std::string(T("Loading ")) + worlds[0].planet + "..." : said,
                           ok ? kYellow : kRed, 8);
                g_dirty = true;
                return;
            }
            if (!worlds.empty() || non_def)
                open_worlds_dropdown(D.saves_btn, worlds, non_def ? cur_slot : "");
        }, ui_theme::BtnStyle::Blue);
        if (D.saves_btn)
            show(D.saves_btn, false);
    }

    // ---- step 3a: Host ----
    auto& HP = D.page_host;
    D.host_title = add_static_label(HP, {200, 108, 720, 134}, "Host a game", "Создать игру", kGold);
    D.port_lbl = add_static_label(HP, {40, 170, 225, 198}, "Port (UDP)", "Порт (UDP)", kWhite);
    D.port_edit = add_edit(HP, "port", {230, 166, 330, 198},
                           load_str("ui", "host_port", std::to_string(A.default_port).c_str()), 5);
    D.port_hint = add_static_label_fn(
        HP, {340, 170, 720, 198},
        []() {
            return std::string("(") + std::to_string(net::kDefaultPort) +
                   T(" if you are not sure)");
        },
        kDim);
    D.host_pw_lbl = add_label(HP, {40, 216, 225, 244}, T("Password"), kWhite);
    D.host_pw_edit = add_edit(HP, "hostpw", {230, 212, 520, 244}, "", 64);
    if (D.host_pw_edit)
        sui::set_edit_password(D.host_pw_edit, !g_host_pw_show);
    D.host_pw_eye = add_button(HP, "hostpweye", {540, 210, 720, 246}, T("Show"), [] {
        g_host_pw_show = !g_host_pw_show;
        if (D.host_pw_edit)
            sui::set_edit_password(D.host_pw_edit, !g_host_pw_show);
        g_dirty = true;
    }, ui_theme::BtnStyle::Blue);
    D.host_btn = add_button(HP, "host", {540, 258, 720, 298}, T("Host"), do_host, ui_theme::BtnStyle::Gold);
    D.host_lan_note = add_label(HP, {40, 314, 720, 338},
                                T("Friends on your network find your game in their list."),
                                kDim);
    D.host_net1 = add_static_label(HP, {40, 340, 720, 364}, "Over the internet: forward the UDP port on your router,",
                                   "Через интернет: откройте UDP-порт на роутере", kDim);
    D.host_net2 = add_static_label(HP, {40, 366, 720, 390}, "or play over a VPN (ZeroTier, Tailscale, Radmin VPN).",
                                   "или играйте через VPN (ZeroTier, Tailscale, Radmin VPN).", kDim);
    D.host_hint = add_label(HP, {40, 406, 720, 432}, "", kWhite);

    // ---- step 3b: Join ----
    auto& J = D.page_join;
    D.join_title = add_static_label(J, {200, 108, 720, 134}, "Join a game", "Подключиться к игре", kGold);
    D.lan_hdr = add_label(J, {40, 144, 590, 168}, "", kDim);
    D.lan_more = add_button(J, "lanmore", {600, 140, 720, 170}, T("More >"), [] {
        g_lan_first += 3;
        g_dirty = true;
    }, ui_theme::BtnStyle::Blue);
    for (int i = 0; i < 3; i++) {
        char nm[16];
        snprintf(nm, sizeof nm, "lan%d", i);
        D.lan_rows[i] = add_button(J, nm, {40, 174.f + i * 36, 720, 206.f + i * 36}, "", [i] {
            if (!D.lan_addr[i].empty()) {
                sui::set_edit_text(D.addr_edit, D.lan_addr[i]);
                if (D.lan_locked[i] && net::g_fix.session_password && D.join_pw_edit &&
                    sui::edit_text(D.join_pw_edit).empty()) {
                    set_status(T("This server requires a password - enter it below and click Join"),
                               kYellow, 15);
                    return;
                }
                do_join(D.lan_addr[i]);
            }
        }, ui_theme::BtnStyle::Blue);
    }
    D.join_or_lbl = add_static_label(J, {40, 286, 720, 310}, "Or type the host's address", "Или введите адрес хоста", kGold);
    D.addr_lbl = add_static_label(J, {40, 320, 225, 348}, "Address", "Адрес", kWhite);
    D.addr_edit = add_edit(J, "address", {230, 316, 520, 348}, load_str("ui", "last_address", ""), 64);
    if (D.addr_edit)
        sui::set_edit_password(D.addr_edit, mask_ip_now());
    D.join_btn = add_button(J, "join", {540, 314, 720, 350}, T("Join"),
                            [] { do_join(sui::edit_text(D.addr_edit)); }, ui_theme::BtnStyle::Gold);
    D.join_pw_lbl = add_label(J, {40, 360, 225, 388}, T("Password"), kWhite);
    D.join_pw_edit = add_edit(J, "joinpw", {230, 356, 520, 388}, "", 64);
    if (D.join_pw_edit)
        sui::set_edit_password(D.join_pw_edit, !g_join_pw_show);
    D.join_pw_eye = add_button(J, "joinpweye", {540, 354, 720, 390}, T("Show"), [] {
        g_join_pw_show = !g_join_pw_show;
        if (D.join_pw_edit)
            sui::set_edit_password(D.join_pw_edit, !g_join_pw_show);
        g_dirty = true;
    }, ui_theme::BtnStyle::Blue);
    D.join_ip_hint = add_static_label_fn(
        J, {40, 396, 720, 418},
        []() {
            return std::string(T("IP or host name (default port ")) +
                   std::to_string(net::kDefaultPort) + T(", e.g. 192.168.1.5)");
        },
        kDim);
    D.rec_hdr = add_label(J, {40, 424, 590, 448}, "", kDim);
    g_named["rechdr"] = D.rec_hdr;
    D.rec_more = add_button(J, "recmore", {600, 420, 720, 450}, T("More >"), [] {
        g_rec_first += (g_compact_footer ? 2 : 3);
        g_dirty = true;
    }, ui_theme::BtnStyle::Blue);
    for (int i = 0; i < 3; i++) {
        char nm[16];
        snprintf(nm, sizeof nm, "rec%d", i);
        D.rec_rows[i] = add_button(J, nm, {40, 454.f + i * 30, 720, 482.f + i * 30}, "", [i] {
            if (!D.rec_addr[i].empty()) {
                sui::set_edit_text(D.addr_edit, D.rec_addr[i]);
                set_status(std::string(T("Selected ")) + mask_addr_text(D.rec_addr[i]), kYellow, 8);
                g_dirty = true;
            }
        }, ui_theme::BtnStyle::Blue);
    }

    // shared by the connect steps: Back (Host / Join), the status line and the update button
    std::vector<Win> steps;
    D.back_btn = add_button(steps, "back", {40, 104, 180, 136}, T("< Back"), [] {
        g_step = kStepChoose;
        set_status("", kYellow);
    }, ui_theme::BtnStyle::Blue);
    D.status = add_label(steps, {40, 548, 560, 576}, "", kYellow);
    D.update_btn = add_button(steps, "update", {570, 544, 720, 580}, "", [] {
        if (A.update_do)
            A.update_do();
        g_dirty = true;
    }, ui_theme::BtnStyle::Gold);

    // ---- lobby page ----
    auto& L = D.page_lobby;
    D.session = add_label(L, {40, 104, 720, 130}, "", kWhite);
    D.col_player_hdr = add_static_label(L, {40, 138, 280, 162}, "Player", "Игрок", kDim);
    D.col_color_hdr = add_static_label(L, {280, 138, 345, 162}, "Colour", "Цвет", kDim);
    D.stage_hdr = add_label(L, {345, 138, 540, 162}, T("Stage"), kDim);
    D.col_ping_hdr = add_static_label(L, {540, 138, 620, 162}, "Ping", "Пинг", kDim);
    D.col_ready_hdr = add_static_label(L, {620, 138, 720, 162}, "Ready", "Готов", kDim);
    for (int i = 0; i < 4; i++) {
        float y = 166.f + i * 28;
        D.row_name[i] = add_label(L, {40, y, 280, y + 26}, "", kWhite);
        D.row_swatch[i] = sui::panel(root, {282, y + 4, 312, y + 20}, ch.swatch, true);
        D.row_color[i] = add_label(L, {280, y, 318, y + 26}, "", kDim);
        D.row_stage[i] = add_label(L, {345, y, 540, y + 26}, "", kWhite);
        D.row_ping[i] = add_label(L, {540, y, 620, y + 26}, "", kWhite);
        D.row_ready[i] = add_label(L, {620, y, 720, y + 26}, "", kWhite);
    }
    D.color_btn = add_button(L, "colour", {318, 167, 346, 191}, ">", [] {
        std::string line;
        bool ok = A.color_next && A.color_next(line);
        set_status(line, ok ? kGreen : kRed, 6);
    }, ui_theme::BtnStyle::Blue);
    if (D.color_btn)
        sui::set_button_borders(D.color_btn, 2.f, 2.f, 2.f, 2.f);
    D.address = add_label(L, {40, 282, 720, 306}, "", kDim);
    D.world = add_label(L, {40, 308, 720, 334}, "", kYellow);
    D.chat_hdr = add_static_label(L, {40, 314, 400, 336}, "Session chat", "Чат сессии", kGold);
    for (int i = 0; i < kMaxChatLines; i++)
        D.chat_lines[i] = add_label(L, {40, 338.f + i * 23, 720, 360.f + i * 23}, "", kWhite);
    std::vector<Win> arrows;
    D.chat_up = add_button(arrows, "chatup", {722, 338, 756, 368}, "^", [] { g_chat_scroll++; g_dirty = true; },
                           ui_theme::BtnStyle::Blue);
    D.chat_down = add_button(arrows, "chatdown", {722, 398, 756, 428}, "v", [] { g_chat_scroll--; g_dirty = true; },
                             ui_theme::BtnStyle::Blue);
    if (D.chat_up)
        sui::set_button_borders(D.chat_up, 2.f, 2.f, 2.f, 2.f);
    if (D.chat_down)
        sui::set_button_borders(D.chat_down, 2.f, 2.f, 2.f, 2.f);

    // Creation & Stage Spotlight panel
    D.spot_hdr = add_static_label(L, {40, 404, 400, 428}, "My Creation & Stage", "Моё творение и этап", kGold);
    D.spot_thumb = sui::panel(root, {0, 0, 104, 104}, nullptr, true);
    D.creation = add_label(L, {40, 434, 560, 460}, "", kGold);
    g_named["creationline"] = D.creation;
    D.creation_prev = add_button(L, "cprev", {570, 430, 640, 460}, "<", [] {
        bool civ_rivals_on = A.mode && A.mode() == modes::kCiv && rivals::stage_is_rivals(rivals::Stage::Civ);
        if (A.mode && A.mode() == 0x1654C04 && A.civ_role_cycle && !g_row_creation && !civ_rivals_on) {
            const uint8_t cur = A.civ_role ? (uint8_t)(A.civ_role() & 3) : (uint8_t)0;
            const bool cd = A.civ_role_cooldown && A.civ_role_cooldown() > 0;
            A.civ_role_cycle(role_logic::ui_role_cycle_delta(cur, -1, g_civ_reclaim_role, cd, g_civ_rejected_mask));
        } else if (A.creation_cycle) {
            A.creation_cycle(-1);
        }
        g_dirty = true;
    }, ui_theme::BtnStyle::Blue);
    D.jump_btn = add_button(L, "jump", {400, 430, 560, 460}, "", [] {
        if (A.jump_do)
            A.jump_do();
        g_dirty = true;
    }, ui_theme::BtnStyle::Blue);
    D.give_btn = add_button(L, "give", {570, 430, 720, 460}, "", [] {
        if (A.give_do)
            A.give_do();
        g_dirty = true;
    }, ui_theme::BtnStyle::Gold);
    D.give_next = add_button(L, "givenext", {520, 430, 560, 460}, ">", [] {
        if (A.give_cycle)
            A.give_cycle();
        g_dirty = true;
    }, ui_theme::BtnStyle::Blue);
    D.creation_next = add_button(L, "cnext", {650, 430, 720, 460}, ">", [] {
        bool civ_rivals_on = A.mode && A.mode() == modes::kCiv && rivals::stage_is_rivals(rivals::Stage::Civ);
        if (A.mode && A.mode() == 0x1654C04 && A.civ_role_cycle && !g_row_creation && !civ_rivals_on) {
            const uint8_t cur = A.civ_role ? (uint8_t)(A.civ_role() & 3) : (uint8_t)0;
            const bool cd = A.civ_role_cooldown && A.civ_role_cooldown() > 0;
            A.civ_role_cycle(role_logic::ui_role_cycle_delta(cur, 1, g_civ_reclaim_role, cd, g_civ_rejected_mask));
        } else if (A.creation_cycle) {
            A.creation_cycle(1);
        }
        g_dirty = true;
    }, ui_theme::BtnStyle::Blue);
    D.browse_models_btn = add_button(L, "browsemodels", {500, 430, 720, 460}, T("Browse Models"), [] {
        open_creations_gallery();
    }, ui_theme::BtnStyle::Blue);
    if (D.creation_prev)
        sui::set_button_borders(D.creation_prev, 2.f, 2.f, 2.f, 2.f);
    if (D.creation_next)
        sui::set_button_borders(D.creation_next, 2.f, 2.f, 2.f, 2.f);
    if (D.give_next)
        sui::set_button_borders(D.give_next, 2.f, 2.f, 2.f, 2.f);

    D.creation_up = add_label(L, {40, 404, 560, 430}, "", kGold);
    g_named["creationup"] = D.creation_up;
    D.cup_prev = add_button(L, "cupprev", {570, 404, 640, 430}, "<", [] {
        if (A.creation_cycle)
            A.creation_cycle(-1);
        g_dirty = true;
    }, ui_theme::BtnStyle::Blue);
    D.cup_next = add_button(L, "cupnext", {650, 404, 720, 430}, ">", [] {
        if (A.creation_cycle)
            A.creation_cycle(1);
        g_dirty = true;
    }, ui_theme::BtnStyle::Blue);
    if (D.cup_prev)
        sui::set_button_borders(D.cup_prev, 2.f, 2.f, 2.f, 2.f);
    if (D.cup_next)
        sui::set_button_borders(D.cup_next, 2.f, 2.f, 2.f, 2.f);

    D.lineage_btn = add_button(L, "lineage", {260, 558, 720, 590}, "", [] {
        if (A.lineage_toggle)
            A.lineage_toggle();
        g_dirty = true;
    }, ui_theme::BtnStyle::Blue);
    D.vote_mode_btn = add_button(L, "votemode", {450, 558, 720, 592}, "", [] {
        if (A.vote_toggle_next_stage)
            A.vote_toggle_next_stage();
        g_dirty = true;
    }, ui_theme::BtnStyle::Blue);
    D.chat_edit = add_edit(L, "chatedit", {40, 466, 560, 498}, "", 120);
    D.send_btn = add_button(L, "send", {570, 462, 720, 502}, T("Send"), do_send_chat, ui_theme::BtnStyle::Blue);
    D.ready_btn = add_button(L, "ready", {40, 510, 240, 550}, "", [] {
        A.set_ready(!A.ready());
        g_dirty = true;
    }, ui_theme::BtnStyle::Gold);
    D.vote_reject_btn = add_button(L, "votereject", {260, 510, 480, 550}, T("Not yet"), [] {
        if (A.vote_reject)
            A.vote_reject();
        g_dirty = true;
    }, ui_theme::BtnStyle::Red);
    if (D.vote_reject_btn)
        show(D.vote_reject_btn, false);
    D.share_btn = add_button(L, "share", {260, 510, 480, 550}, T("Send my world"), [] {
        if (g_share_mode == ShareBtnMode::StartNow) {
            if (A.start_vote_now)
                A.start_vote_now();
            g_dirty = true;
            return;
        }
        if (A.vote_active && A.vote_active())
            return;
        if (g_share_mode == ShareBtnMode::JoinAdventure) {
            std::string err;
            if (A.join_adventure_do && A.join_adventure_do(err)) {
                set_status(T("Joining adventure..."), kYellow, 8);
                open(false);
            } else {
                set_status(err.empty() ? T("Cannot join adventure right now") : err,
                           kRed, 8);
            }
            g_dirty = true;
            return;
        }
        if (A.role() != 1)
            return;
        int why = share_blocked();
        std::string planet, said;
        if (why == 1 && A.resume && A.resume(planet) && A.resume_do) {
            bool ok = A.resume_do(said);
            set_status(ok ? std::string(T("Loading ")) + planet + "..." : said, ok ? kYellow : kRed, 8);
            g_dirty = true;
            return;
        }
        if (why) {
            set_status(why == 1 ? T("Start or load a game first: friends who join get it by themselves")
                                : T("Nobody has joined yet: friends who join get your world by themselves"),
                       kYellow, 8);
            return;
        }
        A.share_world();
        set_status(T("Sending the world to everyone..."), kYellow, g_status_fix ? 5 : 0);
    }, ui_theme::BtnStyle::Blue);
    {
        std::vector<Win> more_dyn;
        D.share_more = add_button(more_dyn, "sharemore", {446, 510, 480, 550}, "v", [] {
            if (g_share_mode == ShareBtnMode::JoinAdventure) {
                auto offers = adventure::host_invites();
                if (offers.size() > 1)
                    open_adv_invites_dropdown(D.share_btn, offers);
                return;
            }
            auto worlds = A.coop_worlds ? A.coop_worlds() : std::vector<SavedWorld>{};
            std::string cur_slot;
            bool non_def = A.non_default_slot && A.non_default_slot(cur_slot);
            if (!worlds.empty() || non_def)
                open_worlds_dropdown(D.share_btn, worlds, non_def ? cur_slot : "");
        }, ui_theme::BtnStyle::Blue);
        if (D.share_more) {
            sui::set_button_borders(D.share_more, 2.f, 2.f, 2.f, 2.f);
            show(D.share_more, false);
        }
    }
    D.leave_btn = add_button(L, "leave", {500, 510, 720, 550}, "", [] {
        A.leave();
        set_status(T("Left the session"), kYellow, g_status_fix ? 5 : 0);
    }, ui_theme::BtnStyle::Red);
    D.ask_btn = add_button(L, "askreports", {40, 558, 440, 592},
                           T("Ask the players for their reports"), [] {
                               std::string line = A.ask_reports ? A.ask_reports()
                                                                : T("Not available in this version yet");
                               if (!line.empty())
                                   set_status(line, kYellow, 10);
                           }, ui_theme::BtnStyle::Blue);
    D.civ_send_btn = add_button(L, "civsend", {450, 558, 676, 592}, "", [] {
        std::string err;
        bool ok = A.civ_send_money_do && A.civ_send_money_do(err);
        if (!ok)
            set_status(err.empty() ? T("Transfer failed") : err, kRed, 5);
        else if (civ_wallet::sends_request())
            set_status(T("Transfer requested"), kYellow, 5);
        else
            set_status(T("Sent $500"), kGreen, 5);
        g_dirty = true;
    }, ui_theme::BtnStyle::Gold);
    D.civ_send_next = add_button(L, "civsendnext", {680, 558, 720, 592}, ">", [] {
        if (A.give_cycle)
            A.give_cycle();
        g_dirty = true;
    }, ui_theme::BtnStyle::Blue);
    if (D.civ_send_next)
        sui::set_button_borders(D.civ_send_next, 2.f, 2.f, 2.f, 2.f);
    if (D.civ_send_btn)
        show(D.civ_send_btn, false);
    if (D.civ_send_next)
        show(D.civ_send_next, false);
    D.rask = add_label(L, {40, 562, 400, 590}, "", kGold);
    g_named["rask"] = D.rask;
    D.rline = add_label(L, {450, 562, 720, 590}, "", kYellow);
    g_named["rline"] = D.rline;
    D.rsend = add_button(L, "rsend", {410, 558, 560, 592}, T("Send"), [] {
        if (A.report_answer)
            A.report_answer(true);
        g_dirty = true;
    }, ui_theme::BtnStyle::Gold);
    D.rnosend = add_button(L, "rnosend", {570, 558, 720, 592}, T("Don't send"), [] {
        if (A.report_answer)
            A.report_answer(false);
        g_dirty = true;
    }, ui_theme::BtnStyle::Red);

    // ---- Visual Creations & Models Gallery Page ----
    auto& CR = D.page_creations;
    static const char* const kGalCatEn[5] = {"Cells", "Creatures", "Spaceships", "Civ Models", "Outfits & Captains"};
    for (int i = 0; i < 5; i++) {
        char nm[16];
        snprintf(nm, sizeof nm, "galcat%d", i);
        D.gal_cat_btn[i] = add_button(CR, nm, {40.f + i * 130.f, 96.f, 162.f + i * 130.f, 128.f}, T(kGalCatEn[i]),
                                      [i] {
                                          g_gal_cat = i;
                                          g_gal_sub = 0;
                                          g_gal_first = 0;
                                          g_gal_status.clear();
                                          g_dirty = true;
                                      },
                                      ui_theme::BtnStyle::TabOff);
    }
    D.gal_search_lbl = add_label(CR, {610, 98, 694, 126}, T("Search:"), kDim, sui::kAlignRight);
    D.gal_search = add_edit(CR, "galsearch", {700, 96, 900, 128}, "", 40);
    D.gal_sub_prev = add_button(CR, "galsubprev", {40, 136, 76, 164}, "<", [] {
        int max_sub = (g_gal_cat == 3) ? 13 : 2;
        g_gal_sub = (g_gal_sub + max_sub - 1) % max_sub;
        g_gal_first = 0;
        g_gal_status.clear();
        g_dirty = true;
    }, ui_theme::BtnStyle::Blue);
    if (D.gal_sub_prev)
        sui::set_button_borders(D.gal_sub_prev, 2.f, 2.f, 2.f, 2.f);
    D.gal_sub_lbl = add_label(CR, {84, 138, 340, 162}, "", kGold);
    D.gal_sub_next = add_button(CR, "galsubnext", {346, 136, 382, 164}, ">", [] {
        int max_sub = (g_gal_cat == 3) ? 13 : 2;
        g_gal_sub = (g_gal_sub + 1) % max_sub;
        g_gal_first = 0;
        g_gal_status.clear();
        g_dirty = true;
    }, ui_theme::BtnStyle::Blue);
    if (D.gal_sub_next)
        sui::set_button_borders(D.gal_sub_next, 2.f, 2.f, 2.f, 2.f);
    D.gal_status = add_label(CR, {400, 138, 900, 162}, "", kDim);
    D.gal_empty = add_label(CR, {80, 310, 860, 346}, "", kDim, sui::kAlignCenter);
    for (int i = 0; i < kGalMaxCards; i++) {
        char nm[16];
        snprintf(nm, sizeof nm, "galcard%d", i);
        // Empty caption on clickable card button so thumb/name/badge sit cleanly on top without text collisions.
        D.gal_card[i] = add_button(CR, nm, {40, 180, 260, 340}, "", [i] { do_gal_pick(i); }, ui_theme::BtnStyle::CardIdle);
        if (D.gal_card[i])
            sui::set_button_borders(D.gal_card[i], 4.f, 4.f, 4.f, 4.f);
        D.gal_thumb[i] = sui::panel(root, {80, 190, 180, 290}, nullptr, true);
        D.gal_name[i] = add_label(CR, {48, 296, 252, 318}, "", kWhite, sui::kAlignCenter);
        D.gal_badge[i] = add_label(CR, {48, 318, 252, 338}, "", kGreen, sui::kAlignCenter);
        if (D.gal_name[i])
            sui::set_flag(D.gal_name[i], sui::kFlagIgnoreMouse, true);
        if (D.gal_badge[i])
            sui::set_flag(D.gal_badge[i], sui::kFlagIgnoreMouse, true);
    }
    D.gal_back = add_button(CR, "galback", {40, 548, 216, 584}, T("< Lobby"), [] {
        tooltip_clear();
        g_creations_page = false;
        g_dirty = true;
    }, ui_theme::BtnStyle::Blue);
    D.gal_prev = add_button(CR, "galprev", {500, 548, 564, 584}, "<", [] {
        g_gal_first = std::max(0, g_gal_first - g_shell.gal_per_page);
        g_dirty = true;
    }, ui_theme::BtnStyle::Blue);
    D.gal_pageno = add_label(CR, {568, 552, 640, 580}, "", kDim, sui::kAlignCenter);
    D.gal_next = add_button(CR, "galnext", {644, 548, 708, 584}, ">", [] {
        if (g_gal_first + g_shell.gal_per_page < g_gal_total)
            g_gal_first += g_shell.gal_per_page;
        g_dirty = true;
    }, ui_theme::BtnStyle::Blue);

    // ---- settings page (settings_core.h kDefs by group + local Display & Network groups + category chips + presets) ----
    auto& G = D.page_settings;
    D.set_title = add_label(G, {40, 104, 300, 130}, T("Session settings"), kGold);
    static const char* const kSetTabEn[ui_layout::kSetTabCount] = {
        "All", "Gameplay", "Stages", "Display & UI", "Network & Library"};
    for (int i = 0; i < ui_layout::kSetTabCount; i++) {
        char nm[16];
        snprintf(nm, sizeof nm, "settab%d", i);
        D.set_tab_btn[i] = add_button(G, nm, {320.f + i * 110.f, 102.f, 424.f + i * 110.f, 130.f}, T(kSetTabEn[i]),
                                      [i] {
                                          close_dropdown();
                                          tooltip_clear();
                                          g_set_tab = i;
                                          g_set_first = 0;
                                          g_dirty = true;
                                      },
                                      ui_theme::BtnStyle::TabOff);
    }
    D.set_note = add_label(G, {40, 130, 720, 154}, "", kDim);
    D.preset_lbl = add_label(G, {320.f, 134.f, 396.f, 158.f}, T("Preset:"), kDim, sui::kAlignRight);
    static const char* const kPresetEn[ui_layout::kPresetCount] = {"Classic", "Hardcore", "Rivals", "Casual"};
    for (int i = 0; i < ui_layout::kPresetCount; i++) {
        char nm[16];
        snprintf(nm, sizeof nm, "preset%d", i);
        D.preset_btn[i] = add_button(G, nm, {400.f + i * 96.f, 132.f, 490.f + i * 96.f, 158.f}, T(kPresetEn[i]),
                                     [i] { apply_rule_preset(i); }, ui_theme::BtnStyle::Blue);
    }
    D.preset_reset_btn = add_button(G, "presetreset", {800.f, 132.f, 900.f, 158.f}, T("Defaults"),
                                    [] { apply_rule_preset(ui_layout::kPresetClassic); }, ui_theme::BtnStyle::Blue);
    for (int i = 0; i < kSetRows; i++) {
        float y = 160.f + i * 27;
        char nm[16];
        D.set_label[i] = add_label(G, {56, y + 1, 422, y + 25}, "", kWhite);
        snprintf(nm, sizeof nm, "set%d", i);
        D.set_btn[i] = add_button(G, nm, {428, y, 584, y + 25}, "", [i] { do_set_click(i); }, ui_theme::BtnStyle::Blue);
        D.set_tag[i] = add_label(G, {590, y + 1, 750, y + 25}, "", kDim);
        D.set_id[i] = -1;
    }
    D.set_line = add_label(G, {40, 514, 720, 538}, "", kDim);
    D.set_back = add_button(G, "setback", {40, 548, 220, 588}, T("< Lobby"), [] {
        tooltip_clear();
        g_settings_page = false;
        g_dirty = true;
    }, ui_theme::BtnStyle::Blue);
    D.set_prev = add_button(G, "setprev", {500, 548, 564, 588}, "<", [] {
        tooltip_clear();
        g_set_first = std::max(0, g_set_first - kSetRows);
        g_dirty = true;
    }, ui_theme::BtnStyle::Blue);
    D.set_pageno = add_label(G, {568, 554, 640, 582}, "", kDim, sui::kAlignCenter);
    D.set_next = add_button(G, "setnext", {644, 548, 708, 588}, ">", [] {
        tooltip_clear();
        if (g_set_first + kSetRows < g_set_total)
            g_set_first += kSetRows;
        g_dirty = true;
    }, ui_theme::BtnStyle::Blue);

    // ---- Space page ----
    auto& S = D.page_space;
    D.space_title = add_label(S, {40, 104, 720, 130}, T("Your galaxy together"), kGold);
    for (int i = 0; i < kSpaceRows; i++) {
        float y = 136.f + i * 29;
        char nm[16];
        D.space_text[i] = add_label(S, {40, y + 2, 545, y + 27}, "", kWhite);
        snprintf(nm, sizeof nm, "sbtn%d", i);
        D.space_button[i] = add_button(S, nm, {555, y, 720, y + 27}, "", [i] {
            if (!D.space_action[i])
                return;
            sk_post_outside_frame(H, std::function<void()>(D.space_action[i]));
            g_dirty = true;
        }, ui_theme::BtnStyle::Blue);
    }
    D.space_back = add_button(S, "sback", {40, 548, 220, 588}, T("< Lobby"), [] {
        g_space_page = false;
        g_dirty = true;
    }, ui_theme::BtnStyle::Blue);
    D.space_prev = add_button(S, "sprev", {500, 548, 564, 588}, "<", [] {
        g_space_first = std::max(0, g_space_first - kSpaceRows);
        g_dirty = true;
    }, ui_theme::BtnStyle::Blue);
    D.space_pageno = add_label(S, {568, 554, 640, 582}, "", kDim, sui::kAlignCenter);
    D.space_next = add_button(S, "snext", {644, 548, 708, 588}, ">", [] {
        if (g_space_first + kSpaceRows < g_space_total)
            g_space_first += kSpaceRows;
        g_dirty = true;
    }, ui_theme::BtnStyle::Blue);

    // ---- Rivals / Race page (WP-R1, BUG-0794) ----
    auto& R = D.page_rivals;
    D.rivals_title = add_label(R, {40, 104, 720, 130}, T("Rivals & Race"), kGold);
    for (int i = 0; i < kRivalsRows; i++) {
        float y = 136.f + i * 29;
        char nm[16];
        D.rivals_text[i] = add_label(R, {40, y + 2, 545, y + 27}, "", kWhite);
        snprintf(nm, sizeof nm, "rrow%d", i);
        g_named[nm] = D.rivals_text[i];
        snprintf(nm, sizeof nm, "rbtn%d", i);
        D.rivals_button[i] = add_button(R, nm, {555, y, 720, y + 27}, "", [i] {
            if (!D.rivals_action[i])
                return;
            sk_post_outside_frame(H, std::function<void()>(D.rivals_action[i]));
            g_dirty = true;
        }, ui_theme::BtnStyle::Blue);
    }
    D.rivals_back = add_button(R, "rback", {40, 548, 220, 588}, T("< Lobby"), [] {
        g_rivals_page = false;
        g_dirty = true;
    }, ui_theme::BtnStyle::Blue);
    D.rivals_prev = add_button(R, "rprev", {500, 548, 564, 588}, "<", [] {
        g_rivals_first = std::max(0, g_rivals_first - kRivalsRows);
        g_dirty = true;
    }, ui_theme::BtnStyle::Blue);
    D.rivals_pageno = add_label(R, {568, 554, 640, 582}, "", kDim, sui::kAlignCenter);
    D.rivals_next = add_button(R, "rnext", {644, 548, 708, 588}, ">", [] {
        if (g_rivals_first + kRivalsRows < g_rivals_total)
            g_rivals_first += kRivalsRows;
        g_dirty = true;
    }, ui_theme::BtnStyle::Blue);

    // ---- Cosmic Glass F9 Mods Manager page (mods/coop/ui_mods_layout.h) ----
    auto& MD = D.page_mods;
    D.mods_back = add_button(MD, "modsback", {40, 100, 152, 132}, T("< Back"), [] {
        tooltip_clear();
        close_dropdown();
        g_mods_compact_opts = false;
        g_mods_page = false;
        g_dirty = true;
    }, ui_theme::BtnStyle::Blue);
    D.mods_search_lbl = add_label(MD, {160, 103, 240, 129}, T("Search:"), kDim, sui::kAlignRight);
    D.mods_search = add_edit(MD, "modssearch", {250, 102, 460, 130}, "", 48);
    D.mods_search_ph = add_label(MD, {256, 104, 454, 128}, T("Search mods..."), kDim);
    if (D.mods_search_ph)
        sui::set_flag(D.mods_search_ph, sui::kFlagIgnoreMouse, true);
    static const char* const kModFilterKeys[mods_layout::kFilterCount] = {
        "All", "Co-op SDK", "Packages", "External", "Issues"};
    for (int i = 0; i < mods_layout::kFilterCount; i++) {
        char nm[20];
        snprintf(nm, sizeof nm, "modsfilter%d", i);
        D.mods_filter[i] = add_button(MD, nm, {470.f + i * 86.f, 102.f, 550.f + i * 86.f, 130.f},
                                      T(kModFilterKeys[i]), [i] {
                                          tooltip_clear();
                                          close_dropdown();
                                          g_mods_compact_opts = false;
                                          g_mods_view.set_filter((mods_layout::ModFilterCat)i);
                                          g_dirty = true;
                                      },
                                      i == 0 ? ui_theme::BtnStyle::TabOn : ui_theme::BtnStyle::TabOff);
    }
    D.mods_empty_title = add_label(MD, {60, 220, 620, 244}, "", kWhite, sui::kAlignCenter);
    D.mods_empty_sub = add_label(MD, {60, 250, 620, 272}, "", kDim, sui::kAlignCenter);
    for (int i = 0; i < mods_layout::kMaxRows; i++) {
        char nm[20];
        snprintf(nm, sizeof nm, "modsel%d", i);
        // Empty-caption row card button strictly left of mods_act_btn[i] so hit testing and layout checks stay disjoint.
        D.mods_row_btn[i] = add_button(MD, nm, {40, 148.f + i * 44.f, 440, 188.f + i * 44.f}, "",
                                       [i] { do_mod_select_row(i); }, ui_theme::BtnStyle::CardIdle);
        if (D.mods_row_btn[i])
            sui::set_button_borders(D.mods_row_btn[i], 4.f, 4.f, 4.f, 4.f);
        D.mods_name[i] = add_label(MD, {48, 152.f + i * 44.f, 290, 184.f + i * 44.f}, "", kWhite);
        D.mods_badge[i] = add_label(MD, {298, 152.f + i * 44.f, 434, 184.f + i * 44.f}, "", kDim, sui::kAlignRight);
        if (D.mods_name[i])
            sui::set_flag(D.mods_name[i], sui::kFlagIgnoreMouse, true);
        if (D.mods_badge[i])
            sui::set_flag(D.mods_badge[i], sui::kFlagIgnoreMouse, true);
        snprintf(nm, sizeof nm, "modbtn%d", i);
        D.mods_act_btn[i] = add_button(MD, nm, {448, 154.f + i * 44.f, 560, 182.f + i * 44.f}, T("Off"),
                                       [i] { do_mod_row_action(i); }, ui_theme::BtnStyle::ToggleOff);
    }
    // Right Inspector (Wide mode) / Bottom Strip + Compact Inspector (Compact mode)
    D.mods_detail_title = add_label(MD, {600, 148, 980, 172}, "", kGold);
    D.mods_detail_meta = add_label(MD, {600, 176, 980, 196}, "", kCyan);
    for (int li = 0; li < mods_layout::kMaxDescLines; li++)
        D.mods_detail_desc_lines[li] = add_label(MD, {600, 200.f + li * 22.f, 980, 220.f + li * 22.f}, "", kWhite);
    D.mods_detail_meta_sub = add_label(MD, {600, 290, 980, 308}, "", kDim);
    D.mods_peers_hdr = add_label(MD, {600, 316, 980, 336}, T("Peer Sync Status"), kGold);
    for (int p = 0; p < mods_layout::kMaxDetailPeers; p++)
        D.mods_peers[p] = add_label(MD, {606, 340.f + p * 24.f, 980, 362.f + p * 24.f}, "", kDim);
    D.mods_opts_hdr = add_label(MD, {600, 444, 860, 466}, T("Mod Options"), kGold);
    D.mods_opt_prev = add_button(MD, "modsoptprev", {866, 444, 902, 466}, "<", [] {
        tooltip_clear();
        close_dropdown();
        g_mods_opt_page = std::max(0, g_mods_opt_page - 1);
        g_dirty = true;
    }, ui_theme::BtnStyle::Blue);
    if (D.mods_opt_prev)
        sui::set_button_borders(D.mods_opt_prev, 2.f, 2.f, 2.f, 2.f);
    D.mods_opt_page = add_label(MD, {906, 446, 944, 464}, "1/1", kDim, sui::kAlignCenter);
    D.mods_opt_next = add_button(MD, "modsoptnext", {948, 444, 984, 466}, ">", [] {
        tooltip_clear();
        close_dropdown();
        g_mods_opt_page++;
        g_dirty = true;
    }, ui_theme::BtnStyle::Blue);
    if (D.mods_opt_next)
        sui::set_button_borders(D.mods_opt_next, 2.f, 2.f, 2.f, 2.f);
    for (int k = 0; k < mods_layout::kMaxDetailOpts; k++) {
        char nm[20], dnm[24];
        snprintf(nm, sizeof nm, "modopt%d", k);
        snprintf(dnm, sizeof dnm, "modoptdec%d", k);
        D.mods_opt_lbl[k] = add_label(MD, {606, 472.f + k * 32.f, 820, 498.f + k * 32.f}, "", kWhite);
        D.mods_opt_dec[k] = add_button(MD, dnm, {830, 470.f + k * 32.f, 862, 498.f + k * 32.f}, "<",
                                       [k] { do_mod_opt_click(k, -1); }, ui_theme::BtnStyle::Blue);
        if (D.mods_opt_dec[k]) {
            sui::set_button_borders(D.mods_opt_dec[k], 2.f, 2.f, 2.f, 2.f);
            sui::set_visible(D.mods_opt_dec[k], false);
        }
        D.mods_opt_val[k] = add_label(MD, {864, 472.f + k * 32.f, 946, 496.f + k * 32.f}, "", kWhite, sui::kAlignCenter);
        if (D.mods_opt_val[k])
            sui::set_visible(D.mods_opt_val[k], false);
        D.mods_opt_btn[k] = add_button(MD, nm, {830, 470.f + k * 32.f, 980, 498.f + k * 32.f}, T("Change"),
                                       [k] { do_mod_opt_click(k, +1); }, ui_theme::BtnStyle::Blue);
    }
    D.mods_compact_opts = add_button(MD, "modsopts", {600, 460, 720, 488}, T("Options"), [] {
        tooltip_clear();
        close_dropdown();
        g_mods_compact_opts = !g_mods_compact_opts;
        g_dirty = true;
    }, ui_theme::BtnStyle::Blue);
    // Bottom Status & Utility Actions Bar
    D.mods_mem_lbl = add_label(MD, {40, 520, 720, 542}, "", kDim);
    D.mods_status_lbl = add_label(MD, {360, 520, 720, 542}, "", kGreen);
    g_named["modsstatus"] = D.mods_status_lbl;
    D.mods_policy_btn = add_button(MD, "modspolicy", {40, 548, 200, 580}, T("Policy: Warn"),
                                   do_mod_policy_click, ui_theme::BtnStyle::Blue);
    D.mods_rescan_btn = add_button(MD, "modsrescan", {206, 548, 304, 580}, T("Rescan"),
                                   do_mod_rescan, ui_theme::BtnStyle::Blue);
    D.mods_copy_btn = add_button(MD, "modscopy", {310, 548, 398, 580}, T("Copy"),
                                 do_mod_copy, ui_theme::BtnStyle::Blue);
    D.mods_folder_btn = add_button(MD, "modsfolder", {404, 548, 502, 580}, T("Folder"),
                                   do_mod_folder, ui_theme::BtnStyle::Blue);
    D.mods_prev = add_button(MD, "modsprev", {560, 548, 618, 580}, "<", [] {
        tooltip_clear();
        close_dropdown();
        g_mods_view.step(-1, g_mods_total, std::max(1, g_mods_per_page));
        g_dirty = true;
    }, ui_theme::BtnStyle::Blue);
    D.mods_pageno = add_label(MD, {622, 551, 686, 577}, "1/1", kDim, sui::kAlignCenter);
    D.mods_next = add_button(MD, "modsnext", {690, 548, 748, 580}, ">", [] {
        tooltip_clear();
        close_dropdown();
        g_mods_view.step(1, g_mods_total, std::max(1, g_mods_per_page));
        g_dirty = true;
    }, ui_theme::BtnStyle::Blue);
    if (D.mods_prev)
        sui::set_button_borders(D.mods_prev, 8.f, 4.f, 8.f, 4.f);
    if (D.mods_next)
        sui::set_button_borders(D.mods_next, 8.f, 4.f, 8.f, 4.f);

    // Enter in text fields
    if (D.chat_edit)
        sui::add_handler(D.chat_edit, [](Win, const sui::Msg& m) {
            if (m.type == sui::kMsgKeyDown && (m.b & 0xFFFF) == VK_RETURN) {
                do_send_chat();
                return true;
            }
            return false;
        });
    if (D.addr_edit)
        sui::add_handler(D.addr_edit, [](Win, const sui::Msg& m) {
            if (m.type == sui::kMsgKeyDown && (m.b & 0xFFFF) == VK_RETURN) {
                do_join(sui::edit_text(D.addr_edit));
                return true;
            }
            return false;
        });
    if (D.host_pw_edit)
        sui::add_handler(D.host_pw_edit, [](Win, const sui::Msg& m) {
            if (m.type == sui::kMsgKeyDown && (m.b & 0xFFFF) == VK_RETURN) {
                do_host();
                return true;
            }
            return false;
        });
    if (D.join_pw_edit)
        sui::add_handler(D.join_pw_edit, [](Win, const sui::Msg& m) {
            if (m.type == sui::kMsgKeyDown && (m.b & 0xFFFF) == VK_RETURN) {
                do_join(sui::edit_text(D.addr_edit));
                return true;
            }
            return false;
        });
    if (D.name_edit)
        sui::add_handler(D.name_edit, [](Win, const sui::Msg& m) {
            if (m.type == sui::kMsgKeyDown && (m.b & 0xFFFF) == VK_RETURN) {
                do_name_ok();
                g_dirty = true;
                return true;
            }
            return false;
        });
    if (D.gal_search)
        sui::add_handler(D.gal_search, [](Win, const sui::Msg& m) {
            if (m.type == sui::kMsgKeyDown) {
                g_gal_first = 0;
                g_dirty = true;
            }
            return false;
        });
    if (D.mods_search)
        sui::add_handler(D.mods_search, [](Win, const sui::Msg& m) {
            if (m.type == sui::kMsgKeyDown) {
                g_dirty = true;
            }
            return false;
        });

    // BUG-0874: native Spore-style hover tooltip overlay (true 9-slice StdDrawable + opaque dark fill backing)
    D.tip_bg = sui::label(D.root, {0, 0, 220, 32}, "", D.font_body, 0, sui::kAlignLeft);
    if (D.tip_bg) {
        sui::set_fill_color(D.tip_bg, 0xF20A1628u);
        sui::set_flag(D.tip_bg, sui::kFlagIgnoreMouse, true);
        sui::set_flag(D.tip_bg, sui::kFlagAlwaysInFront, true);
        sui::set_visible(D.tip_bg, false);
    }
    D.tip_win = sui::label(D.root, {0, 0, 220, 32}, "", D.font_body, 0xFFF2F8FF, sui::kAlignCenter);
    if (D.tip_win) {
        sui::set_button_borders(D.tip_win, 12.f, 5.f, 12.f, 5.f);
        void* img = sui::image(sui::fnv("tooltip_bg"), 0x2F7D0004, sui::fnv("sporecoop"));
        if (img) {
            D.tip_drawable = sui::std_drawable_9slice(img);
            if (D.tip_drawable) {
                uint8_t* drw = (uint8_t*)D.tip_drawable;
                *(uint32_t*)(drw + 0x30) = 2u;
                *(float*)(drw + 0x34) = 0.25f;
                *(float*)(drw + 0x38) = 0.25f;
                *(float*)(drw + 0x3C) = 0.25f;
                *(float*)(drw + 0x40) = 0.25f;
                sui::set_drawable(D.tip_win, D.tip_drawable);
            }
            if (sui::g_release_fix)
                sui::release(img);
        }
        sui::set_flag(D.tip_win, sui::kFlagIgnoreMouse, true);
        sui::set_flag(D.tip_win, sui::kFlagAlwaysInFront, true);
        sui::set_visible(D.tip_win, false);
        for (int i = 0; i < kTipMaxLines; i++) {
            D.tip_lines[i] = sui::label(D.tip_win, {18.f, 8.f + i * 20.f, 202.f, 28.f + i * 20.f}, "", D.font_body,
                                        i == 0 ? kGold : 0xFFF2F8FF, sui::kAlignLeft);
            if (D.tip_lines[i]) {
                sui::set_flag(D.tip_lines[i], sui::kFlagIgnoreMouse, true);
                sui::set_visible(D.tip_lines[i], false);
            }
        }
    }

    // Cosmic Glass dropdown overlay for >2-option rows, saved worlds, and adventure invitations (GitHub #227)
    D.dd_catch = sui::label(D.root, {0, 0, g_shell.sw, g_shell.sh}, "", D.font_body, 0, sui::kAlignLeft);
    if (D.dd_catch) {
        sui::set_fill_color(D.dd_catch, 0x54000000u);
        sui::set_flag(D.dd_catch, sui::kFlagIgnoreMouse, false);
        sui::set_flag(D.dd_catch, sui::kFlagAlwaysInFront, true);
        sui::set_visible(D.dd_catch, false);
        sui::add_handler(D.dd_catch, [](Win, const sui::Msg& m) {
            if (sui::is_click(m)) {
                trace::line("ui", "click dd_catch");
                close_dropdown();
                g_dirty = true;
                return true;
            }
            return false;
        });
    }
    D.dd_bg = sui::label(D.root, {0, 0, 200, 120}, "", D.font_body, 0, sui::kAlignLeft);
    if (D.dd_bg) {
        sui::set_fill_color(D.dd_bg, 0xFA081324u);
        if (ch.shell)
            sui::set_drawable(D.dd_bg, ch.shell);
        sui::set_flag(D.dd_bg, sui::kFlagIgnoreMouse, false);
        sui::set_flag(D.dd_bg, sui::kFlagAlwaysInFront, true);
        sui::set_visible(D.dd_bg, false);
        sui::add_handler(D.dd_bg, [](Win, const sui::Msg& m) { return sui::is_click(m); });
    }
    for (int i = 0; i < Dialog::kDropdownMax; i++) {
        char nm[16];
        snprintf(nm, sizeof nm, "dd%d", i);
        Win w = sui::button_like(D.root, D.like_button, {6.f, 6.f, 186.f, 32.f}, "");
        if (!w)
            continue;
        sui::set_font(w, D.font_body);
        ui_theme::style_button(w, ui_theme::BtnStyle::Blue);
        sui::set_flag(w, sui::kFlagAlwaysInFront, true);
        g_named[nm] = w;
        g_cache[w] = Cache{"", 0, 0};
        std::function<void()> fn = [i] { do_dropdown_pick(i); };
        sui::add_handler(w, [fn, w, name = std::string(nm)](Win, const sui::Msg& m) {
            if (sui::is_click(m)) {
                trace::line("ui", "click %s", name.c_str());
                g_btn_native[w] = H->time_seconds();
                fn();
                return true;
            }
            return false;
        });
        g_btn_fn[w] = fn;
        sui::set_visible(w, false);
        D.dd_opt[i] = w;
    }

    // Place fullscreen overlay and compute responsive Cosmic Glass layout immediately.
    g_placed_w = g_placed_h = -1;
    place_window(root);
    apply_fade_shade(H->time_seconds());
    sui::set_visible(root, false);
    g_cache[root] = Cache{"", 0, 0};
    H->log(M, SK_INFO, "ui: Cosmic Glass co-op dialog ready (%.0fx%.0f shell=%.0fx%.0f)",
           g_shell.sw, g_shell.sh, g_shell.shell.w(), g_shell.shell.h());
}

// BUG-2019: localize the canonical English mode prefix of wire lobby_info ("Galaxy menu", "Creature - Earth", ...)
static std::string localize_lan_info(const std::string& info)
{
    if (info.empty())
        return info;
    size_t sep = info.find(" - ");
    std::string mode = sep == std::string::npos ? info : info.substr(0, sep);
    std::string tail = sep == std::string::npos ? std::string() : info.substr(sep);
    return std::string(i18n::tr(mode.c_str())) + tail;
}

static void refresh_connect()
{
    bool scanning = A.role() == 0 && g_step == kStepJoin;
    bool hosting_step = A.role() == 0 && g_step == kStepHost;
    bool pw_on = net::g_fix.session_password;
    show(D.host_pw_lbl, hosting_step && pw_on);
    show(D.host_pw_edit, hosting_step && pw_on);
    show(D.host_pw_eye, hosting_step && pw_on);
    text(D.host_pw_eye, g_host_pw_show ? T("Hide") : T("Show"));
    show(D.join_pw_lbl, scanning && pw_on);
    show(D.join_pw_edit, scanning && pw_on);
    show(D.join_pw_eye, scanning && pw_on);
    text(D.join_pw_eye, g_join_pw_show ? T("Hide") : T("Show"));
    bool choose_step = A.role() == 0 && g_step == kStepChoose && in_menu();
    if (D.saves_btn) {
        auto worlds = choose_step && A.coop_worlds ? A.coop_worlds() : std::vector<SavedWorld>{};
        std::string cur_slot;
        bool non_def = choose_step && A.non_default_slot && A.non_default_slot(cur_slot);
        bool show_saves = choose_step && (!worlds.empty() || non_def);
        show(D.saves_btn, show_saves);
        if (show_saves) {
            std::string cap;
            if (worlds.size() == 1 && !non_def) {
                std::string pl = worlds[0].planet;
                if (utf8::count(pl) > 18)
                    pl = utf8::head(pl, 17) + ".";
                cap = std::string(T("Continue ")) + pl + " (" + worlds[0].slot + ")";
            } else if (!worlds.empty()) {
                cap = std::string(T("Saved co-op worlds (")) +
                      std::to_string(worlds.size()) + ")";
            } else {
                cap = std::string(T("Return to Game0 (now ")) + cur_slot + ")";
            }
            text(D.saves_btn, cap);
        }
    }
    text(D.me_line, std::string(T("Your name: ")) + A.name());
    auto games = A.lan_games ? A.lan_games() : std::vector<LanGame>{};
    // BUG-0183: only the first three answers were listed; with more hosts on the network (lab lanes,
    // a LAN party) the others could not be joined from the list. "More >" shows the next three.
    bool pages = g_lan_pages_fix && games.size() > 3;
    if (!pages || g_lan_first >= (int)games.size() || g_lan_first < 0)
        g_lan_first = 0;
    if (games.empty())
        text(D.lan_hdr, T("Games on your network: searching..."));
    else if (pages) {
        char b[160];
        snprintf(b, sizeof b, T("Games on your network: %d-%d of %d (click to join)"),
                 g_lan_first + 1, std::min(g_lan_first + 3, (int)games.size()), (int)games.size());
        text(D.lan_hdr, b);
    } else
        text(D.lan_hdr, T("Games on your network (click to join):"));
    show(D.lan_more, pages && scanning);
    if (D.addr_edit)
        sui::set_edit_password(D.addr_edit, mask_ip_now()); // BUG-1692: keep join address edit synced with mask_ip_now()
    for (int i = 0; i < 3; i++) {
        int k = g_lan_first + i;
        bool have = k < (int)games.size();
        if (have) {
            const auto& g = games[k];
            std::string shown = mask_addr_text(g.address);
            std::string info = localize_lan_info(g.info);
            char b[280];
            snprintf(b, sizeof b, "%s%s  -  %s  -  %d/%d  -  %s",
                     g.locked ? T("[Locked] ") : "",
                     g.name.c_str(), info.c_str(), g.players, g.max_players, shown.c_str());
            text(D.lan_rows[i], b);
            D.lan_addr[i] = g.address;
            D.lan_locked[i] = g.locked;
        } else {
            D.lan_addr[i].clear();
            D.lan_locked[i] = false;
        }
        show(D.lan_rows[i], have && scanning);
        g_locked_click.set_binding(D.lan_rows[i],
                                   have && scanning
                                       ? ("lan:" + D.lan_addr[i] + ":" + (D.lan_locked[i] ? "1" : "0"))
                                       : std::string{});
    }
    // BUG-0867 / BUG-1799 (DESIGN-13): recently joined server addresses (pages of 3, or 2 in compact 800x600 so row 2 never overlaps footer)
    auto recs = A.recent_servers ? A.recent_servers() : std::vector<std::string>{};
    const int rec_per_page = g_compact_footer ? 2 : 3;
    bool rec_pages = (int)recs.size() > rec_per_page;
    if (!rec_pages || g_rec_first >= (int)recs.size() || g_rec_first < 0)
        g_rec_first = 0;
    show(D.rec_hdr, scanning && !recs.empty());
    show(D.rec_more, scanning && rec_pages);
    if (!recs.empty()) {
        if (rec_pages) {
            char b[160];
            snprintf(b, sizeof b, T("Recent servers: %d-%d of %d (click to fill)"),
                     g_rec_first + 1, std::min(g_rec_first + rec_per_page, (int)recs.size()), (int)recs.size());
            text(D.rec_hdr, b);
        } else {
            text(D.rec_hdr, T("Recent servers (click to fill address):"));
        }
    }
    for (int i = 0; i < 3; i++) {
        int k = g_rec_first + i;
        bool have = i < rec_per_page && k < (int)recs.size();
        if (have) {
            text(D.rec_rows[i], mask_addr_text(recs[k]));
            D.rec_addr[i] = recs[k];
        } else {
            D.rec_addr[i].clear();
        }
        show(D.rec_rows[i], have && scanning);
        g_locked_click.set_binding(D.rec_rows[i], have && scanning ? ("rec:" + D.rec_addr[i]) : std::string{});
    }
    std::string raw_port = D.port_edit ? sui::edit_text(D.port_edit) : "";
    uint16_t parsed_port = A.default_port;
    bool port_ok = !D.port_edit || parse_port_strict(raw_port, parsed_port);
    if (D.host_lan_note) {
        if (!port_ok) {
            text(D.host_lan_note, T("Enter a valid UDP port (1-65535)."));
            color(D.host_lan_note, kRed);
        } else if (parsed_port != net::kDefaultPort) {
            text(D.host_lan_note,
                 T("Custom port: friends connect via IP:port (LAN scan covers 47810-47829)."));
            color(D.host_lan_note, kYellow);
        } else {
            text(D.host_lan_note, T("Friends on your network find your game in their list."));
            color(D.host_lan_note, kDim);
        }
    }
    std::string hint;
    if (A.local_addresses) {
        auto ips = A.local_addresses();
        std::string port = std::to_string(port_ok ? parsed_port : A.default_port);
        for (size_t i = 0; i < ips.size() && i < 2; i++) // (two fit the line)
            hint += (i ? ",  " : "") + ips[i] + ":" + port;
    }
    if (!g_demo_addr.empty())
        hint = g_demo_addr;
    text(D.host_hint, format_address_line(true, hint));
    std::string up_line, up_btn;
    bool up = A.update && A.update(up_line, up_btn);
    // the session status wins; otherwise the update line (a new SporeCoop release)
    text(D.status, g_status.empty() && up ? up_line : g_status);
    color(D.status, g_status.empty() && up ? kGreen : g_status_color);
    // the Update button belongs to the update line, not to a session message (BUG-0104)
    show(D.update_btn, up && !up_btn.empty() && (!g_status_fix || g_status.empty()));
    text(D.update_btn, up_btn);
}

bool g_give_hint_fix = true;
COOP_FIX("core.ui_give_hint", "BUG-0909", g_give_hint_fix, "ui: the give row shows only in Tribe, Civilization and Space");
// BUG-1403: in Civ the creature row of a guest that plays the host's species and has own creatures (BUG-1289) took the
// role row's place, so it could pick no role while keeping the host's species. On (the owner's decision: two rows):
// the creature row goes one line up (the chat shows 3 lines meanwhile), the role row stays where it was under it;
// each row's arrows change only its own thing. Off: one row, the creature's (rel/0.7.16 before the fix)
static bool g_civ_rows_fix = true;
COOP_FIX("core.ui_civ_two_rows", "BUG-1403", g_civ_rows_fix, "ui: in Civ a guest playing the host's species sees its creature row and its role row at once");

// BUG-1965: tests stretch the time between a roster change and the next quarter-second lobby refresh.
static double g_hold_lobby_until;
void test_hold_lobby(bool hold)
{
    g_hold_lobby_until = hold ? H->time_seconds() + 8.0 : 0.0;
    g_dirty = true;
}

static void open_creations_gallery()
{
    tooltip_clear();
    close_dropdown();
    g_creations_page = true;
    g_mods_page = g_settings_page = g_space_page = g_rivals_page = false;
    g_gal_first = 0;
    g_gal_status.clear();
    int sub = 0;
    uint32_t m = A.mode ? A.mode() : 0u;
    g_gal_cat = ui_layout::default_gallery_cat(m, sub);
    g_gal_sub = sub;
    if (D.gal_search)
        sui::set_edit_text(D.gal_search, "");
    g_dirty = true;
}

static void do_gal_pick(int slot)
{
    if (slot < 0 || slot >= kGalMaxCards || !D.gal_slot_valid[slot])
        return;
    const ModelEntry& item = D.gal_slot_item[slot];
    std::string err;
    bool ok = A.model_pick && A.model_pick(g_gal_cat, g_gal_sub, item.instance, item.type, item.group, err);
    if (ok) {
        g_gal_status = std::string(T("Selected: ")) + item.name;
        g_gal_status_color = kGreen;
    } else {
        g_gal_status = err.empty() ? T("Cannot select this model right now") : err;
        g_gal_status_color = kRed;
    }
    trace::line("ui", "gallery pick cat=%d sub=%d inst=%08X ok=%d (%s)", g_gal_cat, g_gal_sub, item.instance,
                ok ? 1 : 0, err.c_str());
    g_dirty = true;
}

static void refresh_creations()
{
    const float gx1 = g_shell.body.x1 + 16.f;
    const float gx2 = g_shell.body.x2 - 16.f;
    const float gy1 = g_shell.body.y1 + 12.f;
    const float tab_h = g_shell.compact ? 28.f : 32.f;
    static const char* const kGalCatEn[5] = {"Cells", "Creatures", "Spaceships", "Civ Models", "Outfits & Captains"};
    float cat_cap_w[5] = {};
    for (int i = 0; i < 5; i++)
        cat_cap_w[i] = caption_width(T(kGalCatEn[i]));
    const std::string sl = T("Search:");
    const float slw = std::max(54.f, std::round(text_width(sl) + 12.f));
    const float tab_pad = i18n::lang() == i18n::Lang::En ? 48.f : 52.f;
    const float pref_sw = g_shell.compact ? 148.f : 168.f;
    // REA-A-01 / Gemini P0-1 / V3-A-01: NEVER scale gallery filter pills below min_pad (46 px); put Search cleanly
    // on Row 2 at 720p/1080p (168 px) so all 5 tabs fit Row 1 un-wrapped and Civ Models slot/status keep ample room.
    const auto gl = ui_layout::compute_gallery_header_layout(gx1, gx2, gy1, tab_h, cat_cap_w, slw, pref_sw, tab_pad);
    for (int i = 0; i < 5; i++) {
        if (!D.gal_cat_btn[i])
            continue;
        set_rect(D.gal_cat_btn[i], to_sui_rect(gl.tab_rects[i]));
        text(D.gal_cat_btn[i], T(kGalCatEn[i]));
        ui_theme::style_button(D.gal_cat_btn[i], i == g_gal_cat ? ui_theme::BtnStyle::TabOn : ui_theme::BtnStyle::TabOff);
    }
    if (D.gal_search) {
        Rect sr = to_sui_rect(gl.search_box_rect);
        set_panel_rect(D.bg_gal_search, {sr.x1 - 4.f, sr.y1 - 2.f, sr.x2 + 4.f, sr.y2 + 2.f});
        set_rect(D.gal_search, sr);
    }
    if (D.gal_search_lbl) {
        set_rect(D.gal_search_lbl, to_sui_rect(gl.search_lbl_rect));
        text(D.gal_search_lbl, sl);
    }

    const bool has_sub = (g_gal_cat == 3 || g_gal_cat == 4);
    const float sy = gl.status_y;
    const float status_lim_x2 = gl.status_max_x2;
    show(D.gal_sub_prev, has_sub);
    show(D.gal_sub_next, has_sub);
    if (has_sub) {
        std::string slbl;
        if (g_gal_cat == 3) {
            if (g_gal_sub < 0 || g_gal_sub >= 13)
                g_gal_sub = 0;
            slbl = std::string(T("Slot: ")) + T(ui_layout::civ_slot_label(g_gal_sub)) +
                   " (" + std::to_string(g_gal_sub + 1) + "/13)";
        } else {
            g_gal_sub = (g_gal_sub & 1);
            slbl = (g_gal_sub == 0) ? std::string(T("Tribe Outfit")) + " (1/2)"
                                    : std::string(T("Space Captain")) + " (2/2)";
        }
        // V3-A-01: allow full localized slot label + "(N/13)" (up to 360 px) without clipping navigation counter.
        const float max_lbl_w = std::max(150.f, std::min(360.f, (status_lim_x2 - gx1) - 160.f));
        float lbl_w = std::min(max_lbl_w, std::max(150.f, std::round(text_width(slbl) + 8.f)));
        set_rect(D.gal_sub_prev, {gx1, sy, gx1 + 36.f, sy + 28.f});
        set_rect(D.gal_sub_lbl, {gx1 + 44.f, sy + 2.f, gx1 + 44.f + lbl_w, sy + 26.f});
        set_rect(D.gal_sub_next, {gx1 + 50.f + lbl_w, sy, gx1 + 86.f + lbl_w, sy + 28.f});
        const float st_x1 = gx1 + 98.f + lbl_w;
        set_rect(D.gal_status, {st_x1, sy + 2.f, std::max(st_x1 + 80.f, status_lim_x2), sy + 26.f});
        text(D.gal_sub_lbl, trim_left_label(std::move(slbl), lbl_w));
        color(D.gal_sub_lbl, kGold);
        show(D.gal_sub_lbl, true);
    } else {
        show(D.gal_sub_lbl, false);
        set_rect(D.gal_status, {gx1, sy + 2.f, status_lim_x2, sy + 26.f});
    }

    auto all_items = A.model_gallery ? A.model_gallery(g_gal_cat, g_gal_sub) : std::vector<ModelEntry>{};
    std::string q = D.gal_search ? sui::edit_text(D.gal_search) : "";
    auto filtered = ui_layout::filter_model_indices(all_items, q);
    const int per_page = std::clamp(g_shell.gal_per_page, 1, kGalMaxCards);
    g_gal_total = (int)filtered.size();
    g_gal_first = ui_layout::clamp_page_first(g_gal_first, g_gal_total, per_page);
    const int pages = std::max(1, (g_gal_total + per_page - 1) / per_page);

    // VIS-A-20: Adapt single-page visual rows (e.g. 2x4 for <=8 creations) so thumbnails grow to 106-112 px!
    const int gal_cols = std::max(1, g_shell.gal_cols);
    const int vis_rows = ui_layout::adaptive_gallery_rows(g_gal_total, gal_cols, g_shell.gal_rows);
    const float gal_gap = g_shell.compact ? 8.f : 12.f;
    const ui_layout::Box gal_grid{gx1, gl.grid_top_y, gx2, g_shell.body.y2 - (g_shell.compact ? 46.f : 52.f)};

    // REA-A-02 + V3-A-02: Derive page-level species lock (both active gameplay lock AND Guest host-only creature mode).
    const bool cat_species = (g_gal_cat == 0 || g_gal_cat == 1);
    const bool host_species_locked = cat_species && (A.role() == 2) && A.one_creature && A.one_creature();
    const std::string play_lock_why =
        (cat_species && A.creation_locked_reason) ? A.creation_locked_reason() : std::string{};
    const bool play_locked = !play_lock_why.empty();
    const bool gallery_locked = play_locked || host_species_locked;
    if (gallery_locked && !g_gal_status.empty())
        g_gal_status.clear(); // V3-A-03: active lock banner always takes priority over stale "Selected:" feedback.

    int locked_cnt = 0;
    for (int fidx : filtered)
        if (all_items[(size_t)fidx].locked)
            locked_cnt++;
    const int avail_cnt = gallery_locked ? 0 : (g_gal_total - locked_cnt);

    std::string st_txt = g_gal_status;
    uint32_t st_col = g_gal_status_color;
    const bool is_empty = all_items.empty();
    const bool no_match = !is_empty && filtered.empty();
    if (D.gal_empty) {
        show(D.gal_empty, is_empty || no_match);
        if (is_empty) {
            text(D.gal_empty, T("No creations of this type in My Creations yet - build one in an editor!"));
            color(D.gal_empty, kDim);
        } else if (no_match) {
            text(D.gal_empty, T("No matching creations"));
            color(D.gal_empty, kDim);
        }
    }
    auto it_st = g_cache.find(D.gal_status);
    const float status_w = (it_st != g_cache.end() && it_st->second.box.w() > 40.f) ? it_st->second.box.w() : (status_lim_x2 - gx1);
    if (st_txt.empty()) {
        if (is_empty) {
            st_txt.clear();
        } else if (no_match) {
            st_txt = T("No matching creations");
            st_col = kDim;
        } else if (host_species_locked) {
            st_txt = T("Browsing only: host controls everyone's species.");
            st_col = 0xFFE5B46Cu;
        } else if (play_locked) {
            st_txt = T("Browsing only: species swap locked during play.");
            st_col = 0xFFE5B46Cu;
        } else if (locked_cnt > 0) {
            char sb[160];
            snprintf(sb, sizeof sb, T("%d models found (%d available, %d locked)"), g_gal_total, avail_cnt, locked_cnt);
            st_txt = sb;
            st_col = kDim;
        } else if (g_gal_total == 1) {
            st_txt = T("1 model found - click the card to select");
            if (caption_width(st_txt) + 30.f > status_w)
                st_txt = T("1 model");
            st_col = kDim;
        } else {
            char sb[160];
            snprintf(sb, sizeof sb, T("%d models found - click any card to select"), g_gal_total);
            st_txt = sb;
            if (caption_width(st_txt) + 30.f > status_w) {
                snprintf(sb, sizeof sb, T("%d models"), g_gal_total);
                st_txt = sb;
            }
            st_col = kDim;
        }
    }
    st_txt = trim_left_label(std::move(st_txt), status_w);
    text(D.gal_status, st_txt);
    color(D.gal_status, st_col);

    for (int i = 0; i < kGalMaxCards; i++) {
        int idx = g_gal_first + i;
        bool have = (i < per_page) && (idx < g_gal_total);
        D.gal_slot_valid[i] = have;
        show(D.gal_card[i], have);
        show_panel(D.gal_thumb[i], have);
        show(D.gal_name[i], have);
        show(D.gal_badge[i], have);
        if (!have) {
            g_locked_click.set_binding(D.gal_card[i], "");
            continue;
        }
        // Apply adaptive card geometry so 2x4 single-page galleries display crisp large creature portraits.
        const ui_layout::Box cr = ui_layout::gallery_card_rect(gal_grid, gal_cols, vis_rows, i, gal_gap);
        set_rect(D.gal_card[i], {cr.x1, cr.y1, cr.x2, cr.y2});
        const float thumb_sz = std::min(112.f, std::min(cr.w() - 28.f, std::max(48.f, cr.h() - 66.f)));
        const float tx1 = std::floor(cr.x1 + (cr.w() - thumb_sz) * 0.5f);
        const float ty1 = cr.y1 + std::floor(std::max(6.f, (cr.h() - 60.f - thumb_sz) * 0.5f));
        set_panel_rect(D.gal_thumb[i], {tx1, ty1, tx1 + thumb_sz, ty1 + thumb_sz});
        set_rect(D.gal_name[i], {cr.x1 + 8.f, cr.y2 - 54.f, cr.x2 - 8.f, cr.y2 - 32.f});
        set_rect(D.gal_badge[i], {cr.x1 + 8.f, cr.y2 - 28.f, cr.x2 - 8.f, cr.y2 - 8.f});

        const ModelEntry& item = all_items[filtered[idx]];
        D.gal_slot_item[i] = item;
        const bool card_disabled = item.locked || gallery_locked;
        ui_theme::BtnStyle card_st = item.selected   ? ui_theme::BtnStyle::CardSelected
                                     : card_disabled ? ui_theme::BtnStyle::CardLocked
                                                     : ui_theme::BtnStyle::CardIdle;
        ui_theme::style_button(D.gal_card[i], card_st);
        // Calm slate locked/gameplay-locked cards are non-interactive (REA-A-02 / VIS-A-05 / VIS-A-21).
        enable(D.gal_card[i], !card_disabled);
        ui_theme::set_thumb_image(D.gal_thumb[i], D.gal_thumb_drw[i], item.instance, item.group, item.world_default);

        // VIS-A-06: display item.name ("World's species" / "Host's species") consistently with search index.
        std::string disp_name = item.name;
        const float card_w = cr.w() - 18.f;
        disp_name = trim_left_label(std::move(disp_name), card_w);
        text(D.gal_name[i], disp_name);
        color(D.gal_name[i], item.selected ? kGold : card_disabled ? 0xFFC1D2E4u : kWhite);

        std::string badge;
        uint32_t bcol = kDim;
        if (item.selected) {
            badge = T("Active");
            bcol = kGreen;
        } else if (item.locked) {
            badge = T("Higher tier");
            bcol = 0xFFE5B46Cu;
        } else if (item.world_default) {
            badge = T("Default");
            bcol = kDim;
        }
        text(D.gal_badge[i], badge);
        color(D.gal_badge[i], bcol);

        g_locked_click.set_binding(
            D.gal_card[i],
            card_disabled ? std::string{}
                          : ("gal:" + std::to_string(g_gal_cat) + ":" + std::to_string(g_gal_sub) +
                             ":" + std::to_string(item.instance) + ":" + disp_name));
    }

    show(D.gal_prev, pages > 1);
    show(D.gal_next, pages > 1);
    enable(D.gal_prev, g_gal_first > 0);
    enable(D.gal_next, g_gal_first + per_page < g_gal_total);
    show(D.gal_pageno, pages > 1);
    text(D.gal_pageno, std::to_string(g_gal_first / per_page + 1) + "/" + std::to_string(pages));
}

static void refresh_lobby()
{
    static bool s_layout = g_layout_fix;
    if (s_layout != g_layout_fix) {
        s_layout = g_layout_fix;
        apply_shell_layout();
        for (auto& [w, c] : g_cache)
            if (c.left)
                fit(w, c);
    }
    const bool two_col = g_shell.two_col;
    const float players_w = std::max(360.f, D.lob_players_w);

    // BUG-1579 / BUG-1760 / REA-B-03: keep the host lobby header on a single line across all 5 languages
    // without ever truncating autosave state ("(автосохр. вкл.)" -> "(авто)").
    {
        std::string sline = A.session_line();
        auto replace_all = [](std::string& str, const std::string& from, const std::string& to) {
            if (from.empty())
                return;
            size_t pos = 0;
            while ((pos = str.find(from, pos)) != std::string::npos) {
                str.replace(pos, from.size(), to);
                pos += to.size();
            }
        };
        if (caption_width(sline) + 30.f > players_w) {
            replace_all(sline, "  -  ", " - ");
            std::string host_pfx = std::string(i18n::tr("Hosting on UDP port")) + " ";
            if (sline.rfind(host_pfx, 0) == 0)
                sline.replace(0, host_pfx.size(), T("Host UDP "));
            else if (sline.rfind("Hosting on UDP port ", 0) == 0)
                sline.replace(0, 20, T("Host UDP "));
            std::string pl_tok = std::string(" ") + i18n::tr("players");
            size_t pl = sline.find(pl_tok);
            if (pl != std::string::npos && caption_width(sline) + 30.f > players_w)
                sline.replace(pl, pl_tok.size(), T(" pl."));
            else if ((pl = sline.find(" players")) != std::string::npos && caption_width(sline) + 30.f > players_w)
                sline.replace(pl, 8, T(" pl."));
            std::string auto_full = i18n::tr(" (autosave on)");
            size_t as = sline.find(auto_full);
            if (as != std::string::npos && caption_width(sline) + 30.f > players_w)
                sline.replace(as, auto_full.size(), T(" (auto)"));
            std::string saved_now = i18n::tr("saved just now");
            size_t sn = sline.find(saved_now);
            if (sn != std::string::npos && caption_width(sline) + 30.f > players_w)
                sline.replace(sn, saved_now.size(), T("saved now"));
            if (caption_width(sline) + 30.f > players_w)
                sline = trim_left_label(std::move(sline), players_w);
        }
        text(D.session, sline);
    }
    auto rows = A.players();
    int own_row = -1;
    for (int i = 0; i < 4; i++) {
        bool have = i < (int)rows.size();
        if (have && rows[i].me)
            own_row = i;
        show(D.row_name[i], have);
        show(D.row_color[i], have);
        show(D.row_stage[i], have);
        show(D.row_ping[i], have);
        show(D.row_ready[i], have);
        if (!have) {
            show_panel(D.row_swatch[i], false);
            continue;
        }
        const auto& p = rows[i];
        std::string n = p.name;
        if (p.host)
            n += p.me ? T(" (host, you)") : T(" (host)");
        else if (p.me)
            n += T(" (you)");
        text(D.row_name[i], n);
        color(D.row_name[i], p.me ? kGold : kWhite);
        // Cosmic Glass rounded swatch pill tinted to the player's exact ARGB color (keeps caption for tests).
        uint32_t pc = p.color ? p.color : g_test_color ? g_test_color : 0;
        text(D.row_color[i], pc ? "\xE2\x96\xA0\xE2\x96\xA0\xE2\x96\xA0" : "-");
        if (pc && D.row_swatch[i]) {
            sui::set_shade_color(D.row_swatch[i], pc | 0xFF000000u);
            show_panel(D.row_swatch[i], true);
            color(D.row_color[i], 0x00FFFFFFu); // hidden glyphs: crisp pill chip replaces block squares
        } else {
            show_panel(D.row_swatch[i], false);
            color(D.row_color[i], pc ? (pc | 0xFF000000u) : kDim);
        }
        if (p.me && D.color_btn) {
            float ry = D.lob_row_y0 + (float)i * D.lob_row_pitch;
            set_rect(D.color_btn, {D.lob_color_btn_x1, ry + (two_col ? 1.f : 0.f),
                                   D.lob_color_btn_x1 + 30.f, ry + (two_col ? 25.f : 23.f)});
        }
        text(D.row_stage[i], p.stage);
        text(D.row_ping[i], p.me ? "-" : (p.ping_ms >= 0 ? std::to_string(p.ping_ms) + T(" ms") : "?"));
        color(D.row_ping[i], p.me ? kDim : kWhite);
        text(D.row_ready[i], p.ready ? T("ready") : (p.host ? T("Host") : "-"));
        color(D.row_ready[i], p.ready ? kGreen : (p.host ? kGold : kDim));
    }
    show(D.color_btn, own_row >= 0 && A.color_next);
    std::string wl = A.world_line ? A.world_line() : "";
    int share_why = share_blocked();
    if (wl.empty() && g_status.empty() && share_why)
        wl = share_why == 1 && rows.size() <= 1
                 ? T("Start or load a game now: friends can join any time")
             : share_why == 2 ? T("Nobody has joined yet: friends who join get your world by themselves")
                              : "";
    std::string wtxt = trim_left_label(wl.empty() ? g_status : wl, players_w);
    text(D.world, wtxt);

    // ---- Creation Spotlight & Stage Action Row ----
    int ck = 0, cown = 0;
    bool have_creation = false;
    bool hint = false;
    std::string cname, cl;
    bool one = A.one_creature && A.one_creature();
    g_creation_starter_warn = false;
    g_creation_warn_cost = 0;
    g_creation_warn_abil = 0;
    g_creation_warn_outfit = false;
    if (A.creation && A.creation(ck, cname, cown)) {
        have_creation = true;
        if (one && ck != 2)
            cown = 0;
        cl = ck == 1 ? T("My cell: ") : ck == 2 ? T("My ship: ") : T("My creature: ");
        bool me_host = A.role() == 1;
        if (!cname.empty())
            cl += cname;
        else
            cl += ck == 2 ? T("your empire's ship")
                  : me_host ? T("your world's species") : T("the host's species");
        if (one && ck != 2)
            cl += T(" (the host evolves it for everybody)");
        else if (ck == 1 && cown > 0 && A.creation_premades && A.creation_premades())
            cl += std::string(T("  (game cells: ")) + std::to_string(cown) + ")";
        else if (ck != 2 && cown > 0)
            cl += std::string(T("  (in My Creations: ")) + std::to_string(cown) + ")";
        else if (ck != 2 && !me_host) {
            cl += T(" (make one in an editor to pick it)");
            hint = true;
        }
        const uint32_t host_mode = host_stage_mode_now();
        if (!me_host && !one && A.mode && A.mode() == modes::kMenu && (ck == 0 || ck == 1) &&
            starter_warn_host_mode_allows(host_mode, ck)) {
            g_creation_starter_warn = creations::choice_starter_blocked(
                (creations::Kind)ck, &g_creation_warn_cost, &g_creation_warn_abil, &g_creation_warn_outfit);
        }
    }
    // Update the large Creation Spotlight PNG thumbnail in 2-column mode
    if (two_col && D.spot_thumb) {
        uint32_t t_inst = 0, t_group = 0;
        if (A.creation_thumb)
            A.creation_thumb(have_creation ? ck : 0, t_inst, t_group);
        const bool show_world_icon = (t_inst == 0);
        ui_theme::set_thumb_image(D.spot_thumb, D.spot_thumb_drw, t_inst, t_group, show_world_icon);
        show_panel(D.spot_thumb, true);
        // When in Galaxy Menu on Host (before entering a stage), show the currently chosen species/creature under the spotlight.
        if (!have_creation && cl.empty()) {
            std::string pick_name;
            if (A.model_gallery) {
                auto items = A.model_gallery(1, 0);
                for (const auto& it : items)
                    if (it.selected) {
                        pick_name = it.world_default ? std::string(T("World's species")) : it.name;
                        break;
                    }
            }
            if (pick_name.empty())
                pick_name = A.role() == 2 ? T("Host's species") : T("World's species");
            cl = std::string(T("My creature: ")) + pick_name;
        }
    } else {
        show_panel(D.spot_thumb, false);
    }

    std::string gwhat, gto;
    bool civ_rivals_on = A.mode && A.mode() == modes::kCiv && rivals::stage_is_rivals(rivals::Stage::Civ);
    bool rivals_no_give = A.mode && (A.mode() == modes::kTribe || A.mode() == modes::kCiv) &&
                          rivals::stage_is_rivals(rivals::stage_from_mode(A.mode()));
    int gn = (!rivals_no_give && A.give) ? A.give(gwhat, gto) : 0;
    bool space = gwhat == "spice";
    if (!cl.empty() && gn > 0 && A.mode && (A.mode() == 0x1654C02 || A.mode() == 0x1654C04)) {
        cl.clear();
        hint = false;
    }
    std::string up_row;
    if (g_civ_rows_fix && !cl.empty() && gn == 0 && ck == 0 && cown > 0 && A.civ_role && A.mode &&
        A.mode() == 0x1654C04 && !civ_rivals_on)
        up_row.swap(cl);
    bool giving = A.give && !gto.empty() && (cl.empty() || space) && (!gwhat.empty() || !g_give_hint_fix);
    if (space) {
        if (two_col && !cl.empty() && up_row.empty())
            up_row.swap(cl); // Keep "My ship: <name>" visible on Spotlight card above spice status!
        if (gn < 0)
            cl = std::string(T("Partner")) + ": " + gto;
        else
            cl = gn ? std::string(T("Spice in cargo: ")) + std::to_string(gn)
                    : T("No spice in cargo to give");
    } else if (giving) {
        const char* w = gwhat == "city" ? T("the city whose menu you opened")
                        : gwhat == "vehicle" ? T("selected vehicles: ")
                                             : T("selected tribe members: ");
        cl = gn ? std::string(w) + (gwhat == "city" ? "" : std::to_string(gn))
                : T("Select your units to give them to a partner");
    }
    bool roles = giving && gn == 0 && A.civ_role && A.mode && A.mode() == 0x1654C04 && !civ_rivals_on;
    int cur_civ_role = roles ? (A.civ_role() & 3) : 0;
    int role_cd = (roles && A.civ_role_cooldown) ? A.civ_role_cooldown() : 0;
    if (roles) {
        const char* rn[4] = {T("none (governor role - pick)"),
                             T("military (stronger vehicles)"),
                             T("economic (trade earns more)"),
                             T("religious (faster conversion)")};
        cl = std::string(T("My role: ")) + rn[cur_civ_role];
        if (role_cd > 0)
            cl += std::string(" (") + std::to_string(role_cd) + T(" s)");
    }
    if (!up_row.empty() && !roles && !space) {
        cl.swap(up_row);
        up_row.clear();
    }
    const bool warn_up = g_creation_starter_warn && up_row.empty() && !giving && !roles;
    if (warn_up) {
        std::string tag = T(" [high tier: blocked at start]");
        up_row = (!tag.empty() && tag.front() == ' ') ? tag.substr(1) : tag;
    }
    const bool space_ship_up = two_col && space && !up_row.empty();
    const bool two_rows = !up_row.empty();
    const float sx1 = D.lob_spot_x1, sx2 = D.lob_spot_x2, sby = D.lob_spot_by, sbh = D.lob_spot_bh;
    if (D.creation_up) {
        auto& cu = g_cache[D.creation_up];
        float ux2 = (warn_up || space_ship_up) ? sx2 : (sx2 - (two_col ? 94.f : 148.f));
        if (std::abs(cu.box.x2 - ux2) > 0.5f && cu.left) {
            cu.box.x2 = ux2;
            fit(D.creation_up, cu);
        }
        up_row = trim_left_label(std::move(up_row), ux2 - sx1);
    }
    text(D.creation_up, up_row);
    color(D.creation_up, warn_up ? kOrange : kGold);
    show(D.creation_up, two_rows);
    show(D.cup_prev, two_rows && !warn_up && !space_ship_up);
    show(D.cup_next, two_rows && !warn_up && !space_ship_up);
    if (!two_col && D.chat_down) {
        // VIS-B-03: keep compact chat_down >= 6 px above cup_next when two_rows is active.
        const float dy = ui_layout::compact_chat_down_y1(D.lob_compact_by1, two_rows);
        set_rect(D.chat_down, {sx2 - 32.f, dy, sx2, dy + 26.f});
    }

    std::string give_prefix = T("Give to ");
    if (space) {
        char prefix[96];
        int count = g_cargo_amount_fix && gn > 0 ? std::min(gn, kSpiceGiftLimit) : kSpiceGiftLimit;
        snprintf(prefix, sizeof prefix, T("Give %d to "), count);
        give_prefix = prefix;
    }
    std::string give_cap = give_prefix + gto;
    std::string jto;
    bool jump = A.jump && A.jump(jto);
    std::string jump_cap = std::string(T("Jump to ")) + jto;
    bool multi_choices = A.give_choices && A.give_choices() > 1;
    bool pick_give = giving && gn > 0 && multi_choices;
    bool pick_space = multi_choices && A.give_pick_space && A.give_pick_space() && (space || jump);
    bool show_next = (pick_give && !space) || pick_space;
    bool show_give_row = (giving && gn > 0) || jump || pick_space;
    bool can = (!cl.empty() && !giving && ck != 2 && cown > 0) || roles;
    g_row_creation = !cl.empty() && !giving && !roles && ck != 2 && cown > 0;
    std::string clock_why = A.creation_locked_reason ? A.creation_locked_reason() : "";
    bool creation_locked = !clock_why.empty();
    bool arrows_enabled = roles
                              ? role_logic::ui_role_arrows_enabled((uint8_t)cur_civ_role, role_cd, g_civ_reclaim_role)
                              : (g_row_creation ? !creation_locked : true);

    auto place_btn = [](Win w, const Rect& r) {
        if (w && (std::abs(sui::area(w).x1 - r.x1) > 0.5f || std::abs(sui::area(w).x2 - r.x2) > 0.5f ||
                  std::abs(sui::area(w).y1 - r.y1) > 0.5f || std::abs(sui::area(w).y2 - r.y2) > 0.5f))
            sui::set_area(w, r);
    };
    const float min_give_x1 = two_col ? sx1 : (sx1 + 360.f);
    const float min_jump_x1 = two_col ? sx1 : (sx1 + 200.f);
    Rect r_next = pick_space ? Rect{sx2 - 28.f, sby, sx2, sby + sbh} : Rect{sx2 - 206.f, sby, sx2 - 168.f, sby + sbh};
    Rect r_give = pick_space ? Rect{sx2 - 196.f, sby, sx2 - 32.f, sby + sbh} : Rect{sx2 - 160.f, sby, sx2, sby + sbh};
    Rect r_jump = pick_space ? Rect{sx1, sby, (giving && gn > 0) ? (sx2 - 202.f) : (sx2 - 32.f), sby + sbh}
                             : Rect{sx1, sby, sx2 - 170.f, sby + sbh};
    {
        auto need = [](const std::string& cap, float base) {
            return std::max(base, std::round(caption_width(demo_text(cap)) + 48.f));
        };
        float give_lim = pick_give && !space ? (min_give_x1 + 46.f) : min_give_x1;
        if (g_give_clamp_fix && r_give.x2 - need(give_cap, r_give.x2 - r_give.x1) < give_lim)
            give_cap = cut_caption(give_prefix, gto, std::max(100.f, r_give.x2 - give_lim));
        r_give.x1 = r_give.x2 - need(give_cap, r_give.x2 - r_give.x1);
        if (pick_give && !space)
            r_next = Rect{r_give.x1 - 44.f, sby, r_give.x1 - 6.f, sby + sbh};
        float right_lim = (giving && gn > 0) ? r_give.x1 : (pick_space ? r_next.x1 : sx2);
        float jx2 = std::min(r_jump.x2, right_lim - 6.f);
        if (g_give_clamp_fix && jx2 - need(jump_cap, 115.f) < min_jump_x1)
            jump_cap = cut_caption(T("Jump to "), jto, std::max(96.f, jx2 - min_jump_x1));
        r_jump = Rect{jx2 - need(jump_cap, 115.f), sby, jx2, sby + sbh};
    }
    place_btn(D.give_next, r_next);
    place_btn(D.give_btn, r_give);
    place_btn(D.jump_btn, r_jump);
    show(D.give_btn, giving && gn > 0);
    show(D.give_next, show_next);
    text(D.give_btn, give_cap);
    show(D.jump_btn, jump);
    text(D.jump_btn, jump_cap);
    g_locked_click.set_binding(D.give_btn, giving && gn > 0 ? ("give:" + give_cap) : std::string{});
    g_locked_click.set_binding(D.jump_btn, jump ? ("jump:" + jump_cap) : std::string{});

    show(D.creation_prev, can);
    show(D.creation_next, can);
    enable(D.creation_prev, arrows_enabled);
    enable(D.creation_next, arrows_enabled);
    enable(D.cup_prev, !creation_locked);
    enable(D.cup_next, !creation_locked);

    // Prominent "Browse Models" CTA on the Creation Spotlight card when not showing Give/Jump buttons.
    // VIS-B-01 + VIS-B-05: size Browse Models + < > FIRST (without 180px cap so RU 'Выбрать модель' stays 1-line),
    // then strictly clamp D.creation x2 left of the leftmost visible control and trim with trim_left_label().
    const bool show_browse = !show_give_row && (two_col || !hint);
    float compact_cx2 = sx2;
    if (two_col) {
        if (D.browse_models_btn) {
            show(D.browse_models_btn, show_browse);
            if (show_browse) {
                float bx1 = can ? (sx1 + 106.f) : sx1;
                place_btn(D.browse_models_btn, {bx1, sby, sx2, sby + sbh});
            }
        }
        if (can) {
            place_btn(D.creation_prev, {sx1, sby, sx1 + 46.f, sby + sbh});
            place_btn(D.creation_next, {sx1 + 52.f, sby, sx1 + 98.f, sby + sbh});
        }
    } else {
        if (D.browse_models_btn)
            show(D.browse_models_btn, show_browse);
        if (show_give_row) {
            float leftmost = sx2;
            if (giving && gn > 0)
                leftmost = std::min(leftmost, r_give.x1);
            if (show_next)
                leftmost = std::min(leftmost, r_next.x1);
            if (jump)
                leftmost = std::min(leftmost, r_jump.x1);
            compact_cx2 = std::max(sx1 + 60.f, leftmost - 8.f);
        } else {
            const auto crl = ui_layout::compute_compact_creation_row(
                sx1, sx2, sby, sbh, caption_width(T("Browse Models")), show_browse, can);
            if (show_browse && D.browse_models_btn)
                place_btn(D.browse_models_btn, to_sui_rect(crl.browse_rect));
            if (can) {
                place_btn(D.creation_prev, to_sui_rect(crl.prev_rect));
                place_btn(D.creation_next, to_sui_rect(crl.next_rect));
            }
            compact_cx2 = crl.label_rect.x2;
        }
    }

    if (D.creation) {
        auto& c = g_cache[D.creation];
        float cx2 = two_col ? sx2 : compact_cx2;
        if (std::abs(c.box.x2 - cx2) > 0.5f && c.left) {
            c.box.x2 = cx2;
            fit(D.creation, c);
        }
        // In 2-column Spotlight card D.creation is 42..46 px tall (2 wrapping lines), so never truncate full hints!
        if (!two_col)
            cl = trim_left_label(std::move(cl), cx2 - sx1);
    }
    text(D.creation, cl);
    color(D.creation, (g_creation_starter_warn && !giving && !roles) ? kOrange : space_ship_up ? kDim : kGold);

    // ---- Chat history (up to 7 spacious lines at 1080p, wrapped to card width) ----
    static const std::vector<ChatWrapCache::Line> kEmptyChat;
    const ChatState* cs = A.chat_state ? A.chat_state() : nullptr;
    const float wrap_w = std::max(260.f, D.lob_chat_wrap_w);
    static float s_last_wrap_w = 0.f;
    if (std::abs(s_last_wrap_w - wrap_w) > 2.f) {
        s_last_wrap_w = wrap_w;
        g_chat_wrap.reset();
    }
    auto localize_chat_msg = [](const ChatMessage& m) -> std::string {
        switch (m.sys_event) {
        case SystemEvent::HostingPort:
            return std::string("* ") + T("hosting on UDP port ") + m.sys_arg;
        case SystemEvent::PlayerJoined:
            return "* " + m.sys_arg + T(" joined");
        case SystemEvent::PlayerLeft:
            return "* " + m.sys_arg + T(" left");
        case SystemEvent::JoiningMasked:
            return std::string("* ") + T("joining ***.***.***.***");
        case SystemEvent::JoiningAddr:
            return std::string("* ") + T("joining ") + (m.sys_arg.empty() ? std::string(T("a host name")) : m.sys_arg);
        case SystemEvent::Disconnected:
            return std::string("* ") + T("disconnected: ") + m.sys_arg;
        case SystemEvent::OutfitOwnTribe:
            return "* " + m.sys_arg + T(" made a new outfit for its tribe");
        case SystemEvent::OutfitSharedTribe:
            return "* " + m.sys_arg + T(" made a new outfit for the tribe");
        case SystemEvent::UpdatedDesign:
            return "* " + m.sys_arg + T(" updated a design");
        case SystemEvent::CompatNotice:
            return std::string("* ") + (A.localize_compat ? A.localize_compat(m.sys_arg) : m.sys_arg);
        case SystemEvent::None:
        default:
            return m.text;
        }
    };
    const auto& chat = cs ? g_chat_wrap.sync_localized(
                                cs->revision, g_layout_fix, (int)i18n::lang(), cs->messages, kWhite,
                                localize_chat_msg,
                                [wrap_w](const std::string& line) {
                                    return g_layout_fix ? tooltip_wrap::wrap(line, wrap_w, 16)
                                                        : notify_text::wrap(line, kChatCols);
                                })
                          : kEmptyChat;
    const int nchat = two_col ? D.lob_chat_max_lines : (two_rows ? 3 : 4);
    g_chat_scroll = std::max(0, std::min(g_chat_scroll, (int)chat.size() - nchat));
    size_t first = chat.size() > (size_t)nchat ? chat.size() - nchat - (size_t)g_chat_scroll : 0;
    static uint32_t s_chat_col[kMaxChatLines] = {};
    static Win s_chat_w[kMaxChatLines] = {};
    for (int i = 0; i < kMaxChatLines; i++) {
        bool vis_ln = (i < nchat);
        show(D.chat_lines[i], vis_ln);
        text(D.chat_lines[i], vis_ln && first + i < chat.size() ? chat[first + i].text : "");
        uint32_t c = vis_ln && first + i < chat.size() ? chat[first + i].color : kWhite;
        if (D.chat_lines[i] && (c != s_chat_col[i] || D.chat_lines[i] != s_chat_w[i])) {
            sui::set_label_color(D.chat_lines[i], c);
            s_chat_col[i] = c;
            s_chat_w[i] = D.chat_lines[i];
        }
    }
    show(D.chat_up, first > 0);
    show(D.chat_down, g_chat_scroll > 0);

    // ---- Session Action Buttons ----
    bool host = A.role() == 1;
    int offer = A.evolve_offer && !one ? A.evolve_offer() : 0;
    std::string ready_cap = (offer > 0) ? std::string(T("Evolve now"))
                                        : std::string(A.ready() ? T("Not ready") : T("I'm ready"));
    text(D.ready_btn, ready_cap);
    std::string adv_join_title;
    bool vote_now = A.vote_active && A.vote_active();
    bool can_start = vote_now && host && A.can_start_vote_now && A.can_start_vote_now();
    bool join_adv = show_adventure_join(A.role(), vote_now,
                                        A.join_adventure_offer && A.join_adventure_offer(adv_join_title));
    show(D.share_btn, vote_now ? can_start : host || join_adv);
    std::string resume;
    bool can_resume = host && !join_adv && share_why == 1 && A.resume && A.resume(resume);
    auto adv_offers = join_adv ? adventure::host_invites() : std::vector<adventure::InviteChoice>{};
    bool show_more = join_adv && adv_offers.size() > 1;
    if (can_resume) {
        auto worlds = A.coop_worlds ? A.coop_worlds() : std::vector<SavedWorld>{};
        std::string cur_slot;
        bool non_def = A.non_default_slot && A.non_default_slot(cur_slot);
        show_more = worlds.size() > 1 || non_def;
    }
    bool sw_vote = vote_now && A.vote_is_superweapon && A.vote_is_superweapon();
    const float ax1 = D.lob_act_x1, ax2 = D.lob_act_x2, abh = D.lob_act_bh;
    std::string reject_cap = sw_vote ? T("Veto") : T("Not yet");
    std::string leave_cap = host ? T("Close session") : T("Leave");
    float share_room = ax2 - ax1;
    if (two_col) {
        if (vote_now) {
            const float gap = 8.f;
            const float avail = (ax2 - ax1) - gap;
            float w0 = std::max(110.f, std::round(caption_width(ready_cap) + 50.f));
            float w1 = std::max(100.f, std::round(caption_width(reject_cap) + 50.f));
            if (w0 + w1 > avail) {
                float sc = avail / (w0 + w1);
                w0 = std::floor(w0 * sc);
                w1 = avail - w0;
            } else {
                float half = std::floor(avail * 0.5f);
                w0 = std::max(w0, half);
                w1 = avail - w0;
            }
            place_btn(D.ready_btn, {ax1, D.lob_act_row1_y, ax1 + w0, D.lob_act_row1_y + abh});
            place_btn(D.vote_reject_btn, {ax1 + w0 + gap, D.lob_act_row1_y, ax2, D.lob_act_row1_y + abh});
            place_btn(D.share_btn, {ax1, D.lob_act_row2_y, ax2, D.lob_act_row2_y + abh});
            text(D.vote_reject_btn, reject_cap);
            show(D.vote_reject_btn, true);
        } else {
            place_btn(D.ready_btn, {ax1, D.lob_act_row1_y, ax2, D.lob_act_row1_y + abh});
            float sx_end = show_more ? (ax2 - 42.f) : ax2;
            share_room = sx_end - ax1;
            place_btn(D.share_btn, {ax1, D.lob_act_row2_y, sx_end, D.lob_act_row2_y + abh});
            if (D.share_more)
                place_btn(D.share_more, {ax2 - 38.f, D.lob_act_row2_y, ax2, D.lob_act_row2_y + abh});
            show(D.vote_reject_btn, false);
        }
        place_btn(D.leave_btn, {ax1, D.lob_act_leave_y, ax2, D.lob_act_leave_y + abh});
    } else {
        const float sy1 = D.lob_act_row1_y, sy2 = sy1 + abh;
        if (vote_now) {
            if (can_start) {
                std::string start_cap = T("Start now");
                const float kGap = 8.f;
                const float kAvail = (ax2 - ax1) - 3.f * kGap;
                float w[4] = {
                    std::max(100.f, std::round(caption_width(ready_cap) + 48.f)),
                    std::max(96.f, std::round(caption_width(reject_cap) + 48.f)),
                    std::max(116.f, std::round(caption_width(start_cap) + 48.f)),
                    std::max(116.f, std::round(caption_width(leave_cap) + 48.f)),
                };
                float sum = w[0] + w[1] + w[2] + w[3];
                if (sum > kAvail) {
                    float scale = kAvail / sum;
                    for (int i = 0; i < 4; i++)
                        w[i] = std::floor(w[i] * scale);
                } else {
                    float extra = std::floor((kAvail - sum) / 4.f);
                    for (int i = 0; i < 4; i++)
                        w[i] += extra;
                }
                float x = ax1;
                place_btn(D.ready_btn, {x, sy1, x + w[0], sy2});
                x += w[0] + kGap;
                place_btn(D.vote_reject_btn, {x, sy1, x + w[1], sy2});
                x += w[1] + kGap;
                place_btn(D.share_btn, {x, sy1, x + w[2], sy2});
                x += w[2] + kGap;
                place_btn(D.leave_btn, {x, sy1, ax2, sy2});
            } else {
                place_btn(D.ready_btn, {ax1, sy1, ax1 + 210.f, sy2});
                place_btn(D.vote_reject_btn, {ax1 + 220.f, sy1, ax2 - 220.f, sy2});
                place_btn(D.leave_btn, {ax2 - 210.f, sy1, ax2, sy2});
            }
            text(D.vote_reject_btn, reject_cap);
            show(D.vote_reject_btn, true);
        } else {
            place_btn(D.ready_btn, {ax1, sy1, ax1 + 210.f, sy2});
            // Cap center Send my world button width (<= 320 px) on wide compact viewports so I'm ready stays anchored.
            const float avail_mid = (ax2 - 220.f) - (ax1 + 220.f) - (show_more ? 38.f : 0.f);
            const float share_w = std::min(320.f, std::max(140.f, avail_mid));
            const float group_w = share_w + (show_more ? 38.f : 0.f);
            const float gx1 = std::floor((ax1 + 220.f) + std::max(0.f, ((ax2 - 220.f) - (ax1 + 220.f) - group_w) * 0.5f));
            share_room = share_w;
            place_btn(D.share_btn, {gx1, sy1, gx1 + share_w, sy2});
            if (D.share_more)
                place_btn(D.share_more, {gx1 + share_w + 4.f, sy1, gx1 + share_w + 38.f, sy2});
            place_btn(D.leave_btn, {ax2 - 210.f, sy1, ax2, sy2});
            show(D.vote_reject_btn, false);
        }
    }
    if (D.share_more)
        show(D.share_more, show_more && !vote_now);
    enable(D.share_btn, vote_now ? can_start : join_adv || !share_why || can_resume);
    g_share_mode = join_adv   ? ShareBtnMode::JoinAdventure
                   : vote_now ? ShareBtnMode::StartNow
                   : can_resume ? ShareBtnMode::ContinueWorld
                                : ShareBtnMode::SendWorld;
    ui_theme::style_button(D.share_btn, g_share_mode == ShareBtnMode::StartNow ? ui_theme::BtnStyle::Gold
                                                                                : ui_theme::BtnStyle::Blue);
    std::string share_cap;
    if (join_adv)
        share_cap = T("Join Adventure");
    else if (vote_now)
        share_cap = T("Start now");
    else if (can_resume)
        share_cap = cut_caption(T("Continue "), resume, share_room);
    else
        share_cap = T("Send my world");
    text(D.share_btn, share_cap);
    std::string share_bind = "share:" + std::to_string((int)g_share_mode) + "\n" + share_cap;
    if (join_adv) {
        for (const auto& o : adv_offers) {
            if (o.selected) {
                share_bind += "\n" + std::to_string((unsigned)o.source) + ":" + o.title;
                break;
            }
        }
    }
    g_locked_click.set_binding(D.share_btn, share_bind);
    text(D.leave_btn, leave_cap);

    std::string vm_label;
    bool show_vm = host && rivals::enabled() && A.vote_next_stage_mode && A.vote_next_stage_mode(vm_label);
    bool round = host && A.report_round && A.report_round();
    show(D.ask_btn, host && !(show_vm && round));
    std::string rq;
    int asked = !host && A.report_prompt ? A.report_prompt(rq) : 0;
    show(D.rask, asked);
    show(D.rsend, asked);
    show(D.rnosend, asked);
    if (asked)
        text(D.rask, rq);
    {
        const int lb = A.lineage_box ? A.lineage_box() : -1;
        const bool in_space = A.mode && A.mode() == modes::kSpace;
        show(D.lineage_btn, !in_space && !asked && lb >= 0);
        if (lb >= 0) {
            text(D.lineage_btn, lb ? T("[x] My old cells as wild species")
                                   : T("[ ] My old cells as wild species"));
        }
    }
    enable(D.ask_btn, !round);
    show(D.rline, round);
    show(D.vote_mode_btn, show_vm);
    if (show_vm) {
        if (two_col) {
            float vy = round ? D.lob_act_ctx1_y : D.lob_act_ctx2_y;
            place_btn(D.vote_mode_btn, {ax1, vy, ax2, vy + abh});
        } else {
            float vy1 = D.lob_act_ctx1_y, vy2 = vy1 + 28.f;
            place_btn(D.vote_mode_btn, round ? Rect{ax1, vy1, ax1 + 380.f, vy2} : Rect{ax1 + 390.f, vy1, ax2, vy2});
        }
        text(D.vote_mode_btn, vm_label);
    }
    g_locked_click.set_binding(D.vote_mode_btn, show_vm ? ("votemode:" + vm_label) : std::string{});
    {
        std::string send_to;
        bool show_civ_send = !round && !show_vm && !asked && A.civ_send_money_to && A.civ_send_money_to(send_to);
        bool show_civ_next = multi_choices && (show_civ_send || (g_wallet_pick_fix && !send_to.empty()));
        show(D.civ_send_btn, show_civ_send || show_civ_next);
        enable(D.civ_send_btn, show_civ_send);
        show(D.civ_send_next, show_civ_next);
        g_locked_click.set_binding(D.civ_send_btn, show_civ_send ? ("civsend:" + send_to) : std::string{});
        if (show_civ_send || show_civ_next) {
            float cx1 = two_col ? ax1 : (ax1 + 390.f);
            float vy1 = two_col ? D.lob_act_ctx2_y : D.lob_act_ctx1_y;
            float vy2 = vy1 + (two_col ? abh : 28.f);
            float cx2 = show_civ_next ? (ax2 - 44.f) : ax2;
            place_btn(D.civ_send_btn, {cx1, vy1, cx2, vy2});
            if (show_civ_next)
                place_btn(D.civ_send_next, {ax2 - 40.f, vy1, ax2, vy2});
            std::string pfx = T("Send $500 to ");
            std::string scap = pfx + send_to;
            float max_w = cx2 - cx1;
            if (caption_width(scap) + 48.f > max_w)
                scap = cut_caption(pfx, send_to, max_w);
            text(D.civ_send_btn, scap);
        }
    }
    std::string rl = host ? (A.report_line ? A.report_line() : "")
                   : asked ? T("Sent: zip with logs, summary, screenshots, crash files (paths masked)")
                           : rq;
    if (round)
        text(D.rline, rl);
    else if (rl != g_report_seen) {
        g_report_seen = rl;
        if (!rl.empty()) {
            bool is_err = !host && sreport::guest_refused();
            set_status(rl, asked ? kWhite : is_err ? kRed : kGreen, asked ? 0 : 60);
        }
    }
    std::string addr = A.host_address ? A.host_address() : "";
    if (!g_demo_addr.empty() && !addr.empty())
        addr = g_demo_addr;
    std::string addr_line = format_address_line(host, addr, players_w);
    text(D.address, addr_line);
}

// BUG-0865 / BUG-0866 + Cosmic Glass UI: local Display & UI and Network & Library settings
// (editable by host and guest alike; persisted locally in sporekit.ini / coop.ini)
static bool g_display_settings_fix = true;
COOP_FIX("ui.display_settings", "BUG-0865", g_display_settings_fix,
         "ui: Display local settings (frame rate cap, borderless window, third-person FOV) in Settings");

constexpr int kEmptyRow = -20000;
constexpr int kLocalHdr = -10000;
constexpr int kLocalNetHdr = -10001;
constexpr int kLocalFps = 10000;
constexpr int kLocalBorderless = 10001;
constexpr int kLocalFov = 10002;
constexpr int kLocalHideIp = 10003;
constexpr int kLocalLang = 10004;
constexpr int kLocalVsync = 10005;
constexpr int kLocalBgMode = 10006;
constexpr int kLocalOpacity = 10007;
constexpr int kLocalAnim = 10008;
constexpr int kLocalToasts = 10009;
constexpr int kLocalHud = 10010;
constexpr int kLocalLibForeign = 10011;
constexpr int kLocalAutoLoad = 10012;
constexpr int kLocalUpdCheck = 10013;
constexpr int kLocalSyncCheck = 10014;
constexpr int kLocalRepShot = 10015;

static bool is_local_setting(int id)
{
    return id >= kLocalFps && id <= kLocalRepShot;
}

static bool is_bool_setting(int id)
{
    if (is_local_setting(id)) {
        return id == kLocalBorderless || id == kLocalHideIp || id == kLocalBgMode || id == kLocalAnim ||
               id == kLocalToasts || id == kLocalHud || id == kLocalLibForeign || id == kLocalAutoLoad ||
               id == kLocalUpdCheck || id == kLocalRepShot;
    }
    if (id >= 0 && id < settings::kCount) {
        const auto& d = settings::kDefs[id];
        return d.min == 0 && d.max == 1 && !d.names;
    }
    return false;
}

static bool group_matches_tab(const char* g, int tab)
{
    if (tab == ui_layout::kSetTabAll)
        return true;
    if (tab == ui_layout::kSetTabGameplay)
        return !strcmp(g, "All stages") || !strcmp(g, "Adventure");
    if (tab == ui_layout::kSetTabStages)
        return !strcmp(g, "Cell") || !strcmp(g, "Creature") || !strcmp(g, "Tribe") || !strcmp(g, "Civilization") ||
               !strcmp(g, "Space");
    return false;
}

static std::vector<int> settings_entries()
{
    std::vector<const char*> groups;
    for (int i = 0; i < settings::kCount; i++) {
        const char* g = settings::kDefs[i].group;
        if (!group_matches_tab(g, g_set_tab))
            continue;
        if (std::none_of(groups.begin(), groups.end(), [&](const char* x) { return !strcmp(x, g); }))
            groups.push_back(g);
    }
    std::stable_partition(groups.begin(), groups.end(), [](const char* g) { return !strcmp(g, "All stages"); });
    std::vector<int> e;
    auto push_hdr = [&](int hdr_id, int min_follow = 1) {
        int rem = kSetRows - (int)(e.size() % kSetRows);
        if (rem < min_follow + 1 && (e.size() % kSetRows) != 0)
            while ((int)(e.size() % kSetRows) != 0)
                e.push_back(kEmptyRow);
        e.push_back(hdr_id);
    };
    for (const char* g : groups) {
        bool head = false;
        for (int i = 0; i < settings::kCount; i++)
            if (!strcmp(settings::kDefs[i].group, g)) {
                if (!head)
                    push_hdr(-i - 1, 1);
                head = true;
                e.push_back(i);
            }
    }
    if (g_display_settings_fix && (g_set_tab == ui_layout::kSetTabAll || g_set_tab == ui_layout::kSetTabDisplay)) {
        // Keep Display header + Frame rate cap + Borderless + FOV together on one page (coop_display_settings.py)
        push_hdr(kLocalHdr, 3);
        e.push_back(kLocalFps);
        e.push_back(kLocalBorderless);
        e.push_back(kLocalFov);
        e.push_back(kLocalVsync);
        e.push_back(kLocalBgMode);
        e.push_back(kLocalOpacity);
        e.push_back(kLocalAnim);
        e.push_back(kLocalToasts);
        e.push_back(kLocalHud);
        e.push_back(kLocalHideIp);
        e.push_back(kLocalLang);
    }
    if (g_display_settings_fix && (g_set_tab == ui_layout::kSetTabAll || g_set_tab == ui_layout::kSetTabNetwork)) {
        push_hdr(kLocalNetHdr, 1);
        e.push_back(kLocalLibForeign);
        e.push_back(kLocalAutoLoad);
        e.push_back(kLocalUpdCheck);
        e.push_back(kLocalSyncCheck);
        e.push_back(kLocalRepShot);
    }
    while (!e.empty() && e.back() == kEmptyRow)
        e.pop_back();
    return e;
}

static std::string value_label(int id, int v)
{
    return i18n::setting_value(settings::value_text(id, v));
}

static settings::Refusal set_refusal(int id, int candidate = -1)
{
    int cur = (id >= 0 && id < settings::kCount) ? settings::get((settings::Id)id) : -1;
    auto rf = settings::can_set(id, A.role() != 2, settings::started(), cur, candidate);
    if (rf == settings::Refusal::None && !settings::is_live((settings::Id)id) && settings::started())
        rf = settings::Refusal::SessionStarted;
    return rf;
}

static void apply_rule_preset(int preset_id)
{
    if (A.role() == 2) {
        g_set_line = T("Only the host changes the settings");
        g_set_line_color = kRed;
        g_dirty = true;
        return;
    }
    close_dropdown();
    auto changes = ui_layout::preset_changes((ui_layout::RulePresetId)preset_id);
    int applied = 0, locked = 0;
    for (const auto& chg : changes) {
        int cur = settings::get(chg.id);
        if (cur == chg.value)
            continue;
        auto r = set_refusal((int)chg.id, chg.value);
        if (r != settings::Refusal::None) {
            locked++;
            continue;
        }
        if (settings::set(chg.id, chg.value, false, nullptr))
            applied++;
    }
    static const char* const kPresetEn[ui_layout::kPresetCount] = {"Classic", "Hardcore", "Rivals", "Casual"};
    const char* pname = (preset_id >= 0 && preset_id < ui_layout::kPresetCount) ? T(kPresetEn[preset_id]) : T("Classic");
    char buf[160];
    if (locked > 0)
        snprintf(buf, sizeof buf, T("Preset %s: %d updated (%d locked in play)"), pname, applied, locked);
    else
        snprintf(buf, sizeof buf, T("Preset %s applied (%d settings updated)"), pname, applied);
    g_set_line = buf;
    g_set_line_color = locked > 0 && applied == 0 ? kYellow : kGreen;
    g_dirty = true;
}

struct DdOption {
    int val = 0;
    std::string label;
    bool selected = false;
};

static std::vector<DdOption> setting_options(int id)
{
    std::vector<DdOption> opts;
    if (id == kLocalFps) {
        int cur = A.frame_target ? A.frame_target() : 0;
        for (int i = 0; i < skdisp::kFpsPresetCount && i < Dialog::kDropdownMax; i++) {
            int p = skdisp::kFpsPresets[i];
            std::string lb = p == 0 ? T("Auto") : std::to_string(p) + T(" fps");
            opts.push_back({p, lb, p == cur});
        }
        return opts;
    }
    if (id == kLocalFov) {
        int cur = A.fov_step ? A.fov_step() : 0;
        for (int s = 0; s <= 6 && s < Dialog::kDropdownMax; s++) {
            std::string lb = s == 0 ? T("Default") : "+" + std::to_string(s * 3) + "\xC2\xB0";
            opts.push_back({s, lb, s == cur});
        }
        return opts;
    }
    if (id == kLocalVsync) {
        int cur = A.vsync ? A.vsync() : -1;
        opts.push_back({-1, T("Auto"), cur < 0});
        opts.push_back({0, T("Off"), cur == 0});
        opts.push_back({1, T("On"), cur > 0});
        return opts;
    }
    if (id == kLocalOpacity) {
        opts.push_back({0, T("Light"), g_glass_opacity == 0});
        opts.push_back({1, T("Medium"), g_glass_opacity == 1});
        opts.push_back({2, T("Deep"), g_glass_opacity == 2});
        return opts;
    }
    if (id == kLocalSyncCheck) {
        int cur = A.sync_check ? A.sync_check() : 15;
        static constexpr int kIntervals[4] = {0, 15, 30, 60};
        for (int iv : kIntervals) {
            std::string lb = iv == 0 ? T("Off") : std::to_string(iv) + T(" s");
            opts.push_back({iv, lb, cur == iv});
        }
        return opts;
    }
    if (id == kLocalLang) {
        static const i18n::Lang kLangs[5] = {i18n::Lang::En, i18n::Lang::Ru, i18n::Lang::Hu, i18n::Lang::Es, i18n::Lang::Zh};
        int cur = i18n::is_auto() ? 0 : ((int)i18n::lang() + 1);
        opts.push_back({0, T("Auto"), cur == 0});
        for (int i = 0; i < 5; i++)
            opts.push_back({i + 1, i18n::lang_display(kLangs[i]), cur == i + 1});
        return opts;
    }
    if (id >= 0 && id < settings::kCount) {
        const auto& d = settings::kDefs[id];
        int count = d.max - d.min + 1;
        if (count > 2 && count <= Dialog::kDropdownMax) {
            int cur = settings::get((settings::Id)id);
            for (int v = d.min; v <= d.max; v++)
                opts.push_back({v, value_label(id, v), v == cur});
        }
    }
    return opts;
}

static void close_dropdown()
{
    g_dd_open = false;
    g_dd_want_close = false;
    g_dd_mode = 0;
    g_dd_row = -1;
    g_dd_id = -1;
    D.dd_worlds.clear();
    D.dd_mod_id.clear();
    D.dd_mod_opt_key.clear();
    D.dd_game0_idx = -1;
    D.dd_count = 0;
    if (D.dd_catch)
        sui::set_visible(D.dd_catch, false);
    if (D.dd_bg)
        sui::set_visible(D.dd_bg, false);
    for (int i = 0; i < Dialog::kDropdownMax; i++)
        if (D.dd_opt[i]) {
            show(D.dd_opt[i], false);
            g_locked_click.set_binding(D.dd_opt[i], "");
        }
}

static void apply_set_value(int id, int nv)
{
    if (id == kLocalFps) {
        if (A.set_frame_target)
            nv = A.set_frame_target(nv);
        g_set_line = std::string(T("Frame rate cap: ")) + (nv == 0 ? T("Auto") : std::to_string(nv) + T(" fps"));
        g_set_line_color = kGreen;
        trace::line("ui", "display.frame_target -> %d", nv);
        g_dirty = true;
        return;
    }
    if (id == kLocalBorderless) {
        bool nv_b = A.set_borderless ? A.set_borderless(nv != 0) : (nv != 0);
        g_set_line = std::string(T("Borderless window: ")) + (nv_b ? T("On") : T("Off"));
        g_set_line_color = kGreen;
        trace::line("ui", "display.borderless -> %d", nv_b ? 1 : 0);
        g_dirty = true;
        return;
    }
    if (id == kLocalFov) {
        if (A.set_fov_step)
            nv = A.set_fov_step(nv);
        else if (A.cycle_fov)
            nv = A.cycle_fov();
        g_set_line = std::string(T("Third-person FOV: ")) +
                     (nv == 0 ? T("Default") : "+" + std::to_string(nv * 3) + "\xC2\xB0");
        g_set_line_color = kGreen;
        trace::line("ui", "display.fov -> %d", nv);
        g_dirty = true;
        return;
    }
    if (id == kLocalVsync) {
        if (A.set_vsync)
            nv = A.set_vsync(nv);
        g_set_line = std::string(T("VSync: ")) + (nv < 0 ? T("Auto") : nv == 0 ? T("Off") : T("On"));
        g_set_line_color = kGreen;
        trace::line("ui", "display.vsync -> %d", nv);
        g_dirty = true;
        return;
    }
    if (id == kLocalBgMode) {
        bool b = A.set_background_mode ? A.set_background_mode(nv != 0) : (nv != 0);
        g_set_line = std::string(T("Background mode (Alt-Tab): ")) + (b ? T("On") : T("Off"));
        g_set_line_color = kGreen;
        trace::line("ui", "display.background_mode -> %d", b ? 1 : 0);
        g_dirty = true;
        return;
    }
    if (id == kLocalOpacity) {
        g_glass_opacity = std::clamp(nv, 0, 2);
        save_str("ui", "glass_opacity", std::to_string(g_glass_opacity));
        apply_fade_shade(H->time_seconds());
        const char* lb = g_glass_opacity == 0 ? T("Light") : g_glass_opacity == 2 ? T("Deep") : T("Medium");
        g_set_line = std::string(T("Menu glass opacity: ")) + lb;
        g_set_line_color = kGreen;
        trace::line("ui", "display.glass_opacity -> %d", g_glass_opacity);
        g_dirty = true;
        return;
    }
    if (id == kLocalAnim) {
        g_ui_anim = (nv != 0);
        save_str("ui", "animations", g_ui_anim ? "1" : "0");
        if (!g_ui_anim)
            g_fade.snap();
        g_set_line = std::string(T("Menu animations: ")) + (g_ui_anim ? T("On") : T("Off"));
        g_set_line_color = kGreen;
        trace::line("ui", "display.animations -> %d", g_ui_anim ? 1 : 0);
        g_dirty = true;
        return;
    }
    if (id == kLocalToasts) {
        bool b = A.set_toasts ? A.set_toasts(nv != 0) : (nv != 0);
        g_set_line = std::string(T("Toast notifications: ")) + (b ? T("On") : T("Off"));
        g_set_line_color = kGreen;
        trace::line("ui", "display.toasts -> %d", b ? 1 : 0);
        g_dirty = true;
        return;
    }
    if (id == kLocalHud) {
        bool b = A.set_hud_overlay ? A.set_hud_overlay(nv != 0) : (nv != 0);
        g_set_line = std::string(T("HUD status overlay: ")) + (b ? T("On") : T("Off"));
        g_set_line_color = kGreen;
        trace::line("ui", "display.hud_overlay -> %d", b ? 1 : 0);
        g_dirty = true;
        return;
    }
    if (id == kLocalHideIp) {
        set_hide_ip(nv != 0);
        g_set_line = std::string(T("Hide IP (streamer mode): ")) + (g_hide_ip ? T("On") : T("Off"));
        g_set_line_color = kGreen;
        trace::line("ui", "display.hide_ip -> %d", g_hide_ip ? 1 : 0);
        g_dirty = true;
        return;
    }
    if (id == kLocalLang) {
        static const char* const kOrder[6] = {"auto", "en", "ru", "hu", "es", "zh"};
        int idx = std::max(0, std::min(5, nv));
        set_lang(kOrder[idx]);
        save_str("ui", "lang", kOrder[idx]);
        g_set_line = std::string(T("Language: ")) +
                     (i18n::is_auto() ? std::string(T("Auto")) + " (" + i18n::lang_display(i18n::lang()) + ")"
                                      : std::string(i18n::lang_display(i18n::lang())));
        g_set_line_color = kGreen;
        trace::line("ui", "display.lang -> %s", kOrder[idx]);
        g_dirty = true;
        return;
    }
    if (id == kLocalLibForeign) {
        bool b = A.set_library_foreign ? A.set_library_foreign(nv != 0) : (nv != 0);
        g_set_line = std::string(T("Accept foreign creations: ")) + (b ? T("On") : T("Off"));
        g_set_line_color = kGreen;
        trace::line("ui", "client.library_foreign -> %d", b ? 1 : 0);
        g_dirty = true;
        return;
    }
    if (id == kLocalAutoLoad) {
        bool b = A.set_auto_load_world ? A.set_auto_load_world(nv != 0) : (nv != 0);
        g_set_line = std::string(T("Auto-load host world: ")) + (b ? T("On") : T("Off"));
        g_set_line_color = kGreen;
        trace::line("ui", "client.auto_load_world -> %d", b ? 1 : 0);
        g_dirty = true;
        return;
    }
    if (id == kLocalUpdCheck) {
        bool b = A.set_update_check ? A.set_update_check(nv != 0) : (nv != 0);
        g_set_line = std::string(T("Auto-check for updates: ")) + (b ? T("On") : T("Off"));
        g_set_line_color = kGreen;
        trace::line("ui", "client.update_check -> %d", b ? 1 : 0);
        g_dirty = true;
        return;
    }
    if (id == kLocalSyncCheck) {
        if (A.set_sync_check)
            nv = A.set_sync_check(nv);
        g_set_line = std::string(T("Sync check interval: ")) + (nv == 0 ? T("Off") : std::to_string(nv) + T(" s"));
        g_set_line_color = kGreen;
        trace::line("ui", "client.sync_check -> %d", nv);
        g_dirty = true;
        return;
    }
    if (id == kLocalRepShot) {
        bool b = A.set_report_shot_enabled ? A.set_report_shot_enabled(nv != 0) : (nv != 0);
        g_set_line = std::string(T("Screenshot in bug reports: ")) + (b ? T("On") : T("Off"));
        g_set_line_color = kGreen;
        trace::line("ui", "client.report_shot -> %d", b ? 1 : 0);
        g_dirty = true;
        return;
    }
    const auto& d = settings::kDefs[id];
    std::string why;
    auto r = set_refusal(id, nv);
    if (r != settings::Refusal::None || !settings::set((settings::Id)id, nv, false, &why)) {
        g_set_line = r == settings::Refusal::Guest ? T("Only the host changes the settings")
                     : r == settings::Refusal::SessionStarted
                         ? T("Locked: a session setting changes only before the start")
                         : std::string(T("Not changed: ")) + why;
        g_set_line_color = kRed;
    } else {
        g_set_line = std::string(i18n::setting_label(d.key, d.label)) + ": " + value_label(id, nv);
        g_set_line_color = kGreen;
    }
    trace::line("ui", "setting %s -> %d (%s)", d.key, nv, why.c_str());
    g_dirty = true;
}

static void open_dropdown(int row, int id)
{
    auto opts = setting_options(id);
    int n = std::min((int)opts.size(), Dialog::kDropdownMax);
    if (n <= 2 || row < 0 || row >= kSetRows || !D.set_btn[row] || !D.dd_bg || !D.dd_catch) {
        close_dropdown();
        return;
    }
    g_chat_wrap.reset();
    g_chat_scroll = 0;
    g_set_line.clear();
    g_gal_status.clear();
    tooltip_clear();
    if (D.tip_bg)
        sui::set_visible(D.tip_bg, false);
    if (D.tip_win)
        sui::set_visible(D.tip_win, false);
    Rect br = sui::area(D.set_btn[row]);
    float pad = i18n::lang() == i18n::Lang::En ? 68.f : 78.f;
    // REA-A-03: label SessionStarted-refused candidates (e.g. own progress mid-session) clearly inside dropdown!
    auto dd_item_cap = [&](int i, bool& opt_ok) -> std::string {
        settings::Refusal ref = is_local_setting(id) ? settings::Refusal::None : set_refusal(id, opts[i].val);
        opt_ok = (ref == settings::Refusal::None);
        std::string cap = (opts[i].selected ? "> " : "") + opts[i].label;
        if (!opt_ok && ref == settings::Refusal::SessionStarted)
            cap += std::string(" (") + T("session start") + ")";
        return cap;
    };
    float max_w = br.x2 - br.x1;
    for (int i = 0; i < n; i++) {
        bool ok_tmp = true;
        std::string cap = dd_item_cap(i, ok_tmp);
        max_w = std::max(max_w, std::round(caption_width(cap) + pad));
    }
    float bw = std::min(340.f, std::max(br.w(), max_w));
    float pw = bw + 14.f;
    constexpr float kItemH = 26.f;
    constexpr float kStepH = 28.f;
    float ph = (float)n * kStepH + 12.f;
    const auto& sh = g_shell.shell;
    // Right-align open dropdown menu against trigger right edge (clamped strictly left of the 'live' scope column)
    // so wider option labels expand leftward and NEVER clip the right-hand scope tag column (P0-5 / VIS-A-02).
    float right_lim = br.x2 + 4.f;
    if (row >= 0 && row < kSetRows && D.set_tag[row] && sui::visible(D.set_tag[row])) {
        const float tag_x1 = sui::area(D.set_tag[row]).x1;
        if (tag_x1 > br.x1)
            right_lim = std::min(right_lim, tag_x1 - 4.f);
    }
    float px1 = std::max(sh.x1 + 16.f, std::min(sh.x2 - 16.f - pw, right_lim - pw));
    // REA-A-05: 2 px gap below trigger covers underlying next-row toggle rim cleanly without a doubled sliver.
    float py1 = br.y2 + 2.f;
    if (py1 + ph > sh.y2 - 22.f)
        py1 = std::max(sh.y1 + 16.f, br.y1 - ph - 2.f);
    if (py1 + ph > sh.y2 - 14.f)
        py1 = std::max(sh.y1 + 16.f, sh.y2 - 14.f - ph);
    g_dd_open = true;
    g_dd_want_close = false;
    g_dd_mode = 1;
    g_dd_row = row;
    g_dd_id = id;
    D.dd_worlds.clear();
    D.dd_game0_idx = -1;
    D.dd_count = n;
    sui::set_area(D.dd_catch, {0.f, 0.f, g_shell.sw, g_shell.sh});
    sui::bring_to_front(D.root, D.dd_catch);
    sui::set_visible(D.dd_catch, true);
    sui::set_area(D.dd_bg, {px1, py1, px1 + pw, py1 + ph});
    sui::bring_to_front(D.root, D.dd_bg);
    sui::set_visible(D.dd_bg, true);
    for (int i = 0; i < Dialog::kDropdownMax; i++) {
        if (!D.dd_opt[i])
            continue;
        if (i < n) {
            D.dd_vals[i] = opts[i].val;
            float iy1 = py1 + 7.f + (float)i * kStepH;
            sui::set_area(D.dd_opt[i], {px1 + 7.f, iy1, px1 + 7.f + bw, iy1 + kItemH});
            ui_theme::style_button(D.dd_opt[i], opts[i].selected ? ui_theme::BtnStyle::Gold : ui_theme::BtnStyle::Blue);
            // Use "> " for the active dropdown selection so "*" exclusively means "* differs from the default" (VIS-A-03).
            bool opt_ok = true;
            std::string cap = dd_item_cap(i, opt_ok);
            text(D.dd_opt[i], cap);
            enable(D.dd_opt[i], opt_ok);
            sui::bring_to_front(D.root, D.dd_opt[i]);
            show(D.dd_opt[i], true);
            g_locked_click.set_binding(D.dd_opt[i],
                                       opt_ok ? ("dd:set:" + std::to_string(id) + ":" + std::to_string(opts[i].val) +
                                                 "\n" + opts[i].label)
                                              : std::string{});
        } else {
            show(D.dd_opt[i], false);
            g_locked_click.set_binding(D.dd_opt[i], "");
        }
    }
}

static void open_worlds_dropdown(Win anchor, const std::vector<SavedWorld>& worlds, const std::string& non_default_slot)
{
    if (!anchor || !D.dd_bg || !D.dd_catch) {
        close_dropdown();
        return;
    }
    bool add_g0 = !non_default_slot.empty() && A.return_to_game0;
    int max_worlds = add_g0 ? (Dialog::kDropdownMax - 1) : Dialog::kDropdownMax;
    int nw = std::min((int)worlds.size(), max_worlds);
    int n = nw + (add_g0 ? 1 : 0);
    if (n <= 0) {
        close_dropdown();
        return;
    }
    g_chat_wrap.reset();
    g_chat_scroll = 0;
    g_set_line.clear();
    g_gal_status.clear();
    tooltip_clear();
    if (D.tip_bg)
        sui::set_visible(D.tip_bg, false);
    if (D.tip_win)
        sui::set_visible(D.tip_win, false);
    std::vector<std::string> labels;
    labels.reserve(n);
    D.dd_worlds.clear();
    for (int i = 0; i < nw; i++) {
        const auto& w = worlds[i];
        D.dd_worlds.push_back(w);
        std::string pl = w.planet;
        if (utf8::count(pl) > 20)
            pl = utf8::head(pl, 19) + ".";
        std::string lb = pl + " (" + w.slot;
        if (!w.host.empty())
            lb += ", " + (utf8::count(w.host) > 12 ? utf8::head(w.host, 11) + "." : w.host);
        lb += ")";
        labels.push_back(std::move(lb));
    }
    D.dd_game0_idx = -1;
    if (add_g0) {
        D.dd_game0_idx = nw;
        labels.push_back(T("My own galaxy (Game0)"));
    }
    Rect br = sui::area(anchor);
    float pad = i18n::lang() == i18n::Lang::En ? 68.f : 78.f;
    float max_w = br.x2 - br.x1;
    for (const auto& lb : labels)
        max_w = std::max(max_w, std::round(caption_width(lb) + pad));
    float bw = std::min(440.f, std::max(220.f, max_w));
    float pw = bw + 14.f;
    constexpr float kItemH = 26.f;
    constexpr float kStepH = 28.f;
    float ph = (float)n * kStepH + 12.f;
    const auto& sh = g_shell.shell;
    float px1 = std::max(sh.x1 + 16.f, std::min(sh.x2 - 16.f - pw, br.x1));
    float py1 = br.y2 + 2.f;
    if (py1 + ph > sh.y2 - 16.f)
        py1 = std::max(sh.y1 + 16.f, br.y1 - ph - 2.f);
    if (py1 + ph > sh.y2 - 12.f)
        py1 = std::max(sh.y1 + 16.f, sh.y2 - 12.f - ph);
    g_dd_open = true;
    g_dd_want_close = false;
    g_dd_mode = 2;
    g_dd_row = -1;
    g_dd_id = -1;
    D.dd_count = n;
    sui::set_area(D.dd_catch, {0.f, 0.f, g_shell.sw, g_shell.sh});
    sui::bring_to_front(D.root, D.dd_catch);
    sui::set_visible(D.dd_catch, true);
    sui::set_area(D.dd_bg, {px1, py1, px1 + pw, py1 + ph});
    sui::bring_to_front(D.root, D.dd_bg);
    sui::set_visible(D.dd_bg, true);
    for (int i = 0; i < Dialog::kDropdownMax; i++) {
        if (!D.dd_opt[i])
            continue;
        if (i < n) {
            D.dd_vals[i] = i;
            float iy1 = py1 + 7.f + (float)i * kStepH;
            sui::set_area(D.dd_opt[i], {px1 + 7.f, iy1, px1 + 7.f + bw, iy1 + kItemH});
            ui_theme::style_button(D.dd_opt[i], ui_theme::BtnStyle::Blue);
            text(D.dd_opt[i], labels[i]);
            enable(D.dd_opt[i], true);
            sui::bring_to_front(D.root, D.dd_opt[i]);
            show(D.dd_opt[i], true);
            std::string wid = (i == D.dd_game0_idx)
                                  ? std::string("dd:world:game0")
                                  : ("dd:world:" + D.dd_worlds[i].slot + ":" + D.dd_worlds[i].planet);
            g_locked_click.set_binding(D.dd_opt[i], wid + "\n" + labels[i]);
        } else {
            show(D.dd_opt[i], false);
            g_locked_click.set_binding(D.dd_opt[i], "");
        }
    }
}

static void open_adv_invites_dropdown(Win anchor, const std::vector<adventure::InviteChoice>& offers)
{
    if (!anchor || !D.dd_bg || !D.dd_catch) {
        close_dropdown();
        return;
    }
    int n = std::min((int)offers.size(), Dialog::kDropdownMax);
    if (n <= 1) {
        close_dropdown();
        return;
    }
    g_chat_wrap.reset();
    g_chat_scroll = 0;
    g_set_line.clear();
    g_gal_status.clear();
    tooltip_clear();
    if (D.tip_bg)
        sui::set_visible(D.tip_bg, false);
    if (D.tip_win)
        sui::set_visible(D.tip_win, false);
    std::vector<std::string> labels;
    labels.reserve(n);
    for (int i = 0; i < n; i++) {
        D.dd_adv_sources[i] = offers[i].source;
        std::string ttl = offers[i].title.empty() ? std::string(T("Adventure")) : offers[i].title;
        if (utf8::count(ttl) > 26)
            ttl = utf8::head(ttl, 25) + ".";
        std::string partner = offers[i].partner;
        if (utf8::count(partner) > 14)
            partner = utf8::head(partner, 13) + ".";
        std::string lb = (offers[i].selected ? "> " : "") + (partner.empty() ? ttl : (partner + ": " + ttl));
        labels.push_back(std::move(lb));
    }
    Rect br = sui::area(anchor);
    float pad = i18n::lang() == i18n::Lang::En ? 68.f : 78.f;
    float max_w = br.x2 - br.x1;
    for (const auto& lb : labels)
        max_w = std::max(max_w, std::round(caption_width(lb) + pad));
    float bw = std::min(440.f, std::max(220.f, max_w));
    float pw = bw + 14.f;
    constexpr float kItemH = 26.f;
    constexpr float kStepH = 28.f;
    float ph = (float)n * kStepH + 12.f;
    const auto& sh = g_shell.shell;
    float px1 = std::max(sh.x1 + 16.f, std::min(sh.x2 - 16.f - pw, br.x1));
    float py1 = br.y2 + 2.f;
    if (py1 + ph > sh.y2 - 16.f)
        py1 = std::max(sh.y1 + 16.f, br.y1 - ph - 2.f);
    if (py1 + ph > sh.y2 - 12.f)
        py1 = std::max(sh.y1 + 16.f, sh.y2 - 12.f - ph);
    g_dd_open = true;
    g_dd_want_close = false;
    g_dd_mode = 3;
    g_dd_row = -1;
    g_dd_id = -1;
    D.dd_count = n;
    sui::set_area(D.dd_catch, {0.f, 0.f, g_shell.sw, g_shell.sh});
    sui::bring_to_front(D.root, D.dd_catch);
    sui::set_visible(D.dd_catch, true);
    sui::set_area(D.dd_bg, {px1, py1, px1 + pw, py1 + ph});
    sui::bring_to_front(D.root, D.dd_bg);
    sui::set_visible(D.dd_bg, true);
    for (int i = 0; i < Dialog::kDropdownMax; i++) {
        if (!D.dd_opt[i])
            continue;
        if (i < n) {
            D.dd_vals[i] = i;
            float iy1 = py1 + 7.f + (float)i * kStepH;
            sui::set_area(D.dd_opt[i], {px1 + 7.f, iy1, px1 + 7.f + bw, iy1 + kItemH});
            ui_theme::style_button(D.dd_opt[i], offers[i].selected ? ui_theme::BtnStyle::Gold : ui_theme::BtnStyle::Blue);
            text(D.dd_opt[i], labels[i]);
            enable(D.dd_opt[i], true);
            sui::bring_to_front(D.root, D.dd_opt[i]);
            show(D.dd_opt[i], true);
            g_locked_click.set_binding(
                D.dd_opt[i], "dd:adv:" + std::to_string((unsigned)D.dd_adv_sources[i]) + "\n" + labels[i]);
        } else {
            show(D.dd_opt[i], false);
            g_locked_click.set_binding(D.dd_opt[i], "");
        }
    }
}

static void do_dropdown_pick(int idx)
{
    if (!g_dd_open || idx < 0 || idx >= D.dd_count) {
        close_dropdown();
        return;
    }
    if (g_dd_mode == 2) {
        int g0_idx = D.dd_game0_idx;
        SavedWorld picked = (idx >= 0 && idx < (int)D.dd_worlds.size()) ? D.dd_worlds[idx] : SavedWorld{};
        close_dropdown();
        std::string said;
        if (idx == g0_idx && A.return_to_game0) {
            bool ok = A.return_to_game0(said);
            set_status(ok ? T("Switched galaxy menu back to Game0") : said, ok ? kGreen : kRed, 8);
        } else if (!picked.slot.empty() && A.resume_pick) {
            bool ok = A.resume_pick(picked.slot, picked.planet, said);
            set_status(ok ? std::string(T("Loading ")) + picked.planet + "..." : said, ok ? kYellow : kRed, 8);
        }
        g_dirty = true;
        return;
    }
    if (g_dd_mode == 3) {
        const uint8_t src = D.dd_adv_sources[idx];
        close_dropdown();
        adventure::select_host_invite(src);
        g_dirty = true;
        return;
    }
    if (g_dd_mode == 4) {
        const std::string mod_id = D.dd_mod_id;
        const std::string opt_key = D.dd_mod_opt_key;
        const int val = D.dd_vals[idx];
        if (val == -1001 || val == -1002) {
            const int next_page = D.dd_mod_opt_page + (val == -1002 ? 1 : -1);
            const mods_layout::ModUiOption snap_opt = D.dd_mod_opt_snap;
            Win anchor = D.dd_mod_opt_anchor;
            open_mod_option_dropdown(anchor, mod_id, snap_opt, next_page);
            g_dirty = true;
            return;
        }
        close_dropdown();
        if (!mod_id.empty() && !opt_key.empty() && A.mod_set_option) {
            std::string err;
            if (!A.mod_set_option(mod_id, opt_key, val, err))
                flash_mods_status(err.empty() ? T("Could not update mod option") : err, true, 5.0);
            else if (!err.empty())
                flash_mods_status(err, false, 4.0);
        }
        invalidate_mods_snap();
        g_dirty = true;
        return;
    }
    if (g_dd_id < 0) {
        close_dropdown();
        return;
    }
    int id = g_dd_id;
    int val = D.dd_vals[idx];
    close_dropdown();
    apply_set_value(id, val);
}

static void do_set_click(int row)
{
    int id = row >= 0 && row < kSetRows ? D.set_id[row] : -1;
    if (id < 0)
        return;
    if (g_dd_open && g_dd_row == row && g_dd_id == id) {
        close_dropdown();
        g_dirty = true;
        return;
    }
    if (!is_local_setting(id)) {
        bool masked = setting_masked_by_rivals(id);
        bool riv_stage = !masked && setting_stage_is_rivals(id);
        if (masked || riv_stage) {
            close_dropdown();
            g_set_line = masked ? T("Disabled during an active Rivals stage") : T("Disabled in Rivals mode");
            g_set_line_color = kDim;
            g_dirty = true;
            return;
        }
        auto r = set_refusal(id);
        if (r != settings::Refusal::None) {
            close_dropdown();
            apply_set_value(id, settings::get((settings::Id)id));
            return;
        }
    }
    if (setting_options(id).size() > 2) {
        open_dropdown(row, id);
        return;
    }
    close_dropdown();
    if (id == kLocalBorderless) {
        apply_set_value(id, !(A.borderless && A.borderless()) ? 1 : 0);
        return;
    }
    if (id == kLocalBgMode) {
        apply_set_value(id, !(A.background_mode && A.background_mode()) ? 1 : 0);
        return;
    }
    if (id == kLocalAnim) {
        apply_set_value(id, !g_ui_anim ? 1 : 0);
        return;
    }
    if (id == kLocalToasts) {
        apply_set_value(id, !(A.toasts && A.toasts()) ? 1 : 0);
        return;
    }
    if (id == kLocalHud) {
        apply_set_value(id, !(A.hud_overlay && A.hud_overlay()) ? 1 : 0);
        return;
    }
    if (id == kLocalHideIp) {
        apply_set_value(id, !g_hide_ip ? 1 : 0);
        return;
    }
    if (id == kLocalLibForeign) {
        apply_set_value(id, !(A.library_foreign && A.library_foreign()) ? 1 : 0);
        return;
    }
    if (id == kLocalAutoLoad) {
        apply_set_value(id, !(A.auto_load_world && A.auto_load_world()) ? 1 : 0);
        return;
    }
    if (id == kLocalUpdCheck) {
        apply_set_value(id, !(A.update_check && A.update_check()) ? 1 : 0);
        return;
    }
    if (id == kLocalRepShot) {
        apply_set_value(id, !(A.report_shot_enabled && A.report_shot_enabled()) ? 1 : 0);
        return;
    }
    const auto& d = settings::kDefs[id];
    int v = settings::get((settings::Id)id);
    int nv = d.max == 1 && d.min == 0 ? !v : (v >= d.max ? d.min : v + 1);
    apply_set_value(id, nv);
}

static void refresh_settings()
{
    const float sx1 = g_shell.body.x1 + 18.f;
    const float sx2 = g_shell.body.x2 - 18.f;
    const bool c = g_shell.compact;

    // Lay out Settings category filter chips dynamically from measured captions (ZERO 130 px clamp, ZERO mid-word wrap!)
    static const char* const kSetTabEn[ui_layout::kSetTabCount] = {
        "All", "Gameplay", "Stages", "Display & UI", "Network & Library"};
    const float tab_h = 28.f;
    const float tab_pad = i18n::lang() == i18n::Lang::En ? 48.f : 52.f;
    std::string ttl = g_set_tab == ui_layout::kSetTabDisplay   ? T("Display & UI")
                      : g_set_tab == ui_layout::kSetTabNetwork ? T("Network & Library")
                                                               : T("Session settings");
    float tab_cap_w[ui_layout::kSetTabCount];
    for (int i = 0; i < ui_layout::kSetTabCount; i++)
        tab_cap_w[i] = caption_width(T(kSetTabEn[i]));
    const float title_min_w = std::min(220.f, std::max(140.f, std::ceil(text_width(ttl))));
    const auto stabs = ui_layout::compute_settings_tabs_layout(
        sx1, sx2, D.set_top_y, tab_h, tab_cap_w, title_min_w, tab_pad, 46.f, 6.f);

    for (int i = 0; i < ui_layout::kSetTabCount; i++) {
        if (!D.set_tab_btn[i])
            continue;
        set_rect(D.set_tab_btn[i], to_sui_rect(stabs.tab_rects[i]));
        text(D.set_tab_btn[i], T(kSetTabEn[i]));
        ui_theme::style_button(D.set_tab_btn[i], i == g_set_tab ? ui_theme::BtnStyle::TabOn : ui_theme::BtnStyle::TabOff);
    }
    const bool local_only_tab = (g_set_tab == ui_layout::kSetTabDisplay || g_set_tab == ui_layout::kSetTabNetwork);
    if (D.set_title) {
        set_rect(D.set_title, to_sui_rect(stabs.title_rect));
        ttl = trim_left_label(std::move(ttl), stabs.title_rect.w());
        text(D.set_title, ttl);
    }
    const float eff_note_y = stabs.bottom_y + (stabs.two_rows ? 4.f : 4.f);
    if (D.set_tabs_two_rows != stabs.two_rows || std::abs(D.set_note_y - eff_note_y) > 0.5f) {
        D.set_tabs_two_rows = stabs.two_rows;
        D.set_note_y = eff_note_y;
        const float rows_top = eff_note_y + 28.f;
        const float pitch = std::floor((D.set_rows_bot - rows_top) / (float)kSetRows);
        const float rh = std::max(20.f, std::min(30.f, pitch - 4.f));
        const float tag_x2 = sx2 - 4.f;
        const float tag_x1 = tag_x2 - 166.f;
        const float btn_x2 = tag_x1 - 10.f;
        for (int i = 0; i < kSetRows; i++) {
            const float y = rows_top + (float)i * pitch;
            set_rect(D.set_label[i], {D.set_label_x1, y + 1.f, btn_x2 - 164.f, y + rh});
            set_rect(D.set_btn[i], {btn_x2 - 156.f, y, btn_x2, y + rh});
            set_rect(D.set_tag[i], {tag_x1, y + 1.f, tag_x2, y + rh});
        }
    }

    // Host Rule Presets strip right-to-left on Row 2 (shown for host on session-rule tabs, hidden on local-only tabs)
    bool guest = A.role() == 2, started = settings::started();
    const bool show_presets = !guest && !c && !stabs.two_rows && g_set_tab <= ui_layout::kSetTabStages;
    float preset_left = sx2;
    if (D.preset_reset_btn) {
        show(D.preset_reset_btn, show_presets);
        if (show_presets) {
            std::string rcap = T("Defaults");
            float rw = std::max(72.f, std::round(caption_width(rcap) + 48.f));
            preset_left -= rw;
            set_rect(D.preset_reset_btn, {preset_left, D.set_note_y, preset_left + rw, D.set_note_y + 26.f});
            text(D.preset_reset_btn, rcap);
            preset_left -= 4.f;
        }
    }
    static const char* const kPresetEn[ui_layout::kPresetCount] = {"Classic", "Hardcore", "Rivals", "Casual"};
    for (int i = ui_layout::kPresetCount - 1; i >= 0; i--) {
        if (!D.preset_btn[i])
            continue;
        show(D.preset_btn[i], show_presets);
        if (show_presets) {
            std::string pcap = T(kPresetEn[i]);
            float pw = std::max(68.f, std::round(caption_width(pcap) + 48.f));
            preset_left -= pw;
            set_rect(D.preset_btn[i], {preset_left, D.set_note_y, preset_left + pw, D.set_note_y + 26.f});
            text(D.preset_btn[i], pcap);
            preset_left -= 4.f;
        }
    }
    if (D.preset_lbl) {
        show(D.preset_lbl, show_presets);
        if (show_presets) {
            std::string pl = T("Preset:");
            float plw = std::max(48.f, std::round(text_width(pl) + 6.f));
            preset_left -= plw;
            set_rect(D.preset_lbl, {preset_left, D.set_note_y + 2.f, preset_left + plw, D.set_note_y + 24.f});
            text(D.preset_lbl, pl);
            preset_left -= 8.f;
        }
    }

    auto e = settings_entries();
    int n = (int)e.size(), pages = std::max(1, (n + kSetRows - 1) / kSetRows);
    g_set_total = n;
    if (g_set_first < 0)
        g_set_first = 0;
    g_set_first = (g_set_first / kSetRows) * kSetRows;
    if (g_set_first >= n)
        g_set_first = (pages - 1) * kSetRows;
    const bool rivals_base = active_base_is_rivals();
    const float note_x2 = show_presets ? std::max(sx1 + 140.f, preset_left - 8.f) : sx2;
    const float note_w = note_x2 - sx1;
    set_rect(D.set_note, {sx1, D.set_note_y + 2.f, note_x2, D.set_note_y + 24.f});
    std::string note = local_only_tab ? T("Saved locally in coop.ini on this PC only.")
                       : guest        ? T("The host decides these settings: you see them here.")
                       : started      ? T("Live settings change now; the others are locked in play.")
                                      : T("Click to change. Live settings can change in play too.");
    // Gemini P1-2 / REA-A-04: switch to concise measured phrasing beside Presets so note never clips mid-word!
    if (show_presets || caption_width(note) + 30.f > note_w) {
        note = local_only_tab ? T("Saved locally on this PC.")
               : guest        ? T("Host controls these settings.")
               : started      ? T("Live settings apply now.")
                              : T("Click to change settings.");
    }
    note = trim_left_label(std::move(note), note_w);
    text(D.set_note, note);

    auto fit_set_btn = [&](int row, const std::string& cap, bool is_toggle) {
        if (!D.set_btn[row])
            return;
        // Uniform control column width (204 px in desktop shell, 168 px in compact) so toggles & selectors align cleanly.
        float pad = is_toggle ? 68.f : (i18n::lang() == i18n::Lang::En ? 66.f : 76.f);
        float base_w = c ? 168.f : 204.f;
        float want_w = std::min(242.f, std::max(base_w, std::round(caption_width(cap) + pad)));
        float bx1 = D.set_btn_x2 - want_w;
        Rect br = sui::area(D.set_btn[row]);
        if (std::abs(br.x1 - bx1) > 0.5f || std::abs(br.x2 - D.set_btn_x2) > 0.5f) {
            br.x1 = bx1;
            br.x2 = D.set_btn_x2;
            sui::set_area(D.set_btn[row], br);
        }
        if (D.set_label[row]) {
            auto& lc = g_cache[D.set_label[row]];
            float lx2 = bx1 - 10.f;
            if (std::abs(lc.box.x2 - lx2) > 0.5f) {
                lc.box.x2 = lx2;
                fit(D.set_label[row], lc);
            }
        }
    };
    for (int i = 0; i < kSetRows; i++) {
        int k = g_set_first + i;
        bool have = k < n && e[k] != kEmptyRow;
        int id = have ? e[k] : -1;
        D.set_id[i] = id;
        show(D.set_label[i], have);
        show(D.set_btn[i], have && id >= 0);
        show(D.set_tag[i], have && id >= 0);
        if (!have) {
            g_locked_click.set_binding(D.set_btn[i], "");
            continue;
        }
        auto& lc = g_cache[D.set_label[i]];
        float x1 = id < 0 ? D.set_hdr_x1 : D.set_label_x1;
        bool box_changed = (std::abs(lc.box.x1 - x1) > 0.5f);
        lc.box.x1 = x1;
        if (id < 0 && std::abs(lc.box.x2 - D.set_btn_x2) > 0.5f) {
            lc.box.x2 = D.set_btn_x2;
            box_changed = true;
        }
        if (box_changed)
            fit(D.set_label[i], lc);
        if (id == kLocalHdr) {
            text(D.set_label[i], T("Display & UI (this PC)"));
            color(D.set_label[i], kGold);
            g_locked_click.set_binding(D.set_btn[i], "");
            continue;
        }
        if (id == kLocalNetHdr) {
            text(D.set_label[i], T("Network & Library (this PC)"));
            color(D.set_label[i], kGold);
            g_locked_click.set_binding(D.set_btn[i], "");
            continue;
        }
        if (id < 0) {
            text(D.set_label[i], i18n::setting_group(settings::kDefs[-id - 1].group));
            color(D.set_label[i], kGold);
            g_locked_click.set_binding(D.set_btn[i], "");
            continue;
        }
        if (is_local_setting(id)) {
            std::string bcap;
            bool bool_val = false;
            const bool is_bool = is_bool_setting(id);
            if (id == kLocalFps) {
                int fps = A.frame_target ? A.frame_target() : 0;
                text(D.set_label[i], std::string(T("Frame rate cap")) + (fps ? " *" : ""));
                color(D.set_label[i], fps ? kYellow : kWhite);
                bcap = fps == 0 ? T("Auto") : std::to_string(fps) + T(" fps");
            } else if (id == kLocalBorderless) {
                bool_val = A.borderless ? A.borderless() : false;
                text(D.set_label[i], std::string(T("Borderless window")) + (bool_val ? " *" : ""));
                color(D.set_label[i], bool_val ? kYellow : kWhite);
                bcap = bool_val ? T("On") : T("Off");
            } else if (id == kLocalFov) {
                int st = A.fov_step ? A.fov_step() : 0;
                text(D.set_label[i], std::string(T("Third-person FOV")) + (st ? " *" : ""));
                color(D.set_label[i], st ? kYellow : kWhite);
                bcap = st == 0 ? T("Default") : "+" + std::to_string(st * 3) + "\xC2\xB0";
            } else if (id == kLocalVsync) {
                int vs = A.vsync ? A.vsync() : -1;
                text(D.set_label[i], std::string(T("VSync")) + (vs >= 0 ? " *" : ""));
                color(D.set_label[i], vs >= 0 ? kYellow : kWhite);
                bcap = vs < 0 ? T("Auto") : vs == 0 ? T("Off") : T("On");
            } else if (id == kLocalBgMode) {
                bool_val = A.background_mode ? A.background_mode() : true;
                text(D.set_label[i], std::string(T("Background mode (Alt-Tab)")) + (!bool_val ? " *" : ""));
                color(D.set_label[i], !bool_val ? kYellow : kWhite);
                bcap = bool_val ? T("On") : T("Off");
            } else if (id == kLocalOpacity) {
                text(D.set_label[i], std::string(T("Menu glass opacity")) + (g_glass_opacity != 1 ? " *" : ""));
                color(D.set_label[i], g_glass_opacity != 1 ? kYellow : kWhite);
                bcap = g_glass_opacity == 0 ? T("Light") : g_glass_opacity == 2 ? T("Deep") : T("Medium");
            } else if (id == kLocalAnim) {
                bool_val = g_ui_anim;
                text(D.set_label[i], std::string(T("Menu animations")) + (!bool_val ? " *" : ""));
                color(D.set_label[i], !bool_val ? kYellow : kWhite);
                bcap = bool_val ? T("On") : T("Off");
            } else if (id == kLocalToasts) {
                bool_val = A.toasts ? A.toasts() : true;
                text(D.set_label[i], std::string(T("Toast notifications")) + (!bool_val ? " *" : ""));
                color(D.set_label[i], !bool_val ? kYellow : kWhite);
                bcap = bool_val ? T("On") : T("Off");
            } else if (id == kLocalHud) {
                bool_val = A.hud_overlay ? A.hud_overlay() : true;
                text(D.set_label[i], std::string(T("HUD status overlay")) + (!bool_val ? " *" : ""));
                color(D.set_label[i], !bool_val ? kYellow : kWhite);
                bcap = bool_val ? T("On") : T("Off");
            } else if (id == kLocalHideIp) {
                bool_val = g_hide_ip;
                text(D.set_label[i], std::string(T("Hide IP (streamer mode)")) + (bool_val ? " *" : ""));
                color(D.set_label[i], bool_val ? kYellow : kWhite);
                bcap = bool_val ? T("On") : T("Off");
            } else if (id == kLocalLang) {
                bool custom = !i18n::is_auto();
                text(D.set_label[i], std::string(T("Language")) + (custom ? " *" : ""));
                color(D.set_label[i], custom ? kYellow : kWhite);
                bcap = i18n::is_auto() ? std::string(T("Auto")) : std::string(i18n::lang_display(i18n::lang()));
            } else if (id == kLocalLibForeign) {
                bool_val = A.library_foreign ? A.library_foreign() : true;
                text(D.set_label[i], std::string(T("Accept foreign creations")) + (!bool_val ? " *" : ""));
                color(D.set_label[i], !bool_val ? kYellow : kWhite);
                bcap = bool_val ? T("On") : T("Off");
            } else if (id == kLocalAutoLoad) {
                bool_val = A.auto_load_world ? A.auto_load_world() : true;
                text(D.set_label[i], std::string(T("Auto-load host world")) + (!bool_val ? " *" : ""));
                color(D.set_label[i], !bool_val ? kYellow : kWhite);
                bcap = bool_val ? T("On") : T("Off");
            } else if (id == kLocalUpdCheck) {
                bool_val = A.update_check ? A.update_check() : true;
                text(D.set_label[i], std::string(T("Auto-check for updates")) + (!bool_val ? " *" : ""));
                color(D.set_label[i], !bool_val ? kYellow : kWhite);
                bcap = bool_val ? T("On") : T("Off");
            } else if (id == kLocalSyncCheck) {
                int iv = A.sync_check ? A.sync_check() : 15;
                text(D.set_label[i], std::string(T("Sync check interval")) + (iv != 15 ? " *" : ""));
                color(D.set_label[i], iv != 15 ? kYellow : kWhite);
                bcap = iv == 0 ? T("Off") : std::to_string(iv) + T(" s");
            } else {
                bool_val = A.report_shot_enabled ? A.report_shot_enabled() : true;
                text(D.set_label[i], std::string(T("Screenshot in bug reports")) + (!bool_val ? " *" : ""));
                color(D.set_label[i], !bool_val ? kYellow : kWhite);
                bcap = bool_val ? T("On") : T("Off");
            }
            ui_theme::style_button(D.set_btn[i], is_bool ? (bool_val ? ui_theme::BtnStyle::ToggleOn
                                                                     : ui_theme::BtnStyle::ToggleOff)
                                                         : ui_theme::BtnStyle::Blue);
            text(D.set_btn[i], bcap);
            fit_set_btn(i, bcap, is_bool);
            enable(D.set_btn[i], true);
            g_locked_click.set_binding(D.set_btn[i], "set:" + std::to_string(id) + "\n" + bcap);
            text(D.set_tag[i], T("local"));
            color(D.set_tag[i], kCyan);
            continue;
        }
        const auto& d = settings::kDefs[id];
        int v = settings::get((settings::Id)id);
        bool masked = setting_masked_by_rivals(id);
        bool riv_stage = !masked && setting_stage_is_rivals(id);
        bool off_riv = masked || riv_stage;
        bool differs = !off_riv && v != active_setting_default(id, rivals_base);
        int eff_v = off_riv ? 0 : v;
        std::string bcap = value_label(id, eff_v);
        auto r = set_refusal(id);
        bool set_enabled = !off_riv && r == settings::Refusal::None;
        const bool is_bool = is_bool_setting(id);
        ui_theme::BtnStyle bst = is_bool ? (!set_enabled ? ui_theme::BtnStyle::ToggleDisabled
                                            : eff_v      ? ui_theme::BtnStyle::ToggleOn
                                                         : ui_theme::BtnStyle::ToggleOff)
                                         : ui_theme::BtnStyle::Blue;
        ui_theme::style_button(D.set_btn[i], bst);
        text(D.set_btn[i], bcap);
        fit_set_btn(i, bcap, is_bool);
        std::string lbl = i18n::setting_label(d.key, d.label);
        if (differs)
            lbl += " *";
        text(D.set_label[i], lbl);
        color(D.set_label[i], off_riv ? kDim : (differs ? kYellow : kWhite));
        enable(D.set_btn[i], set_enabled);
        g_locked_click.set_binding(D.set_btn[i], set_enabled ? ("set:" + std::to_string(id) + "\n" + bcap) : std::string{});
        bool live = settings::is_live((settings::Id)id);
        bool locked = (!live || (id == settings::kSharedDna && settings::get(settings::kSharedDna) == 2)) && started;
        text(D.set_tag[i], off_riv ? T("off (Rivals)")
                           : locked ? T("locked")
                           : live   ? T("live")
                                    : T("session"));
        color(D.set_tag[i], off_riv ? kDim : locked ? kRed : live ? 0xFF7AD8A8u : kDim);
    }
    const bool dna_dd_locked_hint =
        (g_dd_open && g_dd_mode == 1 && g_dd_id == settings::kSharedDna && started);
    text(D.set_line, !g_set_line.empty()     ? g_set_line
                     : dna_dd_locked_hint    ? T("Own progress must be chosen before starting the world.")
                     : local_only_tab        ? T("* differs from the default. Local: applies only to this PC.")
                                             : T("* differs from the default. Live: the host can change it in play."));
    color(D.set_line, !g_set_line.empty() ? g_set_line_color : (dna_dd_locked_hint ? kGold : kDim));
    show(D.set_prev, pages > 1);
    show(D.set_next, pages > 1);
    enable(D.set_prev, g_set_first > 0);
    enable(D.set_next, g_set_first + kSetRows < n);
    show(D.set_pageno, pages > 1);
    text(D.set_pageno, std::to_string(g_set_first / kSetRows + 1) + "/" + std::to_string(pages));
    if (g_dd_open) {
        bool still_ok = g_dd_row >= 0 && g_dd_row < kSetRows && D.set_id[g_dd_row] == g_dd_id &&
                        (is_local_setting(g_dd_id) ||
                         (!setting_masked_by_rivals(g_dd_id) && !setting_stage_is_rivals(g_dd_id) &&
                          set_refusal(g_dd_id) == settings::Refusal::None));
        if (!still_ok)
            close_dropdown();
    }
}

static void refresh_space()
{
    auto rows = spaceext::rows_all();
    int n = (int)rows.size(), pages = std::max(1, (n + kSpaceRows - 1) / kSpaceRows);
    g_space_total = n;
    if (g_space_first < 0)
        g_space_first = 0;
    g_space_first = (g_space_first / kSpaceRows) * kSpaceRows;
    if (g_space_first >= n)
        g_space_first = (pages - 1) * kSpaceRows;
    std::vector<RowIdentityInput> row_ids_in;
    row_ids_in.reserve(rows.size());
    for (const auto& r : rows)
        row_ids_in.push_back({r.text, r.button, {}, !r.button.empty() && static_cast<bool>(r.on_click)});
    auto row_ids = compute_row_identities("space", g_space_first, 0, row_ids_in);
    for (int i = 0; i < kSpaceRows; i++) {
        int k = g_space_first + i;
        bool have = k < n;
        show(D.space_text[i], have);
        D.space_action[i] = have ? rows[k].on_click : nullptr;
        show(D.space_button[i], have && !rows[k].button.empty() && rows[k].on_click);
        g_locked_click.set_binding(D.space_button[i], have ? row_ids[k] : std::string{});
        if (!have)
            continue;
        text(D.space_text[i], rows[k].text);
        color(D.space_text[i], rows[k].color ? rows[k].color : kWhite);
        text(D.space_button[i], rows[k].button);
        if (!rows[k].button.empty() && rows[k].on_click && D.space_button[i]) {
            float want_w = std::min(300.f, std::max(165.f, std::round(caption_width(rows[k].button) + 58.f)));
            float bx1 = D.sr_x2 - want_w;
            Rect br = sui::area(D.space_button[i]);
            if (std::abs(br.x1 - bx1) > 0.5f || std::abs(br.x2 - D.sr_x2) > 0.5f) {
                br.x1 = bx1;
                br.x2 = D.sr_x2;
                sui::set_area(D.space_button[i], br);
            }
            if (D.space_text[i]) {
                auto& tc = g_cache[D.space_text[i]];
                float tx2 = bx1 - 10.f;
                if (std::abs(tc.box.x2 - tx2) > 0.5f) {
                    tc.box.x2 = tx2;
                    fit(D.space_text[i], tc);
                }
            }
        } else if (D.space_text[i]) {
            auto& tc = g_cache[D.space_text[i]];
            if (std::abs(tc.box.x2 - D.sr_x2) > 0.5f) {
                tc.box.x2 = D.sr_x2;
                fit(D.space_text[i], tc);
            }
        }
    }
    if (rows.empty())
        text(D.space_text[0], T("Nothing here yet"));
    show(D.space_text[0], true);
    show(D.space_prev, pages > 1);
    show(D.space_next, pages > 1);
    enable(D.space_prev, g_space_first > 0);
    enable(D.space_next, g_space_first + kSpaceRows < n);
    show(D.space_pageno, pages > 1);
    text(D.space_pageno, std::to_string(g_space_first / kSpaceRows + 1) + "/" + std::to_string(pages));
}

static void refresh_rivals()
{
    auto rows = rivals::ui_rows();
    // BUG-1590: direct 1-click Civ Rivals starting specialty picker at the top of the guest's Rivals page
    // (available while the guest still owns only their starting capital; zero impact on lobby/Together/host).
    if (A.role() == 2 && civ_rivals::can_pick_my_specialty()) {
        int cur = civ_rivals::my_capital_specialty();
        const char* cur_en = civ_rivals_logic::civ_specialty_name(cur);
        const char* cur_ru = civ_rivals_logic::civ_specialty_name_ru(cur);
        const char* cur_lbl = cur_en[0] ? T(cur_en, cur_ru) : T("None");
        std::string hdr = std::string(T("Starting Specialty (before 2nd city): ")) +
                          cur_lbl;
        std::vector<rivals::UiRow> top;
        top.push_back({hdr, "", nullptr, kGold});
        static const char* const kSpecEn[3] = {
            "  Military (tanks / conquer)",
            "  Religious (convert cities)",
            "  Economic (trade / buy cities)",
        };
        static const char* const kSpecRu[3] = {
            "  Военная (танки / захват)",
            "  Религиозная (обращение городов)",
            "  Торговая (торговля / выкуп)",
        };
        for (int sp = 0; sp <= 2; sp++) {
            bool active_sp = (cur == sp);
            top.push_back({T(kSpecEn[sp], kSpecRu[sp]),
                           active_sp ? "" : T("Choose"),
                           active_sp ? std::function<void()>(nullptr) : std::function<void()>([sp] {
                               std::string err = civ_rivals::request_spec_pick(sp);
                               if (!err.empty())
                                   set_status(err, kRed, 5.0);
                           }),
                           active_sp ? kGreen : kWhite});
        }
        rows.insert(rows.begin(), std::make_move_iterator(top.begin()), std::make_move_iterator(top.end()));
    }
    // BUG-1565 / GD-40 (BUG-1818): compact guest starting-path / Space philosophy picker on the Rivals page (no lobby/Together impact)
    if (A.role() == 2 && history::can_pick_ui()) {
        const uint32_t m = A.mode ? A.mode() : 0;
        const int cur_st = m == modes::kSpace ? history::kSpace
                           : m == modes::kCiv ? history::kCiv
                           : m == modes::kTribe ? history::kTribe
                           : m == modes::kCreature ? history::kCreature
                                                   : -1;
        const int target = D.path_picker.stage;
        if (target >= 0 && ((target < cur_st && !history::stage_pick_locked(target)) ||
                            (target == history::kSpace && cur_st == history::kSpace))) {
            // Keep all alternatives and Back on a single page. Opening the picker sends nothing.
            static_assert(history::kPhilosophyCount + 1 <= kRivalsRows);
            rows.clear();
            rows.push_back({T("Choose once. This cannot be undone."), T("< Back"), [] { D.path_picker = {}; }, kGold});
            if (target == history::kSpace) {
                for (const auto& choice : history::guest_philosophies()) {
                    std::string path;
                    for (int st = 0; st < 4; ++st) {
                        if (st)
                            path += " / ";
                        path += T(history::card_label(st, choice.cards[st], false),
                                  history::card_label(st, choice.cards[st], true));
                    }
                    rows.push_back({T(history::card_label(target, choice.space_card, false),
                                      history::card_label(target, choice.space_card, true)),
                                    T("Choose"), [choice] {
                                        if (g_rivals_page && history::can_pick_ui())
                                            D.path_picker.click(history::kSpace, choice.space_card, history::pick_cards,
                                                                choice.cards.data());
                                    }, kWhite, path});
                }
            } else {
                uint32_t card = 0;
                for (int i = 0; i < 3; ++i) {
                    card = history::next_stage_card(target, card);
                    rows.push_back({T(history::card_label(target, card, false), history::card_label(target, card, true)),
                                    T("Choose"), [target, card] {
                                        if (g_rivals_page && history::can_pick_ui())
                                            D.path_picker.click(target, card, history::pick_cards);
                                    }, kWhite});
                }
            }
        } else if (cur_st > history::kCell) {
            D.path_picker = {};
            rows.push_back({T("Starting Path (Mid-Game)"), "", nullptr, kGold});
            if (cur_st == history::kSpace) {
                bool any_unlocked = false;
                for (int st = 0; st < 4; st++)
                    any_unlocked |= !history::stage_pick_locked(st);
                const uint32_t sp = history::guest_card(history::kSpace);
                std::string label = std::string(T("Space Philosophy: ")) +
                                    T(history::card_label(history::kSpace, sp, false),
                                      history::card_label(history::kSpace, sp, true)) +
                                    (any_unlocked ? "" : T(" (locked)"));
                rows.push_back({label, any_unlocked ? T("Change") : "",
                                any_unlocked ? std::function<void()>([] {
                                    D.path_picker.click(history::kSpace, 0, history::pick_cards);
                                }) : nullptr,
                                any_unlocked ? kWhite : kDim,
                                any_unlocked
                                    ? T("One-time Space philosophy preset for missed prior stages (locks once chosen).")
                                    : T("Locked: your Space philosophy has already been chosen or earned.")});
            }
            static const char* const kStageEn[4] = {"Cell", "Creature", "Tribe", "Civ"};
            static const char* const kStageRu[4] = {"Клетка", "Существо", "Племя", "Цивилизация"};
            for (int st = 0; st < cur_st && st < 4; st++) {
                const bool locked = history::stage_pick_locked(st);
                const uint32_t c = history::guest_card(st);
                std::string label = std::string(T(kStageEn[st], kStageRu[st])) + ": " +
                                    T(history::card_label(st, c, false), history::card_label(st, c, true)) +
                                    (locked ? T(" (locked)") : "");
                rows.push_back({label, locked ? "" : T("Change"),
                                locked ? std::function<void()>(nullptr)
                                       : std::function<void()>([st] { D.path_picker.click(st, 0, history::pick_cards); }),
                                kDim,
                                locked
                                    ? T("Locked: this stage's consequence card was already earned or picked once.")
                                    : T("Pick this missed stage's consequence card (one-time choice).")});
            }
        }
    }
    int n = (int)rows.size(), pages = std::max(1, (n + kRivalsRows - 1) / kRivalsRows);
    int cur_stage_int = (int)rivals::current_stage();
    if (g_rivals_last_stage != cur_stage_int) {
        g_rivals_last_stage = cur_stage_int;
        g_rivals_first = 0; // BUG-1694: always land on Page 1 after changing stages
    }
    g_rivals_total = n;
    if (g_rivals_first < 0)
        g_rivals_first = 0;
    g_rivals_first = (g_rivals_first / kRivalsRows) * kRivalsRows;
    if (g_rivals_first >= n)
        g_rivals_first = (pages - 1) * kRivalsRows;
    bool in_stage = rivals::valid_stage(rivals::current_stage());
    text(D.rivals_title, in_stage ? T("Race, Relations & Chronicle")
                                  : T("Stage Modes"));
    std::vector<RowIdentityInput> rivals_ids_in;
    rivals_ids_in.reserve(rows.size());
    for (const auto& r : rows)
        rivals_ids_in.push_back({r.text, r.button, r.tooltip, !r.button.empty() && static_cast<bool>(r.on_click)});
    auto rivals_ids = compute_row_identities("rivals", g_rivals_first, D.path_picker.stage, rivals_ids_in);
    for (int i = 0; i < kRivalsRows; i++) {
        int k = g_rivals_first + i;
        bool have = k < n;
        show(D.rivals_text[i], have);
        D.rivals_action[i] = have ? rows[k].on_click : nullptr;
        D.rivals_tip[i].clear();
        show(D.rivals_button[i], have && !rows[k].button.empty() && rows[k].on_click);
        g_locked_click.set_binding(D.rivals_button[i], have ? rivals_ids[k] : std::string{});
        if (!have)
            continue;
        D.rivals_tip[i] = !rows[k].tooltip.empty() ? rows[k].tooltip : rows[k].text;
        text(D.rivals_text[i], rows[k].text);
        color(D.rivals_text[i], rows[k].color ? rows[k].color : kWhite);
        text(D.rivals_button[i], rows[k].button);
        // BUG-1575, BUG-1593, BUG-1694: widen Rivals row buttons up to 340 px so Russian/Spanish/German labels never clip.
        if (!rows[k].button.empty() && rows[k].on_click && D.rivals_button[i]) {
            float want_w = std::min(340.f, std::max(165.f, std::round(caption_width(rows[k].button) + 58.f)));
            float bx1 = D.sr_x2 - want_w;
            Rect br = sui::area(D.rivals_button[i]);
            if (std::abs(br.x1 - bx1) > 0.5f || std::abs(br.x2 - D.sr_x2) > 0.5f) {
                br.x1 = bx1;
                br.x2 = D.sr_x2;
                sui::set_area(D.rivals_button[i], br);
            }
            if (D.rivals_text[i]) {
                auto& tc = g_cache[D.rivals_text[i]];
                float tx2 = bx1 - 10.f;
                if (std::abs(tc.box.x2 - tx2) > 0.5f) {
                    tc.box.x2 = tx2;
                    fit(D.rivals_text[i], tc);
                }
            }
        } else if (D.rivals_text[i]) {
            auto& tc = g_cache[D.rivals_text[i]];
            if (std::abs(tc.box.x2 - D.sr_x2) > 0.5f) {
                tc.box.x2 = D.sr_x2;
                fit(D.rivals_text[i], tc);
            }
        }
    }
    if (rows.empty())
        text(D.rivals_text[0], T("Nothing here yet"));
    show(D.rivals_text[0], true);
    show(D.rivals_prev, pages > 1);
    show(D.rivals_next, pages > 1);
    enable(D.rivals_prev, g_rivals_first > 0);
    enable(D.rivals_next, g_rivals_first + kRivalsRows < n);
    show(D.rivals_pageno, pages > 1);
    text(D.rivals_pageno, std::to_string(g_rivals_first / kRivalsRows + 1) + "/" + std::to_string(pages));
}

// ---------------- Cosmic Glass F9 Mods Manager page (mods/coop/ui_mods_layout.h) ----------------

static std::string policy_btn_caption(int policy)
{
    if (policy == mods_layout::kPolicyStrict)
        return T("Policy: Strict");
    if (policy == mods_layout::kPolicyPermissive)
        return T("Policy: Allow");
    return T("Policy: Warn");
}

static bool copy_text_to_clipboard(const std::string& utf8)
{
    if (!OpenClipboard(nullptr))
        return false;
    EmptyClipboard();
    int wlen = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0);
    if (wlen <= 0) {
        CloseClipboard();
        return false;
    }
    HGLOBAL hmem = GlobalAlloc(GMEM_MOVEABLE, (size_t)wlen * sizeof(wchar_t));
    if (!hmem) {
        CloseClipboard();
        return false;
    }
    wchar_t* dst = (wchar_t*)GlobalLock(hmem);
    if (!dst) {
        GlobalFree(hmem);
        CloseClipboard();
        return false;
    }
    MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, dst, wlen);
    GlobalUnlock(hmem);
    if (!SetClipboardData(CF_UNICODETEXT, hmem)) {
        GlobalFree(hmem);
        CloseClipboard();
        return false;
    }
    CloseClipboard();
    return true;
}

static mods_layout::ModsSnapshot query_mods_snapshot()
{
    mods_layout::ModsSnapshot snap;
    if (A.mods_snapshot) {
        snap = A.mods_snapshot();
    } else {
        snap.in_session = (A.role && A.role() != 0);
        snap.is_host = (A.role && A.role() == 1);
    }
    if (snap.mem.limit_mb <= 0) {
        MEMORYSTATUSEX ms{};
        ms.dwLength = sizeof(ms);
        if (GlobalMemoryStatusEx(&ms)) {
            const int limit_mb = std::max(1, (int)(ms.ullTotalVirtual / (1024ull * 1024ull)));
            const int free_mb = std::max(0, (int)(ms.ullAvailVirtual / (1024ull * 1024ull)));
            const int used_mb = std::max(0, limit_mb - free_mb);
            const bool laa = limit_mb > 2500;
            snap.mem = mods_layout::make_mem_health(used_mb, limit_mb, free_mb, std::min(free_mb, 1024), laa);
        } else {
            snap.mem = mods_layout::make_mem_health(512, 2048, 1536, 1024, false);
        }
    }
    mods_layout::recompute_snapshot_counts(snap);
    return snap;
}

static void open_mod_option_dropdown(Win anchor, const std::string& mod_id, const mods_layout::ModUiOption& opt,
                                     int page)
{
    if (!anchor || !D.dd_bg || !D.dd_catch) {
        close_dropdown();
        return;
    }
    const int total = (int)opt.choices.size();
    if (total <= 2) {
        close_dropdown();
        return;
    }
    // P1-23: Paginate choice options with > kDropdownMax (10) entries across pages of 8 + Prev/Next
    // so all entries (11..32) are directly reachable!
    const auto pg = mods_layout::compute_choice_dropdown_page(total, page, Dialog::kDropdownMax);
    const int n = pg.total_slots;
    if (n <= 0) {
        close_dropdown();
        return;
    }
    tooltip_clear();
    if (D.tip_bg)
        sui::set_visible(D.tip_bg, false);
    if (D.tip_win)
        sui::set_visible(D.tip_win, false);

    char prev_lbl[64] = {}, next_lbl[64] = {};
    if (pg.paginated) {
        snprintf(prev_lbl, sizeof prev_lbl, T("< Prev (%d/%d)"), pg.page + 1, pg.pages);
        snprintf(next_lbl, sizeof next_lbl, T("Next (%d/%d) >"), pg.page + 1, pg.pages);
    }

    Rect br = sui::area(anchor);
    float pad = i18n::lang() == i18n::Lang::En ? 68.f : 78.f;
    float max_w = br.x2 - br.x1;
    for (int i = 0; i < pg.item_count; i++) {
        const int abs_i = pg.first_idx + i;
        std::string cap = (opt.value == abs_i ? "> " : "") + opt.choices[(size_t)abs_i];
        max_w = std::max(max_w, std::round(caption_width(cap) + pad));
    }
    if (pg.paginated) {
        max_w = std::max(max_w, std::round(caption_width(prev_lbl) + pad));
        max_w = std::max(max_w, std::round(caption_width(next_lbl) + pad));
    }
    float bw = std::min(300.f, std::max(br.w(), max_w));
    float pw = bw + 14.f;
    constexpr float kItemH = 26.f;
    constexpr float kStepH = 28.f;
    float ph = (float)n * kStepH + 12.f;
    const auto& sh = g_shell.shell;
    // Right-align against trigger right edge so wider labels expand leftward inside the Inspector cleanly.
    float px1 = std::max(sh.x1 + 16.f, std::min(sh.x2 - 16.f - pw, br.x2 + 4.f - pw));
    float py1 = br.y2 + 6.f;
    if (py1 + ph > sh.y2 - 22.f)
        py1 = std::max(sh.y1 + 16.f, br.y1 - ph - 6.f);
    if (py1 + ph > sh.y2 - 14.f)
        py1 = std::max(sh.y1 + 16.f, sh.y2 - 14.f - ph);

    g_dd_open = true;
    g_dd_want_close = false;
    g_dd_mode = 4;
    g_dd_row = -1;
    g_dd_id = -1;
    D.dd_worlds.clear();
    D.dd_game0_idx = -1;
    D.dd_mod_id = mod_id;
    D.dd_mod_opt_key = opt.key;
    D.dd_mod_opt_snap = opt;
    D.dd_mod_opt_anchor = anchor;
    D.dd_mod_opt_page = pg.page;
    D.dd_count = n;
    sui::set_area(D.dd_catch, {0.f, 0.f, g_shell.sw, g_shell.sh});
    sui::bring_to_front(D.root, D.dd_catch);
    sui::set_visible(D.dd_catch, true);
    sui::set_area(D.dd_bg, {px1, py1, px1 + pw, py1 + ph});
    sui::bring_to_front(D.root, D.dd_bg);
    sui::set_visible(D.dd_bg, true);
    for (int i = 0; i < Dialog::kDropdownMax; i++) {
        if (!D.dd_opt[i])
            continue;
        if (i < pg.item_count) {
            const int abs_i = pg.first_idx + i;
            D.dd_vals[i] = abs_i;
            float iy1 = py1 + 7.f + (float)i * kStepH;
            sui::set_area(D.dd_opt[i], {px1 + 7.f, iy1, px1 + 7.f + bw, iy1 + kItemH});
            bool active_ch = (opt.value == abs_i);
            ui_theme::style_button(D.dd_opt[i], active_ch ? ui_theme::BtnStyle::Gold : ui_theme::BtnStyle::Blue);
            std::string cap = (active_ch ? "> " : "") + opt.choices[(size_t)abs_i];
            if (std::round(caption_width(cap)) + 48.f > bw)
                cap = cut_caption(active_ch ? "> " : "", opt.choices[(size_t)abs_i], bw);
            text(D.dd_opt[i], cap);
            enable(D.dd_opt[i], true);
            sui::bring_to_front(D.root, D.dd_opt[i]);
            show(D.dd_opt[i], true);
            g_locked_click.set_binding(
                D.dd_opt[i], "dd:modopt:" + mod_id + ":" + opt.key + ":" + std::to_string(abs_i) + "\n" + cap);
        } else if (pg.paginated && (i == pg.prev_slot || i == pg.next_slot)) {
            const bool is_prev = (i == pg.prev_slot);
            const bool can_nav = is_prev ? (pg.page > 0) : (pg.page + 1 < pg.pages);
            D.dd_vals[i] = is_prev ? -1001 : -1002;
            float iy1 = py1 + 7.f + (float)i * kStepH;
            sui::set_area(D.dd_opt[i], {px1 + 7.f, iy1, px1 + 7.f + bw, iy1 + kItemH});
            ui_theme::style_button(D.dd_opt[i], ui_theme::BtnStyle::TabOff);
            const std::string nav_cap = is_prev ? std::string(prev_lbl) : std::string(next_lbl);
            text(D.dd_opt[i], nav_cap);
            enable(D.dd_opt[i], can_nav);
            sui::bring_to_front(D.root, D.dd_opt[i]);
            show(D.dd_opt[i], true);
            g_locked_click.set_binding(
                D.dd_opt[i],
                can_nav ? ("dd:modopt_page:" + mod_id + ":" + opt.key + ":" + std::to_string(pg.page) +
                           (is_prev ? ":prev" : ":next"))
                        : std::string{});
        } else {
            show(D.dd_opt[i], false);
            g_locked_click.set_binding(D.dd_opt[i], "");
        }
    }
}

// Visual P1-1: offset ToggleOn/ToggleOff text borders away from the circular knob while preserving
// total horizontal padding = 46 px (BUTTON_PAD).
static void set_toggle_borders(Win w, ui_theme::BtnStyle st)
{
    if (!w)
        return;
    if (st == ui_theme::BtnStyle::ToggleOn)
        sui::set_button_borders(w, 12.f, 4.f, 34.f, 4.f);
    else if (st == ui_theme::BtnStyle::ToggleOff)
        sui::set_button_borders(w, 34.f, 4.f, 12.f, 4.f);
    else
        sui::set_button_borders(w, 23.f, 4.f, 23.f, 4.f);
}

static void do_mod_select_row(int row)
{
    if (row < 0 || row >= mods_layout::kMaxRows || g_mods_row_id[row].empty())
        return;
    close_dropdown();
    g_mods_view.select_id(g_mods_row_id[row]);
    g_dirty = true;
}

static void do_mod_row_action(int row)
{
    if (row < 0 || row >= mods_layout::kMaxRows || g_mods_row_id[row].empty())
        return;
    close_dropdown();
    const std::string id = g_mods_row_id[row];
    g_mods_view.select_id(id);
    if (!g_mods_row_toggleable[row] || !A.mod_toggle) {
        if (!g_mods_row_tip[row].empty())
            flash_mods_status(tooltip_wrap::single_line(g_mods_row_tip[row]), false, 5.0);
        g_dirty = true;
        return;
    }
    const bool want = !g_mods_row_enabled[row];
    std::string err;
    if (!A.mod_toggle(id, want, err)) {
        flash_mods_status(err.empty() ? T("Could not toggle mod") : err, true, 6.0);
    } else if (!err.empty()) {
        flash_mods_status(err, false, 6.0);
    } else {
        const std::string& disp = g_mods_row_name[row].empty() ? id : g_mods_row_name[row];
        flash_mods_status(disp + ": " +
                              (want ? T("Enabled for next launch (restart required)")
                                    : T("Disabled for next launch (restart required)")),
                          false, 5.0);
    }
    invalidate_mods_snap();
    g_dirty = true;
}

static void do_mod_opt_click(int slot, int delta)
{
    if (slot < 0 || slot >= (int)g_mods_sel_opts.size() || g_mods_sel_id.empty())
        return;
    const mods_layout::ModUiOption& opt = g_mods_sel_opts[(size_t)slot];
    const bool can_edit = opt.editable && A.mod_set_option &&
                          (!opt.host_synced || !g_mods_snap.in_session || g_mods_snap.is_host);
    if (!can_edit)
        return;
    if (g_dd_open && g_dd_mode == 4 && D.dd_mod_id == g_mods_sel_id && D.dd_mod_opt_key == opt.key) {
        close_dropdown();
        g_dirty = true;
        return;
    }
    if (opt.kind == mods_layout::kOptChoice && opt.choices.size() > 2 && slot < mods_layout::kMaxDetailOpts &&
        D.mods_opt_btn[slot]) {
        const int per_pg = std::max(1, Dialog::kDropdownMax - 2);
        const int start_pg = (int)opt.choices.size() > Dialog::kDropdownMax ? std::max(0, opt.value / per_pg) : 0;
        open_mod_option_dropdown(D.mods_opt_btn[slot], g_mods_sel_id, opt, start_pg);
        return;
    }
    close_dropdown();
    int nv = opt.value;
    if (opt.kind == mods_layout::kOptToggle) {
        nv = (opt.value != 0) ? 0 : 1;
    } else if (opt.kind == mods_layout::kOptChoice) {
        if (opt.choices.empty())
            return;
        nv = (opt.value + 1) % (int)opt.choices.size();
    } else {
        // REA-B-02 + P1-24: independent '<' (delta=-1) and '>' (delta=+1) buttons keep direction exact across
        // resizes and 0.5 s delayed LockedClickController fallback dispatch.
        nv = mods_layout::step_int_option(opt.value, opt.min_val, opt.max_val, delta < 0 ? -1 : 1);
    }
    std::string err;
    if (!A.mod_set_option(g_mods_sel_id, opt.key, nv, err))
        flash_mods_status(err.empty() ? T("Could not update mod option") : err, true, 5.0);
    else if (!err.empty())
        flash_mods_status(err, false, 4.0);
    invalidate_mods_snap();
    g_dirty = true;
}

static void do_mod_policy_click()
{
    close_dropdown();
    const bool can_policy = A.mod_set_policy && (!g_mods_snap.in_session || g_mods_snap.is_host);
    if (!can_policy)
        return;
    const int next_pol = (g_mods_snap.mismatch_policy + 1) % 3;
    std::string err;
    if (!A.mod_set_policy(next_pol, err))
        flash_mods_status(err.empty() ? T("Could not change policy") : err, true, 5.0);
    else
        flash_mods_status(err.empty() ? policy_btn_caption(next_pol) : err, false, 4.0);
    invalidate_mods_snap();
    g_dirty = true;
}

static void do_mod_rescan()
{
    close_dropdown();
    if (A.mod_rescan)
        A.mod_rescan();
    invalidate_mods_snap();
    flash_mods_status(T("Mod list rescanned"), false, 4.0);
    g_dirty = true;
}

static void do_mod_copy()
{
    close_dropdown();
    if (g_mods_snap.entries.empty())
        return;
    // P2-2: report real Win32 clipboard outcome instead of claiming success unconditionally.
    const bool ok = A.mod_copy_list
                        ? A.mod_copy_list()
                        : copy_text_to_clipboard(mods_layout::format_copy_modlist(g_mods_snap));
    if (ok)
        flash_mods_status(T("Mod list copied to clipboard"), false, 4.0);
    else
        flash_mods_status(T("Could not copy mod list to clipboard"), true, 6.0);
    g_dirty = true;
}

static void do_mod_folder()
{
    close_dropdown();
    if (A.mod_open_folder) {
        if (A.mod_open_folder())
            flash_mods_status(T("Opened mods folder"), false, 4.0);
        else
            flash_mods_status(T("Could not open mods folder"), true, 6.0);
    } else {
        flash_mods_status(T("Mods folder: SporebinEP1\\mods\\coop_mods"), false, 5.0);
    }
    g_dirty = true;
}

static void refresh_mods()
{
    // Sync search text from ITextEdit into pure view state (resets to page 1 when query changes)
    const std::string q = D.mods_search ? sui::edit_text(D.mods_search) : std::string{};
    if (q != g_mods_view.search)
        g_mods_compact_opts = false;
    g_mods_view.set_search(q);

    char issues_cap[64];
    if (g_mods_snap.issue_count > 0)
        snprintf(issues_cap, sizeof issues_cap, T("Issues (%d)"), g_mods_snap.issue_count);
    else
        snprintf(issues_cap, sizeof issues_cap, "%s", T("Issues"));
    const std::array<std::string, mods_layout::kFilterCount> filter_labels = {
        T("All"), T("Co-op SDK"), T("Packages"), T("External"), issues_cap};
    const int body_pad = i18n::lang() == i18n::Lang::En ? 50 : 52;

    auto pick_widest = [](std::initializer_list<std::string> items) -> std::string {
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

    auto mod_row_action_caption = [](const mods_layout::ModUiEntry& e) -> std::string {
        if (!e.toggleable)
            return T("Info");
        if (e.restart_needed)
            return T("Restart");
        return e.enabled ? T("Loaded") : T("Off");
    };

    mods_layout::ModsButtonCaptions caps;
    caps.back = A.role() != 0 ? T("< Lobby") : T("< Back");
    caps.search_lbl = T("Search:");
    // Gemini P1-4 + REA-B-06: size row_action strictly from actual row captions (Loaded/Restart/Off/Info),
    // never unused EN "Disabled" (reclaiming 19-29 px per row so CompatHub v1.0.0 & Bot Parts never clip).
    {
        std::string widest_act = T("Info");
        float best_aw = caption_width(widest_act);
        for (const auto& ent : g_mods_snap.entries) {
            const std::string c = mod_row_action_caption(ent);
            float cw = caption_width(c);
            if (cw > best_aw) {
                best_aw = cw;
                widest_act = c;
            }
        }
        caps.row_action = widest_act;
    }
    caps.policy = pick_widest({T("Policy: Warn"), T("Policy: Strict"), T("Policy: Allow")});
    caps.rescan = T("Rescan");
    caps.copy = T("Copy");
    caps.folder = T("Folder");
    caps.prev = "<";
    caps.next = ">";
    caps.opt_action = T("Change");
    caps.options = pick_widest({T("Options"), T("Details"), T("< List")});

    // Pass 1: compute baseline geometry to determine row_count and reconcile view slice & selection.
    mods_layout::ModsLayout lo =
        mods_layout::compute_mods_layout(g_shell, filter_labels, body_pad, caps, 1, 3, true, g_mods_compact_opts);
    if (lo.two_col)
        g_mods_compact_opts = false;
    const mods_layout::ModsViewSlice sl =
        g_mods_view.reconcile(g_mods_snap.entries, lo.row_count, /*sort_rows=*/true);
    const mods_layout::ModUiEntry* sel =
        (sl.selected_entry_idx >= 0 && sl.selected_entry_idx < (int)g_mods_snap.entries.size())
            ? &g_mods_snap.entries[(size_t)sl.selected_entry_idx]
            : nullptr;
    if (!sel)
        g_mods_compact_opts = false;

    // Reset option page whenever selection switches to a different mod.
    const std::string new_sel_id = sel ? sel->id : std::string{};
    if (new_sel_id != g_mods_opt_page_mod_id) {
        g_mods_opt_page = 0;
        g_mods_opt_page_mod_id = new_sel_id;
    }

    auto join_csv = [](const std::vector<std::string>& v) -> std::string {
        std::string out;
        for (size_t idx = 0; idx < v.size(); ++idx) {
            if (idx > 0)
                out += ", ";
            out += v[idx];
        }
        return out;
    };

    // Build description lines & dedicated [hash | path] subline before Pass 2 so inspector height fits snugly.
    const bool show_inspector = lo.two_col || (!lo.two_col && g_mods_compact_opts && sel != nullptr);
    const int max_desc_avail = lo.two_col ? mods_layout::kMaxDescLines : 2;
    const float est_desc_w = std::max(140.f, lo.detail_card.w() - (lo.two_col ? 28.f : 24.f) - 34.f);
    std::vector<std::string> desc_wrapped;
    std::string meta_sub_str;
    auto build_mismatch_summary = [&](const mods_layout::ModUiEntry& entry) -> std::string {
        if (!entry.conflict_reason.empty())
            return {};
        const mods_layout::ModPeerEntry* bad_peer = nullptr;
        for (const auto& p : entry.peers) {
            if (p.mismatch_kind != mods_layout::PeerMismatchKind::None ||
                p.status_code == mods_layout::kPeerMissing || p.status_code == mods_layout::kPeerMismatch) {
                bad_peer = &p;
                break;
            }
        }
        if (!bad_peer)
            return {};
        const std::string mname = entry.name.empty() ? entry.id : entry.name;
        // REA-B-07: use structured mismatch_kind + tier so Missing, LocalMissing, Extra, Version, and Hash
        // mismatches report exact direction and joining consequence.
        mods_layout::PeerMismatchKind mk = bad_peer->mismatch_kind;
        if (mk == mods_layout::PeerMismatchKind::None) {
            if (bad_peer->status_code == mods_layout::kPeerMissing)
                mk = mods_layout::PeerMismatchKind::PeerMissing;
            else if (bad_peer->version_note == "hash")
                mk = mods_layout::PeerMismatchKind::HashDiff;
            else if (bad_peer->version_note == "extra")
                mk = mods_layout::PeerMismatchKind::PeerExtra;
            else
                mk = mods_layout::PeerMismatchKind::VersionDiff;
        }
        char mbuf[240];
        switch (mk) {
        case mods_layout::PeerMismatchKind::LocalMissing:
            snprintf(mbuf, sizeof mbuf, T("You are missing %s (installed on %s)."), mname.c_str(),
                     bad_peer->peer_name.c_str());
            break;
        case mods_layout::PeerMismatchKind::PeerExtra:
            snprintf(mbuf, sizeof mbuf, T("%s has extra mod %s."), bad_peer->peer_name.c_str(), mname.c_str());
            break;
        case mods_layout::PeerMismatchKind::HashDiff:
            snprintf(mbuf, sizeof mbuf, T("Your copy of %s differs from %s."), mname.c_str(),
                     bad_peer->peer_name.c_str());
            break;
        case mods_layout::PeerMismatchKind::VersionDiff:
            snprintf(mbuf, sizeof mbuf, T("%s has a mismatched version of %s."), bad_peer->peer_name.c_str(),
                     mname.c_str());
            break;
        case mods_layout::PeerMismatchKind::PeerMissing:
        default:
            snprintf(mbuf, sizeof mbuf, T("%s is missing %s."), bad_peer->peer_name.c_str(), mname.c_str());
            break;
        }
        const bool is_req = (entry.tier == mods_layout::kTierRequired) || bad_peer->blocking;
        const char* pol_note = !is_req
                                   ? T("Optional mod; joining is allowed.")
                               : (bad_peer->blocking || g_mods_snap.mismatch_policy == mods_layout::kPolicyStrict)
                                   ? T("Strict mode blocks joining until mods match.")
                               : g_mods_snap.mismatch_policy == mods_layout::kPolicyPermissive
                                   ? T("Allow mode permits joining.")
                                   : T("Warn mode allows joining.");
        return std::string(mbuf) + " " + pol_note;
    };
    std::string mismatch_summary;
    if (sel) {
        mismatch_summary = build_mismatch_summary(*sel);
        std::string desc;
        if (!sel->conflict_reason.empty())
            desc += std::string(T("Conflict: ")) + sel->conflict_reason + "\n";
        else if (!mismatch_summary.empty())
            desc += mismatch_summary + "\n";
        if (!sel->description.empty())
            desc += sel->description;
        if (!sel->claims.empty()) {
            if (!desc.empty())
                desc += " ";
            desc += std::string(T("Claims: ")) + join_csv(sel->claims);
        }
        if (!sel->dependencies.empty()) {
            if (!desc.empty())
                desc += " ";
            desc += std::string(T("Requires: ")) + join_csv(sel->dependencies);
        }
        if (!desc.empty())
            desc_wrapped = tooltip_wrap::wrap(desc, est_desc_w, max_desc_avail);

        if (!sel->hash_short.empty() || !sel->path_hint.empty()) {
            std::string ph = sel->path_hint;
            if (ph.rfind("mods\\", 0) == 0 || ph.rfind("mods/", 0) == 0)
                ph.erase(0, 5);
            if (ph.rfind("coop_mods\\", 0) == 0 || ph.rfind("coop_mods/", 0) == 0)
                ph.erase(0, 10);
            if (!sel->hash_short.empty())
                meta_sub_str += sel->hash_short;
            if (!sel->hash_short.empty() && !ph.empty())
                meta_sub_str += " | ";
            if (!ph.empty())
                meta_sub_str += ph;
        }
    } else if (lo.two_col) {
        // Visual P2-6 + V2-P1-2: concise 3-tier overview that fits inside both 1280x720 and 1440x1080 without clamping.
        desc_wrapped = {
            T("Co-op SDK: native DLLs (options & RPC)"),
            T("Packages: .package files hashed for peers"),
            T("External: detected loaders (read-only)"),
        };
    }

    // Clamp option page & size opt_action strictly from visible options on this page (P0-6 / VIS-B-10:
    // toggle-only pages measure On/Off instead of unused "Change"/"Изменить", giving labels ~55 px more room!).
    int opt_pages = 1;
    int opt_first = 0;
    if (sel && !sel->options.empty()) {
        opt_pages = std::max(1, ((int)sel->options.size() + mods_layout::kMaxDetailOpts - 1) / mods_layout::kMaxDetailOpts);
        g_mods_opt_page = std::clamp(g_mods_opt_page, 0, opt_pages - 1);
        opt_first = g_mods_opt_page * mods_layout::kMaxDetailOpts;
        if (show_inspector) {
            std::string widest_opt;
            float best_w = -1.f;
            const float max_opt_cap = std::max(64.f, lo.detail_card.w() * 0.44f - 48.f);
            auto consider = [&](const std::string& cand) {
                float vw = caption_width(cand);
                if (vw > best_w && vw <= max_opt_cap) {
                    best_w = vw;
                    widest_opt = cand;
                }
            };
            for (int k = 0; k < mods_layout::kMaxDetailOpts && (opt_first + k) < (int)sel->options.size(); k++) {
                const auto& o = sel->options[(size_t)(opt_first + k)];
                if (o.kind == mods_layout::kOptToggle) {
                    consider(T("On"));
                    consider(T("Off"));
                } else {
                    consider(mods_layout::format_option_value(o, T("On"), T("Off")));
                }
            }
            if (!widest_opt.empty())
                caps.opt_action = widest_opt;
        }
    } else {
        g_mods_opt_page = 0;
    }

    // Pass 2: final responsive geometry with exact peer rows, desc lines, meta_sub, and option widths.
    const int actual_peer_rows =
        sel ? std::clamp((int)sel->peers.size(), 1, mods_layout::kMaxDetailPeers) : 1;
    const int actual_desc_rows = std::clamp((int)desc_wrapped.size(), 1, max_desc_avail);
    const bool has_meta_sub = !meta_sub_str.empty();
    lo = mods_layout::compute_mods_layout(g_shell, filter_labels, body_pad, caps, actual_peer_rows, actual_desc_rows,
                                          has_meta_sub, g_mods_compact_opts);

    g_mods_lo = lo;
    g_mods_total = (int)sl.filtered.size();
    g_mods_per_page = std::max(1, lo.row_count);

    // Re-wrap description strictly to final detail_desc_lines width - 34 px so fit() never clamps (Visual P1-5 / P2-7).
    if (sel && show_inspector && !desc_wrapped.empty()) {
        std::string desc;
        if (!sel->conflict_reason.empty())
            desc += std::string(T("Conflict: ")) + sel->conflict_reason + "\n";
        else if (!mismatch_summary.empty())
            desc += mismatch_summary + "\n";
        if (!sel->description.empty())
            desc += sel->description;
        if (!sel->claims.empty()) {
            if (!desc.empty())
                desc += " ";
            desc += std::string(T("Claims: ")) + join_csv(sel->claims);
        }
        if (!sel->dependencies.empty()) {
            if (!desc.empty())
                desc += " ";
            desc += std::string(T("Requires: ")) + join_csv(sel->dependencies);
        }
        const float final_desc_w = std::max(100.f, lo.detail_desc_lines[0].w() - 34.f);
        desc_wrapped = tooltip_wrap::wrap(desc, final_desc_w, lo.detail_desc_count);
    }

    // Background cards & recessed search field
    set_panel_rect(D.bg_mods_card, to_sui_rect(lo.card));
    {
        Rect sr = to_sui_rect(lo.search_box);
        set_panel_rect(D.bg_mods_search, {sr.x1 - 3.f, sr.y1 - 2.f, sr.x2 + 3.f, sr.y2 + 2.f});
        set_rect(D.mods_search, sr);
        if (D.mods_search_ph) {
            const bool show_ph = q.empty();
            show(D.mods_search_ph, show_ph);
            if (show_ph) {
                Rect phr{sr.x1 + 4.f, sr.y1 + 2.f, sr.x2 - 4.f, sr.y2 - 2.f};
                set_rect(D.mods_search_ph, phr);
                std::string ph = trim_left_label(T("Search mods..."), phr.w());
                text(D.mods_search_ph, ph);
                color(D.mods_search_ph, kDim);
            }
        }
    }
    set_panel_rect(D.bg_mods_detail, to_sui_rect(lo.detail_card));

    // Toolbar
    set_rect(D.mods_back, to_sui_rect(lo.back_btn));
    text(D.mods_back, caps.back);
    set_rect(D.mods_search_lbl, to_sui_rect(lo.search_lbl));
    text(D.mods_search_lbl, caps.search_lbl);
    color(D.mods_search_lbl, kDim);
    for (int i = 0; i < mods_layout::kFilterCount; i++) {
        if (!D.mods_filter[i])
            continue;
        set_rect(D.mods_filter[i], to_sui_rect(lo.filter_pills[(size_t)i]));
        text(D.mods_filter[i], filter_labels[(size_t)i]);
        const bool is_cur = ((int)g_mods_view.filter == i);
        const bool is_issue_alert = (i == 4 && g_mods_snap.issue_count > 0);
        if (is_issue_alert) {
            ui_theme::style_button(D.mods_filter[i], ui_theme::BtnStyle::Red);
            if (is_cur)
                sui::set_button_colors(D.mods_filter[i], 0xFFFFF2EAu, 0xFFFFFFFFu, 0xFFFFDEC9u, 0xFF8A9AB0u);
        } else {
            ui_theme::style_button(D.mods_filter[i], is_cur ? ui_theme::BtnStyle::TabOn : ui_theme::BtnStyle::TabOff);
        }
    }

    // Localized status badge, peer, and tooltip dictionaries (Visual P1-6 + singular RU External badge)
    const char* ext_singular = (i18n::lang() == i18n::Lang::En) ? "External" : T("External mod");
    mods_layout::BadgeLabels badge_labels;
    badge_labels.active = T("Active");
    badge_labels.synced = T("Synced");
    badge_labels.pending = T("Pending");
    badge_labels.disabled = T("Disabled");
    badge_labels.client_only = T("Client-Only");
    badge_labels.restart_req = T("Restart req.");
    badge_labels.mismatch = T("Mismatch");
    badge_labels.conflict = T("Conflict");
    badge_labels.error = T("Error");
    badge_labels.external = ext_singular;

    mods_layout::PeerLabels peer_labels;
    peer_labels.ok = T("OK");
    peer_labels.optional = T("Client-Only");
    peer_labels.missing = T("Missing");
    peer_labels.required = T("Required");
    peer_labels.extra = T("Extra");
    peer_labels.mismatch = T("Mismatch");
    peer_labels.hash_mismatch = T("Hash mismatch");
    peer_labels.pending = T("Pending");
    peer_labels.unknown = T("Unknown");

    mods_layout::TooltipLabels tip_labels;
    tip_labels.by = T("by");
    tip_labels.conflict = T("Conflict: ");
    tip_labels.peers = T("Peers: ");
    tip_labels.hash = T("Hash: ");
    tip_labels.tier_client = T("Client-Only");
    tip_labels.tier_optional = T("Optional");
    tip_labels.tier_required = T("Required");

    // Precompute LockedClickController row identities (BUG-2234)
    std::vector<std::string> vis_tokens;
    std::vector<std::string> vis_caps;
    std::vector<bool> vis_clickable;
    vis_tokens.reserve((size_t)sl.visible_count);
    vis_caps.reserve((size_t)sl.visible_count);
    vis_clickable.reserve((size_t)sl.visible_count);
    for (int i = 0; i < sl.visible_count && i < lo.row_count; i++) {
        const auto& e = g_mods_snap.entries[(size_t)sl.filtered[(size_t)(sl.first_idx + i)]];
        vis_tokens.push_back(mods_layout::make_mod_row_id_token(e));
        vis_caps.push_back(mod_row_action_caption(e));
        vis_clickable.push_back(!e.toggleable || static_cast<bool>(A.mod_toggle));
    }
    auto row_ids_in = mods_layout::build_row_identity_input<RowIdentityInput>(
        sl.first_idx, g_mods_view.filter, g_mods_view.search, vis_tokens, vis_caps, vis_clickable);
    auto row_ids = compute_row_identities("mods", sl.first_idx, (int)g_mods_view.filter, row_ids_in);

    // Paged mod list rows (hidden while compact inspector subview is expanded)
    const bool hide_list = lo.compact_inspector;
    const float tip_wrap_px = i18n::lang() == i18n::Lang::Ru ? 420.f : 460.f;
    for (int i = 0; i < mods_layout::kMaxRows; i++) {
        const bool have = !hide_list && (i < lo.row_count) && (i < sl.visible_count);
        show(D.mods_row_btn[i], have);
        show(D.mods_name[i], have);
        show(D.mods_badge[i], have);
        show(D.mods_act_btn[i], have);
        if (!have) {
            g_mods_row_id[i].clear();
            g_mods_row_name[i].clear();
            g_mods_row_tip[i].clear();
            g_mods_row_enabled[i] = false;
            g_mods_row_toggleable[i] = false;
            g_mods_row_status[i] = 0;
            g_locked_click.set_binding(D.mods_row_btn[i], "");
            g_locked_click.set_binding(D.mods_act_btn[i], "");
            continue;
        }
        const auto& e = g_mods_snap.entries[(size_t)sl.filtered[(size_t)(sl.first_idx + i)]];
        const auto& rr = lo.rows[(size_t)i];
        const bool is_sel = (i == sl.selected_visible_row);
        const bool is_err = (e.status == mods_layout::ModRowStatus::Mismatch ||
                             e.status == mods_layout::ModRowStatus::Conflict ||
                             e.status == mods_layout::ModRowStatus::Error);
        g_mods_row_id[i] = e.id;
        g_mods_row_name[i] = e.name.empty() ? e.id : e.name;
        g_mods_row_enabled[i] = e.enabled;
        g_mods_row_toggleable[i] = e.toggleable;
        g_mods_row_status[i] = (int)e.status;
        g_mods_row_tip[i] = mods_layout::format_mod_tooltip(
            e, tip_wrap_px, kTipMaxLines, nullptr, g_mods_snap.in_session, badge_labels, tip_labels, peer_labels);

        // Row select button covers left side up to action_btn - 4px (disjoint from action_btn)
        Rect row_click_r{rr.row_bg.x1, rr.row_bg.y1, std::max(rr.row_bg.x1 + 20.f, rr.action_btn.x1 - 4.f),
                         rr.row_bg.y2};
        set_rect(D.mods_row_btn[i], row_click_r);
        ui_theme::style_button(D.mods_row_btn[i], is_sel   ? ui_theme::BtnStyle::CardSelected
                                                  : is_err ? ui_theme::BtnStyle::CardLocked
                                                           : ui_theme::BtnStyle::CardIdle);
        g_locked_click.set_binding(D.mods_row_btn[i], "modsel:" + row_ids[(size_t)i]);

        // Visual P1-4 + P1-7: accurate in-session Synced/Active/Pending badge, right-aligned flush inside row card.
        // Measure badge first so name_lbl reclaims unused badge width and preserves version suffix (REA-B-12).
        auto bi = mods_layout::format_badge(e, g_mods_snap.in_session, badge_labels);
        bi.text = trim_left_label(std::move(bi.text), rr.badge_lbl.w());
        const mods_layout::Rect aligned_badge = mods_layout::align_right_label_rect(rr.badge_lbl, bi.text);
        set_rect(D.mods_badge[i], to_sui_rect(aligned_badge));
        text(D.mods_badge[i], bi.text);
        color(D.mods_badge[i], mods_layout::semantic_argb(bi.color));

        // Name + version label (P0-2 / VIS-B-02 / REA-B-12): single-line left label reclaiming free space left of badge.
        const float name_x2 = std::max(rr.name_lbl.x2, aligned_badge.x1 - 10.f);
        mods_layout::Rect name_box{rr.name_lbl.x1, rr.name_lbl.y1, name_x2, rr.name_lbl.y2};
        std::string base_name = e.name.empty() ? e.id : e.name;
        const std::string ver_suf = mods_layout::format_version_suffix(e.version);
        std::string disp = base_name + ver_suf;
        if (!ver_suf.empty() && fit_width(disp) > name_box.w()) {
            const float vw = caption_width(ver_suf);
            if (name_box.w() > vw + 72.f)
                disp = trim_left_label(std::move(base_name), name_box.w() - vw) + ver_suf;
        }
        disp = trim_left_label(std::move(disp), name_box.w());
        set_rect(D.mods_name[i], to_sui_rect(name_box));
        text(D.mods_name[i], disp);
        color(D.mods_name[i], is_sel ? kGold : (e.enabled ? kWhite : kDim));

        // REA-B-06: distinguish persistent startup-load row actions (Blue "Loaded" / Gold "Restart" / Slate "Off"/"Info")
        // from the Inspector's live runtime green toggle switches ("On"/"Off").
        set_rect(D.mods_act_btn[i], to_sui_rect(rr.action_btn));
        const std::string& acap = vis_caps[(size_t)i];
        const bool can_act = vis_clickable[(size_t)i];
        ui_theme::BtnStyle act_style = !e.toggleable    ? ui_theme::BtnStyle::TabOff
                                       : !can_act       ? ui_theme::BtnStyle::ToggleDisabled
                                       : e.restart_needed ? ui_theme::BtnStyle::Gold
                                       : e.enabled      ? ui_theme::BtnStyle::Blue
                                                        : ui_theme::BtnStyle::TabOff;
        ui_theme::style_button(D.mods_act_btn[i], act_style);
        sui::set_button_borders(D.mods_act_btn[i], 23.f, 11.f, 23.f, 11.f);
        text(D.mods_act_btn[i], acap);
        enable(D.mods_act_btn[i], can_act);
        g_locked_click.set_binding(D.mods_act_btn[i], can_act ? row_ids[(size_t)i] : std::string{});
    }

    // Visual P0-4: 2-line centered empty state inside list_area (never splits .package across lines)
    const bool list_empty = !hide_list && (sl.visible_count == 0);
    if (D.mods_empty_title) {
        show(D.mods_empty_title, list_empty);
        if (list_empty) {
            set_rect(D.mods_empty_title, to_sui_rect(lo.empty_title));
            text(D.mods_empty_title, g_mods_snap.entries.empty()
                                         ? T("No mods installed yet")
                                         : T("No mods match the current filter or search"));
            color(D.mods_empty_title, kWhite);
        }
    }
    if (D.mods_empty_sub) {
        const bool show_sub = list_empty && g_mods_snap.entries.empty();
        show(D.mods_empty_sub, show_sub);
        if (show_sub) {
            set_rect(D.mods_empty_sub, to_sui_rect(lo.empty_sub));
            text(D.mods_empty_sub, T("Place SDK mods in mods/coop_mods/ or add .package files"));
            color(D.mods_empty_sub, kDim);
        }
    }

    // Detail Inspector (Wide mode or Compact Inspector subview) vs Compact 2-line Bottom Strip
    g_mods_sel_id = sel ? sel->id : std::string{};
    g_mods_sel_opts.clear();
    auto kind_label = [ext_singular](int kind) -> const char* {
        if (kind == mods_layout::kModKindSdk)
            return T("Co-op SDK");
        if (kind == mods_layout::kModKindPackage)
            return T("Package");
        return ext_singular;
    };
    auto tier_label = [](int tier) -> const char* {
        if (tier == mods_layout::kTierRequired)
            return T("Required");
        if (tier == mods_layout::kTierOptional)
            return T("Optional");
        return T("Client-Only");
    };

    // Compact mode "Options" / "< List" button (hidden in wide two-column mode)
    if (D.mods_compact_opts) {
        const bool show_comp_btn = !lo.two_col;
        show(D.mods_compact_opts, show_comp_btn);
        if (show_comp_btn) {
            set_rect(D.mods_compact_opts, to_sui_rect(lo.compact_opts_btn));
            const std::string ccap = lo.compact_inspector
                                         ? std::string(T("< List"))
                                         : (sel && !sel->options.empty() ? std::string(T("Options"))
                                                                         : std::string(T("Details")));
            const bool can_open_comp = (sel != nullptr);
            ui_theme::style_button(D.mods_compact_opts,
                                   lo.compact_inspector ? ui_theme::BtnStyle::Gold : ui_theme::BtnStyle::Blue);
            text(D.mods_compact_opts, ccap);
            enable(D.mods_compact_opts, can_open_comp);
            g_locked_click.set_binding(D.mods_compact_opts, can_open_comp ? ("modsopts:" + ccap) : std::string{});
        } else {
            g_locked_click.set_binding(D.mods_compact_opts, "");
        }
    }

    if (show_inspector) {
        set_rect(D.mods_detail_title, to_sui_rect(lo.detail_title));
        set_rect(D.mods_detail_meta, to_sui_rect(lo.detail_meta));
        show(D.mods_detail_title, true);
        show(D.mods_detail_meta, true);

        if (sel) {
            std::string ttl = sel->name.empty() ? sel->id : sel->name;
            ttl += mods_layout::format_version_suffix(sel->version);
            ttl = trim_left_label(std::move(ttl), lo.detail_title.w());
            text(D.mods_detail_title, ttl);
            color(D.mods_detail_title, kGold);

            std::string meta = std::string(kind_label(sel->kind)) + " | " + tier_label(sel->tier);
            if (!sel->author.empty())
                meta += " | " + sel->author;
            meta = trim_left_label(std::move(meta), lo.detail_meta.w());
            text(D.mods_detail_meta, meta);
            color(D.mods_detail_meta, kCyan);

            // Visual P0-3 + P2-7 + VIS-B-12: top-anchored per-line left-aligned description labels,
            // highlighting conflict or peer-mismatch cause + policy consequence in red at top of Inspector.
            const bool has_alert_hdr = !sel->conflict_reason.empty() || !mismatch_summary.empty();
            for (int li = 0; li < mods_layout::kMaxDescLines; li++) {
                const bool have_l = (li < lo.detail_desc_count) && (li < (int)desc_wrapped.size());
                show(D.mods_detail_desc_lines[li], have_l);
                if (!have_l)
                    continue;
                set_rect(D.mods_detail_desc_lines[li], to_sui_rect(lo.detail_desc_lines[(size_t)li]));
                text(D.mods_detail_desc_lines[li],
                     trim_left_label(desc_wrapped[(size_t)li], lo.detail_desc_lines[(size_t)li].w()));
                const bool red_line = !sel->conflict_reason.empty() ? true : (has_alert_hdr && li < 2);
                color(D.mods_detail_desc_lines[li], red_line ? kRed : kWhite);
            }

            // Dedicated dim [hash | path] subline
            if (D.mods_detail_meta_sub) {
                show(D.mods_detail_meta_sub, has_meta_sub);
                if (has_meta_sub) {
                    set_rect(D.mods_detail_meta_sub, to_sui_rect(lo.detail_meta_sub));
                    text(D.mods_detail_meta_sub, trim_left_label(meta_sub_str, lo.detail_meta_sub.w()));
                    color(D.mods_detail_meta_sub, kDim);
                }
            }

            // Live Per-Peer Sync Matrix (localized, dynamic height; compact inspector uses 1 summary line)
            if (lo.two_col) {
                set_rect(D.mods_peers_hdr, to_sui_rect(lo.detail_peers_hdr));
                show(D.mods_peers_hdr, true);
                text(D.mods_peers_hdr, T("Peer Sync Status"));
                if (sel->peers.empty()) {
                    show(D.mods_peers[0], true);
                    set_rect(D.mods_peers[0], to_sui_rect(lo.detail_peers[0]));
                    std::string p0 = g_mods_snap.in_session ? T("Waiting for peer manifest...")
                                                            : T("Join or host a session to compare mods");
                    text(D.mods_peers[0], trim_left_label(std::move(p0), lo.detail_peers[0].w()));
                    color(D.mods_peers[0], kDim);
                    for (int p = 1; p < mods_layout::kMaxDetailPeers; p++)
                        show(D.mods_peers[p], false);
                } else {
                    for (int p = 0; p < mods_layout::kMaxDetailPeers; p++) {
                        bool have_p = p < (int)sel->peers.size() && p < lo.detail_peer_count;
                        show(D.mods_peers[p], have_p);
                        if (!have_p)
                            continue;
                        set_rect(D.mods_peers[p], to_sui_rect(lo.detail_peers[(size_t)p]));
                        std::string ptxt = mods_layout::format_peer_entry(sel->peers[(size_t)p], peer_labels);
                        text(D.mods_peers[p], trim_left_label(std::move(ptxt), lo.detail_peers[(size_t)p].w()));
                        color(D.mods_peers[p],
                              mods_layout::semantic_argb(
                                  mods_layout::peer_status_color(sel->peers[(size_t)p].status_code)));
                    }
                }
            } else {
                // Compact inspector subview: single semantic peer summary line (Visual V2-P2-3: avoid double colons)
                show(D.mods_peers_hdr, false);
                show(D.mods_peers[0], true);
                set_rect(D.mods_peers[0], to_sui_rect(lo.detail_peers[0]));
                std::string psum;
                uint32_t pcol = kDim;
                if (sel->peers.empty()) {
                    psum = g_mods_snap.in_session ? T("Waiting for peer manifest...")
                                                  : T("Join or host a session to compare mods");
                } else {
                    psum = std::string(T("Peer Sync Status")) + " - ";
                    for (size_t pi = 0; pi < sel->peers.size(); ++pi) {
                        if (pi > 0)
                            psum += ", ";
                        psum += mods_layout::format_peer_entry(sel->peers[pi], peer_labels);
                    }
                    pcol = mods_layout::semantic_argb(mods_layout::compact_detail_meta_color(*sel));
                }
                text(D.mods_peers[0], trim_left_label(std::move(psum), lo.detail_peers[0].w()));
                color(D.mods_peers[0], pcol);
                for (int p = 1; p < mods_layout::kMaxDetailPeers; p++)
                    show(D.mods_peers[p], false);
            }

            // Subtle divider between peers and Mod Options
            set_panel_rect(D.bg_mods_opts_div, to_sui_rect(lo.detail_opts_div));
            show_panel(D.bg_mods_opts_div, true);

            // Inline Declarative Mod Options + Option Paging (Code P1-8a + Visual P1-9)
            set_rect(D.mods_opts_hdr, to_sui_rect(lo.detail_opts_hdr));
            show(D.mods_opts_hdr, true);
            text(D.mods_opts_hdr, T("Mod Options"));
            const bool show_opt_pager = (opt_pages > 1);
            show(D.mods_opt_prev, show_opt_pager);
            show(D.mods_opt_page, show_opt_pager);
            show(D.mods_opt_next, show_opt_pager);
            if (show_opt_pager) {
                set_rect(D.mods_opt_prev, to_sui_rect(lo.detail_opt_prev));
                set_rect(D.mods_opt_page, to_sui_rect(lo.detail_opt_page));
                set_rect(D.mods_opt_next, to_sui_rect(lo.detail_opt_next));
                enable(D.mods_opt_prev, g_mods_opt_page > 0);
                enable(D.mods_opt_next, g_mods_opt_page + 1 < opt_pages);
                text(D.mods_opt_page, std::to_string(g_mods_opt_page + 1) + "/" + std::to_string(opt_pages));
            }

            if (sel->options.empty()) {
                show(D.mods_opt_lbl[0], true);
                set_rect(D.mods_opt_lbl[0], {lo.detail_opt_lbl[0].x1, lo.detail_opt_lbl[0].y1,
                                             lo.detail_opt_btn[0].x2, lo.detail_opt_lbl[0].y2});
                text(D.mods_opt_lbl[0], T("No configurable options"));
                color(D.mods_opt_lbl[0], kDim);
                for (int k = 1; k < mods_layout::kMaxDetailOpts; k++)
                    show(D.mods_opt_lbl[k], false);
                for (int k = 0; k < mods_layout::kMaxDetailOpts; k++) {
                    show(D.mods_opt_dec[k], false);
                    show(D.mods_opt_val[k], false);
                    show(D.mods_opt_btn[k], false);
                    g_locked_click.set_binding(D.mods_opt_dec[k], "");
                    g_locked_click.set_binding(D.mods_opt_btn[k], "");
                }
            } else {
                const int avail = std::max(0, (int)sel->options.size() - opt_first);
                const int nopts = std::min(avail, mods_layout::kMaxDetailOpts);
                g_mods_sel_opts.assign(sel->options.begin() + opt_first, sel->options.begin() + opt_first + nopts);
                for (int k = 0; k < mods_layout::kMaxDetailOpts; k++) {
                    bool have_o = k < nopts;
                    show(D.mods_opt_lbl[k], have_o);
                    show(D.mods_opt_btn[k], have_o);
                    if (!have_o) {
                        show(D.mods_opt_dec[k], false);
                        show(D.mods_opt_val[k], false);
                        g_locked_click.set_binding(D.mods_opt_dec[k], "");
                        g_locked_click.set_binding(D.mods_opt_btn[k], "");
                        continue;
                    }
                    const auto& opt = g_mods_sel_opts[(size_t)k];
                    const bool can_edit = opt.editable && A.mod_set_option &&
                                          (!opt.host_synced || !g_mods_snap.in_session || g_mods_snap.is_host);
                    set_rect(D.mods_opt_lbl[k], to_sui_rect(lo.detail_opt_lbl[(size_t)k]));
                    // VIS-B-10: reserve "(Host)" / "(Хост)" suffix width before trimming so host ownership never clips!
                    std::string olbl = opt.label.empty() ? opt.key : opt.label;
                    const float lbl_box_w = lo.detail_opt_lbl[(size_t)k].w();
                    if (opt.host_synced) {
                        const std::string host_suf = std::string(" (") + T("Host") + ")";
                        const float suf_w = caption_width(host_suf);
                        if (fit_width(olbl + host_suf) > lbl_box_w && lbl_box_w > suf_w + 54.f)
                            olbl = trim_left_label(std::move(olbl), lbl_box_w - suf_w);
                        olbl += host_suf;
                    }
                    olbl = trim_left_label(std::move(olbl), lbl_box_w);
                    text(D.mods_opt_lbl[k], olbl);
                    color(D.mods_opt_lbl[k], can_edit ? (opt.host_synced ? kCyan : kWhite) : kDim);

                    if (opt.kind == mods_layout::kOptIntRange) {
                        // REA-B-02: separate '<' and '>' stepper buttons + centered value readout eliminate
                        // HWND vs UTFWin resize drift and preserve decrement direction across delayed locked clicks!
                        mods_layout::Rect dec_r, val_r, inc_r;
                        mods_layout::split_int_stepper_rects(lo.detail_opt_btn[(size_t)k], dec_r, val_r, inc_r);
                        const int lo_v = std::min(opt.min_val, opt.max_val);
                        const int hi_v = std::max(opt.min_val, opt.max_val);
                        const std::string num_str =
                            std::to_string(std::clamp(opt.value, lo_v, hi_v)) + " / " + std::to_string(hi_v);
                        show(D.mods_opt_dec[k], true);
                        show(D.mods_opt_val[k], true);
                        set_rect(D.mods_opt_dec[k], to_sui_rect(dec_r));
                        ui_theme::style_button(D.mods_opt_dec[k], ui_theme::BtnStyle::Blue);
                        sui::set_button_borders(D.mods_opt_dec[k], 2.f, 2.f, 2.f, 2.f);
                        text(D.mods_opt_dec[k], "<");
                        enable(D.mods_opt_dec[k], can_edit);
                        g_locked_click.set_binding(
                            D.mods_opt_dec[k],
                            can_edit ? ("modoptdec:" + sel->id + ":" + opt.key + ":" + std::to_string(opt.value))
                                     : std::string{});

                        set_rect(D.mods_opt_val[k], to_sui_rect(val_r));
                        text(D.mods_opt_val[k], num_str);
                        color(D.mods_opt_val[k], can_edit ? kWhite : kDim);

                        set_rect(D.mods_opt_btn[k], to_sui_rect(inc_r));
                        ui_theme::style_button(D.mods_opt_btn[k], ui_theme::BtnStyle::Blue);
                        sui::set_button_borders(D.mods_opt_btn[k], 2.f, 2.f, 2.f, 2.f);
                        text(D.mods_opt_btn[k], ">");
                        enable(D.mods_opt_btn[k], can_edit);
                        g_locked_click.set_binding(
                            D.mods_opt_btn[k],
                            can_edit ? ("modoptinc:" + sel->id + ":" + opt.key + ":" + std::to_string(opt.value))
                                     : std::string{});
                    } else {
                        show(D.mods_opt_dec[k], false);
                        show(D.mods_opt_val[k], false);
                        g_locked_click.set_binding(D.mods_opt_dec[k], "");
                        Rect obr = to_sui_rect(lo.detail_opt_btn[(size_t)k]);
                        set_rect(D.mods_opt_btn[k], obr);
                        std::string vcap = mods_layout::format_option_value(opt, T("On"), T("Off"));
                        if (std::round(caption_width(vcap)) + 48.f > obr.w())
                            vcap = cut_caption("", vcap, obr.w());
                        ui_theme::BtnStyle ost = !can_edit ? (opt.kind == mods_layout::kOptToggle
                                                                  ? ui_theme::BtnStyle::ToggleDisabled
                                                                  : ui_theme::BtnStyle::Blue)
                                                 : opt.kind == mods_layout::kOptToggle
                                                       ? (opt.value != 0 ? ui_theme::BtnStyle::ToggleOn
                                                                         : ui_theme::BtnStyle::ToggleOff)
                                                       : ui_theme::BtnStyle::Blue;
                        ui_theme::style_button(D.mods_opt_btn[k], ost);
                        if (opt.kind == mods_layout::kOptToggle)
                            set_toggle_borders(D.mods_opt_btn[k], ost);
                        else
                            sui::set_button_borders(D.mods_opt_btn[k], 23.f, 11.f, 23.f, 11.f);
                        text(D.mods_opt_btn[k], vcap);
                        enable(D.mods_opt_btn[k], can_edit);
                        g_locked_click.set_binding(
                            D.mods_opt_btn[k],
                            can_edit ? ("modopt:" + sel->id + ":" + opt.key + ":" + std::to_string(opt.value) + "\n" + vcap)
                                     : std::string{});
                    }
                }
            }
        } else {
            // VIS-A-07: calm helpful empty guidance when 0 mods are installed (never tell user to "Select a mod"!).
            const bool zero_mods = g_mods_snap.entries.empty();
            text(D.mods_detail_title, zero_mods ? T("No third-party mods installed") : T("Mod Inspector"));
            color(D.mods_detail_title, kGold);
            text(D.mods_detail_meta,
                 trim_left_label(zero_mods ? T("SporeCoop works cleanly with vanilla Spore.")
                                           : T("Select a mod to inspect sync & options"),
                                 lo.detail_meta.w()));
            color(D.mods_detail_meta, kCyan);
            for (int li = 0; li < mods_layout::kMaxDescLines; li++) {
                const bool have_l = (li < lo.detail_desc_count) && (li < (int)desc_wrapped.size());
                show(D.mods_detail_desc_lines[li], have_l);
                if (!have_l)
                    continue;
                set_rect(D.mods_detail_desc_lines[li], to_sui_rect(lo.detail_desc_lines[(size_t)li]));
                text(D.mods_detail_desc_lines[li],
                     trim_left_label(desc_wrapped[(size_t)li], lo.detail_desc_lines[(size_t)li].w()));
                color(D.mods_detail_desc_lines[li], kWhite);
            }
            show(D.mods_detail_meta_sub, false);
            show_panel(D.bg_mods_opts_div, false);
            show(D.mods_peers_hdr, false);
            for (int p = 0; p < mods_layout::kMaxDetailPeers; p++)
                show(D.mods_peers[p], false);
            show(D.mods_opts_hdr, false);
            show(D.mods_opt_prev, false);
            show(D.mods_opt_page, false);
            show(D.mods_opt_next, false);
            for (int k = 0; k < mods_layout::kMaxDetailOpts; k++) {
                show(D.mods_opt_lbl[k], false);
                show(D.mods_opt_dec[k], false);
                show(D.mods_opt_val[k], false);
                show(D.mods_opt_btn[k], false);
                g_locked_click.set_binding(D.mods_opt_dec[k], "");
                g_locked_click.set_binding(D.mods_opt_btn[k], "");
            }
        }
    } else {
        // Compact list mode (800x600 / 960x640 / 1024x768): 56px bottom detail strip + Options button
        set_rect(D.mods_detail_title, to_sui_rect(lo.detail_title));
        set_rect(D.mods_detail_meta, to_sui_rect(lo.detail_meta));
        show(D.mods_detail_title, true);
        show(D.mods_detail_meta, true);
        for (int li = 0; li < mods_layout::kMaxDescLines; li++)
            show(D.mods_detail_desc_lines[li], false);
        show(D.mods_detail_meta_sub, false);
        show_panel(D.bg_mods_opts_div, false);
        show(D.mods_peers_hdr, false);
        for (int p = 0; p < mods_layout::kMaxDetailPeers; p++)
            show(D.mods_peers[p], false);
        show(D.mods_opts_hdr, false);
        show(D.mods_opt_prev, false);
        show(D.mods_opt_page, false);
        show(D.mods_opt_next, false);
        for (int k = 0; k < mods_layout::kMaxDetailOpts; k++) {
            show(D.mods_opt_lbl[k], false);
            show(D.mods_opt_dec[k], false);
            show(D.mods_opt_val[k], false);
            show(D.mods_opt_btn[k], false);
            g_locked_click.set_binding(D.mods_opt_dec[k], "");
            g_locked_click.set_binding(D.mods_opt_btn[k], "");
        }
        if (sel) {
            std::string l1 = (sel->name.empty() ? sel->id : sel->name);
            l1 += mods_layout::format_version_suffix(sel->version);
            const std::string l1_meta = " | " + std::string(kind_label(sel->kind)) + " | " + tier_label(sel->tier);
            if (fit_width(l1 + l1_meta) <= lo.detail_title.w())
                l1 += l1_meta;
            text(D.mods_detail_title, trim_left_label(std::move(l1), lo.detail_title.w()));
            color(D.mods_detail_title, kGold);

            std::string l2;
            if (!sel->conflict_reason.empty())
                l2 = std::string(T("Conflict: ")) + sel->conflict_reason;
            else if (!sel->peers.empty()) {
                for (size_t p = 0; p < sel->peers.size(); ++p) {
                    if (p > 0)
                        l2 += " | ";
                    l2 += mods_layout::format_peer_entry(sel->peers[p], peer_labels);
                }
            } else if (!sel->description.empty()) {
                l2 = sel->description;
            } else if (!sel->path_hint.empty()) {
                l2 = sel->path_hint;
            }
            text(D.mods_detail_meta, trim_left_label(std::move(l2), lo.detail_meta.w()));
            // Visual P1-3: color compact detail meta semantically (kRed on conflict/missing/mismatch, kGreen on OK)
            color(D.mods_detail_meta, mods_layout::semantic_argb(mods_layout::compact_detail_meta_color(*sel)));
        } else {
            const bool zero_mods = g_mods_snap.entries.empty();
            text(D.mods_detail_title, zero_mods ? T("No third-party mods installed") : T("Mod Inspector"));
            color(D.mods_detail_title, kGold);
            text(D.mods_detail_meta,
                 trim_left_label(zero_mods ? T("SporeCoop works cleanly with vanilla Spore.")
                                           : T("Select a mod to view details"),
                                 lo.detail_meta.w()));
            color(D.mods_detail_meta, kDim);
        }
    }

    // Bottom Status & Utility Actions Bar
    {
        std::string mtxt = mods_layout::format_mem_health(
            g_mods_snap.mem, T("32-bit VA"), T("GB"), T("4GB OK"), T("NO 4GB PATCH!"), T("LOW VA"), T("CRITICAL VA!"));
        mtxt = trim_left_label(std::move(mtxt), lo.mem_lbl.w());
        const uint32_t mcol =
            (!g_mods_snap.mem.laa_enabled && g_mods_snap.mem.severity == mods_layout::kMemOk)
                ? kOrange
                : (g_mods_snap.mem.severity == mods_layout::kMemOk
                       ? kDim
                       : mods_layout::semantic_argb(mods_layout::mem_severity_color(g_mods_snap.mem.severity)));

        // P2-1 / VIS-B-19 / REA-B-20: Render Mods-scoped transient status feedback inline right of the 32-bit VA readout
        // without inheriting unrelated Connect/Join errors from global g_status.
        const bool have_mod_status = !g_mods_status.empty();
        const float mem_used_w = fit_width(mtxt);
        const float status_x1 = lo.mem_lbl.x1 + mem_used_w + 14.f;
        const bool status_beside = have_mod_status && (lo.mem_lbl.x2 - status_x1 >= 90.f);
        const bool status_replace = have_mod_status && !status_beside;

        set_rect(D.mods_mem_lbl, to_sui_rect(lo.mem_lbl));
        text(D.mods_mem_lbl, mtxt);
        color(D.mods_mem_lbl, mcol);
        show(D.mods_mem_lbl, !status_replace);

        if (D.mods_status_lbl) {
            show(D.mods_status_lbl, have_mod_status);
            if (have_mod_status) {
                Rect sr = status_beside ? Rect{status_x1, lo.mem_lbl.y1, lo.mem_lbl.x2, lo.mem_lbl.y2}
                                        : to_sui_rect(lo.mem_lbl);
                set_rect(D.mods_status_lbl, sr);
                text(D.mods_status_lbl, trim_left_label(g_mods_status, sr.w()));
                color(D.mods_status_lbl, g_mods_status_color);
            }
        }

        // Visual V2-P1-1: Policy is a 3-way cycle button, never a toggle switch (always Blue, let enable() dim it).
        const bool can_policy = A.mod_set_policy && (!g_mods_snap.in_session || g_mods_snap.is_host);
        const std::string pol_cap = policy_btn_caption(g_mods_snap.mismatch_policy);
        set_rect(D.mods_policy_btn, to_sui_rect(lo.policy_btn));
        ui_theme::style_button(D.mods_policy_btn, ui_theme::BtnStyle::Blue);
        text(D.mods_policy_btn, pol_cap);
        enable(D.mods_policy_btn, can_policy);
        g_locked_click.set_binding(D.mods_policy_btn,
                                   can_policy ? ("modpol:" + std::to_string(g_mods_snap.mismatch_policy)) : std::string{});

        set_rect(D.mods_rescan_btn, to_sui_rect(lo.rescan_btn));
        text(D.mods_rescan_btn, caps.rescan);
        // Visual P2-6: disable Copy button when 0 mods are installed
        const bool can_copy = !g_mods_snap.entries.empty();
        set_rect(D.mods_copy_btn, to_sui_rect(lo.copy_btn));
        text(D.mods_copy_btn, caps.copy);
        enable(D.mods_copy_btn, can_copy);
        g_locked_click.set_binding(D.mods_copy_btn, can_copy ? "modscopy" : std::string{});
        set_rect(D.mods_folder_btn, to_sui_rect(lo.folder_btn));
        text(D.mods_folder_btn, caps.folder);

        // Visual P2-1: hide < 1/1 > pager when single page (consistent with Creations/Settings/Space/Rivals)
        const bool show_pager = (sl.pages > 1) && !lo.compact_inspector;
        show(D.mods_prev, show_pager);
        show(D.mods_pageno, show_pager);
        show(D.mods_next, show_pager);
        if (show_pager) {
            set_rect(D.mods_prev, to_sui_rect(lo.prev_btn));
            set_rect(D.mods_pageno, to_sui_rect(lo.page_lbl));
            set_rect(D.mods_next, to_sui_rect(lo.next_btn));
            enable(D.mods_prev, sl.page > 1);
            enable(D.mods_next, sl.page < sl.pages);
            text(D.mods_pageno, std::to_string(sl.page) + "/" + std::to_string(sl.pages));
        }
    }

    // Close open mod-option dropdown if the selected mod or editability changed underneath it
    if (g_dd_open && g_dd_mode == 4) {
        bool still_ok = false;
        if (sel && sel->id == D.dd_mod_id) {
            for (const auto& o : g_mods_sel_opts) {
                if (o.key == D.dd_mod_opt_key && o.editable &&
                    (!o.host_synced || !g_mods_snap.in_session || g_mods_snap.is_host)) {
                    still_ok = true;
                    break;
                }
            }
        }
        if (!still_ok)
            close_dropdown();
    }
}

// ---------------- "Report a problem" in the game's pause menu (0.7.12 F1, docs/08-ui.md#ui-window-steps) ----
// The pause menu (Esc in a stage: "Options", window 0x064C23F8 inside 0x0615B50D, loaded once per stage and shown /
// hidden) is a column of buttons (Resume Game, Spore Guide, Spy Glass, Ban, Settings, Save, Exit to Main Menu, Quit
// Spore in Creature). One more button is added at its end: the column keeps its top and its bottom (the frame
// does not grow), the buttons get a smaller pitch. A copy of the "Spore Guide" button (its "?" icon). Done from
// refresh (outside the frame), mostly while the menu is still hidden; never a pointer kept: found anew each time.
constexpr uint32_t kIdPauseMenu = 0x064C23F8, kIdPauseReport = 0xC00F0002, kIdPauseGuide = 0x0447060A;
static bool g_pause_report_fix = true;
COOP_FIX("core.ui_pause_report", "BUG-0765", g_pause_report_fix, "ui: \"Report a problem\" in the game's pause menu");
static Win g_pause_mine; // the button this mod instance made (compared only, never used across refreshes)
static uint32_t g_pause_lang_rev = 0; // BUG-1760: refresh Pause Menu report button caption on live language switch
static unsigned g_pause_clicks; // tests: clicks on it

static bool shown_chain(Win w)
{
    for (; w; w = sui::parent(w))
        if (!(sui::flags(w) & sui::kFlagVisible))
            return false;
    return true;
}

static Win pause_menu() { return in_menu() ? nullptr : sui::find(sui::main_window(), kIdPauseMenu); }

static void pause_menu_tick()
{
    Win pm = pause_menu();
    if (!pm)
        return;
    std::vector<Win> btns;
    Win mine = nullptr;
    for (Win c : sui::children(pm)) {
        if (sui::control_id(c) == kIdPauseReport) {
            mine = c;
            continue;
        }
        if ((sui::flags(c) & sui::kFlagVisible) && sui::as_button(c) && !sui::caption(c).empty())
            btns.push_back(c); // (the close cross has no caption)
    }
    if (btns.size() < 2)
        return;
    // The game's buttons are anchored (their area is the layout input, relative to the menu's bottom / right edge;
    // real_area is where they are): they are placed in their own area space, ours (no anchors) at the real place,
    // the anchors' offset taken from the first button before anything moves.
    std::sort(btns.begin(), btns.end(), [](Win a, Win b) { return sui::real_area(a).y1 < sui::real_area(b).y1; });
    Rect first = sui::area(btns.front()), last = sui::area(btns.back()), fr = sui::real_area(btns.front());
    Rect off{fr.x1 - first.x1, fr.y1 - first.y1, fr.x2 - first.x2, fr.y2 - first.y2};
    float bottom = last.y2;
    if (mine) {
        bottom = std::max(bottom, sui::area(mine).y2 - off.y2); // (ours: area = real)
        if (mine != g_pause_mine || !g_pause_report_fix) { // a button of an earlier mod instance (hot reload): dead handler
            sui::remove_child(pm, mine);
            mine = nullptr;
        }
    }
    int n = (int)btns.size() + (g_pause_report_fix ? 1 : 0);
    float pitch = (bottom - first.y1 + 3) / n, h = pitch - 3;
    auto target = [&](int i) { return Rect{first.x1, first.y1 + i * pitch, first.x2, first.y1 + i * pitch + h}; };
    auto place = [&](Win w, Rect r) {
        Rect a = sui::area(w);
        if (std::abs(a.y1 - r.y1) > 0.5f || std::abs(a.y2 - r.y2) > 0.5f || std::abs(a.x1 - r.x1) > 0.5f ||
            std::abs(a.x2 - r.x2) > 0.5f)
            sui::set_area(w, r);
    };
    for (int i = 0; i < (int)btns.size(); i++)
        place(btns[i], target(i));
    if (!g_pause_report_fix)
        return;
    Rect t = target(n - 1);
    Rect r{t.x1 + off.x1, t.y1 + off.y1, t.x2 + off.x2, t.y2 + off.y2}; // ours: the real place
    if (mine) {
        place(mine, r);
        if (g_pause_lang_rev != g_lang_rev + 1) {
            g_pause_lang_rev = g_lang_rev + 1;
            sui::set_caption(mine, T("Report a problem"));
        }
        return;
    }
    Win like = nullptr;
    for (Win b : btns)
        if (sui::control_id(b) == kIdPauseGuide)
            like = b;
    if (!like)
        like = btns.front();
    Win b = sui::button_like(nullptr, like, r, T("Report a problem"));
    if (!b)
        return;
    sui::set_ids(b, kIdPauseReport, kIdPauseReport);
    sui::add_handler(b, [](Win, const sui::Msg& m) {
        if (sui::is_click(m)) {
            g_pause_clicks++;
            trace::line("ui", "click pause_report");
            H->log(M, SK_INFO, "ui: \"Report a problem\" in the pause menu");
            do_report();
            return true;
        }
        return false;
    });
    sui::add_child(pm, b);
    if (sui::g_release_fix)
        sui::release(b); // BUG-1759: pm holds its own ref (add_child); release ours from button_like()
    g_pause_mine = b;
    g_pause_lang_rev = g_lang_rev + 1;
    H->log(M, SK_INFO, "ui: \"Report a problem\" added to the pause menu (%d buttons, pitch %.1f)", n, pitch);
}

// tests (ui_golden's twin, docs/06-testing.md#testing-ui-golden): a named control moved by (dx, dy) or hidden,
// applied at the end of every refresh, so the page logic cannot put it back
struct Nudge {
    float dx = 0, dy = 0;
    float dw = 0; // BUG-1065's twin: the width changed by this much (a caption that no longer fits)
    bool hide = false;
    bool have_base = false;
    Rect base{};
};
static std::map<std::string, Nudge> g_nudges;

static void apply_test_nudges()
{
    for (auto& [name, n] : g_nudges) {
        auto it = g_named.find(name);
        if (it == g_named.end() || !it->second)
            continue;
        Win w = it->second;
        if (!n.have_base) {
            n.base = sui::area(w);
            n.have_base = true;
        }
        if (n.hide)
            sui::set_visible(w, false);
        else
            sui::set_area(w, Rect{n.base.x1 + n.dx, n.base.y1 + n.dy, n.base.x2 + n.dx + n.dw, n.base.y2 + n.dy});
    }
}

// ---------------- Spore-style hover tooltips (BUG-0874) ----------------
static std::string tooltip_for(const std::string& name)
{
    if (name == "nameok")
        return T("Save your display name and continue");
    if (name == "rename")
        return T("Change the name other players see");
    if (name == "gohost")
        return T("Host a co-op session in your world");
    if (name == "gojoin")
        return T("Join a friend's co-op session");
    if (name == "back")
        return T("Return to Host or Join");
    if (name == "host")
        return T("Start hosting on this UDP port");
    if (name == "hostpweye")
        return T("Show or hide the session password");
    if (name == "join")
        return T("Connect to the host address");
    if (name == "joinpweye")
        return T("Show or hide the server password");
    if (name == "lanmore")
        return T("Show more games found on your network");
    if (name == "recmore")
        return T("Show more recently joined servers");
    if (name == "lan0" || name == "lan1" || name == "lan2")
        return T("Click to join this game on your network");
    if (name == "rec0" || name == "rec1" || name == "rec2")
        return T("Click to fill the host address field");
    if (name == "update")
        return T("Download and install the new SporeCoop version");
    if (name == "report")
        return T("Save a zip with logs and diagnostics for bug reports");
    if (name == "settings")
        return T("View or change session rules and display options");
    if (name == "tablobby")
        return T("Return to the co-op lobby overview");
    if (name == "mods")
        return T("Inspect and manage installed mods, .package packs, and peer compatibility");
    if (name == "modsback")
        return A.role() != 0 ? T("Return to the co-op lobby") : T("Return to Host or Join");
    if (name == "modspolicy")
        return T("Host mismatch policy: Warn (notify), Strict (require matching synced mods), or Allow");
    if (name == "modsrescan")
        return T("Rescan mods/coop_mods/ and Spore Data folders for installed mods");
    if (name == "modscopy")
        return T("Copy the installed mod list to your clipboard to share with friends");
    if (name == "modsfolder")
        return T("Open the SporeCoop mods folder (mods/coop_mods/)");
    if (name == "modsopts")
        return g_mods_compact_opts ? T("Return to the mod list")
                                   : T("Open inspector & options for the selected mod");
    if (name == "modsoptprev")
        return T("Previous options page");
    if (name == "modsoptnext")
        return T("Next options page");
    if (name == "modsprev")
        return T("Previous mods page");
    if (name == "modsnext")
        return T("Next mods page");
    if (name == "modsfilter0")
        return T("Show all installed mods");
    if (name == "modsfilter1")
        return T("Show Co-op SDK mods");
    if (name == "modsfilter2")
        return T("Show DBPF .package mods");
    if (name == "modsfilter3")
        return T("Show external mod loaders");
    if (name == "modsfilter4")
        return T("Show mod mismatches and issues");
    if (name == "modsmem" && g_mods_page) {
        const auto& mem = g_mods_snap.mem;
        const char* tag = !mem.laa_enabled
                              ? (mem.severity >= mods_layout::kMemCritical ? T("CRITICAL VA!") : T("NO 4GB PATCH!"))
                              : (mem.severity >= mods_layout::kMemCritical ? T("CRITICAL VA!")
                                 : mem.severity == mods_layout::kMemWarn   ? T("LOW VA")
                                                                           : T("4GB OK"));
        char l1[160], l2[160], l3[160];
        snprintf(l1, sizeof l1, "%s (%s)", T("32-bit Virtual Memory"), tag);
        snprintf(l2, sizeof l2, T("Used: %d / %d MB | Free: %d MB"), mem.used_mb, mem.limit_mb, mem.free_mb);
        snprintf(l3, sizeof l3, T("Largest block: %d MB"), mem.largest_block_mb);
        std::string tip = std::string(l1) + "\n" + l2 + "\n" + l3;
        if (!mem.laa_enabled) {
            tip += "\n";
            if (GetModuleHandleW(L"ribosome.dll") != nullptr)
                tip += T("Ribosome may require an unpatched SporeApp.exe (the 4GB/LAA patch can break its build hash check).");
            else
                tip += T("Install the 4GB (LAA) patch to prevent crashes with mods.");
        }
        return tip;
    }
    if (is_mods_opt_tip(name) && g_mods_page) {
        int slot = atoi(name.c_str() + (name.rfind("modoptdec", 0) == 0 ? 9 : 6));
        if (slot >= 0 && slot < (int)g_mods_sel_opts.size()) {
            const auto& opt = g_mods_sel_opts[(size_t)slot];
            std::string tip = (opt.label.empty() ? opt.key : opt.label) + " (" +
                              (opt.host_synced ? T("Host") : T("Local")) + ")";
            if (!opt.tooltip.empty()) {
                tip += "\n";
                tip += opt.tooltip;
            }
            if (opt.kind == mods_layout::kOptIntRange) {
                const int lo = std::min(opt.min_val, opt.max_val);
                const int hi = std::max(opt.min_val, opt.max_val);
                tip += "\n";
                tip += std::string(T("Range:")) + " " + std::to_string(lo) + " .. " + std::to_string(hi);
            } else if (opt.kind == mods_layout::kOptChoice && !opt.choices.empty()) {
                tip += "\n";
                tip += std::string(T("Choices:")) + " ";
                for (size_t ci = 0; ci < opt.choices.size(); ++ci) {
                    if (ci > 0)
                        tip += ", ";
                    tip += opt.choices[ci];
                }
            }
            if (opt.host_synced && g_mods_snap.in_session && !g_mods_snap.is_host) {
                tip += "\n";
                tip += T("Controlled by the host");
            }
            return tip;
        }
    }
    if (is_mods_row_tip(name) && g_mods_page) {
        int row = atoi(name.c_str() + 6);
        if (row >= 0 && row < mods_layout::kMaxRows && !g_mods_row_tip[row].empty()) {
            if (name.rfind("modbtn", 0) == 0 && g_mods_row_toggleable[row])
                return std::string(T("Startup load toggle (takes effect after restarting Spore)")) + "\n" +
                       g_mods_row_tip[row];
            return g_mods_row_tip[row];
        }
    }
    if (name == "creations" || name == "browsemodels")
        return T("Browse visual thumbnails of your cells, creatures, ships, vehicles, buildings, outfits and captains");
    if (name == "galback")
        return T("Return to the co-op lobby");
    if (name == "preset0")
        return T("Apply balanced classic co-op session rules");
    if (name == "preset1")
        return T("Apply Hardcore co-op rules: higher difficulty, friendly fire on, rescue and revive off");
    if (name == "preset2")
        return T("Apply competitive Rivals rules: friendly fire on, separate DNA and economy");
    if (name == "preset3")
        return T("Apply relaxed Casual rules: 100% solo difficulty, full DNA gains, all rescues enabled");
    if (name == "presetreset")
        return T("Restore session rules to built-in defaults");
    if (name == "ready")
        return T("Mark yourself ready for stage transitions and votes");
    if (name == "share") {
        switch (g_share_mode) {
        case ShareBtnMode::JoinAdventure:
            return T("Join your partner's Galactic Adventure");
        case ShareBtnMode::StartNow:
            return T("Start the pending evolution or stage transition now");
        case ShareBtnMode::ContinueWorld:
            return T("Load and resume your last co-op world");
        default:
            return T("Send your current world save to all joined players");
        }
    }
    if (name == "leave")
        return T("Close this session or disconnect from the host");
    if (name == "askreports")
        return T("Ask all joined players to send their problem reports");
    if (name == "send")
        return T("Send your chat message to everyone in the session");
    if (name == "space")
        return T("Open the Space stage co-op status and actions");
    if (name == "rivals")
        return T("Open Rivals mode settings, race progress, relations, and influence");
    if (is_rivals_tip(name) && g_rivals_page) {
        // BUG-1694: whole-row localized tooltips for ALL Rivals rows for both Host and Guest
        int row = atoi(name.c_str() + 4);
        if (row >= 0 && row < kRivalsRows && !D.rivals_tip[row].empty())
            return D.rivals_tip[row];
    }
    if (name == "votemode")
        return T("Toggle Together or Rivals mode for the next stage");
    if (name == "votereject") {
        bool sw_vote = A.vote_is_superweapon && A.vote_is_superweapon();
        return sw_vote ? T("Veto and cancel this superweapon vote immediately")
                       : T("Vote Not yet (marks you not ready and notifies the lobby)");
    }
    if (name == "civsend")
        return T("Send $500 from your own Civilization wallet to this partner");
    if (name == "civsendnext")
        return T("Pick another partner to send $500 to");
    if (name == "colour")
        return T("Pick your next player colour");
    auto starter_warn_tip = []() -> std::string {
        char tb[320];
        const char* outf = g_creation_warn_outfit ? T(", outfit parts") : "";
        snprintf(tb, sizeof tb,
                 T("Starter-tier warning: this creation exceeds starting limits (DNA cost %d, ability lv %d%s) "
                   "and will be blocked when the world starts. Pick a starter creature or the host's species."),
                 g_creation_warn_cost, g_creation_warn_abil, outf);
        return tb;
    };
    if (name == "creationline" || name == "creationup") {
        if (g_creation_starter_warn)
            return starter_warn_tip();
        return {};
    }
    if (name == "cprev" || name == "cnext") {
        if (g_row_creation && A.creation_locked_reason) {
            std::string why = A.creation_locked_reason();
            if (!why.empty())
                return why;
        } else if (!g_row_creation && A.mode && A.mode() == modes::kCiv && A.civ_role_cooldown) {
            int rcd = A.civ_role_cooldown();
            uint8_t cur_r = A.civ_role ? (uint8_t)(A.civ_role() & 3) : (uint8_t)0;
            if (rcd > 0 && !role_logic::ui_role_arrows_enabled(cur_r, rcd, g_civ_reclaim_role)) {
                char tb[128];
                snprintf(tb, sizeof tb,
                         T("Governor role change on cooldown (%d s remaining)"),
                         rcd);
                return tb;
            }
        }
        if (g_row_creation && g_creation_starter_warn)
            return starter_warn_tip();
        return T("Choose a different creation or role");
    }
    if (name == "cupprev" || name == "cupnext") {
        if (A.creation_locked_reason) {
            std::string why = A.creation_locked_reason();
            if (!why.empty())
                return why;
        }
        return T("Choose a different creature from My Creations");
    }
    if (name == "give")
        return T("Transfer the selected units or spice to this partner");
    if (name == "givenext")
        return T("Pick another partner for Give or Jump to");
    if (name == "jump")
        return T("Fly to your partner's star system");
    if (name == "rsend")
        return T("Pack and send your logs (.zip) to the host's report");
    if (name == "rnosend")
        return T("Decline sending your report this time");
    if (name == "setback" || name == "sback" || name == "rback")
        return T("Return to the co-op lobby");
    if (name == "close")
        return T("Close the co-op window (press F9 to reopen)");
    // BUG-1575, BUG-1584: detailed multi-line localized hover tooltips on every Settings row (label, value button, tag)
    if (is_setting_tip(name)) {
        int row = atoi(name.c_str() + 3);
        int id = row >= 0 && row < kSetRows ? D.set_id[row] : -1;
        std::string title, scope, help;
        if (id == kLocalFps) {
            title = T("Frame rate cap");
            scope = T("local");
            help = T("Cap the game's frame rate (60-240 FPS) to reduce stutter, GPU heat, and physics quirks. Auto uses Spore's default cap. Saved on this PC only.");
        } else if (id == kLocalBorderless) {
            title = T("Borderless window");
            scope = T("local");
            help = T("On: stretches Spore into a borderless fullscreen window for instant Alt-Tab without minimizing or flicker. Off: normal game display mode. Local to this PC.");
        } else if (id == kLocalFov) {
            title = T("Third-person FOV");
            scope = T("local");
            help = T("Widens the 3rd-person camera field of view (+3 to +18 deg) in Creature and Galactic Adventures stages. Default keeps Spore's original camera angle. Local to this PC.");
        } else if (id == kLocalVsync) {
            title = T("VSync");
            scope = T("local");
            help = T("Auto: let the game and driver decide. Off: lowest input latency (may tear). On: lock presentation to display refresh rate (takes effect cleanly on next frame/reset). Saved in sporekit.ini.");
        } else if (id == kLocalBgMode) {
            title = T("Background mode (Alt-Tab)");
            scope = T("local");
            help = T("On: keeps Spore running smoothly when Alt-Tabbed so co-op never pauses or disconnects. Off: restore Spore's original pause-on-minimize behavior. Saved in sporekit.ini.");
        } else if (id == kLocalOpacity) {
            title = T("Menu glass opacity");
            scope = T("local");
            help = T("Adjusts the translucency of the fullscreen Cosmic Glass co-op menu: Light (more world visible), Medium (balanced), or Deep (highest text contrast). Saved in coop.ini.");
        } else if (id == kLocalAnim) {
            title = T("Menu animations");
            scope = T("local");
            help = T("On: smooth fade-in transition when opening the F9 co-op menu. Off: instant open with zero animation delay. Saved in coop.ini.");
        } else if (id == kLocalToasts) {
            title = T("Toast notifications");
            scope = T("local");
            help = T("On: show compact on-screen event popups for joins, saves, and co-op alerts. Off: mute routine popups (critical votes and prompts still appear). Saved in coop.ini.");
        } else if (id == kLocalHud) {
            title = T("HUD status overlay");
            scope = T("local");
            help = T("On: show the co-op status HUD bar and partner indicators during gameplay. Off: hide the top-left HUD bar for a cleaner screen (F9 still works). Saved in coop.ini.");
        } else if (id == kLocalHideIp) {
            title = T("Hide IP (streamer mode)");
            scope = T("local");
            help = T("On: hides IP addresses as ***.***.***.*** in the lobby, join list, and during vote popups (ideal for streams and recordings). Off: shows real IP addresses.");
        } else if (id == kLocalLang) {
            title = T("Language");
            scope = T("local");
            help = T("Switch the SporeCoop interface language between Auto (system language), English, Russian, Hungarian, Spanish, and Chinese. Saved in coop.ini.");
        } else if (id == kLocalLibForeign) {
            title = T("Accept foreign creations");
            scope = T("local");
            help = T("On: save other players' custom creations shared during co-op into your Shared Library so they appear seamlessly. Off: refuse incoming foreign creations. Saved in coop.ini.");
        } else if (id == kLocalAutoLoad) {
            title = T("Auto-load host world");
            scope = T("local");
            help = T("On: automatically load the host's transferred world as soon as it arrives. Off: wait in the galaxy menu until you load it manually. Saved in coop.ini.");
        } else if (id == kLocalUpdCheck) {
            title = T("Auto-check for updates");
            scope = T("local");
            help = T("On: check GitHub for newer SporeCoop releases on startup and show a 1-click Update button. Off: skip startup update checks. Saved in coop.ini.");
        } else if (id == kLocalSyncCheck) {
            title = T("Sync check interval");
            scope = T("local");
            help = T("How often co-op verifies world consistency between host and guests (Off, 15 s, 30 s, or 60 s). Default is 15 s. Saved in coop.ini.");
        } else if (id == kLocalRepShot) {
            title = T("Screenshot in bug reports");
            scope = T("local");
            help = T("On: include a clean screenshot of the game inside bug report archives created with Report a problem. Off: omit screenshots from reports. Saved in coop.ini.");
        } else if (id >= 0 && id < settings::kCount) {
            const auto& d = settings::kDefs[id];
            bool live = settings::is_live((settings::Id)id);
            bool locked = (!live || (id == settings::kSharedDna && settings::get(settings::kSharedDna) == 2)) && settings::started();
            bool masked = setting_masked_by_rivals(id);
            bool riv_stage = !masked && setting_stage_is_rivals(id);
            title = i18n::setting_label(d.key, d.label);
            scope = (masked || riv_stage) ? T("off in Rivals")
                    : locked ? T("locked")
                    : live   ? T("live")
                             : T("session");
            if (i18n::lang() == i18n::Lang::En && !strcmp(d.key, "all.shared_dna"))
                help = "own wallet: shared evolution bar, each player spends only their own DNA in the editor; "
                       "shared: one DNA pool for the party; own progress: separate evolution bar and wallet per player "
                       "(in Rivals each player always has their own evolution bar and wallet). "
                       "Own progress must be chosen before starting the world.";
            else {
                help = i18n::setting_help(d.key, d.help);
                if (!strcmp(d.key, "all.shared_dna") && !help.empty())
                    help += std::string(" ") + T("Own progress must be chosen before starting the world.");
            }
            if (masked || riv_stage) {
                if (!help.empty())
                    help += "\n";
                help += masked ? T("Disabled in Rivals mode (always Off during an active Rivals stage).")
                               : T("Off in Rivals stages (your value is kept if switched back to Together).");
                std::string kept = value_label(id, settings::get((settings::Id)id));
                char kb[160];
                snprintf(kb, sizeof kb, T("Kept for Together: %s"), kept.c_str());
                help += "\n";
                help += kb;
            }
        }
        if (help.empty())
            return {};
        if (!g_settings_tooltips_fix || title.empty())
            return help;
        return title + " (" + scope + ")\n" + help;
    }
    return {};
}

static void tooltip_clear()
{
    g_tip_hover_btn.clear();
    if (!g_tip_shown_btn.empty() || !g_tip_shown_text.empty()) {
        g_tip_shown_btn.clear();
        g_tip_shown_text.clear();
        g_dirty = true;
    }
}

static void tooltip_tick(double now, bool clicked)
{
    if (!g_tooltips_fix || !g_dialog.open || !D.root || !sui::visible(D.root)) {
        tooltip_clear();
        g_tip_clicked = false;
        return;
    }
    if (clicked) {
        g_tip_clicked = true;
        if (!g_tip_shown_btn.empty()) {
            g_tip_shown_btn.clear();
            g_tip_shown_text.clear();
            g_dirty = true;
        }
    }
    int mx = 0, my = 0;
    bool have_move = mouse::last_move(mx, my);
    std::string hit;
    if (have_move) {
        // BUG-1584: on the Settings page, hovering anywhere on a setting row (name, value button, or scope tag)
        // maps to set0..set11 so players can read each setting's detailed description effortlessly.
        if (g_settings_tooltips_fix && g_settings_page) {
            for (int i = 0; i < kSetRows; i++) {
                if (D.set_id[i] < 0 || !D.set_btn[i] || !sui::visible(D.set_btn[i]))
                    continue;
                Rect rb = sui::screen_rect(D.set_btn[i]);
                float x1 = (D.set_label[i] && sui::visible(D.set_label[i])) ? sui::screen_rect(D.set_label[i]).x1 : rb.x1;
                float x2 = rb.x2;
                if (D.set_tag[i] && sui::visible(D.set_tag[i]))
                    x2 = std::max(x2, sui::screen_rect(D.set_tag[i]).x2);
                if (mx >= x1 && mx < x2 && my >= rb.y1 && my < rb.y2) {
                    hit = "set" + std::to_string(i);
                    break;
                }
            }
        }
        // BUG-1694: on the Rivals page, hovering anywhere on a row (label or button, for both Host and Guest)
        // maps to rrow0..rrow11 so every row's tooltip is readable without needing a Host-only button.
        if (hit.empty() && g_rivals_page) {
            for (int i = 0; i < kRivalsRows; i++) {
                if (!D.rivals_text[i] || !sui::visible(D.rivals_text[i]) || D.rivals_tip[i].empty())
                    continue;
                Rect rt = sui::screen_rect(D.rivals_text[i]);
                float x2 = rt.x2;
                float y1 = rt.y1, y2 = rt.y2;
                if (D.rivals_button[i] && sui::visible(D.rivals_button[i])) {
                    Rect rb = sui::screen_rect(D.rivals_button[i]);
                    x2 = std::max(x2, rb.x2);
                    y1 = std::min(y1, rb.y1);
                    y2 = std::max(y2, rb.y2);
                } else if (D.root) {
                    x2 = std::max(x2, sui::screen_rect(D.root).x1 + D.sr_x2);
                }
                if (mx >= rt.x1 && mx < x2 && my >= y1 && my < y2) {
                    hit = "rrow" + std::to_string(i);
                    break;
                }
            }
        }
        if (hit.empty() && g_mods_page) {
            // Visual P1-9: hovering anywhere on a mod option row (label or button) shows option tooltip.
            for (int k = 0; k < mods_layout::kMaxDetailOpts && k < (int)g_mods_sel_opts.size(); k++) {
                if (!D.mods_opt_btn[k] || !sui::visible(D.mods_opt_btn[k]))
                    continue;
                Rect rb = sui::screen_rect(D.mods_opt_btn[k]);
                float x1 = (D.mods_opt_lbl[k] && sui::visible(D.mods_opt_lbl[k]))
                               ? sui::screen_rect(D.mods_opt_lbl[k]).x1
                               : rb.x1;
                if (mx >= x1 && mx < rb.x2 && my >= rb.y1 && my < rb.y2) {
                    hit = "modopt" + std::to_string(k);
                    break;
                }
            }
            // Visual P2-4: hovering the 32-bit RAM/LAA status line shows detailed virtual memory tooltip.
            if (hit.empty() && D.mods_mem_lbl && sui::visible(D.mods_mem_lbl)) {
                Rect mr = sui::screen_rect(D.mods_mem_lbl);
                if (mx >= mr.x1 && mx < mr.x2 && my >= mr.y1 && my < mr.y2)
                    hit = "modsmem";
            }
        }
        if (hit.empty()) {
            for (const auto& [name, w] : g_named) {
                if (!w || !sui::visible(w) || tooltip_for(name).empty())
                    continue;
                Rect r = sui::screen_rect(w);
                if (mx >= r.x1 && mx < r.x2 && my >= r.y1 && my < r.y2) {
                    hit = name;
                    break;
                }
            }
        }
    }
    bool moved = (mx != g_tip_mx || my != g_tip_my);
    if (moved) {
        g_tip_mx = mx;
        g_tip_my = my;
        g_tip_clicked = false;
        g_tip_rest_since = now;
        g_tip_hover_btn = hit;
        if (!g_tip_shown_btn.empty()) {
            g_tip_shown_btn.clear();
            g_tip_shown_text.clear();
            g_dirty = true;
        }
        return;
    }
    if (hit != g_tip_hover_btn) {
        g_tip_hover_btn = hit;
        g_tip_rest_since = now;
        if (!g_tip_shown_btn.empty()) {
            g_tip_shown_btn.clear();
            g_tip_shown_text.clear();
            g_dirty = true;
        }
        return;
    }
    const double delay = (g_settings_tooltips_fix &&
                          (is_setting_tip(g_tip_hover_btn) || is_rivals_tip(g_tip_hover_btn) ||
                           is_mods_row_tip(g_tip_hover_btn) || is_mods_opt_tip(g_tip_hover_btn) ||
                           g_tip_hover_btn == "modsmem"))
                             ? kSettingTooltipDelay
                             : kTooltipDelay;
    if (!g_tip_hover_btn.empty() && !g_tip_clicked && g_tip_shown_btn.empty() &&
        (now - g_tip_rest_since >= delay)) {
        g_tip_shown_btn = g_tip_hover_btn;
        g_tip_shown_text = tooltip_for(g_tip_shown_btn);
        g_dirty = true;
    }
}

static void refresh_tooltip()
{
    if (!D.tip_win)
        return;
    auto hide_tip_lines = [&] {
        for (int i = 0; i < kTipMaxLines; i++)
            if (D.tip_lines[i])
                sui::set_visible(D.tip_lines[i], false);
    };
    auto hide_tip = [&] {
        hide_tip_lines();
        if (D.tip_bg)
            sui::set_visible(D.tip_bg, false);
        sui::set_visible(D.tip_win, false);
    };
    if (!g_tooltips_fix || g_dd_open || !g_dialog.open || !D.root || !sui::visible(D.root) || g_tip_shown_btn.empty() ||
        g_tip_shown_text.empty()) {
        hide_tip();
        return;
    }
    Win anchor = nullptr;
    if (g_tip_shown_btn == "modsmem") {
        anchor = D.mods_mem_lbl;
    } else if (auto it = g_named.find(g_tip_shown_btn); it != g_named.end()) {
        anchor = it->second;
    }
    if (!anchor || !sui::visible(anchor)) {
        g_tip_shown_btn.clear();
        g_tip_shown_text.clear();
        hide_tip();
        return;
    }
    const auto& sh = g_shell.shell;
    const float min_x = sh.x1 + 20.f;
    const float max_x = sh.x2 - 20.f;
    const float min_y = sh.y1 + 20.f;
    const float max_y = sh.y2 - 14.f;
    const float max_tw = std::min(680.f, std::max(320.f, max_x - min_x));
    auto show_tip_bg = [&](float tx, float ty, float tw, float th) {
        if (!D.tip_bg)
            return;
        sui::set_area(D.tip_bg, {tx + 4.f, ty + 4.f, tx + tw - 4.f, ty + th - 4.f});
        sui::bring_to_front(D.root, D.tip_bg);
        sui::set_visible(D.tip_bg, true);
    };
    Rect br = sui::area(anchor);
    float wrap_px = i18n::lang() == i18n::Lang::Ru ? 540.f : 580.f;
    bool want_multi = g_settings_tooltips_fix &&
                      (g_tip_shown_text.find('\n') != std::string::npos ||
                       tip_text_width(g_tip_shown_text) + 44.f > max_tw);
    std::vector<std::string> lines = want_multi ? tooltip_wrap::wrap(g_tip_shown_text, wrap_px, kTipMaxLines) : std::vector<std::string>{};
    if (lines.size() <= 1) {
        hide_tip_lines();
        float tw = std::min(max_tw, std::max(140.f, std::round(tip_text_width(g_tip_shown_text) + 44.f)));
        float th = 32.f;
        float tx = std::max(min_x, std::min(max_x - tw, (br.x1 + br.x2 - tw) * 0.5f));
        float ty = br.y1 - th - 6.f;
        if (ty < min_y)
            ty = br.y2 + 6.f;
        if (ty + th > max_y)
            ty = std::max(min_y, max_y - th);
        show_tip_bg(tx, ty, tw, th);
        sui::set_area(D.tip_win, {tx, ty, tx + tw, ty + th});
        sui::set_caption(D.tip_win, g_tip_shown_text);
        sui::bring_to_front(D.root, D.tip_win);
        sui::set_visible(D.tip_win, true);
        return;
    }
    float max_w = 0.f;
    for (const auto& ln : lines)
        max_w = std::max(max_w, tip_text_width(ln));
    float tw = std::min(max_tw, std::max(300.f, std::round(max_w + 68.f)));
    float th = 30.f + (float)lines.size() * 20.f;
    bool is_set = is_setting_tip(g_tip_shown_btn) || is_rivals_tip(g_tip_shown_btn) ||
                  is_mods_row_tip(g_tip_shown_btn) || is_mods_opt_tip(g_tip_shown_btn) ||
                  g_tip_shown_btn == "modsmem";
    float tx = is_set ? std::round(sh.x1 + (sh.w() - tw) * 0.5f)
                      : std::max(min_x, std::min(max_x - tw, (br.x1 + br.x2 - tw) * 0.5f));
    tx = std::max(min_x, std::min(max_x - tw, tx));
    float ty = br.y1 - th - 6.f;
    if (ty < g_shell.body.y1 + 24.f)
        ty = br.y2 + 6.f;
    if (ty + th > max_y)
        ty = std::max(min_y, max_y - th);
    show_tip_bg(tx, ty, tw, th);
    sui::set_area(D.tip_win, {tx, ty, tx + tw, ty + th});
    sui::set_caption(D.tip_win, "");
    for (int i = 0; i < kTipMaxLines; i++) {
        if (!D.tip_lines[i])
            continue;
        if (i < (int)lines.size()) {
            float x1 = 18.f;
            float x2 = std::min(tw - 18.f, x1 + tip_text_width(lines[i]) + 30.f);
            float y1 = 14.f + (float)i * 20.f;
            sui::set_area(D.tip_lines[i], {x1, y1, x2, y1 + 20.f});
            sui::set_label_color(D.tip_lines[i], (i == 0 && is_set) ? kGold : 0xFFF2F8FF);
            sui::set_caption(D.tip_lines[i], lines[i]);
            sui::set_visible(D.tip_lines[i], true);
        } else {
            sui::set_visible(D.tip_lines[i], false);
        }
    }
    sui::bring_to_front(D.root, D.tip_win);
    sui::set_visible(D.tip_win, true);
}

static void refresh_static_labels()
{
    if (!D.root)
        return;
    // Update static button/header labels on live language switch (BUG-1575) and anchor Report button to footer.x2
    // (preserving exact 210 px width in EN and widening dynamically in RU/HU/ES/ZH for coop_ui_privacy_i18n.py).
    std::string rcap = T("Report a problem");
    text(D.report_btn, rcap);
    if (D.report_btn) {
        float want_w = i18n::lang() == i18n::Lang::En
                           ? 210.f
                           : std::min(320.f, std::max(210.f, std::round(caption_width(rcap) + 72.f)));
        Rect rr = sui::area(D.report_btn);
        float rx2 = g_shell.footer.x2;
        float rx1 = rx2 - want_w;
        if (std::abs(rr.x1 - rx1) > 0.5f || std::abs(rr.x2 - rx2) > 0.5f) {
            rr.x1 = rx1;
            rr.x2 = rx2;
            sui::set_area(D.report_btn, rr);
        }
        if (D.version) {
            auto& vc = g_cache[D.version];
            float vx2 = rx1 - 12.f;
            if (std::abs(vc.box.x2 - vx2) > 0.5f) {
                vc.box.x2 = vx2;
                fit(D.version, vc);
            }
        }
    }
    text(D.tab_lobby, T("Lobby"));
    text(D.creations_btn, T("Creations"));
    text(D.mods_tab, T("Mods"));
    invalidate_mods_snap();
    text(D.mods_search_lbl, T("Search:"));
    text(D.mods_search_ph, T("Search mods..."));
    text(D.mods_rescan_btn, T("Rescan"));
    text(D.mods_copy_btn, T("Copy"));
    text(D.mods_folder_btn, T("Folder"));
    text(D.mods_back, A.role() != 0 ? T("< Lobby") : T("< Back"));
    text(D.browse_models_btn, T("Browse Models"));
    text(D.gal_back, T("< Lobby"));
    text(D.settings_btn, T("Settings"));
    text(D.space_btn, T("Space"));
    text(D.rivals_btn, T("Rivals"));
    text(D.send_btn, T("Send"));
    layout_chat_send_row();
    text(D.gal_search_lbl, T("Search:"));
    text(D.ask_btn, T("Ask the players for their reports"));
    text(D.rsend, T("Send"));
    text(D.rnosend, T("Don't send"));
    text(D.set_title, T("Session settings"));
    text(D.set_back, T("< Lobby"));
    text(D.space_title, T("Your galaxy together"));
    text(D.space_back, T("< Lobby"));
    text(D.rivals_title, T("Rivals & Race"));
    text(D.rivals_back, T("< Lobby"));
    text(D.stage_hdr, T("Stage"));
    text(D.back_btn, T("< Back"));
    text(D.lan_more, T("More >"));
    text(D.rec_more, T("More >"));
    text(D.name_ok, T("Continue"));
    text(D.host_btn, T("Host"));
    text(D.host_pw_lbl, T("Password"));
    text(D.join_btn, T("Join"));
    text(D.join_pw_lbl, T("Password"));
    if (auto it = g_named.find("rename"); it != g_named.end())
        text(it->second, T("Change name"));
    if (auto it = g_named.find("gohost"); it != g_named.end())
        text(it->second, T("Host a game"));
    if (auto it = g_named.find("gojoin"); it != g_named.end())
        text(it->second, T("Join a game"));
    for (const auto& sl : D.static_labels)
        if (sl.w && sl.text_fn)
            text(sl.w, sl.text_fn());
    if (g_menu_btn && in_menu())
        sui::set_caption(g_menu_btn, T("Co-op"));
}

static void refresh()
{
    g_pending = false;
    if (!g_ok || (g_hold_lobby_until > 0 && H->time_seconds() < g_hold_lobby_until))
        return;
    if (int r = A.role())
        g_step = r == 2 ? kStepJoin : kStepHost;
    if (!g_name_first_fix && g_step == kStepName)
        g_step = kStepChoose;
    ensure_menu_button();
    pause_menu_tick();
    if (g_dialog.open && !D.root) {
        build_dialog();
        g_lang_applied_rev = 0;
    }
    if (!D.root)
        return;
    g_dialog.refresh_name();
    if (g_lang_applied_rev != g_lang_rev + 1) {
        g_lang_applied_rev = g_lang_rev + 1;
        refresh_static_labels();
    }
    static uint32_t s_last_mode = 0;
    uint32_t cur_mode = A.mode ? A.mode() : 0u;
    if (cur_mode != s_last_mode) {
        s_last_mode = cur_mode;
        if (g_f9_stage_reraise_fix && g_dialog.open)
            g_dialog.raise = true;
    }
    const bool modal_yield =
        should_yield_to_native_modal(g_dialog.open, g_dialog.vote_auto, interactive_native_modal_up(), g_modal_yield_fix);
    void* cur_modal = game_modal();
    if (g_dialog.open && !modal_yield && cur_modal && cur_modal != g_last_raised_modal)
        g_dialog.raise = true;
    g_last_raised_modal = cur_modal;
    if (g_dialog.open && g_dialog.raise && !modal_yield) {
        g_dialog.raise = false;
        Win main = sui::main_window();
        if (Win p = sui::parent(D.root))
            if (p != main)
                sui::remove_child(p, D.root);
        if (sui::parent(D.root) != main)
            sui::add_child(main, D.root);
        // Set kFlagAlwaysInFront BEFORE bring_to_front so D.root moves past all front-layer siblings.
        sui::set_flag(D.root, sui::kFlagAlwaysInFront, true);
        sui::bring_to_front(main, D.root);
    }
    if (g_dialog.open && g_recenter_fix) {
        int prev_w = g_placed_w, prev_h = g_placed_h;
        place_window(D.root);
        if (prev_w != g_placed_w || prev_h != g_placed_h)
            refresh_static_labels();
    }
    const bool root_vis = g_dialog.open && H->time_seconds() >= g_aside_until && !g_shot_hide && !modal_yield;
    show(D.root, root_vis);
    sync_menu_offline_notice(root_vis);
    if (modal_yield) {
        close_dropdown();
        if (D.tip_bg)
            sui::set_visible(D.tip_bg, false);
        if (D.tip_win)
            sui::set_visible(D.tip_win, false);
    }
    if (g_shot_hide && D.root && !sui::visible(D.root))
        g_shot_hidden_applied = true;
    if (g_dd_want_close) {
        g_dd_want_close = false;
        if (g_dd_open)
            close_dropdown();
    }
    if (!g_dialog.open) {
        restore_hidden_menu_notice();
        close_dropdown();
        if (D.tip_bg)
            sui::set_visible(D.tip_bg, false);
        if (D.tip_win)
            sui::set_visible(D.tip_win, false);
        if (A.lan_scan)
            A.lan_scan(false);
        return;
    }
    apply_fade_shade(H->time_seconds());

    int role = A.role();
    bool lobby = role != 0;
    bool space = lobby && A.mode && A.mode() == modes::kSpace;
    bool rivals_on = rivals::enabled();
    if (!space)
        g_space_page = false;
    if (!lobby || !rivals_on)
        g_rivals_page = false;
    if (!lobby) {
        g_settings_page = false;
        g_creations_page = false;
    }
    bool mpage = g_mods_page && !g_space_page && !g_rivals_page && !g_settings_page && !g_creations_page;
    bool cpage = lobby && g_creations_page && !g_space_page && !g_rivals_page && !g_settings_page && !mpage;
    bool sett = lobby && g_settings_page && !g_space_page && !g_rivals_page && !cpage && !mpage;
    bool rpage = lobby && g_rivals_page && !g_space_page && !sett && !cpage && !mpage;
    bool spage = lobby && g_space_page && !mpage;
    bool lpage = lobby && !spage && !sett && !rpage && !cpage && !mpage;
    bool connect_view = !lobby && !mpage;
    if (g_dd_open && ((g_dd_mode == 1 && !sett) ||
                      ((g_dd_mode == 2 || g_dd_mode == 3) && (!in_menu() || !lpage)) ||
                      (g_dd_mode == 4 && !mpage)))
        close_dropdown();
    if (D.saves_btn && (!connect_view || g_step != kStepChoose || !in_menu()))
        show(D.saves_btn, false);
    if (D.share_more && !lpage)
        show(D.share_more, false);

    // Toggle Cosmic Glass cards & input field backings cleanly per active view
    const bool pw_on = net::g_fix.session_password;
    if (connect_view && g_step >= 0 && g_step < 4) {
        set_panel_rect(D.bg_connect_card, D.bg_connect_rects[g_step]);
        if (g_step == kStepHost || g_step == kStepJoin)
            set_rect(D.back_btn, D.back_btn_rects[g_step]);
    }
    show_panel(D.bg_connect_card, connect_view);
    show_panel(D.bg_name_input, connect_view && g_step == kStepName);
    show_panel(D.bg_port_input, connect_view && g_step == kStepHost);
    show_panel(D.bg_hostpw_input, connect_view && g_step == kStepHost && pw_on);
    show_panel(D.bg_addr_input, connect_view && g_step == kStepJoin);
    show_panel(D.bg_joinpw_input, connect_view && g_step == kStepJoin && pw_on);
    show_panel(D.bg_players_card, lpage);
    show_panel(D.bg_chat_card, lpage);
    show_panel(D.bg_chat_input, lpage);
    show_panel(D.bg_creation_card, lpage && g_shell.two_col);
    show_panel(D.bg_spot_frame, lpage && g_shell.two_col);
    show_panel(D.bg_actions_card, lpage);
    show_panel(D.bg_gal_card, cpage);
    show_panel(D.bg_gal_search, cpage);
    show_panel(D.bg_set_card, sett);
    show_panel(D.bg_space_card, spage);
    show_panel(D.bg_rivals_card, rpage);
    show_panel(D.bg_mods_card, mpage);
    show_panel(D.bg_mods_search, mpage);
    show_panel(D.bg_mods_detail, mpage);
    if (!mpage)
        show_panel(D.bg_mods_opts_div, false);
    if (!lpage) {
        for (int i = 0; i < 4; i++)
            show_panel(D.row_swatch[i], false);
        show_panel(D.spot_thumb, false);
    }
    if (!cpage) {
        for (int i = 0; i < kGalMaxCards; i++)
            show_panel(D.gal_thumb[i], false);
    }

    for (Win w : D.page_name)
        show(w, connect_view && g_step == kStepName);
    for (Win w : D.page_choose)
        show(w, connect_view && g_step == kStepChoose);
    for (Win w : D.page_host)
        show(w, connect_view && g_step == kStepHost);
    for (Win w : D.page_join)
        show(w, connect_view && g_step == kStepJoin);
    show(D.back_btn, connect_view && (g_step == kStepHost || g_step == kStepJoin));
    show(D.status, connect_view);
    if (!connect_view)
        show(D.update_btn, false);
    for (Win w : D.page_lobby)
        show(w, lpage);
    if (lpage && !g_shell.two_col) {
        show(D.chat_hdr, false);
        show(D.spot_hdr, false);
    }
    for (Win w : D.page_creations)
        show(w, cpage);
    for (Win w : D.page_settings)
        show(w, sett);
    for (Win w : D.page_space)
        show(w, spage);
    for (Win w : D.page_rivals)
        show(w, rpage);
    for (Win w : D.page_mods)
        show(w, mpage);
    if (!lpage) {
        show(D.chat_up, false);
        show(D.chat_down, false);
    }

    // Code P2-3: rebuild ModsSnapshot every refresh while viewing Mods tab; throttle to 1.0 s on other tabs
    // so Lobby/Chat 0.25 s ticks do not lock modsdk::g_mu needlessly just to update the header count badge.
    {
        const double now_s = H ? H->time_seconds() : 0.0;
        if (mpage || !g_mods_snap_have || (now_s - g_mods_snap_at) >= 1.0) {
            g_mods_snap = query_mods_snapshot();
            g_mods_snap_at = now_s;
            g_mods_snap_have = true;
        }
    }

    // ---- Top Header Navigation Tabs (6-tab bar in session; Mods entry also accessible on Connect per U1) ----
    {
        const bool rivals_base = active_base_is_rivals();
        int changed = 0;
        for (int i = 0; i < settings::kCount; i++)
            changed += !(setting_masked_by_rivals(i) || setting_stage_is_rivals(i)) &&
                       settings::get((settings::Id)i) != active_setting_default(i, rivals_base);
        char sb[80];
        if (changed && g_layout_fix)
            snprintf(sb, sizeof sb, T("Settings (%d)"), changed);
        else if (changed)
            snprintf(sb, sizeof sb, T("Settings (%d changed)"), changed);
        else
            snprintf(sb, sizeof sb, "%s", T("Settings"));

        // Visual P1-8: surface active mod mismatches distinctly as "Mods (N!)" with alert color.
        char mb[80];
        const bool mods_alert = g_mods_snap.issue_count > 0;
        if (mods_alert)
            snprintf(mb, sizeof mb, T("Mods (%d!)"), g_mods_snap.issue_count);
        else if (!g_mods_snap.entries.empty())
            snprintf(mb, sizeof mb, T("Mods (%d)"), (int)g_mods_snap.entries.size());
        else
            snprintf(mb, sizeof mb, "%s", T("Mods"));

        const bool in_rivals_stage = rivals::valid_stage(rivals::current_stage()) && rivals::active_in_stage();
        const std::array<std::string, mods_layout::kHeaderTabCount> tab_caps = {
            T("Lobby"), T("Creations"), mb, sb, in_rivals_stage ? T("Race") : T("Rivals"), T("Space")};
        const std::array<bool, mods_layout::kHeaderTabCount> vis_mask =
            lobby ? std::array<bool, mods_layout::kHeaderTabCount>{true, true, true, true, rivals_on, space}
                  : std::array<bool, mods_layout::kHeaderTabCount>{false, false, true, false, false, false};
        const int hdr_pad = i18n::lang() == i18n::Lang::En ? 52 : 56;
        const auto hfit = mods_layout::verify_header_tabs_fit(g_shell, tab_caps, hdr_pad, vis_mask, true);

        const Win tab_wins[mods_layout::kHeaderTabCount] = {
            D.tab_lobby, D.creations_btn, D.mods_tab, D.settings_btn, D.rivals_btn, D.space_btn};
        const bool tab_active[mods_layout::kHeaderTabCount] = {lpage, cpage, mpage, sett, rpage, spage};
        for (int i = 0; i < mods_layout::kHeaderTabCount; i++) {
            if (!tab_wins[i])
                continue;
            show(tab_wins[i], hfit.tab_visible[(size_t)i]);
            if (!hfit.tab_visible[(size_t)i])
                continue;
            text(tab_wins[i], hfit.effective_captions[(size_t)i]);
            set_rect(tab_wins[i], to_sui_rect(hfit.tab_rects[(size_t)i]));
            if (i == 2 && mods_alert) {
                // P1-7 / VIS-B-20: WCAG AAA (>= 8:1) contrast on active Mods (N!) alert tab via rich crimson pill + bright warm text.
                ui_theme::style_button(tab_wins[i], ui_theme::BtnStyle::Red);
                if (tab_active[i])
                    sui::set_button_colors(tab_wins[i], 0xFFFFF2EAu, 0xFFFFFFFFu, 0xFFFFDEC9u, 0xFF8A9AB0u);
            } else {
                ui_theme::style_button(tab_wins[i],
                                       tab_active[i] ? ui_theme::BtnStyle::TabOn : ui_theme::BtnStyle::TabOff);
            }
        }

        std::string sub_txt = mpage   ? T("CO-OP: MODS")
                              : spage ? T("CO-OP: SPACE")
                              : rpage ? T("CO-OP: RIVALS")
                              : sett  ? T("CO-OP: SETTINGS")
                              : cpage ? T("CO-OP: CREATIONS")
                              : lobby ? T("CO-OP: LOBBY")
                                      : T("CO-OP");
        std::string sub_short = mpage   ? T("Mods")
                                : spage ? T("Space")
                                : rpage ? T("Rivals")
                                : sett  ? T("Settings")
                                : cpage ? T("Creations")
                                : lobby ? T("Lobby")
                                        : T("CO-OP");
        if (!hfit.subtitle_visible) {
            show(D.subtitle, false);
        } else {
            show(D.subtitle, true);
            // VIS-B-25: fall back to section name (e.g. "Lobby" / "Лобби") before bare "CO-OP".
            if (text_width(sub_txt) > hfit.sub_avail)
                sub_txt = sub_short;
            if (text_width(sub_txt) > hfit.sub_avail)
                sub_txt = T("CO-OP");
            sub_txt = trim_left_label(std::move(sub_txt), hfit.sub_avail);
            set_rect(D.subtitle, to_sui_rect(hfit.subtitle_rect));
            text(D.subtitle, sub_txt);
        }
    }

    if (A.version_line)
        text(D.version, format_footer_version(A.version_line()));
    if (A.lan_scan)
        A.lan_scan(!lobby);
    if (mpage)
        refresh_mods();
    else if (spage)
        refresh_space();
    else if (rpage)
        refresh_rivals();
    else if (cpage)
        refresh_creations();
    else if (sett)
        refresh_settings();
    else if (lobby) {
        refresh_lobby();
        g_locked_click.mark_vote_shown();
    } else
        refresh_connect();
    refresh_tooltip();
    if (!g_nudges.empty())
        apply_test_nudges();
}

static void refresh_task(void*) { refresh(); }

void init(const SkHost* host, SkMod* mod, Api api)
{
    H = host;
    M = mod;
    A = std::move(api);
    g_ok = sui::init(H, M);
    std::string lang = load_str("ui", "lang", "auto");
    set_lang(lang);
    g_hide_ip = load_str("ui", "hide_ip", "0") == "1";
    g_glass_opacity = std::clamp(std::atoi(load_str("ui", "glass_opacity", "1").c_str()), 0, 2);
    g_ui_anim = load_str("ui", "animations", "1") != "0";
    g_dialog.vote_auto = false;
    if (g_ok) {
        sui::set_state_provider(debug_state);
        sui::register_commands();
    }
    bool chosen = load_str("ui", "name_chosen", "0") == "1";
    g_step = g_name_first_fix && !chosen && (A.name().empty() || A.name() == "Player") ? kStepName : kStepChoose;
}

void first_start()
{
    g_step = kStepName;
    g_settings_page = g_space_page = g_rivals_page = g_creations_page = g_mods_page = false;
    g_mods_view.reset();
    g_dialog.name_pending = true;
    set_status("", kYellow);
}

void open(bool on)
{
    if (g_dialog.request(on)) {
        if (on) {
            invalidate_mods_snap();
            g_fade.start(H ? H->time_seconds() : 0.0, g_ui_anim);
        } else {
            g_fade.snap();
            g_mods_compact_opts = false;
            g_locked_click.cancel_dialog();
            g_locked_edit_ctl.cancel_dialog();
            g_chat_wrap.reset();
            g_chat_scroll = 0;
            tooltip_clear();
        }
    }
    g_dirty = true;
}

void open_for_vote()
{
    vote_changed();
    g_settings_page = false;
    g_space_page = false;
    g_rivals_page = false;
    g_creations_page = false;
    g_mods_page = false;
    if (g_dialog.request(true, true))
        g_fade.start(H ? H->time_seconds() : 0.0, g_ui_anim);
    g_dirty = true;
}

void on_history_visible(bool up)
{
    if (g_history_yield.should_close_dialog(up, g_dialog.open, g_modal_yield_fix))
        open(false);
}

bool hide_ip() { return g_hide_ip; }
bool mask_ip_now() { return g_hide_ip_fix && (g_hide_ip || g_dialog.vote_auto); }

void set_hide_ip(bool on)
{
    g_hide_ip = on;
    save_str("ui", "hide_ip", on ? "1" : "0");
    if (mask_ip_now()) {
        if (!g_status.empty())
            g_status = i18n::redact_ip_error(g_status, g_join_addr);
        if (!g_join_line.empty())
            g_join_line = i18n::redact_ip_error(g_join_line, g_join_addr);
    }
    if (D.addr_edit)
        sui::set_edit_password(D.addr_edit, mask_ip_now());
    if (D.address && A.host_address)
        text(D.address, format_address_line(A.role() == 1, A.host_address(), std::max(360.f, D.lob_players_w)));
    g_dirty = true;
}

bool is_open() { return g_dialog.open; }

void test_reset()
{
    g_locked_click.cancel_dialog();
    g_locked_edit_ctl.cancel_dialog();
    g_history_yield.reset();
    g_hold_lobby_until = 0;
    g_settings_page = false;
    g_space_page = false;
    g_rivals_page = false;
    g_creations_page = false;
    g_mods_page = false;
    g_mods_view.reset();
    g_mods_opt_page = 0;
    g_mods_opt_page_mod_id.clear();
    g_mods_compact_opts = false;
    g_mods_status.clear();
    g_mods_status_until = 0.0;
    invalidate_mods_snap();
    g_mods_total = 0;
    g_rivals_first = 0;
    g_gal_first = 0;
    g_set_tab = ui_layout::kSetTabAll;
    g_fade.snap();
    g_shot_hide = false;
    g_shot_hidden_applied = false;
    g_shot_tag.clear();
    g_shot_caption.clear();
    g_chat_wrap.reset();
    g_chat_scroll = 0;
    g_set_line.clear();
    g_gal_status.clear();
    tooltip_clear();
    g_tip_clicked = false;
    if (D.host_pw_edit)
        sui::set_edit_text(D.host_pw_edit, "");
    if (D.join_pw_edit)
        sui::set_edit_text(D.join_pw_edit, "");
    if (D.gal_search)
        sui::set_edit_text(D.gal_search, "");
    if (D.mods_search)
        sui::set_edit_text(D.mods_search, "");
    open(false);
}

void open_lobby()
{
    g_settings_page = false;
    g_space_page = false;
    g_rivals_page = false;
    g_creations_page = false;
    g_mods_page = false;
    open(true);
}

bool step_aside(int x, int y, double secs)
{
    if (!g_dialog.open || !D.root || !sui::visible(D.root))
        return false;
    Rect r = sui::screen_rect(D.root);
    if (x < r.x1 || x >= r.x2 || y < r.y1 || y >= r.y2)
        return false;
    sui::set_visible(D.root, false);
    g_cache[D.root].vis = 0;
    restore_hidden_menu_notice();
    g_aside_until = H->time_seconds() + secs;
    g_dirty = true;
    return true;
}
int input_lock_now() { return input_lock(); }
bool game_modal_up() { return game_modal() != nullptr; }

// BUG-1591: swallow VK_ESCAPE while the F9 co-op window is open (and no native game modal is on top) so Escape
// closes only the F9 window instead of also opening Spore's native Pause Menu underneath.
static bool on_window_key(int vk, bool down)
{
    if (!g_esc_close_fix || !down || vk != VK_ESCAPE || !g_dialog.open || g_esc_close_pending || game_modal())
        return false;
    g_esc_close_pending = true;
    return true;
}

// Intercept mouse wheel while F9 Cosmic Glass menu is open so scrolling pages/chat never zooms the 3D camera behind it.
static bool on_window_wheel(int delta, uint16_t)
{
    if (!g_dialog.open || !D.root || !sui::visible(D.root) || game_modal())
        return false;
    if (delta != 0)
        g_wheel_accum = g_wheel_accum + delta;
    return true;
}

void tick()
{
    if (!g_ok)
        return;
    mouse::install((HWND)H->game_window());
    mouse::set_key_handler(on_window_key);
    mouse::set_ui_wheel_handler(on_window_wheel);
    if (g_esc_close_pending) {
        g_esc_close_pending = false;
        if (g_dd_open) {
            g_dd_want_close = true;
            g_dirty = true;
        } else {
            open(false);
        }
    }
    if (g_wheel_accum != 0) {
        int acc = g_wheel_accum;
        g_wheel_accum = 0;
        if (g_dialog.open && !g_dd_open && (A.role() != 0 || g_mods_page)) {
            const int step = acc > 0 ? -1 : 1; // wheel up -> previous page / older chat
            if (g_mods_page) {
                // VIS-B-17: when compact Inspector is open, wheel steps option pages instead of scrolling hidden list!
                if (g_mods_compact_opts)
                    g_mods_opt_page = std::max(0, g_mods_opt_page + step);
                else
                    g_mods_view.wheel(acc, g_mods_total, std::max(1, g_mods_per_page));
            } else if (g_creations_page) {
                const int per = std::max(1, g_shell.gal_per_page);
                g_gal_first = ui_layout::clamp_page_first(g_gal_first + step * per, g_gal_total, per);
            } else if (g_settings_page) {
                g_set_first = ui_layout::clamp_page_first(g_set_first + step * kSetRows, g_set_total, kSetRows);
            } else if (g_space_page) {
                g_space_first = ui_layout::clamp_page_first(g_space_first + step * kSpaceRows, g_space_total, kSpaceRows);
            } else if (g_rivals_page) {
                g_rivals_first = ui_layout::clamp_page_first(g_rivals_first + step * kRivalsRows, g_rivals_total, kRivalsRows);
            } else {
                g_chat_scroll = std::max(0, g_chat_scroll - step * 2);
            }
            g_dirty = true;
        }
    }
    static uint32_t s_f9_seen = mouse::key_presses(VK_F9);
    bool f9_press = mouse::key_pressed(VK_F9, s_f9_seen);
    bool f9 = mouse::g_window_input ? f9_press : (GetAsyncKeyState(VK_F9) & 0x8000) != 0;
    if (f9 && (mouse::g_window_input || !g_f9_down))
        open(!g_dialog.open);
    g_f9_down = f9;
    if (g_menu_drop_fix && g_menu_btn && !in_menu())
        g_menu_btn = g_menu_parent = nullptr;
    HWND gw = (HWND)H->game_window();
    mouse::install(gw);
    uint32_t nclicks = mouse::clicks();
    bool lb = mouse::g_fix ? nclicks != g_lb_seen : (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    g_lb_seen = nclicks;
    locked_click_tick(mouse::g_fix && lb);
    locked_edit_tick(mouse::g_fix && lb);
    if (mouse::g_fix)
        g_lb_down = false;
    if (lb && !g_lb_down && gw && g_menu_btn && !g_dialog.open && !g_skip_since &&
        (!g_menu_drop_fix || world::menu_intro_playing()) && sui::visible(g_menu_btn) &&
        world::menu_intro_playing()) {
        POINT c{};
        int cx = 0, cy = 0;
        Rect r = sui::screen_rect(g_menu_btn);
        mouse::last_click(cx, cy);
        bool at = mouse::g_fix ? (c = POINT{cx, cy}, true) : GetCursorPos(&c) && ScreenToClient(gw, &c);
        if (at && c.x >= r.x1 && c.x < r.x2 && c.y >= r.y1 && c.y < r.y2) {
            H->log(M, SK_INFO, "ui: Co-op clicked during the menu intro: Escape skips it, then the window opens");
            LPARAM lp = 1 | (MapVirtualKeyW(VK_ESCAPE, MAPVK_VK_TO_VSC) << 16);
            PostMessageW(gw, WM_KEYDOWN, VK_ESCAPE, lp);
            PostMessageW(gw, WM_KEYUP, VK_ESCAPE, lp | 0xC0000000);
            g_skip_since = H->time_seconds();
        }
    }
    g_lb_down = lb;
    if (g_skip_since) {
        double t = H->time_seconds();
        if (world::menu_intro_playing())
            g_intro_over = 0;
        else if (!g_intro_over)
            g_intro_over = t;
        if (g_intro_over && t - g_intro_over >= 3.0) {
            g_skip_since = g_intro_over = 0;
            if (A.mode && A.mode() == modes::kMenu)
                open(true);
        } else if (t - g_skip_since > 20) {
            g_skip_since = g_intro_over = 0;
        }
    }
    double now = H->time_seconds();
    // P1-2: Never mutate UTFWin or walk the window tree inside Present().
    // Perform only O(1) read-only checks on the cached offline-notice handle (verified by exact
    // vtable identity against heap reuse) or on main's child-list endpoints so all sui::set_visible()
    // calls execute strictly inside refresh_task (run_outside_frame) without idle 12.5 Hz polling.
    if (g_dialog.open && D.root && sui::visible(D.root) && in_menu()) {
        if (g_hidden_menu_notice) {
            if (!skg::readable(g_hidden_menu_notice, 4) ||
                *(const uintptr_t*)g_hidden_menu_notice != g_hidden_menu_notice_vt ||
                !gamefixes::modal_alive(g_hidden_menu_notice) ||
                sui::control_id(g_hidden_menu_notice) != kNativeConfirmBoxId ||
                sui::visible(g_hidden_menu_notice))
                g_dirty = true;
        } else {
            Win main = sui::main_window();
            if (main && skg::readable(main, 0x40)) {
                const uintptr_t head = skg::field<uintptr_t>(main, 0x38);
                const uintptr_t tail = skg::field<uintptr_t>(main, 0x3C);
                if (head != g_menu_main_head || tail != g_menu_main_tail)
                    g_dirty = true;
            }
        }
    }
    tooltip_tick(now, mouse::g_fix && lb);
    shot_hide_tick(now);
    report_tick(now);
    if (g_status_until > 0 && now >= g_status_until) {
        g_status.clear();
        g_status_until = 0;
        g_dirty = true;
    }
    if (g_mods_status_until > 0 && now >= g_mods_status_until) {
        g_mods_status.clear();
        g_mods_status_until = 0;
        g_dirty = true;
    }
    double period = (g_dialog.open && g_fade.active) ? 0.016 : (g_dialog.open ? 0.25 : 1.0);
    if (!g_pending && (g_dirty || now - g_last_refresh >= period)) {
        g_pending = true;
        g_dirty = false;
        g_last_refresh = now;
        H->run_outside_frame(refresh_task, nullptr);
    }
}

void shutdown()
{
    g_locked_click.cancel_dialog();
    g_locked_edit_ctl.cancel_dialog();
    g_history_yield.reset();
    mouse::set_key_handler(nullptr);
    mouse::set_ui_wheel_handler(nullptr);
    g_wheel_accum = 0;
    g_esc_close_pending = false;
    g_shot_hide = false;
    g_shot_hidden_applied = false;
    g_shot_tag.clear();
    g_shot_caption.clear();
    g_chat_wrap.reset();
    g_chat_scroll = 0;
    g_set_line.clear();
    g_gal_status.clear();
    tooltip_clear();
    close_dropdown();
    restore_hidden_menu_notice();
    g_last_raised_modal = nullptr;
    g_mods_compact_opts = false;
    g_mods_opt_page = 0;
    g_mods_opt_page_mod_id.clear();
    g_mods_status.clear();
    g_mods_status_until = 0.0;
    invalidate_mods_snap();
    if (D.tip_bg)
        sui::set_visible(D.tip_bg, false);
    if (D.tip_win)
        sui::set_visible(D.tip_win, false);
    if (D.root)
        sui::set_visible(D.root, false);
    release_dialog_thumbs();
    ui_theme::shutdown();
    if (g_ok)
        if (Win pm = pause_menu())
            if (Win mine = sui::find(pm, kIdPauseReport))
                sui::set_visible(mine, false);
    if (g_menu_btn && (!g_menu_drop_fix || in_menu()))
        sui::set_visible(g_menu_btn, false);
}

std::string debug_state()
{
    static const char* const steps[] = {"name", "choose", "host", "join"};
    std::string s = "open=" + std::to_string(g_dialog.open) + " page=" +
                    (g_mods_page       ? "mods"
                     : !A.role()       ? "connect"
                     : g_space_page    ? "space"
                     : g_rivals_page   ? "rivals"
                     : g_creations_page ? "creations"
                     : g_settings_page ? "settings"
                                       : "lobby") +
                    " step=" + steps[g_step & 3] +
                    " menu_button=" + (g_menu_btn ? "yes" : "no") + " in_menu=" + (in_menu() ? "1" : "0") +
                    " input_lock=" + std::to_string(input_lock()) + " modal=" + (game_modal() ? "1" : "0") +
                    " modal_seen=" + std::to_string(g_modal_seen) + " locked_clicks=" + std::to_string(g_locked_click.locked_clicks) +
                    " locked_pending=" + (g_locked_click.has_pending() ? "1" : "0") +
                    " locked_native=" + std::to_string(g_locked_click.locked_native) +
                    " locked_typed=" + std::to_string(g_locked_edit_ctl.locked_typed) +
                    " share_enabled=" + (D.share_btn && (sui::flags(D.share_btn) & sui::kFlagEnabled) ? "1" : "0") +
                    " vote_rejected=" + std::to_string(A.vote_rejected_count ? A.vote_rejected_count() : 0u) +
                    " tooltip_btn=" + (g_tip_shown_btn.empty() ? std::string("none") : g_tip_shown_btn) + "\n";
    char b[256];
    int sw = 0, sh = 0;
    H->screen_size(&sw, &sh);
    snprintf(b, sizeof b, "screen %d %d\n", sw, sh);
    s += b;
    if (D.root) { // Report Cosmic Glass shell rect as `window` (ui_golden crops shell; dropdown outside-click uses it)
        Rect r = sui::screen_rect(D.bg_shell ? D.bg_shell : D.root);
        snprintf(b, sizeof b, "window %.0f %.0f %.0f %.0f %d\n", r.x1, r.y1, r.x2, r.y2, (int)sui::visible(D.root));
        s += b;
        std::vector<std::pair<std::string, Win>> areas = {
            {"session", D.session}, {"hostaddr", D.address}, {"version", D.version}, {"lanhdr", D.lan_hdr},
            {"statusline", D.status}, {"world", D.world}, {"creationline", D.creation}, {"creationupline", D.creation_up},
            {"setline", D.set_line}, {"meline", D.me_line}, {"hosthint", D.host_hint}, {"modsmem", D.mods_mem_lbl}};
        for (int i = 0; i < 4; i++)
            areas.push_back({"ping" + std::to_string(i), D.row_ping[i]});
        for (int i = 0; i < kMaxChatLines; i++)
            areas.push_back({"chatline" + std::to_string(i), D.chat_lines[i]});
        for (auto& [nm, w] : areas)
            if (w) {
                Rect a = sui::screen_rect(w);
                snprintf(b, sizeof b, "area %s %.0f %.0f %.0f %.0f %d\n", nm.c_str(), a.x1, a.y1, a.x2, a.y2,
                         (int)sui::visible(w));
                s += b;
            }
    }
    if (g_menu_btn && in_menu()) {
        Rect r = sui::screen_rect(g_menu_btn);
        snprintf(b, sizeof b, "menu %.0f %.0f %.0f %.0f %d '%s'\n", r.x1, r.y1, r.x2, r.y2,
                 (int)sui::visible(g_menu_btn), sui::caption(g_menu_btn).c_str());
        s += b;
    }
    for (auto& [name, w] : g_named) {
        Rect r = sui::screen_rect(w);
        bool vis = sui::visible(w) && D.root && sui::visible(D.root);
        std::string cap;
        if (name == "hostpw" || name == "joinpw")
            cap.assign(sui::edit_text(w).size(), '*');
        else if (name == "address")
            cap = mask_addr_text(sui::edit_text(w));
        else if (name == "name" || name == "port" || name == "chatedit" || name == "galsearch" ||
                 name == "modssearch")
            cap = sui::edit_text(w);
        else if (name.rfind("galcard", 0) == 0) {
            int idx = atoi(name.c_str() + 7);
            if (idx >= 0 && idx < kGalMaxCards && D.gal_slot_valid[idx])
                cap = D.gal_slot_item[idx].world_default ? std::string(T("World's own")) : D.gal_slot_item[idx].name;
        } else if (name.rfind("modsel", 0) == 0) {
            int idx = atoi(name.c_str() + 6);
            if (idx >= 0 && idx < mods_layout::kMaxRows)
                cap = g_mods_row_id[idx];
        } else
            cap = sui::caption(w);
        snprintf(b, sizeof b, "%s %.0f %.0f %.0f %.0f %d '%s'\n", name.c_str(), r.x1, r.y1, r.x2, r.y2, (int)vis,
                 cap.c_str());
        s += b;
    }
    if (D.tip_win) {
        Rect tr = sui::screen_rect(D.tip_win);
        bool tvis = sui::visible(D.tip_win) && D.root && sui::visible(D.root);
        snprintf(b, sizeof b, "tooltip %.0f %.0f %.0f %.0f %d '", tr.x1, tr.y1, tr.x2, tr.y2, (int)tvis);
        s += b;
        if (tvis)
            s += tooltip_wrap::single_line(g_tip_shown_text);
        s += "'\n";
    }
    if (A.recent_servers) {
        auto recs = A.recent_servers();
        for (size_t i = 0; i < recs.size(); i++)
            s += "recent " + std::to_string(i) + " '" + mask_addr_text(recs[i]) + "'\n";
    }
    for (int i = 0; i < 4; i++)
        if (D.row_name[i] && sui::visible(D.row_name[i]))
            s += "row " + std::to_string(i) + " '" + sui::caption(D.row_name[i]) + "' '" + sui::caption(D.row_color[i]) +
                 "' '" + sui::caption(D.row_stage[i]) +
                 "' '" + sui::caption(D.row_ping[i]) + "' '" + sui::caption(D.row_ready[i]) + "'\n";
    {
        auto rows = A.players ? A.players() : std::vector<PlayerRow>{};
        for (size_t i = 0; i < rows.size() && i < 4; i++) {
            char cb[96];
            snprintf(cb, sizeof cb, "rowcolor %u id=%u argb=%08X\n", (unsigned)i, (unsigned)rows[i].id, rows[i].color);
            s += cb;
        }
    }
    for (int i = 0; i < kMaxChatLines; i++)
        if (D.chat_lines[i] && !sui::caption(D.chat_lines[i]).empty())
            s += "chat '" + sui::caption(D.chat_lines[i]) + "'\n";
    if (D.session)
        s += "session '" + sui::caption(D.session) + "'\n";
    if (D.world) {
        std::string wl = (!g_dialog.open && A.world_line) ? A.world_line() : sui::caption(D.world);
        if (!g_dialog.open && wl.empty())
            wl = g_status;
        s += "world '" + wl + "'\n";
    }
    if (D.creation)
        s += "creation '" + sui::caption(D.creation) + "'\n";
    if (D.lan_hdr)
        s += "lan '" + sui::caption(D.lan_hdr) + "'\n";
    std::string dbg_status = mask_ip_now() ? i18n::redact_ip_error(g_status, g_join_addr) : g_status;
    std::string dbg_join = mask_ip_now() ? i18n::redact_ip_error(g_join_line, g_join_addr) : g_join_line;
    s += "status '" + dbg_status + "'\n";
    s += "joinline '" + dbg_join + "'\n";
    if (g_creations_page) {
        s += "galpage cat=" + std::to_string(g_gal_cat) + " sub=" + std::to_string(g_gal_sub) +
             " first=" + std::to_string(g_gal_first) + " total=" + std::to_string(g_gal_total) + "\n";
    }
    s += "spage first=" + std::to_string(g_space_first) + " rows=" + std::to_string(kSpaceRows) + "\n";
    if (g_space_page) {
        for (int i = 0; i < kSpaceRows; i++)
            if (D.space_text[i] && sui::visible(D.space_text[i]))
                s += "srow " + std::to_string(i) + " '" + sui::caption(D.space_text[i]) + "' '" +
                     (D.space_button[i] && sui::visible(D.space_button[i]) ? sui::caption(D.space_button[i]) : "") +
                     "'\n";
    }
    s += "rpage first=" + std::to_string(g_rivals_first) + " rows=" + std::to_string(kRivalsRows) + "\n";
    if (g_rivals_page) {
        for (int i = 0; i < kRivalsRows; i++)
            if (D.rivals_text[i] && sui::visible(D.rivals_text[i]))
                s += "rrow " + std::to_string(i) + " '" + sui::caption(D.rivals_text[i]) + "' '" +
                     (D.rivals_button[i] && sui::visible(D.rivals_button[i]) ? sui::caption(D.rivals_button[i]) : "") +
                     "'\n";
    }
    if (g_mods_page) {
        s += "modsfilter " + std::to_string((int)g_mods_view.filter) + " first=" + std::to_string(g_mods_view.first_idx) +
             " total=" + std::to_string(g_mods_total) + " per=" + std::to_string(g_mods_per_page) +
             " sel='" + g_mods_sel_id + "' policy=" + std::to_string(g_mods_snap.mismatch_policy) + "\n";
        if (D.mods_mem_lbl) {
            char mb[256];
            snprintf(mb, sizeof mb, "modsmem '%s' used=%d limit=%d free=%d laa=%d sev=%d\n",
                     sui::caption(D.mods_mem_lbl).c_str(), g_mods_snap.mem.used_mb, g_mods_snap.mem.limit_mb,
                     g_mods_snap.mem.free_mb, g_mods_snap.mem.laa_enabled ? 1 : 0, g_mods_snap.mem.severity);
            s += mb;
        }
        for (int i = 0; i < mods_layout::kMaxRows; i++) {
            if (D.mods_name[i] && sui::visible(D.mods_name[i])) {
                s += "modrow " + std::to_string(i) + " '" + g_mods_row_id[i] + "' '" + sui::caption(D.mods_name[i]) +
                     "' '" + (D.mods_badge[i] ? sui::caption(D.mods_badge[i]) : "") + "' '" +
                     (D.mods_act_btn[i] && sui::visible(D.mods_act_btn[i]) ? sui::caption(D.mods_act_btn[i]) : "") +
                     "' enabled=" + (g_mods_row_enabled[i] ? "1" : "0") +
                     " status=" + std::to_string(g_mods_row_status[i]) + "\n";
            }
        }
        for (int p = 0; p < mods_layout::kMaxDetailPeers; p++) {
            if (D.mods_peers[p] && sui::visible(D.mods_peers[p]))
                s += "modpeer " + std::to_string(p) + " '" + sui::caption(D.mods_peers[p]) + "'\n";
        }
        for (int k = 0; k < mods_layout::kMaxDetailOpts && k < (int)g_mods_sel_opts.size(); k++) {
            if (D.mods_opt_btn[k] && sui::visible(D.mods_opt_btn[k])) {
                const bool is_int = (g_mods_sel_opts[(size_t)k].kind == mods_layout::kOptIntRange);
                const std::string val_cap = (is_int && D.mods_opt_val[k] && sui::visible(D.mods_opt_val[k]))
                                                ? sui::caption(D.mods_opt_val[k])
                                                : sui::caption(D.mods_opt_btn[k]);
                s += "modoptrow " + std::to_string(k) + " '" + g_mods_sel_opts[(size_t)k].key + "' '" +
                     (D.mods_opt_lbl[k] ? sui::caption(D.mods_opt_lbl[k]) : "") + "' '" + val_cap + "' en=" +
                     ((sui::flags(D.mods_opt_btn[k]) & sui::kFlagEnabled) ? "1" : "0") + "\n";
            }
        }
    }
    if (D.address)
        s += "hostaddr '" + sui::caption(D.address) + "'\n";
    s += "privacy hide_ip=" + std::string(g_hide_ip ? "1" : "0") + " vote_auto=" + (g_dialog.vote_auto ? "1" : "0") +
         " lang=" + i18n::lang_code(i18n::lang()) + " glass_opacity=" + std::to_string(g_glass_opacity) +
         " animations=" + (g_ui_anim ? "1" : "0") + "\n";
    for (int i = 0; i < kSetRows; i++)
        if (D.set_id[i] >= 0 && D.set_btn[i] && sui::visible(D.set_btn[i])) {
            int id = D.set_id[i];
            if (is_local_setting(id)) {
                const char* key = "display.unknown";
                int val = 0;
                switch (id) {
                case kLocalFps: key = "display.frame_target"; val = A.frame_target ? A.frame_target() : 0; break;
                case kLocalBorderless: key = "display.borderless"; val = (A.borderless && A.borderless()) ? 1 : 0; break;
                case kLocalFov: key = "display.fov"; val = A.fov_step ? A.fov_step() : 0; break;
                case kLocalVsync: key = "display.vsync"; val = A.vsync ? A.vsync() : -1; break;
                case kLocalBgMode: key = "display.background_mode"; val = (A.background_mode && A.background_mode()) ? 1 : 0; break;
                case kLocalOpacity: key = "display.glass_opacity"; val = g_glass_opacity; break;
                case kLocalAnim: key = "display.animations"; val = g_ui_anim ? 1 : 0; break;
                case kLocalToasts: key = "display.toasts"; val = (A.toasts && A.toasts()) ? 1 : 0; break;
                case kLocalHud: key = "display.hud_overlay"; val = (A.hud_overlay && A.hud_overlay()) ? 1 : 0; break;
                case kLocalHideIp: key = "display.hide_ip"; val = g_hide_ip ? 1 : 0; break;
                case kLocalLang: key = "display.lang"; val = (int)i18n::lang(); break;
                case kLocalLibForeign: key = "client.library_foreign"; val = (A.library_foreign && A.library_foreign()) ? 1 : 0; break;
                case kLocalAutoLoad: key = "client.auto_load_world"; val = (A.auto_load_world && A.auto_load_world()) ? 1 : 0; break;
                case kLocalUpdCheck: key = "client.update_check"; val = (A.update_check && A.update_check()) ? 1 : 0; break;
                case kLocalSyncCheck: key = "client.sync_check"; val = A.sync_check ? A.sync_check() : 15; break;
                case kLocalRepShot: key = "client.report_shot"; val = (A.report_shot_enabled && A.report_shot_enabled()) ? 1 : 0; break;
                default: break;
                }
                s += "setting " + std::to_string(i) + " " + key + " " + std::to_string(val) + " " +
                     ((sui::flags(D.set_btn[i]) & sui::kFlagEnabled) ? "1" : "0") + " '" + sui::caption(D.set_tag[i]) +
                     "'\n";
            } else {
                s += "setting " + std::to_string(i) + " " + settings::kDefs[id].key + " " +
                     std::to_string(settings::get((settings::Id)id)) + " " +
                     ((sui::flags(D.set_btn[i]) & sui::kFlagEnabled) ? "1" : "0") + " '" + sui::caption(D.set_tag[i]) +
                     "'\n";
            }
        }
    if (D.set_line)
        s += "setline '" + sui::caption(D.set_line) + "'\n";
    if (Win pm = g_ok ? pause_menu() : nullptr) {
        if (Win mine = sui::find(pm, kIdPauseReport)) {
            Rect r = sui::screen_rect(mine);
            snprintf(b, sizeof b, "pausereport %.0f %.0f %.0f %.0f %d '%s' clicks=%u\n", r.x1, r.y1, r.x2, r.y2,
                     (int)shown_chain(mine), sui::caption(mine).c_str(), g_pause_clicks);
            s += b;
        }
        for (Win c : sui::children(pm)) // the game's own buttons (tests: no overlap with ours)
            if (sui::control_id(c) != kIdPauseReport && sui::as_button(c) && !sui::caption(c).empty() &&
                (sui::flags(c) & sui::kFlagVisible)) {
                Rect r = sui::screen_rect(c);
                snprintf(b, sizeof b, "pausebtn %.0f %.0f %.0f %.0f '%s'\n", r.x1, r.y1, r.x2, r.y2, sui::caption(c).c_str());
                s += b;
            }
    }
    return s;
}

uint32_t text_font() { return g_text_font; }
int glass_opacity() { return g_glass_opacity; }

bool russian() { return i18n::is_ru(); }

void set_russian(bool ru)
{
    i18n::set_lang(ru ? i18n::Lang::Ru : i18n::Lang::En, false);
    g_lang_rev++;
    g_chat_wrap.reset();
    g_chat_scroll = 0;
    g_set_line.clear();
    g_gal_status.clear();
    tooltip_clear();
    if (g_dd_open)
        g_dd_want_close = true;
    g_dirty = true;
}

bool set_lang(const std::string& code)
{
    i18n::Lang l = i18n::Lang::En;
    bool is_auto = false;
    if (!i18n::parse_lang(code, l, is_auto))
        return false;
    if (is_auto)
        l = i18n::lang_from_win_primary((uint16_t)PRIMARYLANGID(GetUserDefaultUILanguage()));
    i18n::set_lang(l, is_auto);
    g_lang_rev++;
    g_chat_wrap.reset();
    g_chat_scroll = 0;
    g_set_line.clear();
    g_gal_status.clear();
    tooltip_clear();
    if (g_dd_open)
        g_dd_want_close = true;
    g_dirty = true;
    return true;
}

std::string lang_code() { return i18n::lang_code(i18n::lang()); }

void set_test_color(uint32_t argb)
{
    g_test_color = argb;
    g_dirty = true;
}

void set_demo(const std::string& addr, const std::string& from, const std::string& to)
{
    g_demo_addr = addr;
    g_demo_from = from;
    g_demo_to = to;
    g_dirty = true;
}

std::string widgets_state()
{
    // every visible widget of the window (tests: layout checks): screen rect, kind (L label, B button), the width
    // the caption needs (caption_width) and the caption
    std::string s;
    if (!D.root || !sui::visible(D.root))
        return s;
    char b[512];
    for (auto& [w, c] : g_cache) {
        if (!sui::visible(w) || sui::parent(w) != D.root)
            continue;
        bool btn = g_btn_fn.count(w) != 0;
        std::string cap = sui::caption(w);
        Rect r = sui::screen_rect(w);
        snprintf(b, sizeof b, "widget %.0f %.0f %.0f %.0f %c %.0f '%s'\n", r.x1, r.y1, r.x2, r.y2, btn ? 'B' : 'L',
                 cap.empty() ? 0.f : caption_width(cap), cap.c_str());
        s += b;
    }
    return s;
}

std::string test_nudge(const std::string& name, float dx, float dy, bool hide, float dw)
{
    if (name == "off") { // every nudged control back to its place
        for (auto& [nm, n] : g_nudges) {
            auto it = g_named.find(nm);
            if (it != g_named.end() && it->second && n.have_base)
                sui::set_area(it->second, n.base);
        }
        g_nudges.clear();
        g_dirty = true;
        return "ui: no control nudged";
    }
    if (!g_named.count(name))
        return "ui: no control '" + name + "' (the window is built at its first open)";
    Nudge& n = g_nudges[name];
    n.dx = dx;
    n.dy = dy;
    n.dw = dw;
    n.hide = hide;
    g_dirty = true;
    char b[160];
    snprintf(b, sizeof b, "ui: %s %s (%.0f, %.0f) width %+.0f", name.c_str(), hide ? "hidden" : "moved by", dx, dy, dw);
    return b;
}

} // namespace coop_ui
