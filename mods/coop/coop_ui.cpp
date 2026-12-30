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
constexpr float kGiveMinX1 = 400.f, kJumpMinX1 = 240.f;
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
                   kRed = 0xFFFF7A6A, kYellow = 0xFFFFD866, kOrange = 0xFFFF9A3C;
constexpr float kW = 760, kH = 660; // the lobby rows, the host's "Ask the players" row, the footer (version, "Report a problem")
constexpr int kSpaceRows = 12;
constexpr int kRivalsRows = 12;
static bool g_space_page;  // the lobby shows the Space page instead
static bool g_rivals_page; // the lobby shows the Rivals / Race page instead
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
// `room` px (its button's text borders included: +48)
static std::string cut_caption(const std::string& prefix, std::string name, float room)
{
    if (std::round(caption_width(prefix + name)) + 48 <= room)
        return prefix + name;
    while (!name.empty()) {
        size_t n = name.size() - 1;
        while (n > 0 && ((unsigned char)name[n] & 0xC0) == 0x80)
            n--; // the start of the last code point
        name.resize(n);
        if (std::round(caption_width(prefix + name + "...")) + 48 <= room)
            break;
    }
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

static void fit(Win w, const Cache& c)
{
    Rect r = c.box;
    r.x2 = std::min(r.x2, r.x1 + text_width(c.text));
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
static float g_dlg_h = kH; // BUG-1799 (DESIGN-13): actual dialog height (<= kH; e.g. 600 at 800x600)
static void apply_footer_layout();
static void place_window(Win root)
{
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
    if (sw_f < 100.f || sh_f < 100.f) {
        int iw = 0, ih = 0;
        H->screen_size(&iw, &ih);
        sw_f = (float)iw;
        sh_f = (float)ih;
    }
    int sw = (int)std::round(sw_f), sh = (int)std::round(sh_f);
    if (sw <= 0 || sh <= 0 || (sw == g_placed_w && sh == g_placed_h))
        return;
    g_placed_w = sw;
    g_placed_h = sh;
    bool compact = sh < (int)kH;
    float dlg_h = std::min(kH, (float)sh);
    g_dlg_h = dlg_h;
    float x = std::max(0.f, (sw - kW) / 2.f), y = std::max(0.f, (sh - dlg_h) / 2.f);
    sui::set_area(root, Rect{x, y, x + kW, y + dlg_h});
    if (compact != g_compact_footer) {
        g_compact_footer = compact;
        apply_footer_layout();
        g_dirty = true;
    }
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
    Win like_button = nullptr; // gold "Login" button of the layout
    Win subtitle = nullptr;
    Win version = nullptr, report_btn = nullptr; // every page: the version line, "Report a problem"
    // connect steps: every widget belongs to one step (status / update / back are shared, shown by refresh)
    std::vector<Win> page_name, page_choose, page_host, page_join;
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
    Win ready_btn = nullptr, vote_reject_btn = nullptr, share_btn = nullptr, share_more = nullptr, leave_btn = nullptr,
        ask_btn = nullptr, settings_btn = nullptr;
    Win civ_send_btn = nullptr, civ_send_next = nullptr; // GD-39: Civ Together own-money $500 transfer
    Win rask = nullptr, rsend = nullptr, rnosend = nullptr; // a guest asked for its report (F4, BUG-0767)
    Win rline = nullptr;                                     // the host: the answers while a round runs
    Win row_name[4] = {}, row_color[4] = {}, row_stage[4] = {}, row_ping[4] = {}, row_ready[4] = {};
    Win color_btn = nullptr; // F2: ">" next to the own colour: the next colour
    Win stage_hdr = nullptr;  // the Stage column's header (moved with the column, BUG-0908)
    Win chat_lines[5] = {};
    Win chat_up = nullptr, chat_down = nullptr;
    Win creation = nullptr, creation_prev = nullptr, creation_next = nullptr, give_btn = nullptr, give_next = nullptr, jump_btn = nullptr;
    Win creation_up = nullptr, cup_prev = nullptr, cup_next = nullptr; // BUG-1403: the creature row above the role row
    Win space_btn = nullptr;   // lobby -> the Space page (Space stage only)
    Win rivals_btn = nullptr;  // lobby -> the Rivals / Race page (WP-R1, BUG-0794)
    Win vote_mode_btn = nullptr; // stage transition vote: next stage Together/Rivals toggle (host)
    Win lineage_btn = nullptr; // BUG-1477: a guest's consent box "my old cells as wild species" (Cell, setting on)
    // settings page: group headers and the rows of settings_core.h kDefs, a value button and a scope tag each
    std::vector<Win> page_settings;
    Win set_title = nullptr, set_note = nullptr, set_line = nullptr, set_back = nullptr, set_prev = nullptr,
        set_next = nullptr, set_pageno = nullptr;
    Win set_label[kSetRows] = {}, set_btn[kSetRows] = {}, set_tag[kSetRows] = {};
    int set_id[kSetRows] = {}; // the setting of each row now (-1: a group header or nothing)
    // Settings / Co-op Saved Worlds dropdown overlay (GitHub #227 & saved slot picker)
    static constexpr int kDropdownMax = 10;
    Win dd_catch = nullptr, dd_bg = nullptr;
    Win dd_opt[kDropdownMax] = {};
    int dd_vals[kDropdownMax] = {};
    uint8_t dd_adv_sources[kDropdownMax] = {};
    std::vector<SavedWorld> dd_worlds;
    int dd_game0_idx = -1;
    int dd_count = 0;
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

static void set_box_y(Win w, float y1, float y2)
{
    if (!w)
        return;
    Rect r = sui::area(w);
    if (std::abs(r.y1 - y1) > 0.5f || std::abs(r.y2 - y2) > 0.5f) {
        r.y1 = y1;
        r.y2 = y2;
        sui::set_area(w, r);
    }
    auto it = g_cache.find(w);
    if (it != g_cache.end()) {
        it->second.box.y1 = y1;
        it->second.box.y2 = y2;
        if (it->second.left)
            fit(w, it->second);
    }
}

static void apply_footer_layout()
{
    if (!D.root)
        return;
    const bool c = g_compact_footer;
    set_box_y(D.version, c ? 572.f : 608.f, c ? 594.f : 630.f);
    set_box_y(D.report_btn, c ? 568.f : 602.f, c ? 596.f : 634.f);
    set_box_y(D.status, c ? 535.f : 548.f, c ? 563.f : 576.f);
    set_box_y(D.update_btn, c ? 533.f : 544.f, c ? 565.f : 580.f);
    set_box_y(D.ready_btn, c ? 504.f : 510.f, c ? 534.f : 550.f);
    set_box_y(D.vote_reject_btn, c ? 504.f : 510.f, c ? 534.f : 550.f);
    set_box_y(D.share_btn, c ? 504.f : 510.f, c ? 534.f : 550.f);
    set_box_y(D.share_more, c ? 504.f : 510.f, c ? 534.f : 550.f);
    set_box_y(D.leave_btn, c ? 504.f : 510.f, c ? 534.f : 550.f);
    set_box_y(D.ask_btn, c ? 537.f : 558.f, c ? 565.f : 592.f);
    set_box_y(D.civ_send_btn, c ? 537.f : 558.f, c ? 565.f : 592.f);
    set_box_y(D.civ_send_next, c ? 537.f : 558.f, c ? 565.f : 592.f);
    set_box_y(D.rask, c ? 539.f : 562.f, c ? 563.f : 590.f);
    set_box_y(D.rline, c ? 539.f : 562.f, c ? 563.f : 590.f);
    set_box_y(D.rsend, c ? 537.f : 558.f, c ? 565.f : 592.f);
    set_box_y(D.rnosend, c ? 537.f : 558.f, c ? 565.f : 592.f);
    set_box_y(D.lineage_btn, c ? 537.f : 558.f, c ? 565.f : 590.f);
    set_box_y(D.vote_mode_btn, c ? 537.f : 558.f, c ? 565.f : 592.f);
    set_box_y(D.set_line, c ? 510.f : 514.f, c ? 532.f : 538.f);
    for (Win w : {D.set_back, D.set_prev, D.set_next, D.space_back, D.space_prev, D.space_next,
                  D.rivals_back, D.rivals_prev, D.rivals_next})
        set_box_y(w, c ? 535.f : 548.f, c ? 565.f : 588.f);
    for (Win w : {D.set_pageno, D.space_pageno, D.rivals_pageno})
        set_box_y(w, c ? 539.f : 554.f, c ? 563.f : 582.f);
}
static bool g_dd_open = false;
static bool g_dd_want_close = false;
static int g_dd_mode = 0; // 0 none, 1 setting, 2 saved co-op worlds, 3 adventure invitations
static int g_dd_row = -1;
static int g_dd_id = -1;
static void open_worlds_dropdown(Win anchor, const std::vector<SavedWorld>& worlds, const std::string& non_default_slot);
static void open_adv_invites_dropdown(Win anchor, const std::vector<adventure::InviteChoice>& offers);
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
                      std::function<void()> fn)
{
    Win w = sui::button_like(D.root, D.like_button, r, t);
    if (!w)
        return nullptr;
    sui::set_font(w, D.font_body); // the dialog text font reads better than the small button font
    if (void* b = sui::as_button(w)) {
        // High-contrast dark ink on bright pale-yellow hover/active states (keeps idle state 0 white-on-gold intact)
        for (uint32_t st : {2u, 3u, 6u, 7u})
            skg::vcall<void>(b, 0x4C / 4, st, 0xFF141820u);
    }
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

// Adapter connecting LockedClickController to the live F9 UTFWin dialog (BUG-0273, BUG-2235).
struct LockedClickEnv {
    bool mouse_fix() const { return mouse::g_fix; }
    bool dialog_open() const { return g_dialog.open; }
    bool root_visible() const { return D.root && sui::visible(D.root); }
    bool clicks_locked() const { return ::coop_ui::clicks_locked(); }
    bool dropdown_open() const { return g_dd_open; }
    void last_click(int& cx, int& cy) const { mouse::last_click(cx, cy); }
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
    void last_click(int& cx, int& cy) const { mouse::last_click(cx, cy); }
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

static std::string format_address_line(bool host, const std::string& raw)
{
    if (raw.empty())
        return {};
    std::string addr = mask_addr_text(raw);
    std::string pfx = host ? T("Friends connect to: ")
                           : T("Host address: ");
    std::string line = pfx + addr;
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
        std::string hint = std::string(T(" (internet: public IP")) + port_suf +
                           T(" or VPN)");
        std::string full = lan_pfx + addr + hint;
        if (text_width(full) <= 680.f) {
            line = full;
        } else {
            std::string one = lan_pfx + first + hint;
            if (text_width(one) <= 680.f) {
                line = one;
            } else {
                std::string shint = T(" (internet: public IP/VPN)");
                line = text_width(lan_pfx + first + shint) <= 680.f ? (lan_pfx + first + shint) : (lan_pfx + first);
            }
        }
    }
    // BUG-1852: clamp to 680 px so WinButton never wraps onto 2 lines and overlaps D.world.
    if (text_width(line) > 680.f)
        line = cut_caption("", line, 680.f + 18.f);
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

static void build_dialog()
{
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
    // keep the frame, glow, logo and close button; hide the account dialog's own content
    for (uint32_t id : {0x0451D381u, 0x0519E168u, 0x06555818u, 0x065D20A8u, 0x0519D9B8u, 0x0451A4C0u})
        if (Win w = sui::find(root, id))
            sui::set_visible(w, false);
    if (Win x = sui::find(root, 0xFFFFFFF2u)) {
        g_named["close"] = x;
        auto close_fn = [] { open(false); };
        sui::add_handler(x, [x, close_fn](Win, const sui::Msg& m) {
            if (sui::is_click(m)) {
                trace::line("ui", "click close");
                g_btn_native[x] = H->time_seconds();
                close_fn();
                return true;
            }
            return false;
        });
        g_btn_fn[x] = close_fn; // BUG-1623: ensure X close works under input lock / modal boxes too
    }
    place_window(root);

    std::vector<Win> common;
    D.subtitle = add_label(common, {0, 70, kW, 96}, T("CO-OP"), kGold, sui::kAlignCenter);
    // every page: which SporeCoop and game build run, and a report for bug reports
    D.version = add_label(common, {40, 608, 500, 630}, A.version_line ? format_footer_version(A.version_line()) : "", kDim);
    D.report_btn = add_button(common, "report", {510, 602, 720, 634}, T("Report a problem"),
                              do_report);

    // ---- step 1: the name (first start) ----
    auto& N = D.page_name;
    add_static_label(N, {40, 116, 720, 144}, "Welcome to SporeCoop!", "Добро пожаловать в SporeCoop!", kGold);
    add_static_label(N, {40, 156, 720, 182}, "Choose the name the other players will see.",
                     "Выберите имя, которое увидят другие игроки.", kWhite);
    add_static_label(N, {40, 184, 720, 210}, "You can change it later.", "Его можно сменить позже.", kDim);
    add_static_label(N, {40, 240, 225, 268}, "Your name", "Ваше имя", kWhite);
    D.name_edit = add_edit(N, "name", {230, 236, 520, 268}, A.name(), 24);
    D.name_ok = add_button(N, "nameok", {540, 232, 720, 272}, T("Continue"), do_name_ok);

    // ---- step 2: Host or Join ----
    auto& C = D.page_choose;
    D.me_line = add_label(C, {40, 112, 520, 140}, "", kWhite);
    add_button(C, "rename", {540, 106, 720, 142}, T("Change name"), [] {
        g_step = kStepName;
        sui::set_edit_text(D.name_edit, A.name());
        set_status("", kYellow);
    });
    add_static_label(C, {40, 176, 720, 204}, "What would you like to do?", "Что вы хотите сделать?", kGold);
    add_button(C, "gohost", {40, 214, 360, 264}, T("Host a game"), [] {
        g_step = kStepHost;
        set_status("", kYellow);
    });
    add_button(C, "gojoin", {400, 214, 720, 264}, T("Join a game"), [] {
        g_step = kStepJoin;
        g_lan_first = 0;
        set_status("", kYellow);
    });
    add_static_label(C, {40, 272, 360, 296}, "Play your world, friends join you", "Ваш мир, друзья входят к вам", kDim);
    add_static_label(C, {400, 272, 720, 296}, "Play in a friend's world", "Игра в мире друга", kDim);
    add_static_label(C, {40, 330, 720, 354}, "Everyone needs SporeCoop and Spore with Galactic Adventures.",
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
        });
        if (D.saves_btn)
            show(D.saves_btn, false);
    }

    // ---- step 3a: Host ----
    auto& HP = D.page_host;
    add_static_label(HP, {200, 108, 720, 134}, "Host a game", "Создать игру", kGold);
    add_static_label(HP, {40, 170, 225, 198}, "Port (UDP)", "Порт (UDP)", kWhite);
    D.port_edit = add_edit(HP, "port", {230, 166, 330, 198},
                           load_str("ui", "host_port", std::to_string(A.default_port).c_str()), 5);
    add_static_label_fn(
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
    });
    D.host_btn = add_button(HP, "host", {540, 258, 720, 298}, T("Host"), do_host);
    D.host_lan_note = add_label(HP, {40, 314, 720, 338},
                                T("Friends on your network find your game in their list."),
                                kDim);
    add_static_label(HP, {40, 340, 720, 364}, "Over the internet: forward the UDP port on your router,",
                     "Через интернет: откройте UDP-порт на роутере", kDim);
    add_static_label(HP, {40, 366, 720, 390}, "or play over a VPN (ZeroTier, Tailscale, Radmin VPN).",
                     "или играйте через VPN (ZeroTier, Tailscale, Radmin VPN).", kDim);
    D.host_hint = add_label(HP, {40, 406, 720, 432}, "", kWhite);

    // ---- step 3b: Join ----
    auto& J = D.page_join;
    add_static_label(J, {200, 108, 720, 134}, "Join a game", "Подключиться к игре", kGold);
    D.lan_hdr = add_label(J, {40, 144, 590, 168}, "", kDim);
    D.lan_more = add_button(J, "lanmore", {600, 140, 720, 170}, T("More >"), [] {
        g_lan_first += 3; // refresh_connect wraps it to the first page
        g_dirty = true;
    });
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
        });
    }
    add_static_label(J, {40, 286, 720, 310}, "Or type the host's address", "Или введите адрес хоста", kGold);
    add_static_label(J, {40, 320, 225, 348}, "Address", "Адрес", kWhite);
    D.addr_edit = add_edit(J, "address", {230, 316, 520, 348}, load_str("ui", "last_address", ""), 64);
    if (D.addr_edit)
        sui::set_edit_password(D.addr_edit, mask_ip_now()); // CORE-06, BUG-1692: mask visible IP in streamer mode
    D.join_btn = add_button(J, "join", {540, 314, 720, 350}, T("Join"),
                            [] { do_join(sui::edit_text(D.addr_edit)); });
    D.join_pw_lbl = add_label(J, {40, 360, 225, 388}, T("Password"), kWhite);
    D.join_pw_edit = add_edit(J, "joinpw", {230, 356, 520, 388}, "", 64);
    if (D.join_pw_edit)
        sui::set_edit_password(D.join_pw_edit, !g_join_pw_show);
    D.join_pw_eye = add_button(J, "joinpweye", {540, 354, 720, 390}, T("Show"), [] {
        g_join_pw_show = !g_join_pw_show;
        if (D.join_pw_edit)
            sui::set_edit_password(D.join_pw_edit, !g_join_pw_show);
        g_dirty = true;
    });
    add_static_label_fn(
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
    });
    for (int i = 0; i < 3; i++) {
        char nm[16];
        snprintf(nm, sizeof nm, "rec%d", i);
        D.rec_rows[i] = add_button(J, nm, {40, 454.f + i * 30, 720, 482.f + i * 30}, "", [i] {
            if (!D.rec_addr[i].empty()) {
                sui::set_edit_text(D.addr_edit, D.rec_addr[i]);
                set_status(std::string(T("Selected ")) + mask_addr_text(D.rec_addr[i]), kYellow, 8);
                g_dirty = true;
            }
        });
    }

    // shared by the connect steps: Back (Host / Join), the status line and the update button
    std::vector<Win> steps;
    D.back_btn = add_button(steps, "back", {40, 104, 180, 136}, T("< Back"), [] {
        g_step = kStepChoose;
        set_status("", kYellow);
    });
    D.status = add_label(steps, {40, 548, 560, 576}, "", kYellow);
    D.update_btn = add_button(steps, "update", {570, 544, 720, 580}, "", [] {
        if (A.update_do)
            A.update_do();
        g_dirty = true;
    });

    // ---- lobby page ----
    auto& L = D.page_lobby;
    D.settings_btn = add_button(L, "settings", {40, 66, 250, 98}, T("Settings"), [] {
        g_settings_page = true;
        g_set_line.clear();
        g_dirty = true;
    });
    D.session = add_label(L, {40, 104, 720, 130}, "", kWhite);
    add_static_label(L, {40, 138, 280, 162}, "Player", "Игрок", kDim);
    add_static_label(L, {280, 138, 345, 162}, "Colour", "Цвет", kDim);
    D.stage_hdr = add_label(L, {345, 138, 540, 162}, T("Stage"), kDim);
    add_static_label(L, {540, 138, 620, 162}, "Ping", "Пинг", kDim);
    add_static_label(L, {620, 138, 720, 162}, "Ready", "Готов", kDim);
    for (int i = 0; i < 4; i++) {
        float y = 166.f + i * 28;
        D.row_name[i] = add_label(L, {40, y, 280, y + 26}, "", kWhite);
        D.row_color[i] = add_label(L, {280, y, 318, y + 26}, "", kDim); // (the own row: ">" at 318..346)
        D.row_stage[i] = add_label(L, {345, y, 540, y + 26}, "", kWhite);
        D.row_ping[i] = add_label(L, {540, y, 620, y + 26}, "", kWhite);
        D.row_ready[i] = add_label(L, {620, y, 720, y + 26}, "", kWhite);
    }
    D.color_btn = add_button(L, "colour", {318, 167, 346, 191}, ">", [] { // F2: moved onto the own row by refresh_lobby
        std::string line;
        bool ok = A.color_next && A.color_next(line);
        set_status(line, ok ? kGreen : kRed, 6);
    });
    D.address = add_label(L, {40, 282, 720, 306}, "", kDim);
    D.world = add_label(L, {40, 308, 720, 334}, "", kYellow);
    for (int i = 0; i < 4; i++)
        D.chat_lines[i] = add_label(L, {40, 338.f + i * 23, 720, 360.f + i * 23}, "", kWhite);
    std::vector<Win> arrows; // shown by refresh_lobby only when there is more to see
    D.chat_up = add_button(arrows, "chatup", {722, 338, 756, 368}, "^", [] { g_chat_scroll++; g_dirty = true; });
    D.chat_down = add_button(arrows, "chatdown", {722, 398, 756, 428}, "v", [] { g_chat_scroll--; g_dirty = true; });
    // the own creation of this stage: "My creature: Kirgle  < >"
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
    });
    D.jump_btn = add_button(L, "jump", {400, 430, 560, 460}, "", [] {
        if (A.jump_do)
            A.jump_do();
        g_dirty = true;
    });
    D.give_btn = add_button(L, "give", {570, 430, 720, 460}, "", [] {
        if (A.give_do)
            A.give_do();
        g_dirty = true;
    });
    // 3 or 4 players: ">" picks the next other player as the recipient (BUG-0075)
    D.give_next = add_button(L, "givenext", {520, 430, 560, 460}, ">", [] {
        if (A.give_cycle)
            A.give_cycle();
        g_dirty = true;
    });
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
    });
    // BUG-1403: Civ, a guest playing the host's species: "My creature: ... < >" one line up (the chat's 4th line),
    // "My role: ... < >" under it in the row above; these arrows always pick a creature
    D.creation_up = add_label(L, {40, 404, 560, 430}, "", kGold);
    g_named["creationup"] = D.creation_up;
    D.cup_prev = add_button(L, "cupprev", {570, 404, 640, 430}, "<", [] {
        if (A.creation_cycle)
            A.creation_cycle(-1);
        g_dirty = true;
    });
    D.cup_next = add_button(L, "cupnext", {650, 404, 720, 430}, ">", [] {
        if (A.creation_cycle)
            A.creation_cycle(1);
        g_dirty = true;
    });
    // BUG-1477: a guest's consent to its old cells as wild species (only in Cell with the host's setting on)
    D.lineage_btn = add_button(L, "lineage", {260, 558, 720, 590}, "", [] {
        if (A.lineage_toggle)
            A.lineage_toggle();
        g_dirty = true;
    });
    D.space_btn = add_button(L, "space", {520, 66, 720, 98}, T("Space >"), [] {
        g_space_page = true;
        g_rivals_page = false;
        g_dirty = true;
    });
    // WP-R1 (BUG-0794): dedicated Rivals / Race page button in the lobby top bar (200 px wide so RU "Соперники >" fits on one line)
    D.rivals_btn = add_button(L, "rivals", {520, 66, 720, 98}, T("Rivals >"), [] {
        g_rivals_page = true;
        D.path_picker = {};
        g_space_page = false;
        g_settings_page = false;
        g_dirty = true;
    });
    // WP-R1 (BUG-0794, BUG-1551): stage transition vote mode preview/toggle button (host toggles before Ready; sits to the right of ask_btn)
    D.vote_mode_btn = add_button(L, "votemode", {450, 558, 720, 592}, "", [] {
        if (A.vote_toggle_next_stage)
            A.vote_toggle_next_stage();
        g_dirty = true;
    });
    D.chat_edit = add_edit(L, "chatedit", {40, 466, 560, 498}, "", 120);
    D.send_btn = add_button(L, "send", {570, 462, 720, 502}, T("Send"), do_send_chat);
    D.ready_btn = add_button(L, "ready", {40, 510, 240, 550}, "", [] {
        A.set_ready(!A.ready());
        g_dirty = true;
    });
    // GD-66 (BUG-1818): "Not yet" / superweapon "Veto" button shown next to "I'm ready" only while a vote is active
    D.vote_reject_btn = add_button(L, "votereject", {260, 510, 480, 550}, T("Not yet"), [] {
        if (A.vote_reject)
            A.vote_reject();
        g_dirty = true;
    });
    if (D.vote_reject_btn)
        show(D.vote_reject_btn, false);
    D.share_btn = add_button(L, "share", {260, 510, 480, 550}, T("Send my world"), [] {
        // BUG-1946: never turn a vote click into a world transfer or vice versa.
        if (g_share_mode == ShareBtnMode::StartNow) {
            if (A.start_vote_now)
                A.start_vote_now();
            g_dirty = true;
            return;
        }
        if (A.vote_active && A.vote_active())
            return;
        if (g_share_mode == ShareBtnMode::JoinAdventure) { // join_host_adventure rechecks the live offer and mode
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
        if (why == 1 && A.resume && A.resume(planet) && A.resume_do) { // BUG-1434: Continue <planet>
            bool ok = A.resume_do(said);
            set_status(ok ? std::string(T("Loading ")) + planet + "..." : said, ok ? kYellow : kRed, 8);
            g_dirty = true;
            return;
        }
        if (why) { // BUG-0597: say why nothing is sent (the button is greyed out, a locked click still comes here)
            set_status(why == 1 ? T("Start or load a game first: friends who join get it by themselves")
                                : T("Nobody has joined yet: friends who join get your world by themselves"),
                       kYellow, 8);
            return;
        }
        A.share_world();
        set_status(T("Sending the world to everyone..."), kYellow, g_status_fix ? 5 : 0);
    });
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
        });
        if (D.share_more)
            show(D.share_more, false);
    }
    D.leave_btn = add_button(L, "leave", {500, 510, 720, 550}, "", [] {
        A.leave();
        set_status(T("Left the session"), kYellow, g_status_fix ? 5 : 0);
    });
    // the host: ask every guest for its problem report (F4 of 0.7.12 does the asking), any time
    D.ask_btn = add_button(L, "askreports", {40, 558, 440, 592},
                           T("Ask the players for their reports"), [] {
                               std::string line = A.ask_reports ? A.ask_reports()
                                                                : T("Not available in this version yet");
                               if (!line.empty())
                                   set_status(line, kYellow, 10);
                           });
    // GD-39 (BUG-1818): Civ Together own-money transfer ($500 to partner; hidden outside Civ Together with civ.own_money)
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
    });
    D.civ_send_next = add_button(L, "civsendnext", {680, 558, 720, 592}, ">", [] {
        if (A.give_cycle)
            A.give_cycle();
        g_dirty = true;
    });
    if (D.civ_send_btn)
        show(D.civ_send_btn, false);
    if (D.civ_send_next)
        show(D.civ_send_next, false);
    // a guest asked by the host for its report (F4, BUG-0767): the question in the row of the host's button, what is
    // sent in the status line
    D.rask = add_label(L, {40, 562, 400, 590}, "", kGold);
    g_named["rask"] = D.rask;
    D.rline = add_label(L, {450, 562, 720, 590}, "", kYellow);
    g_named["rline"] = D.rline;
    D.rsend = add_button(L, "rsend", {410, 558, 560, 592}, T("Send"), [] {
        if (A.report_answer)
            A.report_answer(true);
        g_dirty = true;
    });
    D.rnosend = add_button(L, "rnosend", {570, 558, 720, 592}, T("Don't send"), [] {
        if (A.report_answer)
            A.report_answer(false);
        g_dirty = true;
    });

    // ---- settings page (settings_core.h kDefs by group; docs/07-modes.md#modes-session-settings) ----
    auto& G = D.page_settings;
    D.set_title = add_label(G, {40, 104, 720, 130}, T("Session settings"), kGold);
    D.set_note = add_label(G, {40, 130, 720, 154}, "", kDim);
    for (int i = 0; i < kSetRows; i++) {
        float y = 160.f + i * 27;
        char nm[16];
        // BUG-2021: wider tag column (590..750 = 160 px) holds "выкл. (Соперн.)" cleanly while keeping full RU labels untruncated
        D.set_label[i] = add_label(G, {40, y + 1, 422, y + 25}, "", kWhite);
        snprintf(nm, sizeof nm, "set%d", i);
        D.set_btn[i] = add_button(G, nm, {428, y, 584, y + 25}, "", [i] { do_set_click(i); });
        D.set_tag[i] = add_label(G, {590, y + 1, 750, y + 25}, "", kDim);
        D.set_id[i] = -1;
    }
    D.set_line = add_label(G, {40, 514, 720, 538}, "", kDim);
    D.set_back = add_button(G, "setback", {40, 548, 240, 588}, T("< Lobby"), [] {
        tooltip_clear();
        g_settings_page = false;
        g_dirty = true;
    });
    D.set_prev = add_button(G, "setprev", {500, 548, 570, 588}, "<", [] {
        tooltip_clear();
        g_set_first = std::max(0, g_set_first - kSetRows);
        g_dirty = true;
    });
    D.set_pageno = add_label(G, {575, 554, 645, 582}, "", kDim, sui::kAlignCenter);
    D.set_next = add_button(G, "setnext", {650, 548, 720, 588}, ">", [] {
        tooltip_clear();
        if (g_set_first + kSetRows < g_set_total)
            g_set_first += kSetRows;
        g_dirty = true;
    });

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
            // game calls and UI changes of a feature: outside the frame (BUG-2221: owned cleanup on drop)
            sk_post_outside_frame(H, std::function<void()>(D.space_action[i]));
            g_dirty = true;
        });
    }
    D.space_back = add_button(S, "sback", {40, 548, 240, 588}, T("< Lobby"), [] {
        g_space_page = false;
        g_dirty = true;
    });
    // more rows than fit: pages
    D.space_prev = add_button(S, "sprev", {500, 548, 570, 588}, "<", [] {
        g_space_first = std::max(0, g_space_first - kSpaceRows);
        g_dirty = true;
    });
    D.space_pageno = add_label(S, {575, 554, 645, 582}, "", kDim, sui::kAlignCenter);
    D.space_next = add_button(S, "snext", {650, 548, 720, 588}, ">", [] {
        if (g_space_first + kSpaceRows < g_space_total)
            g_space_first += kSpaceRows;
        g_dirty = true;
    });

    // ---- Rivals / Race page (WP-R1, BUG-0794) ----
    auto& R = D.page_rivals;
    D.rivals_title = add_label(R, {40, 104, 720, 130}, T("Rivals & Race"), kGold);
    for (int i = 0; i < kRivalsRows; i++) {
        float y = 136.f + i * 29;
        char nm[16];
        D.rivals_text[i] = add_label(R, {40, y + 2, 545, y + 27}, "", kWhite);
        snprintf(nm, sizeof nm, "rrow%d", i);
        g_named[nm] = D.rivals_text[i]; // BUG-1694: anchor whole-row tooltips for both Host and Guest
        snprintf(nm, sizeof nm, "rbtn%d", i);
        D.rivals_button[i] = add_button(R, nm, {555, y, 720, y + 27}, "", [i] {
            if (!D.rivals_action[i])
                return;
            sk_post_outside_frame(H, std::function<void()>(D.rivals_action[i]));
            g_dirty = true;
        });
    }
    D.rivals_back = add_button(R, "rback", {40, 548, 240, 588}, T("< Lobby"), [] {
        g_rivals_page = false;
        g_dirty = true;
    });
    D.rivals_prev = add_button(R, "rprev", {500, 548, 570, 588}, "<", [] {
        g_rivals_first = std::max(0, g_rivals_first - kRivalsRows);
        g_dirty = true;
    });
    D.rivals_pageno = add_label(R, {575, 554, 645, 582}, "", kDim, sui::kAlignCenter);
    D.rivals_next = add_button(R, "rnext", {650, 548, 720, 588}, ">", [] {
        if (g_rivals_first + kRivalsRows < g_rivals_total)
            g_rivals_first += kRivalsRows;
        g_dirty = true;
    });
    // Enter in a field does what its button does: the chat sends, the address joins, the name continues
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
    // BUG-0874: native Spore-style hover tooltip overlay (true 9-slice StdDrawable + opaque dark fill backing, mouse-transparent)
    D.tip_bg = sui::label(D.root, {0, 0, 220, 32}, "", D.font_body, 0, sui::kAlignLeft);
    if (D.tip_bg) {
        skg::vcall<void>(D.tip_bg, 0xAC / 4, 0xF20D1828u); // IWindow::SetFillColor (opaque dark navy backing)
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
                // StdDrawable ctor defaults mScaleType (+0x30) to 1 (plain stretch), which distorted 48x48 corners into
                // a translucent oval on wide cards. Mode 2 is true 9-slice with 12 px (0.25) unstretched corners.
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
    // Settings dropdown overlay for >2-option rows (GitHub #227): all elements are direct children of D.root
    // with kFlagAlwaysInFront so WinButton ancestors never intercept clicks meant for D.dd_opt[i]; open_dropdown
    // brings dd_catch -> dd_bg -> dd_opt[0..n-1] to front in z-order.
    D.dd_catch = sui::label(D.root, {0, 0, kW, g_dlg_h > 100.f ? g_dlg_h : kH}, "", D.font_body, 0, sui::kAlignLeft);
    if (D.dd_catch) {
        skg::vcall<void>(D.dd_catch, 0xAC / 4, 0x48000000u); // subtle modal dim behind open dropdown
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
        skg::vcall<void>(D.dd_bg, 0xAC / 4, 0xF60B1524u); // opaque dark navy panel backing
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
        if (void* b = sui::as_button(w)) {
            for (uint32_t st : {2u, 3u, 6u, 7u})
                skg::vcall<void>(b, 0x4C / 4, st, 0xFF141820u);
        }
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
    for (Win w : common)
        (void)w;
    if (g_compact_footer)
        apply_footer_layout();
    sui::set_visible(root, false);
    g_cache[root] = Cache{"", 0, 0};
    H->log(M, SK_INFO, "ui: co-op dialog ready");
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

static void refresh_lobby()
{

    static bool s_layout = g_layout_fix; // the switch changed: every left-aligned label is fitted anew
    if (s_layout != g_layout_fix) {
        s_layout = g_layout_fix;
        for (auto& [w, c] : g_cache)
            if (c.left)
                fit(w, c);
    }
    { // BUG-0908: the Stage column starts after the colour button (318..346) with room, not at its edge
        float x1 = g_layout_fix ? 362.f : 345.f;
        for (int i = -1; i < 4; i++) {
            Win w = i < 0 ? D.stage_hdr : D.row_stage[i];
            if (!w)
                continue;
            auto& c = g_cache[w];
            if (c.box.x1 != x1) {
                c.box.x1 = x1;
                fit(w, c);
            }
        }
    }
    // BUG-1579 / BUG-1760: keep the host lobby header on a single line across all 5 languages.
    {
        std::string sline = A.session_line();
        if (caption_width(sline) + 30.f > 680.f) {
            std::string host_pfx = std::string(i18n::tr("Hosting on UDP port")) + " ";
            if (sline.rfind(host_pfx, 0) == 0)
                sline.replace(0, host_pfx.size(), T("Host UDP "));
            else if (sline.rfind("Hosting on UDP port ", 0) == 0)
                sline.replace(0, 20, T("Host UDP "));
            std::string pl_tok = std::string(" ") + i18n::tr("players");
            size_t pl = sline.find(pl_tok);
            if (pl != std::string::npos && caption_width(sline) + 30.f > 680.f)
                sline.replace(pl, pl_tok.size(), T(" pl."));
            else if ((pl = sline.find(" players")) != std::string::npos && caption_width(sline) + 30.f > 680.f)
                sline.replace(pl, 8, T(" pl."));
            static const char kRuAutoFull[] = " (\xD0\xB0\xD0\xB2\xD1\x82\xD0\xBE\xD1\x81\xD0\xBE\xD1\x85\xD1\x80\xD0\xB0\xD0\xBD\xD0\xB5\xD0\xBD\xD0\xB8\xD0\xB5)";
            size_t as = sline.find(kRuAutoFull);
            if (as != std::string::npos && caption_width(sline) + 30.f > 680.f)
                sline.replace(as, sizeof(kRuAutoFull) - 1, " (\xD0\xB0\xD0\xB2\xD1\x82\xD0\xBE\xD1\x81\xD0\xBE\xD1\x85\xD1\x80.)");
            if (caption_width(sline) + 30.f > 680.f)
                sline = cut_caption("", sline, 680.f + 18.f);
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
        if (!have)
            continue;
        const auto& p = rows[i];
        std::string n = p.name;
        if (p.host)
            n += p.me ? T(" (host, you)") : T(" (host)");
        else if (p.me)
            n += T(" (you)");
        text(D.row_name[i], n);
        color(D.row_name[i], p.me ? kGold : kWhite);
        // the player's colour (F2 of 0.7.12 assigns it): a swatch in that colour, "-" while it has none
        uint32_t pc = p.color ? p.color : g_test_color ? g_test_color : 0;
        text(D.row_color[i], pc ? "\xE2\x96\xA0\xE2\x96\xA0\xE2\x96\xA0" : "-");
        color(D.row_color[i], pc ? (pc | 0xFF000000u) : kDim);
        if (p.me && D.color_btn) { // F2: the own colour's ">" on the own row
            float y = 166.f + i * 28;
            static float s_y = -1;
            if (s_y != y) {
                sui::set_area(D.color_btn, {318, y + 1, 346, y + 25});
                s_y = y;
            }
        }
        text(D.row_stage[i], p.stage);
        text(D.row_ping[i], p.me ? "" : (p.ping_ms >= 0 ? std::to_string(p.ping_ms) + T(" ms") : "?"));
        text(D.row_ready[i], p.ready ? T("ready") : "-");
        color(D.row_ready[i], p.ready ? kGreen : kDim);
    }
    show(D.color_btn, own_row >= 0 && A.color_next);
    std::string wl = A.world_line ? A.world_line() : "";
    int share_why = share_blocked();
    if (wl.empty() && g_status.empty() && share_why) // BUG-0597: a host alone can play now
        wl = share_why == 1 && rows.size() <= 1
                 ? T("Start or load a game now: friends can join any time")
             : share_why == 2 ? T("Nobody has joined yet: friends who join get your world by themselves")
                              : "";
    // BUG-1852: clamp D.world to 680 px so vote banners never wrap onto 2 lines and overlap D.address or chat.
    std::string wtxt = wl.empty() ? g_status : wl;
    if (text_width(wtxt) > 680.f)
        wtxt = cut_caption("", wtxt, 680.f + 18.f);
    text(D.world, wtxt);
    int ck = 0, cown = 0;
    bool hint = false; // the creation row says how to get a choice: it may take the arrows' room
    std::string cname, cl;
    bool one = A.one_creature && A.one_creature(); // F5 (BUG-0769): the host's creature for everybody
    g_creation_starter_warn = false;
    g_creation_warn_cost = 0;
    g_creation_warn_abil = 0;
    g_creation_warn_outfit = false;
    if (A.creation && A.creation(ck, cname, cown)) {
        if (one && ck != 2)
            cown = 0;
        cl = ck == 1 ? T("My cell: ") : ck == 2 ? T("My ship: ") : T("My creature: ");
        bool me_host = A.role() == 1;
        if (!cname.empty())
            cl += cname;
        else // BUG-0598: say whose it is
            cl += ck == 2 ? T("your empire's ship")
                  : me_host ? T("your world's species") : T("the host's species");
        if (one && ck != 2)
            cl += T(" (the host evolves it for everybody)");
        else if (ck == 1 && cown > 0 && A.creation_premades && A.creation_premades()) // BUG-1476
            cl += std::string(T("  (game cells: ")) + std::to_string(cown) + ")";
        else if (ck != 2 && cown > 0)
            cl += std::string(T("  (in My Creations: ")) + std::to_string(cown) + ")";
        else if (ck != 2 && !me_host) { // no arrows: how to get a choice
            cl += T(" (make one in an editor to pick it)");
            hint = true;
        }
        // BUG-2021 / NET-01: warn Guest in Lobby (kMenu) ONLY when Host's current stage mode can
        // actually enforce starter-tier limits (Cell for ck == 1; Menu/Creature for ck == 0; never
        // Tribe/Civ/Space), and skip when choice_starter_blocked() detects recorded world progress.
        const uint32_t host_mode = host_stage_mode_now();
        if (!me_host && !one && A.mode && A.mode() == modes::kMenu && (ck == 0 || ck == 1) &&
            starter_warn_host_mode_allows(host_mode, ck)) {
            g_creation_starter_warn = creations::choice_starter_blocked(
                (creations::Kind)ck, &g_creation_warn_cost, &g_creation_warn_abil, &g_creation_warn_outfit);
        }
    }
    std::string gwhat, gto;
    // BUG-1579 / BUG-1680: hide Together-mode Give row and Civ Governor role selector in Rivals stages.
    bool civ_rivals_on = A.mode && A.mode() == modes::kCiv && rivals::stage_is_rivals(rivals::Stage::Civ);
    bool rivals_no_give = A.mode && (A.mode() == modes::kTribe || A.mode() == modes::kCiv) &&
                          rivals::stage_is_rivals(rivals::stage_from_mode(A.mode()));
    int gn = (!rivals_no_give && A.give) ? A.give(gwhat, gto) : 0;
    bool space = gwhat == "spice";
    // BUG-1289: in Tribe and Civ the creature row of a guest without its own creature gives way to selected units
    if (!cl.empty() && gn > 0 && A.mode && (A.mode() == 0x1654C02 || A.mode() == 0x1654C04)) {
        cl.clear();
        hint = false;
    }
    // BUG-1403 / BUG-1680: in Civ Together with nothing selected the creature row moves one line up and the role row sits under it
    std::string up_row;
    if (g_civ_rows_fix && !cl.empty() && gn == 0 && ck == 0 && cown > 0 && A.civ_role && A.mode &&
        A.mode() == 0x1654C04 && !civ_rivals_on)
        up_row.swap(cl);
    // BUG-0909: give() names what is given only in Tribe, Civilization and Space; elsewhere (the galaxy menu, Cell,
    // Creature) the row showed the Tribe / Civ hint "Select your units to give them to a partner"
    bool giving = A.give && !gto.empty() && (cl.empty() || space) && (!gwhat.empty() || !g_give_hint_fix);
    if (space && gn < 0) // BUG-1943: an unavailable gift is different from an empty cargo hold.
        cl = std::string(T("Partner")) + ": " + gto;
    else if (space) // the ship can't be changed in flight: the row is for the cargo
        cl = gn ? std::string(T("Spice in cargo: ")) + std::to_string(gn)
                : T("No spice in cargo to give");
    else if (giving) {
        const char* w = gwhat == "city" ? T("the city whose menu you opened")
                        : gwhat == "vehicle" ? T("selected vehicles: ")
                                             : T("selected tribe members: ");
        cl = gn ? std::string(w) + (gwhat == "city" ? "" : std::to_string(gn))
                : T("Select your units to give them to a partner");
    }
    bool roles = giving && gn == 0 && A.civ_role && A.mode && A.mode() == 0x1654C04 && !civ_rivals_on; // Civ Together only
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
    if (!up_row.empty() && !roles) { // no role row here (no partner to give to): the creature row keeps its place
        cl.swap(up_row);
        up_row.clear();
    }
    const bool warn_up = g_creation_starter_warn && up_row.empty() && !giving && !roles;
    if (warn_up) {
        std::string tag = T(" [high tier: blocked at start]");
        up_row = (!tag.empty() && tag.front() == ' ') ? tag.substr(1) : tag;
    }
    const bool two_rows = !up_row.empty();
    if (D.creation_up) {
        auto& cu = g_cache[D.creation_up];
        float ux2 = warn_up ? 720.f : 560.f;
        if (cu.box.x2 != ux2 && cu.left) {
            cu.box.x2 = ux2;
            fit(D.creation_up, cu);
        }
    }
    text(D.creation_up, up_row);
    color(D.creation_up, warn_up ? kOrange : kGold);
    show(D.creation_up, two_rows);
    show(D.cup_prev, two_rows && !warn_up);
    show(D.cup_next, two_rows && !warn_up);
    if (D.creation) { // the row is wider while it has no arrows and no buttons
        auto& c = g_cache[D.creation];
        float x2 = hint && !giving && !roles ? 720.f : 560.f;
        if (c.box.x2 != x2 && c.left) {
            c.box.x2 = x2;
            fit(D.creation, c);
        }
    }
    text(D.creation, cl);
    color(D.creation, (g_creation_starter_warn && !giving && !roles) ? kOrange : kGold);
    show(D.give_btn, giving && gn > 0);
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
    // BUG-1050 / BUG-1654: in 3-4p Space show ">" target picker for Jump even when cargo spice == 0.
    bool multi_choices = A.give_choices && A.give_choices() > 1;
    bool pick_give = giving && gn > 0 && multi_choices;
    // BUG-1945: keep cycling possible when the current target has neither action.
    bool pick_space = multi_choices && A.give_pick_space && A.give_pick_space() && (space || jump);
    bool show_next = (pick_give && !space) || pick_space;
    auto place = [](Win w, const Rect& r) {
        if (w && (std::abs(sui::area(w).x1 - r.x1) > 0.5f || std::abs(sui::area(w).x2 - r.x2) > 0.5f))
            sui::set_area(w, r);
    };
    Rect r_next = pick_space ? Rect{694, 430, 720, 460} : Rect{520, 430, 560, 460};
    Rect r_give = pick_space ? Rect{520, 430, 690, 460} : Rect{570, 430, 720, 460};
    Rect r_jump = pick_space ? Rect{400, 430, (giving && gn > 0) ? 515.f : 690.f, 460} : Rect{400, 430, 560, 460};
    { // BUG-1062: right to left, each button as wide as its caption needs (+48: the button's text
        // borders are 23 px left and right, IButton +0x50: docs/08-ui.md#ui-give-fit)
        auto need = [](const std::string& c, float base) { return std::max(base, std::round(caption_width(demo_text(c)) + 48)); };
        if (g_give_clamp_fix && r_give.x2 - need(give_cap, r_give.x2 - r_give.x1) < kGiveMinX1) // BUG-1518
            give_cap = cut_caption(give_prefix, gto, r_give.x2 - kGiveMinX1);
        r_give.x1 = r_give.x2 - need(give_cap, r_give.x2 - r_give.x1);
        if (pick_give && !space) // Tribe / Civ: ">" left of the give button
            r_next = Rect{r_give.x1 - 50, 430, r_give.x1 - 10, 460};
        float right_lim = (giving && gn > 0) ? r_give.x1 : (pick_space ? r_next.x1 : 720.f);
        float jx2 = std::min(r_jump.x2, right_lim - 5.f);
        if (g_give_clamp_fix && jx2 - need(jump_cap, 115.f) < kJumpMinX1) // BUG-1518
            jump_cap = cut_caption(T("Jump to "), jto, jx2 - kJumpMinX1);
        r_jump = Rect{jx2 - need(jump_cap, 115.f), 430, jx2, 460};
    }
    place(D.give_next, r_next);
    place(D.give_btn, r_give);
    place(D.jump_btn, r_jump);
    show(D.give_next, show_next);
    text(D.give_btn, give_cap);
    show(D.jump_btn, jump);
    text(D.jump_btn, jump_cap);
    g_locked_click.set_binding(D.give_btn, giving && gn > 0 ? ("give:" + give_cap) : std::string{});
    g_locked_click.set_binding(D.jump_btn, jump ? ("jump:" + jump_cap) : std::string{});
    bool can = (!cl.empty() && !giving && ck != 2 && cown > 0) || roles;
    g_row_creation = !cl.empty() && !giving && !roles && ck != 2 && cown > 0; // BUG-1289: the arrows pick a creature
    std::string clock_why = A.creation_locked_reason ? A.creation_locked_reason() : "";
    bool creation_locked = !clock_why.empty();
    bool arrows_enabled = roles
                              ? role_logic::ui_role_arrows_enabled((uint8_t)cur_civ_role, role_cd, g_civ_reclaim_role)
                              : (g_row_creation ? !creation_locked : true);
    show(D.creation_prev, can);
    show(D.creation_next, can);
    enable(D.creation_prev, arrows_enabled);
    enable(D.creation_next, arrows_enabled);
    enable(D.cup_prev, !creation_locked);
    enable(D.cup_next, !creation_locked);
    // the chat history (50 lines kept): wrapped once per history revision, scrolled with the arrows (BUG-0129, BUG-1623, BUG-2002)
    static const std::vector<ChatWrapCache::Line> kEmptyChat;
    const ChatState* cs = A.chat_state ? A.chat_state() : nullptr;
    const auto& chat = cs ? g_chat_wrap.sync(
                                cs->revision, g_layout_fix, cs->messages, kWhite,
                                [](const std::string& line) {
                                    return g_layout_fix ? tooltip_wrap::wrap(line, 630.f, 16)
                                                        : notify_text::wrap(line, kChatCols);
                                })
                          : kEmptyChat;
    const int nchat = two_rows ? 3 : 4; // BUG-1403: the creature row above the role row takes the 4th line
    g_chat_scroll = std::max(0, std::min(g_chat_scroll, (int)chat.size() - nchat));
    size_t first = chat.size() > (size_t)nchat ? chat.size() - nchat - (size_t)g_chat_scroll : 0;
    static uint32_t s_chat_col[4] = {kWhite, kWhite, kWhite, kWhite};
    static Win s_chat_w[4] = {};
    for (int i = 0; i < 4; i++) {
        text(D.chat_lines[i], i < nchat && first + i < chat.size() ? chat[first + i].text : "");
        uint32_t c = first + i < chat.size() ? chat[first + i].color : kWhite;
        if (D.chat_lines[i] && (c != s_chat_col[i] || D.chat_lines[i] != s_chat_w[i])) {
            sui::set_label_color(D.chat_lines[i], c);
            s_chat_col[i] = c;
            s_chat_w[i] = D.chat_lines[i];
        }
    }
    show(D.chat_up, first > 0);
    show(D.chat_down, g_chat_scroll > 0);
    bool host = A.role() == 1;
    int offer = A.evolve_offer && !one ? A.evolve_offer() : 0; // BUG-0516: the host evolves now, this guest may follow
    if (offer > 0)
        text(D.ready_btn, T("Evolve now"));
    else
        text(D.ready_btn, A.ready() ? T("Not ready") : T("I'm ready"));
    std::string adv_join_title;
    bool vote_now = A.vote_active && A.vote_active();
    bool can_start = vote_now && host && A.can_start_vote_now && A.can_start_vote_now();
    bool join_adv = show_adventure_join(A.role(), vote_now,
                                               A.join_adventure_offer && A.join_adventure_offer(adv_join_title));
    show(D.share_btn, vote_now ? can_start : host || join_adv);
    std::string resume; // BUG-1434: a host in the galaxy menu continues the co-op world it played last
    bool can_resume = host && !join_adv && share_why == 1 && A.resume && A.resume(resume);
    auto adv_offers = join_adv ? adventure::host_invites() : std::vector<adventure::InviteChoice>{};
    bool show_more = join_adv && adv_offers.size() > 1;
    if (can_resume) {
        auto worlds = A.coop_worlds ? A.coop_worlds() : std::vector<SavedWorld>{};
        std::string cur_slot;
        bool non_def = A.non_default_slot && A.non_default_slot(cur_slot);
        show_more = worlds.size() > 1 || non_def;
    }
    auto set_btn_rect = [](Win w, const Rect& want) {
        if (!w)
            return;
        Rect cur = sui::area(w);
        if (std::abs(cur.x1 - want.x1) > 0.5f || std::abs(cur.x2 - want.x2) > 0.5f ||
            std::abs(cur.y1 - want.y1) > 0.5f || std::abs(cur.y2 - want.y2) > 0.5f)
            sui::set_area(w, want);
    };
    const float sy1 = g_compact_footer ? 504.f : 510.f, sy2 = g_compact_footer ? 534.f : 550.f;
    bool sw_vote = vote_now && A.vote_is_superweapon && A.vote_is_superweapon();
    if (vote_now) {
        std::string reject_cap = sw_vote ? T("Veto") : T("Not yet");
        if (can_start) {
            // BUG-2018: size the 4-button vote row dynamically from measured caption widths so RU/HU/ES never clip.
            std::string ready_cap = (offer > 0) ? std::string(T("Evolve now"))
                                                : std::string(A.ready() ? T("Not ready") : T("I'm ready"));
            std::string start_cap = T("Start now");
            std::string leave_cap = host ? T("Close session") : T("Leave");
            constexpr float kRowX1 = 40.f, kRowX2 = 720.f, kGap = 8.f;
            constexpr float kAvail = (kRowX2 - kRowX1) - 3.f * kGap; // 656 px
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
            float x = kRowX1;
            set_btn_rect(D.ready_btn, {x, sy1, x + w[0], sy2});
            x += w[0] + kGap;
            set_btn_rect(D.vote_reject_btn, {x, sy1, x + w[1], sy2});
            x += w[1] + kGap;
            set_btn_rect(D.share_btn, {x, sy1, x + w[2], sy2});
            x += w[2] + kGap;
            set_btn_rect(D.leave_btn, {x, sy1, kRowX2, sy2});
        } else {
            set_btn_rect(D.ready_btn, {40, sy1, 240, sy2});
            set_btn_rect(D.vote_reject_btn, {260, sy1, 480, sy2});
            set_btn_rect(D.leave_btn, {500, sy1, 720, sy2});
        }
        text(D.vote_reject_btn, reject_cap);
        show(D.vote_reject_btn, true);
    } else {
        set_btn_rect(D.ready_btn, {40, sy1, 240, sy2});
        set_btn_rect(D.share_btn, show_more ? Rect{260, sy1, 442, sy2} : Rect{260, sy1, 480, sy2});
        set_btn_rect(D.leave_btn, {500, sy1, 720, sy2});
        show(D.vote_reject_btn, false);
    }
    if (D.share_more)
        show(D.share_more, show_more && !vote_now);
    enable(D.share_btn, vote_now ? can_start : join_adv || !share_why || can_resume);
    g_share_mode = join_adv ? ShareBtnMode::JoinAdventure
                   : vote_now     ? ShareBtnMode::StartNow
                   : can_resume   ? ShareBtnMode::ContinueWorld
                                  : ShareBtnMode::SendWorld;
    std::string share_cap;
    if (join_adv) {
        share_cap = T("Join Adventure");
    } else if (vote_now) {
        share_cap = T("Start now");
    } else if (can_resume) {
        float share_room = show_more ? (442.f - 260.f) : (480.f - 260.f);
        share_cap = cut_caption(T("Continue "), resume, share_room);
    } else {
        share_cap = T("Send my world");
    }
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
    text(D.leave_btn, host ? T("Close session") : T("Leave"));
    std::string vm_label;
    bool show_vm = host && rivals::enabled() && A.vote_next_stage_mode && A.vote_next_stage_mode(vm_label);
    bool round = host && A.report_round && A.report_round();
    // BUG-1551: keep ask_btn, rline, and vote_mode_btn disjoint in every state.
    // Normally ask_btn occupies 40..440 and vote_mode_btn occupies 450..720; while a report round runs
    // simultaneously (ask_btn is already disabled and rline occupies 450..720), vote_mode_btn moves to 40..440.
    show(D.ask_btn, host && !(show_vm && round));
    // F4 (BUG-0767): the guest's question and the host's line about the round, in the status line
    std::string rq;
    int asked = !host && A.report_prompt ? A.report_prompt(rq) : 0;
    show(D.rask, asked);
    show(D.rsend, asked);
    show(D.rnosend, asked);
    if (asked)
        text(D.rask, rq);
    { // BUG-1477 / BUG-1759: hide guest lineage checkbox while a host report prompt occupies y=558..592
        const int lb = A.lineage_box ? A.lineage_box() : -1;
        const bool in_space = A.mode && A.mode() == modes::kSpace;
        show(D.lineage_btn, !in_space && !asked && lb >= 0);
        if (lb >= 0) {
            text(D.lineage_btn, lb ? T("[x] My old cells as wild species")
                                   : T("[ ] My old cells as wild species"));
        }
    }
    enable(D.ask_btn, !round);
    show(D.rline, round); // the answers while the round runs ("Reports: 1 of 3 answered"); the status keeps "Report saved"
    show(D.vote_mode_btn, show_vm);
    if (show_vm) {
        const float vy1 = g_compact_footer ? 537.f : 558.f, vy2 = g_compact_footer ? 565.f : 592.f;
        sui::set_area(D.vote_mode_btn, round ? Rect{40, vy1, 440, vy2} : Rect{450, vy1, 720, vy2});
        text(D.vote_mode_btn, vm_label);
    }
    g_locked_click.set_binding(D.vote_mode_btn, show_vm ? ("votemode:" + vm_label) : std::string{});
    { // GD-39 (BUG-1818): Civ Together own-money transfer button in the unused right slot of the bottom lobby row
        std::string send_to;
        bool show_civ_send = !round && !show_vm && !asked && A.civ_send_money_to && A.civ_send_money_to(send_to);
        bool show_civ_next = multi_choices && (show_civ_send || (g_wallet_pick_fix && !send_to.empty()));
        show(D.civ_send_btn, show_civ_send || show_civ_next);
        enable(D.civ_send_btn, show_civ_send);
        show(D.civ_send_next, show_civ_next);
        g_locked_click.set_binding(D.civ_send_btn, show_civ_send ? ("civsend:" + send_to) : std::string{});
        if (show_civ_send || show_civ_next) {
            const float vy1 = g_compact_footer ? 537.f : 558.f, vy2 = g_compact_footer ? 565.f : 592.f;
            float sx2 = show_civ_next ? 676.f : 720.f;
            set_btn_rect(D.civ_send_btn, {450, vy1, sx2, vy2});
            if (show_civ_next)
                set_btn_rect(D.civ_send_next, {680, vy1, 720, vy2});
            std::string pfx = T("Send $500 to ");
            std::string scap = pfx + send_to;
            float max_w = sx2 - 450.f;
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
    // the address to give to friends (the host) or the host's (a guest)
    std::string addr = A.host_address ? A.host_address() : "";
    if (!g_demo_addr.empty() && !addr.empty())
        addr = g_demo_addr;
    text(D.address, format_address_line(host, addr));
    // the settings button says how many settings differ from the active mode's preset defaults (F3: the lobby shows it)
    const bool rivals_base = active_base_is_rivals();
    int changed = 0;
    for (int i = 0; i < settings::kCount; i++)
        changed += !(setting_masked_by_rivals(i) || setting_stage_is_rivals(i)) &&
                   settings::get((settings::Id)i) != active_setting_default(i, rivals_base);
    char sb[80];
    if (changed && g_layout_fix) // BUG-0904: the long caption wrapped out of the button; the page marks them with *
        snprintf(sb, sizeof sb, T("Settings (%d)"), changed);
    else if (changed)
        snprintf(sb, sizeof sb, T("Settings (%d changed)"), changed);
    else
        snprintf(sb, sizeof sb, "%s", T("Settings"));
    text(D.settings_btn, sb);
}

// BUG-0865 / BUG-0866: local Display settings (frame rate cap, borderless window, third-person FOV)
// shown as a local group at the end of the Settings page (editable by host and guest alike; no wire)
static bool g_display_settings_fix = true;
COOP_FIX("ui.display_settings", "BUG-0865", g_display_settings_fix,
         "ui: Display local settings (frame rate cap, borderless window, third-person FOV) in Settings");

constexpr int kEmptyRow = -20000; // BUG-1623: page-break pad so a group header never sits orphaned on a page's last row
constexpr int kLocalHdr = -10000;
constexpr int kLocalFps = 10000;
constexpr int kLocalBorderless = 10001;
constexpr int kLocalFov = 10002;
constexpr int kLocalHideIp = 10003; // BUG-1572: streamer mode IP masking
constexpr int kLocalLang = 10004;   // BUG-1575: 5-language selector (Auto / EN / RU / HU / ES / ZH)

static bool is_local_setting(int id)
{
    return id == kLocalFps || id == kLocalBorderless || id == kLocalFov || id == kLocalHideIp || id == kLocalLang;
}

// the settings page's entries: a group header (-1 - the index of its first setting) or a setting id. "All stages"
// first, then the groups in the order of their first row; the rows of a group in kDefs order.
static std::vector<int> settings_entries()
{
    std::vector<const char*> groups;
    for (int i = 0; i < settings::kCount; i++) {
        const char* g = settings::kDefs[i].group;
        if (std::none_of(groups.begin(), groups.end(), [&](const char* x) { return !strcmp(x, g); }))
            groups.push_back(g);
    }
    std::stable_partition(groups.begin(), groups.end(), [](const char* g) { return !strcmp(g, "All stages"); });
    std::vector<int> e;
    auto push_hdr = [&](int hdr_id) {
        if ((int)(e.size() % kSetRows) == kSetRows - 1)
            e.push_back(kEmptyRow); // BUG-1623: start group on next page instead of an empty orphan header
        e.push_back(hdr_id);
    };
    for (const char* g : groups) {
        bool head = false;
        for (int i = 0; i < settings::kCount; i++)
            if (!strcmp(settings::kDefs[i].group, g)) {
                if (!head)
                    push_hdr(-i - 1);
                head = true;
                e.push_back(i);
            }
    }
    if (g_display_settings_fix) {
        push_hdr(kLocalHdr);
        e.push_back(kLocalFps);
        e.push_back(kLocalBorderless);
        e.push_back(kLocalFov);
        e.push_back(kLocalHideIp);
        e.push_back(kLocalLang);
    }
    while (!e.empty() && e.back() == kEmptyRow)
        e.pop_back();
    return e;
}

// a setting's value as its button shows it: On / Off, a named value (creature.mode: Own / Host's), a number
static std::string value_label(int id, int v)
{
    return i18n::setting_value(settings::value_text(id, v));
}

// who may change setting `id` from this window now (settings_core.h can_set: a guest never, a session setting
// only before the start; BUG-1850: all.shared_dna allows live 0 <-> 1 toggles while locking value 2 once started)
static settings::Refusal set_refusal(int id, int candidate = -1)
{
    int cur = (id >= 0 && id < settings::kCount) ? settings::get((settings::Id)id) : -1;
    auto rf = settings::can_set(id, A.role() != 2, settings::started(), cur, candidate);
    if (rf == settings::Refusal::None && !settings::is_live((settings::Id)id) && settings::started())
        rf = settings::Refusal::SessionStarted;
    return rf;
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
        g_set_line = std::string(T("Frame rate cap: ")) +
                     (nv == 0 ? T("Auto") : std::to_string(nv) + T(" fps"));
        g_set_line_color = kGreen;
        trace::line("ui", "display.frame_target -> %d", nv);
        g_dirty = true;
        return;
    }
    if (id == kLocalBorderless) {
        bool nv_b = A.set_borderless ? A.set_borderless(nv != 0) : (nv != 0);
        g_set_line = std::string(T("Borderless window: ")) +
                     (nv_b ? T("On") : T("Off"));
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
    if (id == kLocalHideIp) {
        set_hide_ip(nv != 0);
        g_set_line = std::string(T("Hide IP (streamer mode): ")) +
                     (g_hide_ip ? T("On") : T("Off"));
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
    tooltip_clear();
    if (D.tip_bg)
        sui::set_visible(D.tip_bg, false);
    if (D.tip_win)
        sui::set_visible(D.tip_win, false);
    Rect br = sui::area(D.set_btn[row]);
    float pad = i18n::lang() == i18n::Lang::En ? 68.f : 78.f;
    float max_w = br.x2 - br.x1;
    for (int i = 0; i < n; i++) {
        std::string cap = (opts[i].selected ? "* " : "") + opts[i].label;
        max_w = std::max(max_w, std::round(caption_width(cap) + pad));
    }
    float bw = std::min(260.f, std::max(168.f, max_w));
    float pw = bw + 12.f;
    constexpr float kItemH = 26.f;
    constexpr float kStepH = 28.f;
    float ph = (float)n * kStepH + 10.f;
    const float dlg_h = g_dlg_h > 100.f ? g_dlg_h : kH;
    float px1 = std::max(24.f, std::min(kW - 24.f - pw, br.x2 + 6.f - pw));
    float py1 = br.y2 + 2.f;
    if (py1 + ph > dlg_h - 18.f)
        py1 = std::max(44.f, br.y1 - ph - 2.f);
    if (py1 + ph > dlg_h - 12.f)
        py1 = std::max(44.f, dlg_h - 12.f - ph);
    g_dd_open = true;
    g_dd_want_close = false;
    g_dd_mode = 1;
    g_dd_row = row;
    g_dd_id = id;
    D.dd_worlds.clear();
    D.dd_game0_idx = -1;
    D.dd_count = n;
    sui::set_area(D.dd_catch, {0, 0, kW, dlg_h});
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
            float iy1 = py1 + 6.f + (float)i * kStepH;
            sui::set_area(D.dd_opt[i], {px1 + 6.f, iy1, px1 + 6.f + bw, iy1 + kItemH});
            text(D.dd_opt[i], (opts[i].selected ? "* " : "") + opts[i].label);
            bool opt_ok = is_local_setting(id) || set_refusal(id, opts[i].val) == settings::Refusal::None;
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
    float bw = std::min(420.f, std::max(220.f, max_w));
    float pw = bw + 12.f;
    constexpr float kItemH = 26.f;
    constexpr float kStepH = 28.f;
    float ph = (float)n * kStepH + 10.f;
    const float dlg_h = g_dlg_h > 100.f ? g_dlg_h : kH;
    float px1 = std::max(24.f, std::min(kW - 24.f - pw, br.x1));
    float py1 = br.y2 + 2.f;
    if (py1 + ph > dlg_h - 18.f)
        py1 = std::max(44.f, br.y1 - ph - 2.f);
    if (py1 + ph > dlg_h - 12.f)
        py1 = std::max(44.f, dlg_h - 12.f - ph);
    g_dd_open = true;
    g_dd_want_close = false;
    g_dd_mode = 2;
    g_dd_row = -1;
    g_dd_id = -1;
    D.dd_count = n;
    sui::set_area(D.dd_catch, {0, 0, kW, dlg_h});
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
            float iy1 = py1 + 6.f + (float)i * kStepH;
            sui::set_area(D.dd_opt[i], {px1 + 6.f, iy1, px1 + 6.f + bw, iy1 + kItemH});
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
        std::string lb = (offers[i].selected ? "* " : "") + (partner.empty() ? ttl : (partner + ": " + ttl));
        labels.push_back(std::move(lb));
    }
    Rect br = sui::area(anchor);
    float pad = i18n::lang() == i18n::Lang::En ? 68.f : 78.f;
    float max_w = br.x2 - br.x1;
    for (const auto& lb : labels)
        max_w = std::max(max_w, std::round(caption_width(lb) + pad));
    float bw = std::min(420.f, std::max(220.f, max_w));
    float pw = bw + 12.f;
    constexpr float kItemH = 26.f;
    constexpr float kStepH = 28.f;
    float ph = (float)n * kStepH + 10.f;
    const float dlg_h = g_dlg_h > 100.f ? g_dlg_h : kH;
    float px1 = std::max(24.f, std::min(kW - 24.f - pw, br.x1));
    float py1 = br.y2 + 2.f;
    if (py1 + ph > dlg_h - 18.f)
        py1 = std::max(44.f, br.y1 - ph - 2.f);
    if (py1 + ph > dlg_h - 12.f)
        py1 = std::max(44.f, dlg_h - 12.f - ph);
    g_dd_open = true;
    g_dd_want_close = false;
    g_dd_mode = 3;
    g_dd_row = -1;
    g_dd_id = -1;
    D.dd_count = n;
    sui::set_area(D.dd_catch, {0, 0, kW, dlg_h});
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
            float iy1 = py1 + 6.f + (float)i * kStepH;
            sui::set_area(D.dd_opt[i], {px1 + 6.f, iy1, px1 + 6.f + bw, iy1 + kItemH});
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
            set_status(ok ? T("Switched galaxy menu back to Game0") : said,
                       ok ? kGreen : kRed, 8);
        } else if (!picked.slot.empty() && A.resume_pick) {
            bool ok = A.resume_pick(picked.slot, picked.planet, said);
            set_status(ok ? std::string(T("Loading ")) + picked.planet + "..." : said,
                       ok ? kYellow : kRed, 8);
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
        // BUG-1797 (DESIGN-12) / BUG-2021: off_in_rivals settings are disabled both during active Rivals stages and in Lobby when Rivals applies.
        bool masked = setting_masked_by_rivals(id);
        bool riv_stage = !masked && setting_stage_is_rivals(id);
        if (masked || riv_stage) {
            close_dropdown();
            g_set_line = masked ? T("Disabled during an active Rivals stage")
                                : T("Disabled in Rivals mode");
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
        bool cur = A.borderless ? A.borderless() : false;
        apply_set_value(id, !cur ? 1 : 0);
        return;
    }
    if (id == kLocalHideIp) {
        apply_set_value(id, !g_hide_ip ? 1 : 0);
        return;
    }
    const auto& d = settings::kDefs[id];
    int v = settings::get((settings::Id)id);
    int nv = d.max == 1 && d.min == 0 ? !v : (v >= d.max ? d.min : v + 1);
    apply_set_value(id, nv);
}

static void refresh_settings()
{
    auto e = settings_entries();
    int n = (int)e.size(), pages = std::max(1, (n + kSetRows - 1) / kSetRows);
    g_set_total = n;
    if (g_set_first < 0)
        g_set_first = 0;
    g_set_first = (g_set_first / kSetRows) * kSetRows;
    if (g_set_first >= n)
        g_set_first = (pages - 1) * kSetRows;
    bool guest = A.role() == 2, started = settings::started();
    const bool rivals_base = active_base_is_rivals();
    std::string note = guest ? T("The host decides these settings: you see them here.")
                       : started ? T("Live settings change now; the others are locked in play.")
                                 : T("Click to change. Live settings can change in play too.");
    if (text_width(note) > 680.f)
        note = cut_caption("", note, 680.f + 18.f);
    text(D.set_note, note);
    auto fit_set_btn = [](int row, const std::string& cap) {
        if (!D.set_btn[row])
            return;
        float pad = i18n::lang() == i18n::Lang::En ? 66.f : 76.f;
        float want_w = std::min(220.f, std::max(156.f, std::round(caption_width(cap) + pad)));
        float bx1 = 584.f - want_w;
        Rect br = sui::area(D.set_btn[row]);
        if (std::abs(br.x1 - bx1) > 0.5f || std::abs(br.x2 - 584.f) > 0.5f) {
            br.x1 = bx1;
            br.x2 = 584.f;
            sui::set_area(D.set_btn[row], br);
        }
        if (D.set_label[row]) {
            auto& lc = g_cache[D.set_label[row]];
            float lx2 = bx1 - 6.f;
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
        auto& c = g_cache[D.set_label[i]]; // a group header at the left, its settings indented
        float x1 = id < 0 ? 40.f : 52.f;
        bool box_changed = (c.box.x1 != x1);
        c.box.x1 = x1;
        if (id < 0 && std::abs(c.box.x2 - 464.f) > 0.5f) {
            c.box.x2 = 464.f;
            box_changed = true;
        }
        if (box_changed)
            fit(D.set_label[i], c);
        if (id == kLocalHdr) {
            text(D.set_label[i], T("Display (this PC)"));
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
            if (id == kLocalFps) {
                int fps = A.frame_target ? A.frame_target() : 0;
                text(D.set_label[i], std::string(T("Frame rate cap")) + (fps ? " *" : ""));
                color(D.set_label[i], fps ? kYellow : kWhite);
                bcap = fps == 0 ? T("Auto") : std::to_string(fps) + T(" fps");
            } else if (id == kLocalBorderless) {
                bool bl = A.borderless ? A.borderless() : false;
                text(D.set_label[i], std::string(T("Borderless window")) + (bl ? " *" : ""));
                color(D.set_label[i], bl ? kYellow : kWhite);
                bcap = bl ? T("On") : T("Off");
            } else if (id == kLocalFov) {
                int st = A.fov_step ? A.fov_step() : 0;
                text(D.set_label[i], std::string(T("Third-person FOV")) + (st ? " *" : ""));
                color(D.set_label[i], st ? kYellow : kWhite);
                bcap = st == 0 ? T("Default") : "+" + std::to_string(st * 3) + "\xC2\xB0";
            } else if (id == kLocalHideIp) {
                text(D.set_label[i], std::string(T("Hide IP (streamer mode)")) + (g_hide_ip ? " *" : ""));
                color(D.set_label[i], g_hide_ip ? kYellow : kWhite);
                bcap = g_hide_ip ? T("On") : T("Off");
            } else {
                bool custom = !i18n::is_auto();
                text(D.set_label[i], std::string(T("Language")) + (custom ? " *" : ""));
                color(D.set_label[i], custom ? kYellow : kWhite);
                bcap = i18n::is_auto() ? std::string(T("Auto")) : std::string(i18n::lang_display(i18n::lang()));
            }
            text(D.set_btn[i], bcap);
            fit_set_btn(i, bcap);
            enable(D.set_btn[i], true);
            g_locked_click.set_binding(D.set_btn[i], "set:" + std::to_string(id) + "\n" + bcap);
            text(D.set_tag[i], T("local"));
            color(D.set_tag[i], kGreen);
            continue;
        }
        const auto& d = settings::kDefs[id];
        int v = settings::get((settings::Id)id);
        bool masked = setting_masked_by_rivals(id);
        bool riv_stage = !masked && setting_stage_is_rivals(id);
        bool off_riv = masked || riv_stage;
        bool differs = !off_riv && v != active_setting_default(id, rivals_base);
        // BUG-2021: show effective Rivals value (value_label(id, 0), e.g. 100 % / Off) and disable button in BOTH
        // active Rivals stages and Lobby when Rivals suppresses this setting (hover tooltip still shows preserved Together value).
        std::string bcap = value_label(id, off_riv ? 0 : v);
        text(D.set_btn[i], bcap);
        fit_set_btn(i, bcap);
        std::string lbl = i18n::setting_label(d.key, d.label);
        if (differs)
            lbl += " *";
        text(D.set_label[i], lbl);
        color(D.set_label[i], off_riv ? kDim : (differs ? kYellow : kWhite));
        auto r = set_refusal(id);
        bool set_enabled = !off_riv && r == settings::Refusal::None;
        enable(D.set_btn[i], set_enabled);
        g_locked_click.set_binding(D.set_btn[i], set_enabled ? ("set:" + std::to_string(id) + "\n" + bcap) : std::string{});
        bool live = settings::is_live((settings::Id)id);
        bool locked = (!live || (id == settings::kSharedDna && settings::get(settings::kSharedDna) == 2)) && started; // (a guest too: the host's started flag)
        text(D.set_tag[i], off_riv ? T("off (Rivals)")
                           : locked ? T("locked")
                           : live   ? T("live")
                                    : T("session"));
        color(D.set_tag[i], off_riv ? kDim : locked ? kRed : live ? kGreen : kDim);
    }
    text(D.set_line, !g_set_line.empty() ? g_set_line
                     : T("* differs from the default. Live: the host can change it in play."));
    color(D.set_line, !g_set_line.empty() ? g_set_line_color : kDim);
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
        // BUG-1596: dynamically widen Space row buttons with full native border padding (+58 px, up to 280 px)
        // so captions like "Propose alliance" and "Switch to allies" never wrap or collide vertically.
        if (!rows[k].button.empty() && rows[k].on_click && D.space_button[i]) {
            float want_w = std::min(280.f, std::max(165.f, std::round(caption_width(rows[k].button) + 58.f)));
            float bx1 = 720.f - want_w;
            Rect br = sui::area(D.space_button[i]);
            if (std::abs(br.x1 - bx1) > 0.5f) {
                br.x1 = bx1;
                sui::set_area(D.space_button[i], br);
            }
            if (D.space_text[i]) {
                auto& tc = g_cache[D.space_text[i]];
                float tx2 = bx1 - 8.f;
                if (std::abs(tc.box.x2 - tx2) > 0.5f) {
                    tc.box.x2 = tx2;
                    fit(D.space_text[i], tc);
                }
            }
        } else if (D.space_text[i]) {
            auto& tc = g_cache[D.space_text[i]];
            if (std::abs(tc.box.x2 - 720.f) > 0.5f) {
                tc.box.x2 = 720.f;
                fit(D.space_text[i], tc);
            }
        }
    }
    if (rows.empty())
        text(D.space_text[0], T("Nothing here yet"));
    show(D.space_text[0], true);
    show(D.space_prev, pages > 1);
    show(D.space_next, pages > 1);
    // BUG-1597: disable < / > pager buttons at first/last Space page just like Rivals/Settings pages.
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
                                  : T("Rivals Stage Modes"));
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
        // BUG-1575, BUG-1593, BUG-1694: widen Rivals row buttons up to 320 px so Russian/Spanish/German labels never clip.
        if (!rows[k].button.empty() && rows[k].on_click && D.rivals_button[i]) {
            float want_w = std::min(320.f, std::max(165.f, std::round(caption_width(rows[k].button) + 58.f)));
            float bx1 = 720.f - want_w;
            Rect br = sui::area(D.rivals_button[i]);
            if (std::abs(br.x1 - bx1) > 0.5f) {
                br.x1 = bx1;
                sui::set_area(D.rivals_button[i], br);
            }
            if (D.rivals_text[i]) {
                auto& tc = g_cache[D.rivals_text[i]];
                float tx2 = bx1 - 8.f;
                if (std::abs(tc.box.x2 - tx2) > 0.5f) {
                    tc.box.x2 = tx2;
                    fit(D.rivals_text[i], tc);
                }
            }
        } else if (D.rivals_text[i]) {
            auto& tc = g_cache[D.rivals_text[i]];
            if (std::abs(tc.box.x2 - 720.f) > 0.5f) {
                tc.box.x2 = 720.f;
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
        } else if (id == kLocalHideIp) {
            title = T("Hide IP (streamer mode)");
            scope = T("local");
            help = T("On: hides IP addresses as ***.***.***.*** in the lobby, join list, and during vote popups (ideal for streams and recordings). Off: shows real IP addresses.");
        } else if (id == kLocalLang) {
            title = T("Language");
            scope = T("local");
            help = T("Switch the SporeCoop interface language between Auto (system language), English, Russian, Hungarian, Spanish, and Chinese. Saved in coop.ini.");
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
                       "(in Rivals each player always has their own evolution bar and wallet)";
            else
                help = i18n::setting_help(d.key, d.help);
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
                    x2 = std::max(x2, sui::screen_rect(D.root).x1 + 720.f);
                }
                if (mx >= rt.x1 && mx < x2 && my >= y1 && my < y2) {
                    hit = "rrow" + std::to_string(i);
                    break;
                }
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
    const double delay = (g_settings_tooltips_fix && (is_setting_tip(g_tip_hover_btn) || is_rivals_tip(g_tip_hover_btn)))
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
    auto it = g_named.find(g_tip_shown_btn);
    if (it == g_named.end() || !it->second || !sui::visible(it->second)) {
        g_tip_shown_btn.clear();
        g_tip_shown_text.clear();
        hide_tip();
        return;
    }
    constexpr float kTipMargin = 36.f;
    constexpr float kTipMaxW = 680.f; // stays strictly inside [36, kW - 36] of the 760 px modal
    auto show_tip_bg = [&](float tx, float ty, float tw, float th) {
        if (!D.tip_bg)
            return;
        sui::set_area(D.tip_bg, {tx + 4.f, ty + 4.f, tx + tw - 4.f, ty + th - 4.f});
        sui::bring_to_front(D.root, D.tip_bg);
        sui::set_visible(D.tip_bg, true);
    };
    Rect br = sui::area(it->second);
    float wrap_px = i18n::lang() == i18n::Lang::Ru ? 540.f : 580.f;
    bool want_multi = g_settings_tooltips_fix &&
                      (g_tip_shown_text.find('\n') != std::string::npos ||
                       tip_text_width(g_tip_shown_text) + 44.f > kTipMaxW);
    std::vector<std::string> lines = want_multi ? tooltip_wrap::wrap(g_tip_shown_text, wrap_px, kTipMaxLines) : std::vector<std::string>{};
    const float dlg_h = g_dlg_h > 100.f ? g_dlg_h : kH;
    if (lines.size() <= 1) {
        hide_tip_lines();
        float tw = std::min(kTipMaxW, std::max(140.f, std::round(tip_text_width(g_tip_shown_text) + 44.f)));
        float th = 32.f;
        float tx = std::max(kTipMargin, std::min(kW - kTipMargin - tw, (br.x1 + br.x2 - tw) * 0.5f));
        float ty = br.y1 - th - 6.f;
        // BUG-1623: for lobby creation/give row buttons directly below the chat log (y=338..429), place the tooltip
        // below the button so it does not cover chat lines.
        bool lobby_below_chat = !g_settings_page && !g_space_page && !g_rivals_page && A.role() != 0 &&
                                br.y1 >= 400.f && br.y1 <= 470.f && (br.y2 + th + 6.f <= dlg_h - 12.f);
        if (ty < 40.f || lobby_below_chat)
            ty = br.y2 + 6.f;
        if (ty + th > dlg_h - 12.f)
            ty = std::max(40.f, dlg_h - 12.f - th);
        show_tip_bg(tx, ty, tw, th);
        sui::set_area(D.tip_win, {tx, ty, tx + tw, ty + th});
        sui::set_caption(D.tip_win, g_tip_shown_text);
        sui::bring_to_front(D.root, D.tip_win);
        sui::set_visible(D.tip_win, true);
        return;
    }
    // BUG-1584: multi-line wrapped 9-slice tooltip card with opaque dark backing inside the modal frame
    // and flush-left child labels (gold header on Settings rows).
    float max_w = 0.f;
    for (const auto& ln : lines)
        max_w = std::max(max_w, tip_text_width(ln));
    float tw = std::min(kTipMaxW, std::max(300.f, std::round(max_w + 68.f)));
    float th = 30.f + (float)lines.size() * 20.f;
    bool is_set = is_setting_tip(g_tip_shown_btn) || is_rivals_tip(g_tip_shown_btn);
    float tx = is_set ? std::round((kW - tw) * 0.5f)
                      : std::max(kTipMargin, std::min(kW - kTipMargin - tw, (br.x1 + br.x2 - tw) * 0.5f));
    tx = std::max(kTipMargin, std::min(kW - kTipMargin - tw, tx));
    float ty = br.y1 - th - 6.f;
    if (ty < 108.f)
        ty = br.y2 + 6.f;
    if (ty + th > dlg_h - 12.f)
        ty = std::max(44.f, dlg_h - 12.f - th);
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
    // Update static button/header labels on live language switch (BUG-1575) and widen Report button (BUG-1579:
    // +72 px accounts for Spore's 46 px pill borders + Cyrillic glyph width so "Сообщить об ошибке" never clips).
    std::string rcap = T("Report a problem");
    text(D.report_btn, rcap);
    if (D.report_btn) {
        float want_w = i18n::lang() == i18n::Lang::En
                           ? 210.f
                           : std::min(320.f, std::max(210.f, std::round(caption_width(rcap) + 72.f)));
        Rect rr = sui::area(D.report_btn);
        float rx1 = 720.f - want_w;
        if (std::abs(rr.x1 - rx1) > 0.5f) {
            rr.x1 = rx1;
            sui::set_area(D.report_btn, rr);
        }
        if (D.version) {
            auto& vc = g_cache[D.version];
            float vx2 = rx1 - 10.f;
            if (std::abs(vc.box.x2 - vx2) > 0.5f) {
                vc.box.x2 = vx2;
                fit(D.version, vc);
            }
        }
    }
    text(D.settings_btn, T("Settings"));
    text(D.space_btn, T("Space >"));
    text(D.rivals_btn, T("Rivals >"));
    text(D.send_btn, T("Send"));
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
    // a session leaves the window on the step of its role (the next session of a guest is a join again), also one
    // joined or hosted from the console while the window was closed
    if (int r = A.role())
        g_step = r == 2 ? kStepJoin : kStepHost;
    if (!g_name_first_fix && g_step == kStepName) // (switched off after the start: the 0.7.11 window, no name step)
        g_step = kStepChoose;
    ensure_menu_button();
    pause_menu_tick();
    if (g_dialog.open && !D.root) {
        build_dialog();
        g_lang_applied_rev = 0; // force initial label sizing (e.g. Report button width for non-English)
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
    if (g_dialog.open && g_dialog.raise) {
        // on top of every UI layer (in game the HUD layers cover the menu layer and take
        // the mouse): a direct child of the main window, brought to the front
        g_dialog.raise = false;
        Win main = sui::main_window();
        if (Win p = sui::parent(D.root))
            if (p != main)
                sui::remove_child(p, D.root);
        if (sui::parent(D.root) != main)
            sui::add_child(main, D.root);
        sui::bring_to_front(main, D.root);
        sui::set_flag(D.root, sui::kFlagAlwaysInFront, true);
    }
    if (g_dialog.open && g_recenter_fix)
        place_window(D.root);
    show(D.root, g_dialog.open && H->time_seconds() >= g_aside_until && !g_shot_hide);
    if (g_shot_hide && D.root && !sui::visible(D.root))
        g_shot_hidden_applied = true;
    if (g_dd_want_close) {
        g_dd_want_close = false;
        if (g_dd_open)
            close_dropdown();
    }
    if (!g_dialog.open) {
        close_dropdown();
        if (D.tip_bg)
            sui::set_visible(D.tip_bg, false);
        if (D.tip_win)
            sui::set_visible(D.tip_win, false);
        if (A.lan_scan)
            A.lan_scan(false);
        return;
    }
    int role = A.role();
    bool lobby = role != 0;
    bool space = lobby && A.mode && A.mode() == modes::kSpace;
    bool rivals_on = rivals::enabled();
    if (!space)
        g_space_page = false;
    if (!lobby || !rivals_on)
        g_rivals_page = false;
    if (!lobby)
        g_settings_page = false;
    bool sett = lobby && g_settings_page && !g_space_page && !g_rivals_page;
    bool rpage = lobby && g_rivals_page && !g_space_page && !sett;
    if (g_dd_open && ((g_dd_mode == 1 && !sett) ||
                      ((g_dd_mode == 2 || g_dd_mode == 3) && (!in_menu() || sett || g_space_page || rpage))))
        close_dropdown();
    if (D.saves_btn && (lobby || g_step != kStepChoose || !in_menu()))
        show(D.saves_btn, false);
    if (D.share_more && (!lobby || g_space_page || sett || rpage))
        show(D.share_more, false);
    for (Win w : D.page_name)
        show(w, !lobby && g_step == kStepName);
    for (Win w : D.page_choose)
        show(w, !lobby && g_step == kStepChoose);
    for (Win w : D.page_host)
        show(w, !lobby && g_step == kStepHost);
    for (Win w : D.page_join)
        show(w, !lobby && g_step == kStepJoin);
    show(D.back_btn, !lobby && (g_step == kStepHost || g_step == kStepJoin));
    show(D.status, !lobby);
    if (lobby)
        show(D.update_btn, false);
    for (Win w : D.page_lobby)
        show(w, lobby && !g_space_page && !sett && !rpage);
    for (Win w : D.page_settings)
        show(w, sett);
    for (Win w : D.page_space)
        show(w, lobby && g_space_page);
    for (Win w : D.page_rivals)
        show(w, rpage);
    bool show_sbtn = space && !g_space_page && !sett && !rpage;
    show(D.space_btn, show_sbtn);
    { // WP-R1 (BUG-0794): Rivals / Race button in lobby top bar (shares right side with Space > when in Space)
        bool show_rbtn = lobby && rivals_on && !g_space_page && !sett && !rpage;
        show(D.rivals_btn, show_rbtn);
        if (show_rbtn) {
            bool in_rivals_stage = rivals::valid_stage(rivals::current_stage()) && rivals::active_in_stage();
            std::string rcap = in_rivals_stage ? T("Race >") : T("Rivals >");
            text(D.rivals_btn, rcap);
            if (show_sbtn) {
                std::string scap = T("Space >");
                float pad = i18n::lang() == i18n::Lang::En ? 60.f : 68.f;
                float sw = std::max(116.f, std::min(144.f, std::round(caption_width(scap) + pad)));
                float rw = std::max(128.f, std::min(172.f, std::round(caption_width(rcap) + pad)));
                float sx1 = 720.f - sw;
                float rx2 = sx1 - 6.f;
                float rx1 = std::max(422.f, rx2 - rw);
                sui::set_area(D.rivals_btn, {rx1, 66, rx2, 98});
                sui::set_area(D.space_btn, {sx1, 66, 720, 98});
            } else {
                float rw = std::max(140.f, std::min(184.f, std::round(caption_width(rcap) + 64.f)));
                sui::set_area(D.rivals_btn, {720.f - rw, 66, 720, 98});
            }
        } else if (show_sbtn) {
            sui::set_area(D.space_btn, {580, 66, 720, 98});
        }
    }
    if (!lobby || g_space_page || sett || rpage) {
        show(D.chat_up, false);
        show(D.chat_down, false);
    }
    text(D.subtitle, lobby && g_space_page ? T("CO-OP: SPACE")
                     : rpage               ? T("CO-OP: RIVALS")
                     : sett                ? T("CO-OP: SETTINGS")
                     : lobby && show_sbtn && rivals_on && i18n::lang() != i18n::Lang::En ? T("LOBBY")
                     : lobby               ? T("CO-OP LOBBY")
                                           : T("CO-OP"));
    if (A.version_line)
        text(D.version, format_footer_version(A.version_line()));
    if (A.lan_scan)
        A.lan_scan(!lobby);
    if (lobby && g_space_page)
        refresh_space();
    else if (rpage)
        refresh_rivals();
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
    g_dialog.vote_auto = false;
    if (g_ok) {
        sui::set_state_provider(debug_state);
        sui::register_commands();
    }
    // BUG-0765: the first start (no name chosen yet: coop.ini still has the default name) begins with the name
    bool chosen = load_str("ui", "name_chosen", "0") == "1";
    g_step = g_name_first_fix && !chosen && (A.name().empty() || A.name() == "Player") ? kStepName : kStepChoose;
}

void first_start()
{
    g_step = kStepName;
    g_settings_page = g_space_page = false;
    g_dialog.name_pending = true;
    set_status("", kYellow);
}

void open(bool on)
{
    if (g_dialog.request(on) && !on) {
        g_locked_click.cancel_dialog();
        g_locked_edit_ctl.cancel_dialog();
        g_chat_wrap.reset();
        g_chat_scroll = 0;
        tooltip_clear();
    }
    g_dirty = true;
}

void open_for_vote()
{
    vote_changed();
    g_settings_page = false;
    g_space_page = false;
    g_rivals_page = false;
    g_dialog.request(true, true);
    g_dirty = true;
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
        text(D.address, format_address_line(A.role() == 1, A.host_address()));
    g_dirty = true;
}

bool is_open() { return g_dialog.open; }

void test_reset()
{
    g_locked_click.cancel_dialog();
    g_locked_edit_ctl.cancel_dialog();
    g_hold_lobby_until = 0;
    g_settings_page = false;
    g_space_page = false;
    g_rivals_page = false;
    g_rivals_first = 0;
    g_shot_hide = false;
    g_shot_hidden_applied = false;
    g_shot_tag.clear();
    g_shot_caption.clear();
    g_chat_wrap.reset();
    g_chat_scroll = 0;
    tooltip_clear();
    g_tip_clicked = false;
    if (D.host_pw_edit)
        sui::set_edit_text(D.host_pw_edit, "");
    if (D.join_pw_edit)
        sui::set_edit_text(D.join_pw_edit, "");
    open(false);
}

void open_lobby()
{
    g_settings_page = false;
    g_space_page = false;
    g_rivals_page = false;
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

void tick()
{
    if (!g_ok)
        return;
    // F9: show/hide the co-op window anywhere in the game. BUG-0713: a press the game window took (mouse.h), not
    // the physical key: F9 in another program toggled the window (input.window off: the old polling)
    mouse::install((HWND)H->game_window());
    mouse::set_key_handler(on_window_key);
    if (g_esc_close_pending) {
        g_esc_close_pending = false;
        if (g_dd_open) {
            g_dd_want_close = true;
            g_dirty = true;
        } else {
            open(false);
        }
    }
    static uint32_t s_f9_seen = mouse::key_presses(VK_F9);
    bool f9_press = mouse::key_pressed(VK_F9, s_f9_seen);
    bool f9 = mouse::g_window_input ? f9_press : (GetAsyncKeyState(VK_F9) & 0x8000) != 0;
    if (f9 && (mouse::g_window_input || !g_f9_down))
        open(!g_dialog.open);
    g_f9_down = f9;
    // The galaxy menu's intro cinematic (~10 s, starting ~16 s after the menu came up unless the
    // start-up video was skipped with Escape) holds the game's input lock: the game drops every click
    // on the menu, so a click on our "Co-op" item did nothing (seen in coop_ui.py on GOG 2024, where
    // the menu is reached faster; docs/re/space.md 7.9). The button press is seen here instead: on our
    // item the mod presses Escape for the player (the game's own skip of the intro, the menu's key
    // handler) and opens the window once the menu takes clicks again. (Ending the intro with EndCinematic in the
    // menu, as before a load, left the menu broken: an access violation in UTFWin::Window::SetFlag
    // from App::Canvas::Tick 10 s later, or a game that stopped answering.)
    if (g_menu_drop_fix && g_menu_btn && !in_menu())
        g_menu_btn = g_menu_parent = nullptr;
    // BUG-0145: the primary click from the window's messages (mouse.h), not the physical left button
    HWND gw = (HWND)H->game_window();
    mouse::install(gw);
    uint32_t nclicks = mouse::clicks();
    bool lb = mouse::g_fix ? nclicks != g_lb_seen : (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    g_lb_seen = nclicks;
    locked_click_tick(mouse::g_fix && lb);
    locked_edit_tick(mouse::g_fix && lb);
    if (mouse::g_fix)
        g_lb_down = false;
    // menu_intro_playing() (mode-checked) before any call on the item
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
    // the game also drops clicks for ~2-3 s after the intro is over (a click 1 s or 2 s after its end
    // did nothing, 3 s after it worked; GOG 2024 lane 9): the window opens when it takes clicks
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
            g_skip_since = g_intro_over = 0; // (the intro ends on its own after ~10 s; a load may have left the menu)
        }
    }
    double now = H->time_seconds();
    tooltip_tick(now, mouse::g_fix && lb);
    shot_hide_tick(now);
    report_tick(now);
    if (g_status_until > 0 && now >= g_status_until) { // a message of a finished action (BUG-0104)
        g_status.clear();
        g_status_until = 0;
        g_dirty = true;
    }
    double period = g_dialog.open ? 0.25 : 1.0;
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
    mouse::set_key_handler(nullptr);
    g_esc_close_pending = false;
    g_shot_hide = false;
    g_shot_hidden_applied = false;
    g_shot_tag.clear();
    g_shot_caption.clear();
    g_chat_wrap.reset();
    g_chat_scroll = 0;
    tooltip_clear();
    close_dropdown();
    if (D.tip_bg)
        sui::set_visible(D.tip_bg, false);
    if (D.tip_win)
        sui::set_visible(D.tip_win, false);
    if (D.root)
        sui::set_visible(D.root, false);
    if (g_ok)
        if (Win pm = pause_menu()) // the next mod instance makes its own (this one's handler dies with the DLL)
            if (Win mine = sui::find(pm, kIdPauseReport))
                sui::set_visible(mine, false);
    if (g_menu_btn && (!g_menu_drop_fix || in_menu()))
        sui::set_visible(g_menu_btn, false);
}

std::string debug_state()
{
    static const char* const steps[] = {"name", "choose", "host", "join"};
    std::string s = "open=" + std::to_string(g_dialog.open) + " page=" +
                    (A.role() ? (g_space_page ? "space" : g_rivals_page ? "rivals" : g_settings_page ? "settings" : "lobby")
                              : "connect") +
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
    if (D.root) { // the window's frame on the screen (tests: ui_golden crops it)
        Rect r = sui::screen_rect(D.root);
        snprintf(b, sizeof b, "window %.0f %.0f %.0f %.0f %d\n", r.x1, r.y1, r.x2, r.y2, (int)sui::visible(D.root));
        s += b;
        // the texts that vary between runs (ui_golden masks them): addresses, ports, pings, the version, chat, LAN
        std::vector<std::pair<std::string, Win>> areas = {
            {"session", D.session}, {"hostaddr", D.address}, {"version", D.version}, {"lanhdr", D.lan_hdr},
            {"statusline", D.status}, {"world", D.world}, {"creationline", D.creation}, {"creationupline", D.creation_up}, {"setline", D.set_line},
            {"meline", D.me_line}, {"hosthint", D.host_hint}};
        for (int i = 0; i < 4; i++)
            areas.push_back({"ping" + std::to_string(i), D.row_ping[i]});
        for (int i = 0; i < 5; i++)
            areas.push_back({"chatline" + std::to_string(i), D.chat_lines[i]});
        for (auto& [nm, w] : areas)
            if (w) {
                Rect a = sui::screen_rect(w);
                snprintf(b, sizeof b, "area %s %.0f %.0f %.0f %.0f %d\n", nm.c_str(), a.x1, a.y1, a.x2, a.y2,
                         (int)sui::visible(w));
                s += b;
            }
    }
    if (g_menu_btn && in_menu()) { // never a call on an item of a menu that is gone (BUG-0163)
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
            cap.assign(sui::edit_text(w).size(), '*'); // BUG-0867: never leak raw password in uistate / logs
        else if (name == "address")
            cap = mask_addr_text(sui::edit_text(w)); // CORE-06: never leak raw IP when streamer mode is on
        else if (name == "name" || name == "port" || name == "chatedit")
            cap = sui::edit_text(w);
        else
            cap = sui::caption(w);
        snprintf(b, sizeof b, "%s %.0f %.0f %.0f %.0f %d '%s'\n", name.c_str(), r.x1, r.y1, r.x2, r.y2, (int)vis,
                 cap.c_str());
        s += b;
    }
    if (D.tip_win) { // BUG-0874, BUG-1584: hover tooltip state for UI tests (flattened to single line, no 256-byte truncation)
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
    { // F2: the colour of each row's swatch (ARGB; tests)
        auto rows = A.players ? A.players() : std::vector<PlayerRow>{};
        for (size_t i = 0; i < rows.size() && i < 4; i++) {
            char cb[96];
            snprintf(cb, sizeof cb, "rowcolor %u id=%u argb=%08X\n", (unsigned)i, (unsigned)rows[i].id, rows[i].color);
            s += cb;
        }
    }
    for (int i = 0; i < 5; i++)
        if (D.chat_lines[i] && !sui::caption(D.chat_lines[i]).empty())
            s += "chat '" + sui::caption(D.chat_lines[i]) + "'\n";
    if (D.session)
        s += "session '" + sui::caption(D.session) + "'\n";
    if (D.world) {
        // BUG-1805: refresh() returns early while F9 is closed, leaving stale text on D.world; read live world_line.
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
    if (D.address)
        s += "hostaddr '" + sui::caption(D.address) + "'\n";
    s += "privacy hide_ip=" + std::string(g_hide_ip ? "1" : "0") + " vote_auto=" + (g_dialog.vote_auto ? "1" : "0") +
         " lang=" + i18n::lang_code(i18n::lang()) + "\n";
    for (int i = 0; i < kSetRows; i++) // the settings rows on the page now: key, value, editable, tag
        if (D.set_id[i] >= 0 && D.set_btn[i] && sui::visible(D.set_btn[i])) {
            int id = D.set_id[i];
            if (is_local_setting(id)) {
                const char* key = id == kLocalFps ? "display.frame_target"
                                  : id == kLocalBorderless ? "display.borderless"
                                  : id == kLocalFov ? "display.fov"
                                  : id == kLocalHideIp ? "display.hide_ip"
                                                       : "display.lang";
                int val = id == kLocalFps ? (A.frame_target ? A.frame_target() : 0)
                          : id == kLocalBorderless ? (A.borderless && A.borderless() ? 1 : 0)
                          : id == kLocalFov ? (A.fov_step ? A.fov_step() : 0)
                          : id == kLocalHideIp ? (g_hide_ip ? 1 : 0)
                                               : (int)i18n::lang();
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

bool russian() { return i18n::is_ru(); }

void set_russian(bool ru)
{
    i18n::set_lang(ru ? i18n::Lang::Ru : i18n::Lang::En, false);
    g_lang_rev++;
    g_chat_wrap.reset();
    g_chat_scroll = 0;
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
