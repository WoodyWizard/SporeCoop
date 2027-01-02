// Pure, host-testable Cosmic Glass F9 "Mods" Tab layout geometry, 6-tab header width guard,
// filtering/paging/selection state machine, memory/badge/peer formatting, and row-identity
// helpers for LockedClickController (BUG-2234).
// Zero Win32 / UTFWin / SporeKit dependencies so it compiles cleanly on both Linux host (tests/)
// and Windows MinGW-32 (mods/coop/coop_ui.cpp).
#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "tooltip_wrap.h"
#include "ui_layout.h"

namespace coop_ui::mods_layout {

using Rect = ui_layout::Box;
using Shell = ui_layout::ShellMetrics;

// Layout constants aligned with coop_ui.cpp and tools/tests/coop_ui.py (BUTTON_PAD = 46).
inline constexpr float kButtonPad = 46.f;
inline constexpr int kMaxRows = 9;
inline constexpr int kMinRows = 5;
inline constexpr int kFilterCount = 5;
inline constexpr int kHeaderTabCount = 6;
inline constexpr int kMaxDetailPeers = 4;
inline constexpr int kMaxDetailOpts = 4;
inline constexpr int kMaxDescLines = 4;

// Semantic kind / tier / policy / peer / option constants (kept as int constants for low-friction ABI/UI wiring).
inline constexpr int kModKindSdk = 0;
inline constexpr int kModKindPackage = 1;
inline constexpr int kModKindExternal = 2;

inline constexpr int kTierClientOnly = 0;
inline constexpr int kTierOptional = 1;
inline constexpr int kTierRequired = 2;

inline constexpr int kOptToggle = 0;
inline constexpr int kOptChoice = 1;
inline constexpr int kOptIntRange = 2;

inline constexpr int kPeerOk = 0;
inline constexpr int kPeerOptional = 1;
inline constexpr int kPeerMissing = 2;
inline constexpr int kPeerMismatch = 3;
inline constexpr int kPeerPending = 4;

inline constexpr int kPolicyWarn = 0;
inline constexpr int kPolicyStrict = 1;
inline constexpr int kPolicyPermissive = 2;

inline constexpr int kMemOk = 0;
inline constexpr int kMemWarn = 1;
inline constexpr int kMemCritical = 2;

// -----------------------------------------------------------------------------
// Data View Models (decoupled from modsdk.cpp)
// -----------------------------------------------------------------------------

enum class ModFilterCat : int {
    All = 0,
    Sdk = 1,
    Packages = 2,
    External = 3,
    Issues = 4,
};

enum class ModRowStatus : int {
    Active = 0,
    Disabled = 1,
    ClientOnly = 2,
    RestartRequired = 3,
    Mismatch = 4,
    Conflict = 5,
    Error = 6,
    ExternalInfo = 7,
};

enum class SemanticColor : int {
    Green = 0,
    Gold = 1,
    Blue = 2,
    Red = 3,
    Amber = 4,
    Dim = 5,
};

// Cosmic Glass ARGB palette matching mods/coop/coop_ui.cpp.
inline uint32_t semantic_argb(SemanticColor c)
{
    switch (c) {
    case SemanticColor::Green: return 0xFF8CF08Cu;
    case SemanticColor::Gold:  return 0xFFFFCC4Du;
    case SemanticColor::Blue:  return 0xFF7AD4FFu;
    case SemanticColor::Red:   return 0xFFFF7A6Au;
    case SemanticColor::Amber: return 0xFFFF9A3Cu;
    case SemanticColor::Dim:   return 0xFF9DB8CCu;
    default:                   return 0xFFFFFFFFu;
    }
}

struct ModUiOption {
    std::string key;
    std::string label;
    std::string tooltip;
    int kind = kOptToggle; // 0 = toggle, 1 = choice, 2 = int_range
    int value = 0;
    int min_val = 0;
    int max_val = 1;
    std::vector<std::string> choices;
    bool host_synced = false;
    bool editable = true;
};

enum class PeerMismatchKind : uint8_t {
    None = 0,
    PeerMissing,  // remote peer lacks this mod that local has
    LocalMissing, // local player lacks this mod that remote host has
    PeerExtra,    // remote peer has an extra mod that local lacks
    VersionDiff,  // both have the mod, versions differ
    HashDiff,     // both have the mod, content hashes differ
};

struct ModPeerEntry {
    std::string peer_name;
    int status_code = kPeerOk; // 0=ok, 1=optional, 2=missing, 3=mismatch, 4=pending
    std::string detail;        // e.g. "Host: OK", "Bob: Missing v1.2"
    std::string version_note;  // structured non-localized note (e.g. "v1.2" or "hash") for 5-locale formatting
    PeerMismatchKind mismatch_kind = PeerMismatchKind::None;
    bool blocking = false;     // true only when policy strictly blocks joining on this mismatch
};

struct ModUiEntry {
    std::string id;
    std::string name;
    std::string version;
    std::string author;
    std::string description;
    int kind = kModKindSdk;      // 0=SDK, 1=Package, 2=External
    int tier = kTierClientOnly;  // 0=ClientOnly, 1=Optional, 2=Required
    ModRowStatus status = ModRowStatus::Active;
    bool enabled = true;
    bool toggleable = true;
    bool restart_needed = false;
    std::string hash_short;
    std::string path_hint;
    std::string conflict_reason;
    std::vector<std::string> claims;
    std::vector<std::string> dependencies;
    std::vector<ModPeerEntry> peers;
    std::vector<ModUiOption> options;
};

struct MemHealthUi {
    int used_mb = 0;
    int limit_mb = 2048;
    int free_mb = 2048;
    int largest_block_mb = 1024;
    bool laa_enabled = false;
    int severity = kMemOk; // 0=ok, 1=warn (<350 MB free or >80%), 2=critical (<180 MB free or <64 MB largest block)
};

struct ModsSnapshot {
    std::vector<ModUiEntry> entries;
    int mismatch_policy = kPolicyWarn;
    bool is_host = false;
    bool in_session = false;
    int total_sdk = 0;
    int total_packages = 0;
    int total_external = 0;
    int issue_count = 0;
    MemHealthUi mem;
};

// -----------------------------------------------------------------------------
// Geometry & Measurement Primitives
// -----------------------------------------------------------------------------

inline float caption_width(const std::string& s)
{
    return tooltip_wrap::measure(s);
}

inline float text_width(const std::string& s)
{
    return tooltip_wrap::measure(s) + 30.f;
}

// Only prepend " v" when version begins with an ASCII digit ('0'..'9'), or " " when already
// prefixed with 'v'/'V' followed by a digit. Eliminates bogus "vinstalled", "vloaded", "vexternal", "vv1.0".
inline std::string format_version_suffix(const std::string& version)
{
    if (version.empty())
        return {};
    const unsigned char c0 = (unsigned char)version[0];
    if (c0 >= '0' && c0 <= '9')
        return " v" + version;
    if ((c0 == 'v' || c0 == 'V') && version.size() > 1 &&
        (unsigned char)version[1] >= '0' && (unsigned char)version[1] <= '9')
        return " " + version;
    return {};
}

// Strip trailing '.' and ASCII whitespace before appending "..." so truncated filenames never show "....".
inline void strip_trailing_ellipsis_chars(std::string& s)
{
    while (!s.empty() && (s.back() == '.' || s.back() == ' '))
        s.pop_back();
}

// Pure integer option step (P1-24): steps by +1 or -1 with clean wrap across [lo, hi] so every value is reachable.
inline int step_int_option(int cur, int min_val, int max_val, int delta = 1)
{
    const int lo = std::min(min_val, max_val);
    const int hi = std::max(min_val, max_val);
    if (lo == hi)
        return lo;
    const int c = std::clamp(cur, lo, hi);
    if (delta < 0)
        return c <= lo ? hi : (c - 1);
    return c >= hi ? lo : (c + 1);
}

// Pure integer stepper layout (REA-B-02): splits an option button slot into independent '<' decrement button,
// centered value readout ("0 / 50"), and '>' increment button so click direction never depends on raw HWND coords
// and stays intact across window resizes and 0.5 s delayed LockedClickController fallback dispatch.
inline void split_int_stepper_rects(const Rect& obr, Rect& dec_btn, Rect& val_lbl, Rect& inc_btn)
{
    const float bw = std::clamp(std::floor(obr.w() * 0.22f), 28.f, 32.f);
    dec_btn = {obr.x1, obr.y1, obr.x1 + bw, obr.y2};
    inc_btn = {obr.x2 - bw, obr.y1, obr.x2, obr.y2};
    val_lbl = {dec_btn.x2 + 2.f, obr.y1 + 2.f, std::max(dec_btn.x2 + 12.f, inc_btn.x1 - 2.f), obr.y2 - 2.f};
}

// Pure paginated dropdown slice for choice options with > max_slots (10) entries (P1-23, up to 32 entries).
// Reserves the final 2 slots for "< Prev" and "Next >" when total_choices > max_slots, making every entry reachable.
struct ChoiceDropdownPage {
    bool paginated = false;
    int page = 0;
    int pages = 1;
    int first_idx = 0;
    int item_count = 0;
    int prev_slot = -1;
    int next_slot = -1;
    int total_slots = 0;
};

inline ChoiceDropdownPage compute_choice_dropdown_page(int total_choices, int req_page, int max_slots = 10)
{
    ChoiceDropdownPage out;
    if (total_choices <= 0 || max_slots <= 0)
        return out;
    if (total_choices <= max_slots) {
        out.paginated = false;
        out.page = 0;
        out.pages = 1;
        out.first_idx = 0;
        out.item_count = total_choices;
        out.total_slots = total_choices;
        return out;
    }
    const int per_page = std::max(1, max_slots - 2);
    out.paginated = true;
    out.pages = (total_choices + per_page - 1) / per_page;
    out.page = std::clamp(req_page, 0, out.pages - 1);
    out.first_idx = out.page * per_page;
    out.item_count = std::min(per_page, total_choices - out.first_idx);
    out.prev_slot = out.item_count;
    out.next_slot = out.item_count + 1;
    out.total_slots = out.item_count + 2;
    return out;
}

inline bool rect_valid(const Rect& r)
{
    return r.x2 > r.x1 && r.y2 > r.y1;
}

inline bool rect_inside(const Rect& inner, const Rect& outer, float eps = 0.01f)
{
    if (!rect_valid(inner) || !rect_valid(outer))
        return false;
    return inner.x1 >= outer.x1 - eps && inner.y1 >= outer.y1 - eps &&
           inner.x2 <= outer.x2 + eps && inner.y2 <= outer.y2 + eps;
}

inline bool rects_overlap(const Rect& a, const Rect& b, float eps = 0.01f)
{
    if (!rect_valid(a) || !rect_valid(b))
        return false;
    return a.x1 < b.x2 - eps && b.x1 < a.x2 - eps &&
           a.y1 < b.y2 - eps && b.y1 < a.y2 - eps;
}

inline bool button_fits_caption(const Rect& btn, const std::string& cap, float button_pad = kButtonPad)
{
    return rect_valid(btn) && (caption_width(cap) + button_pad <= btn.w() + 0.01f);
}

// Shrink excess padding above kButtonPad uniformly if a horizontal strip of buttons would exceed max_w.
// Never shrinks any button below ceil(caption_width(cap) + kButtonPad).
template <size_t N>
inline void fit_button_strip_widths(std::array<float, N>& widths, const std::array<float, N>& min_widths,
                                    float gap, float max_w)
{
    float total = gap * (float)(N > 0 ? N - 1 : 0);
    float min_total = total;
    for (size_t i = 0; i < N; ++i) {
        total += widths[i];
        min_total += min_widths[i];
    }
    if (total <= max_w)
        return;
    const float excess_avail = total - min_total;
    if (excess_avail <= 0.f) {
        widths = min_widths;
        return;
    }
    const float need_cut = std::min(excess_avail, total - max_w);
    const float keep_ratio = std::max(0.f, (excess_avail - need_cut) / excess_avail);
    for (size_t i = 0; i < N; ++i) {
        const float extra = widths[i] - min_widths[i];
        widths[i] = min_widths[i] + std::floor(extra * keep_ratio);
    }
}

// -----------------------------------------------------------------------------
// Responsive Mods Tab Layout (Wide Two-Column & Compact Single-Column)
// -----------------------------------------------------------------------------

struct ModRowRects {
    Rect row_bg;
    Rect name_lbl;
    Rect badge_lbl;
    Rect action_btn;
};

struct ModsButtonCaptions {
    std::string back = "< Back";
    std::string search_lbl = "Search:";
    std::string row_action = "Disabled";
    std::string policy = "Policy: Warn";
    std::string rescan = "Rescan";
    std::string copy = "Copy";
    std::string folder = "Folder";
    std::string prev = "<";
    std::string next = ">";
    std::string opt_action = "Change";
    std::string options = "Options";
};

struct ModsLayout {
    bool two_col = true;
    bool compact = false;
    bool compact_inspector = false;
    bool toolbar_two_rows = false;
    bool footer_split = false;
    int row_count = kMinRows;
    int detail_desc_count = kMaxDescLines;
    int detail_peer_count = kMaxDetailPeers;

    Rect card;
    Rect list_area;

    // Toolbar controls
    Rect back_btn;
    Rect search_lbl;
    Rect search_box;
    std::array<Rect, kFilterCount> filter_pills{};

    // Empty list 2-line centered rects (inside list_area)
    Rect empty_title;
    Rect empty_sub;

    // Paged list rows (valid for i in [0, row_count))
    std::array<ModRowRects, kMaxRows> rows{};

    // Detail / Inspector card (right panel in wide mode; bottom strip or full compact inspector in narrow mode)
    Rect detail_card;
    Rect detail_title;
    Rect detail_meta;
    std::array<Rect, kMaxDescLines> detail_desc_lines{};
    Rect detail_meta_sub;
    Rect detail_peers_hdr;
    std::array<Rect, kMaxDetailPeers> detail_peers{};
    Rect detail_opts_div;
    Rect detail_opts_hdr;
    Rect detail_opt_prev;
    Rect detail_opt_page;
    Rect detail_opt_next;
    std::array<Rect, kMaxDetailOpts> detail_opt_lbl{};
    std::array<Rect, kMaxDetailOpts> detail_opt_btn{};
    Rect compact_opts_btn;

    // Bottom footer bar
    Rect mem_lbl;
    Rect policy_btn;
    Rect rescan_btn;
    Rect copy_btn;
    Rect folder_btn;
    Rect prev_btn;
    Rect page_lbl;
    Rect next_btn;
};

// Right-align a fitted label rect flush against slot.x2 (never exceeding slot bounds).
inline Rect align_right_label_rect(const Rect& slot, const std::string& label_text)
{
    const float w = std::min(slot.w(), text_width(label_text));
    return {std::max(slot.x1, slot.x2 - w), slot.y1, slot.x2, slot.y2};
}

inline ModsLayout compute_mods_layout(const ui_layout::ShellMetrics& sh,
                                      const std::array<std::string, kFilterCount>& filter_labels,
                                      int lang_pad = 52,
                                      const ModsButtonCaptions& caps = {},
                                      int peer_rows = kMaxDetailPeers,
                                      int desc_lines = kMaxDescLines,
                                      bool has_meta_sub = true,
                                      bool compact_inspector = false)
{
    ModsLayout lo;
    // Visual P0-2: give 1280x720 (body ~1116x515) full two-column Inspector + Options without
    // altering global ui_layout::ShellMetrics::two_col for Lobby/Creations/Settings.
    lo.two_col = (sh.body.w() >= 900.f && sh.body.h() >= 450.f);
    lo.compact = sh.compact;
    lo.compact_inspector = !lo.two_col && compact_inspector;
    lo.card = sh.body;

    const bool snug_v = sh.compact || (sh.body.h() < 560.f);
    const float pad_x = sh.compact ? 14.f : 18.f;
    const float pad_y = snug_v ? 8.f : 12.f;
    const float ix1 = sh.body.x1 + pad_x;
    const float ix2 = sh.body.x2 - pad_x;
    const float iy1 = sh.body.y1 + pad_y;
    const float iy2 = sh.body.y2 - pad_y;
    const float iw = std::max(1.f, ix2 - ix1);

    // Guarantee every button width strictly obeys caption_width + BUTTON_PAD (46 px) <= btn_w.
    const float btn_pad = std::max(kButtonPad + 2.f, (float)lang_pad);
    const float pill_gap = 6.f;

    // 1. Filter pills sizing
    std::array<float, kFilterCount> pill_w{};
    std::array<float, kFilterCount> pill_min_w{};
    for (int i = 0; i < kFilterCount; ++i) {
        pill_min_w[i] = std::max(60.f, std::ceil(caption_width(filter_labels[i]) + kButtonPad));
        pill_w[i] = std::max(66.f, std::ceil(caption_width(filter_labels[i]) + btn_pad));
    }
    fit_button_strip_widths(pill_w, pill_min_w, pill_gap, iw);
    float pills_total_w = pill_gap * (float)(kFilterCount - 1);
    for (int i = 0; i < kFilterCount; ++i)
        pills_total_w += pill_w[i];

    // 2. Toolbar row(s): back_btn, search_lbl ("Search:"), search_box, filter_pills[5]
    const float back_w = std::max(104.f, std::ceil(caption_width(caps.back) + btn_pad));
    const float search_lbl_w = std::max(54.f, std::min(120.f, std::ceil(caption_width(caps.search_lbl) + 20.f)));
    const float min_search_1row = 148.f;
    const float need_1row = back_w + 10.f + search_lbl_w + 6.f + min_search_1row + 12.f + pills_total_w;
    // Visual P2-5: split toolbar only when 1 row truly overflows iw (1280x720 stays crisp 1-row).
    lo.toolbar_two_rows = (need_1row > iw);

    float toolbar_bottom = iy1;
    if (!lo.toolbar_two_rows) {
        const float tb_h = snug_v ? 30.f : 32.f;
        lo.back_btn = {ix1, iy1, ix1 + back_w, iy1 + tb_h};
        lo.search_lbl = {lo.back_btn.x2 + 10.f, iy1 + 3.f, lo.back_btn.x2 + 10.f + search_lbl_w, iy1 + tb_h - 3.f};

        float px = ix2;
        for (int i = kFilterCount - 1; i >= 0; --i) {
            px -= pill_w[i];
            lo.filter_pills[i] = {px, iy1 + 1.f, px + pill_w[i], iy1 + tb_h - 1.f};
            px -= pill_gap;
        }
        const float sx1 = lo.search_lbl.x2 + 6.f;
        const float sx2_max = lo.filter_pills[0].x1 - 12.f;
        const float sw = std::min(240.f, std::max(60.f, sx2_max - sx1));
        lo.search_box = {sx1, iy1 + 1.f, sx1 + sw, iy1 + tb_h - 1.f};
        toolbar_bottom = iy1 + tb_h;
    } else {
        const float tb_h = 28.f;
        const float tb_gap = 6.f;
        lo.back_btn = {ix1, iy1, ix1 + back_w, iy1 + tb_h};

        const float avail_search = std::max(80.f, ix2 - (lo.back_btn.x2 + 10.f + search_lbl_w + 6.f));
        const float sw = std::min(240.f, avail_search);
        lo.search_box = {ix2 - sw, iy1 + 1.f, ix2, iy1 + tb_h - 1.f};
        lo.search_lbl = {lo.search_box.x1 - 6.f - search_lbl_w, iy1 + 2.f, lo.search_box.x1 - 6.f, iy1 + tb_h - 2.f};

        // Visual P2-5: left-align row 2 filter pills on narrow screens (800x600) cleanly under Back.
        const float y2 = iy1 + tb_h + tb_gap;
        float px = ix1;
        for (int i = 0; i < kFilterCount; ++i) {
            lo.filter_pills[i] = {px, y2, px + pill_w[i], y2 + tb_h};
            px += pill_w[i] + pill_gap;
        }
        toolbar_bottom = y2 + tb_h;
    }

    // 3. Bottom footer bar: mem_lbl, policy_btn, rescan_btn, copy_btn, folder_btn, prev_btn, page_lbl, next_btn
    const float f_btn_h = snug_v ? 28.f : 32.f;
    const float f_gap = 6.f;

    std::array<float, 4> util_min_w = {
        std::max(108.f, std::ceil(caption_width(caps.policy) + kButtonPad)),
        std::max(78.f, std::ceil(caption_width(caps.rescan) + kButtonPad)),
        std::max(74.f, std::ceil(caption_width(caps.copy) + kButtonPad)),
        std::max(78.f, std::ceil(caption_width(caps.folder) + kButtonPad)),
    };
    std::array<float, 4> util_w = {
        std::max(114.f, std::ceil(caption_width(caps.policy) + btn_pad)),
        std::max(84.f, std::ceil(caption_width(caps.rescan) + btn_pad)),
        std::max(78.f, std::ceil(caption_width(caps.copy) + btn_pad)),
        std::max(84.f, std::ceil(caption_width(caps.folder) + btn_pad)),
    };

    const float prev_w = std::max(58.f, std::ceil(caption_width(caps.prev) + kButtonPad + 2.f));
    const float next_w = std::max(58.f, std::ceil(caption_width(caps.next) + kButtonPad + 2.f));
    const float page_w = sh.compact ? 54.f : 64.f;
    const float pager_w = prev_w + 4.f + page_w + 4.f + next_w;

    const float util_sum_pref = util_w[0] + util_w[1] + util_w[2] + util_w[3] + 3.f * f_gap;
    lo.footer_split = (util_sum_pref + 12.f + pager_w > iw);

    float footer_top = iy2;
    const float fy2 = iy2;
    const float fy1 = fy2 - f_btn_h;

    if (!lo.footer_split) {
        // Row F2: [policy][rescan][copy][folder] ... [prev][page][next]
        // Row F1: [mem_lbl (full width)]
        fit_button_strip_widths(util_w, util_min_w, f_gap, iw - pager_w - 12.f);
        float ux = ix1;
        lo.policy_btn = {ux, fy1, ux + util_w[0], fy2};
        ux = lo.policy_btn.x2 + f_gap;
        lo.rescan_btn = {ux, fy1, ux + util_w[1], fy2};
        ux = lo.rescan_btn.x2 + f_gap;
        lo.copy_btn = {ux, fy1, ux + util_w[2], fy2};
        ux = lo.copy_btn.x2 + f_gap;
        lo.folder_btn = {ux, fy1, ux + util_w[3], fy2};

        lo.next_btn = {ix2 - next_w, fy1, ix2, fy2};
        lo.page_lbl = {lo.next_btn.x1 - 4.f - page_w, fy1 + 3.f, lo.next_btn.x1 - 4.f, fy2 - 3.f};
        lo.prev_btn = {lo.page_lbl.x1 - 4.f - prev_w, fy1, lo.page_lbl.x1 - 4.f, fy2};

        const float my2 = fy1 - 6.f;
        const float my1 = my2 - 22.f;
        lo.mem_lbl = {ix1, my1, ix2, my2};
        footer_top = my1;
    } else {
        // Narrow mode (e.g. 800x600):
        // Row F2: [policy][rescan][copy][folder]
        // Row F1: [mem_lbl (left)] ... [prev][page][next] (right)
        fit_button_strip_widths(util_w, util_min_w, f_gap, iw);
        float ux = ix1;
        lo.policy_btn = {ux, fy1, ux + util_w[0], fy2};
        ux = lo.policy_btn.x2 + f_gap;
        lo.rescan_btn = {ux, fy1, ux + util_w[1], fy2};
        ux = lo.rescan_btn.x2 + f_gap;
        lo.copy_btn = {ux, fy1, ux + util_w[2], fy2};
        ux = lo.copy_btn.x2 + f_gap;
        lo.folder_btn = {ux, fy1, ux + util_w[3], fy2};

        const float my2 = fy1 - 6.f;
        const float my1 = my2 - f_btn_h;
        lo.next_btn = {ix2 - next_w, my1, ix2, my2};
        lo.page_lbl = {lo.next_btn.x1 - 4.f - page_w, my1 + 3.f, lo.next_btn.x1 - 4.f, my2 - 3.f};
        lo.prev_btn = {lo.page_lbl.x1 - 4.f - prev_w, my1, lo.page_lbl.x1 - 4.f, my2};
        lo.mem_lbl = {ix1, my1 + 3.f, lo.prev_btn.x1 - 10.f, my2 - 3.f};
        footer_top = my1;
    }

    // 4. Content area split: Wide (~56% list + 12px gap + ~44% inspector) vs Compact (list + detail strip or inspector)
    const float gap_v = snug_v ? 6.f : 10.f;
    const float content_top = toolbar_bottom + gap_v;
    const float content_bot = footer_top - gap_v;

    const int eff_peers = std::clamp(peer_rows, 1, kMaxDetailPeers);
    const int eff_desc = std::clamp(desc_lines, 1, kMaxDescLines);
    lo.detail_peer_count = eff_peers;
    lo.detail_desc_count = eff_desc;

    auto layout_opt_header_and_rows = [&](float dx1, float dx2, float dy, float dy_max, bool spacious) {
        const float opt_hdr_h = spacious ? 26.f : 24.f;
        const float opt_pbtn_w = 40.f;
        const float opt_plbl_w = 54.f;
        lo.detail_opt_next = {dx2 - opt_pbtn_w, dy, dx2, dy + opt_hdr_h};
        lo.detail_opt_page = {lo.detail_opt_next.x1 - 4.f - opt_plbl_w, dy + 2.f,
                              lo.detail_opt_next.x1 - 4.f, dy + opt_hdr_h - 2.f};
        lo.detail_opt_prev = {lo.detail_opt_page.x1 - 4.f - opt_pbtn_w, dy,
                              lo.detail_opt_page.x1 - 4.f, dy + opt_hdr_h};
        lo.detail_opts_hdr = {dx1, dy + (spacious ? 2.f : 1.f),
                              std::max(dx1 + 60.f, lo.detail_opt_prev.x1 - 6.f),
                              dy + opt_hdr_h - (spacious ? 2.f : 1.f)};
        dy += opt_hdr_h + (spacious ? 6.f : 4.f);

        const float rem_h = std::max(1.f, dy_max - dy);
        const float opt_gap = (rem_h < 100.f) ? 2.f : (spacious ? 8.f : 4.f);
        // Visual P1-1 + VIS-B-14: clamp option button height to <= 28 px (native toggle_on_n.png height) so knobs
        // stay round while preserving >= 26 px comfortable target height in compact 800x600 inspector.
        const float opt_h = std::clamp(std::floor((rem_h - opt_gap * (float)(kMaxDetailOpts - 1)) /
                                                  (float)kMaxDetailOpts),
                                       18.f, 28.f);
        const float opt_btn_min = std::ceil(caption_width(caps.opt_action) + kButtonPad);
        const float opt_btn_pref = std::max(86.f, std::ceil(caption_width(caps.opt_action) + btn_pad));
        const float opt_btn_w = std::max(opt_btn_min, std::min(std::floor((dx2 - dx1) * 0.46f), opt_btn_pref));
        for (int k = 0; k < kMaxDetailOpts; ++k) {
            const float oy = dy + (float)k * (opt_h + opt_gap);
            lo.detail_opt_btn[k] = {dx2 - opt_btn_w, oy, dx2, oy + opt_h};
            lo.detail_opt_lbl[k] = {dx1 + 6.f, oy + 2.f, lo.detail_opt_btn[k].x1 - 10.f, oy + opt_h - 2.f};
        }
    };

    if (lo.two_col) {
        const float col_gap = 12.f;
        const float left_w = std::floor((iw - col_gap) * 0.56f);
        lo.list_area = {ix1, content_top, ix1 + left_w, content_bot};
        lo.detail_card = {lo.list_area.x2 + col_gap, content_top, ix2, content_bot};

        // Right inspector panel internals (cleanly adapts between 1280x720 ~363..399px and 1440x1080 ~580px).
        // Visual V2-P0-1: non-spacious line heights stay >= 19px (21px pitch) to clear Spore's 18px glyphs
        // whenever card height permits, falling back to 18px/19px pitch only on extreme 4-peer 2-row stress cases.
        const bool spacious = lo.detail_card.h() >= 470.f;
        const float dpad_x = spacious ? 14.f : 8.f;
        const float dpad_y = spacious ? 12.f : 8.f;
        const float dx1 = lo.detail_card.x1 + dpad_x;
        const float dx2 = lo.detail_card.x2 - dpad_x;
        const float dy_max = lo.detail_card.y2 - dpad_y;
        float dy = lo.detail_card.y1 + dpad_y;

        // Minimum options block height (header 24 + gap 4 + 4x22 buttons + 3x4 gaps = 128px)
        const float opt_min_h = 128.f;
        const float avail_upper = (dy_max - dy) - opt_min_h;
        // Comfortable non-spacious upper height at 21px line pitch (clears 18px font with 3px gap)
        const float comfy_upper = 24.f + 22.f + (float)eff_desc * 19.f + (float)std::max(0, eff_desc - 1) * 2.f +
                                  (has_meta_sub ? 22.f : 0.f) + 6.f + 22.f + (float)eff_peers * 19.f +
                                  (float)std::max(0, eff_peers - 1) * 2.f + 10.f;
        const bool tight_nonspacious = !spacious && (comfy_upper > avail_upper);

        const float ttl_h = spacious ? 24.f : (tight_nonspacious ? 20.f : 22.f);
        const float ttl_gap = spacious ? 4.f : 2.f;
        const float meta_h = spacious ? 20.f : (tight_nonspacious ? 18.f : 19.f);
        const float meta_gap = spacious ? 5.f : (tight_nonspacious ? 2.f : 3.f);
        const float dline_h = spacious ? 20.f : (tight_nonspacious ? 18.f : 19.f);
        const float dline_gap = spacious ? 2.f : (tight_nonspacious ? 1.f : 2.f);
        const float msub_h = spacious ? 18.f : (tight_nonspacious ? 18.f : 19.f);
        const float msub_gap = spacious ? 4.f : (tight_nonspacious ? 2.f : 3.f);
        const float sec_gap = spacious ? 10.f : (tight_nonspacious ? 4.f : 6.f);
        const float hdr_h = spacious ? 20.f : (tight_nonspacious ? 18.f : 19.f);
        const float hdr_gap = spacious ? 4.f : (tight_nonspacious ? 2.f : 3.f);
        const float peer_h = spacious ? 22.f : (tight_nonspacious ? 18.f : 19.f);
        const float peer_gap = spacious ? 4.f : (tight_nonspacious ? 1.f : 2.f);

        lo.detail_title = {dx1, dy, dx2, dy + ttl_h};
        dy += ttl_h + ttl_gap;

        lo.detail_meta = {dx1, dy, dx2, dy + meta_h};
        dy += meta_h + meta_gap;

        // Visual P0-3 + P2-7: top-anchored single-line description labels (zero centering, zero jump).
        for (int li = 0; li < eff_desc; ++li) {
            lo.detail_desc_lines[li] = {dx1, dy, dx2, dy + dline_h};
            dy += dline_h + (li + 1 < eff_desc ? dline_gap : 0.f);
        }
        if (has_meta_sub) {
            dy += msub_gap;
            lo.detail_meta_sub = {dx1, dy, dx2, dy + msub_h};
            dy += msub_h;
        }
        dy += sec_gap;

        lo.detail_peers_hdr = {dx1, dy, dx2, dy + hdr_h};
        dy += hdr_h + hdr_gap;

        // Visual P2-2: dynamic peer section height from actual peer rows (1..4), eliminating dead 89px chasm.
        for (int p = 0; p < eff_peers; ++p) {
            lo.detail_peers[p] = {dx1 + 6.f, dy, dx2, dy + peer_h};
            dy += peer_h + (p + 1 < eff_peers ? peer_gap : 0.f);
        }

        const float div_top = dy + (spacious ? 5.f : (tight_nonspacious ? 3.f : 5.f));
        lo.detail_opts_div = {dx1, div_top, dx2, div_top + 2.f};
        dy += spacious ? 12.f : (tight_nonspacious ? 7.f : 10.f);

        layout_opt_header_and_rows(dx1, dx2, dy, dy_max, spacious);
    } else if (!lo.compact_inspector) {
        // Compact list mode (800x600 / 960x640 / 1024x768): full-width list + 56px 2-line detail bar + Options button
        const float compact_detail_h = 56.f;
        lo.detail_card = {ix1, content_bot - compact_detail_h, ix2, content_bot};
        const float ob_w = std::max(104.f, std::ceil(caption_width(caps.options) + btn_pad));
        const float ob_h = 28.f;
        const float ob_y = std::floor(lo.detail_card.y1 + (compact_detail_h - ob_h) * 0.5f);
        lo.compact_opts_btn = {ix2 - 10.f - ob_w, ob_y, ix2 - 10.f, ob_y + ob_h};
        const float text_x2 = std::max(ix1 + 120.f, lo.compact_opts_btn.x1 - 10.f);
        lo.detail_title = {ix1 + 10.f, lo.detail_card.y1 + 6.f, text_x2, lo.detail_card.y1 + 26.f};
        lo.detail_meta = {ix1 + 10.f, lo.detail_card.y1 + 30.f, text_x2, lo.detail_card.y1 + 50.f};
        lo.list_area = {ix1, content_top, ix2, lo.detail_card.y1 - 6.f};
    } else {
        // Compact inspector/options subview (800x600): expands detail_card over full content area so options are reachable.
        // VIS-B-14: cap compact description to 2 crisp lines so all 4 option toggle pills stay >= 26 px tall (never 23 px squish).
        lo.detail_card = {ix1, content_top, ix2, content_bot};
        lo.list_area = lo.detail_card;
        const float dpad_x = 12.f;
        const float dpad_y = 6.f;
        const float dx1 = lo.detail_card.x1 + dpad_x;
        const float dx2 = lo.detail_card.x2 - dpad_x;
        const float dy_max = lo.detail_card.y2 - dpad_y;
        float dy = lo.detail_card.y1 + dpad_y;

        const float ob_w = std::max(104.f, std::ceil(caption_width(caps.options) + btn_pad));
        lo.compact_opts_btn = {dx2 - ob_w, dy, dx2, dy + 28.f};
        lo.detail_title = {dx1, dy + 2.f, std::max(dx1 + 100.f, lo.compact_opts_btn.x1 - 10.f), dy + 26.f};
        dy += 29.f;

        lo.detail_meta = {dx1, dy, dx2, dy + 19.f};
        dy += 21.f;

        const int comp_desc = std::min(eff_desc, 2);
        lo.detail_desc_count = comp_desc;
        for (int li = 0; li < comp_desc; ++li) {
            lo.detail_desc_lines[li] = {dx1, dy, dx2, dy + 19.f};
            dy += 19.f + (li + 1 < comp_desc ? 2.f : 0.f);
        }
        if (has_meta_sub) {
            dy += 3.f;
            lo.detail_meta_sub = {dx1, dy, dx2, dy + 18.f};
            dy += 18.f;
        }
        dy += 4.f;

        lo.detail_peer_count = 1;
        lo.detail_peers[0] = {dx1, dy, dx2, dy + 19.f};
        dy += 22.f;

        lo.detail_opts_div = {dx1, dy, dx2, dy + 2.f};
        dy += 5.f;

        layout_opt_header_and_rows(dx1, dx2, dy, dy_max, /*spacious=*/false);
    }

    // 5. Empty state 2-line centered rects inside list_area (Visual P0-4)
    {
        const float em_h = 24.f + 6.f + 22.f;
        const float ey1 = lo.list_area.y1 + std::max(10.f, std::floor((lo.list_area.h() - em_h) * 0.44f));
        const float ex1 = lo.list_area.x1 + 12.f;
        const float ex2 = lo.list_area.x2 - 12.f;
        lo.empty_title = {ex1, ey1, ex2, std::min(lo.list_area.y2 - 26.f, ey1 + 24.f)};
        lo.empty_sub = {ex1, lo.empty_title.y2 + 6.f, ex2, std::min(lo.list_area.y2 - 4.f, lo.empty_title.y2 + 28.f)};
    }

    // 6. Paged list rows (5..9 dynamically from available height)
    // VIS-B-17: preserve fixed compact list height even while compact Inspector is expanded so opening/closing
    // the Inspector at 800x600 never changes row_count or resets page 2 back to page 1.
    const float compact_list_h = std::max(1.f, (content_bot - 56.f - 6.f) - content_top);
    const float list_h = lo.two_col ? std::max(1.f, lo.list_area.h()) : compact_list_h;
    const float min_pitch = 38.f;
    const float max_pitch = 56.f;
    lo.row_count = std::clamp((int)std::floor(list_h / min_pitch), kMinRows, kMaxRows);

    const float pitch = std::min(max_pitch, std::floor(list_h / (float)lo.row_count));
    const float row_h = std::max(26.f, std::min(44.f, pitch - 5.f));
    const float rx1 = lo.list_area.x1;
    const float rx2 = lo.list_area.x2;
    const float rw = rx2 - rx1;
    const float rpad = 8.f;

    const float act_min_w = std::ceil(caption_width(caps.row_action) + kButtonPad);
    const float act_w = std::max(std::max(86.f, act_min_w), std::ceil(caption_width(caps.row_action) + btn_pad));
    // Visual P1-1: center toggle pill vertically at native <= 28px height so circular knob never stretches.
    const float act_h = std::min(28.f, std::max(22.f, row_h - 6.f));
    const float badge_w = rw >= 600.f ? 148.f : 132.f;

    for (int i = 0; i < lo.row_count; ++i) {
        const float y = lo.list_area.y1 + (float)i * pitch;
        const float act_y1 = std::floor(y + (row_h - act_h) * 0.5f);
        ModRowRects& rr = lo.rows[i];
        rr.row_bg = {rx1, y, rx2, y + row_h};
        rr.action_btn = {rx2 - rpad - act_w, act_y1, rx2 - rpad, act_y1 + act_h};
        // Visual P1-7: right-aligned badge slot anchored 8px inside row_click_r.x2 (action_btn.x1 - 4px).
        const float badge_x2 = rr.action_btn.x1 - 12.f;
        rr.badge_lbl = {badge_x2 - badge_w, y + 4.f, badge_x2, y + row_h - 4.f};
        rr.name_lbl = {rx1 + rpad, y + 4.f, rr.badge_lbl.x1 - 8.f, y + row_h - 4.f};
    }

    return lo;
}

// -----------------------------------------------------------------------------
// 6-Tab Responsive Header Width Guard (Lobby, Creations, Mods, Settings, Rivals, Space)
// -----------------------------------------------------------------------------

struct HeaderTabsFitResult {
    bool ok = false;
    bool used_tight_spacing = false;
    bool used_compact_caption = false;
    bool subtitle_visible = false;
    float sub_avail = 0.f;
    float tabs_total_w = 0.f;
    Rect close_rect;
    Rect subtitle_rect;
    std::array<Rect, kHeaderTabCount> tab_rects{};
    std::array<bool, kHeaderTabCount> tab_visible{};
    std::array<std::string, kHeaderTabCount> effective_captions{};
    std::string failure_reason;
};

// Strip an optional count badge suffix such as " (12)" or " (9)" without truncating the base label.
inline std::string strip_badge_suffix(const std::string& cap)
{
    const size_t pos = cap.rfind(" (");
    if (pos != std::string::npos && pos > 0 && !cap.empty() && cap.back() == ')')
        return cap.substr(0, pos);
    return cap;
}

// Canonical tab indices: 0=Lobby, 1=Creations, 2=Mods, 3=Settings, 4=Rivals/Race, 5=Space.
// Mirrors coop_ui.cpp's right-to-left header layout (Lobby hidden when sh.compact == true),
// with responsive padding/gap tightening and optional badge-suffix fallback for ultra-narrow 800x600.
inline HeaderTabsFitResult verify_header_tabs_fit(
    const ui_layout::ShellMetrics& sh,
    const std::array<std::string, kHeaderTabCount>& tab_labels,
    int lang_pad = 52,
    const std::array<bool, kHeaderTabCount>& visible_mask = {true, true, true, true, true, true},
    bool allow_compact_fallback = true)
{
    HeaderTabsFitResult res;
    const float close_sz = sh.compact ? 30.f : 34.f;
    const float hy_mid = sh.header.y1 + sh.header.h() * 0.5f;
    const float tab_h = sh.compact ? 30.f : 34.f;
    const float ty1 = std::floor(hy_mid - tab_h * 0.5f);
    const float ty2 = ty1 + tab_h;

    res.close_rect = {sh.header.x2 - close_sz, std::floor(hy_mid - close_sz * 0.5f),
                      sh.header.x2, std::floor(hy_mid + close_sz * 0.5f)};

    // Compact mode hides the Lobby tab (index 0), matching coop_ui.cpp:6168.
    for (int i = 0; i < kHeaderTabCount; ++i) {
        res.tab_visible[i] = visible_mask[i] && !(sh.compact && i == 0);
        res.effective_captions[i] = tab_labels[i];
    }

    auto attempt_layout = [&](const std::array<std::string, kHeaderTabCount>& caps, float pad, float gap,
                              float close_gap, float min_tw, std::array<Rect, kHeaderTabCount>& out_rects,
                              float& out_left, float& out_total_w) -> bool {
        out_rects = {};
        float tabs_left = res.close_rect.x1 - close_gap;
        float right_edge = tabs_left;
        int vis_count = 0;
        for (int i = kHeaderTabCount - 1; i >= 0; --i) {
            if (!res.tab_visible[i])
                continue;
            const float need_min = std::ceil(caption_width(caps[i]) + kButtonPad);
            const float tw = std::max(std::max(min_tw, need_min),
                                      std::min(210.f, std::round(caption_width(caps[i]) + pad)));
            tabs_left -= tw;
            out_rects[i] = {tabs_left, ty1, tabs_left + tw, ty2};
            tabs_left -= gap;
            vis_count++;
        }
        out_left = vis_count > 0 ? (tabs_left + gap) : right_edge;
        out_total_w = vis_count > 0 ? (right_edge - out_left) : 0.f;
        return out_left >= sh.header.x1 - 0.01f;
    };

    const float pref_pad = std::max(kButtonPad + 2.f, (float)lang_pad);
    float left_edge = 0.f;
    float total_w = 0.f;
    // VIS-B-25: 6 px tab gap in compact 800x600 mode gives CO-OP: LOBBY (+8 px) room without losing section title.
    float active_gap = sh.compact ? 6.f : 8.f;
    float active_close_gap = sh.compact ? 10.f : 12.f;

    // Pass 1: standard Cosmic Glass spacing (pad=52/56, gap=6/8, close_gap=10/12, min_tw=78)
    bool fits = attempt_layout(res.effective_captions, pref_pad, active_gap, active_close_gap, 78.f,
                               res.tab_rects, left_edge, total_w);

    // Pass 2: tighten spacing down to BUTTON_PAD (46 px) and 4px gaps without touching captions
    if (!fits) {
        res.used_tight_spacing = true;
        active_gap = 4.f;
        active_close_gap = 6.f;
        fits = attempt_layout(res.effective_captions, kButtonPad, 4.f, 6.f, 64.f, res.tab_rects, left_edge, total_w);
    }

    // Pass 3: on ultra-narrow 800x600 when both Settings (N) and Mods (N) badges are present simultaneously,
    // drop the optional count suffix from Settings first (then Mods only if still needed), keeping full localized words.
    if (!fits && allow_compact_fallback) {
        const int fallback_order[2] = {3, 2}; // Settings first, then Mods
        for (int idx : fallback_order) {
            if (!res.tab_visible[idx])
                continue;
            const std::string stripped = strip_badge_suffix(res.effective_captions[idx]);
            if (stripped != res.effective_captions[idx]) {
                res.effective_captions[idx] = stripped;
                res.used_compact_caption = true;
                fits = attempt_layout(res.effective_captions, kButtonPad, 4.f, 6.f, 64.f,
                                      res.tab_rects, left_edge, total_w);
                if (fits)
                    break;
            }
        }
    }

    res.tabs_total_w = total_w;
    res.sub_avail = (left_edge - active_gap) - sh.header.x1;
    if (res.sub_avail >= 68.f) {
        res.subtitle_visible = true;
        res.subtitle_rect = {sh.header.x1, std::floor(hy_mid - 14.f),
                             sh.header.x1 + res.sub_avail, std::floor(hy_mid + 14.f)};
    } else {
        res.subtitle_visible = false;
        res.subtitle_rect = {};
    }

    // Strict independent audit of every invariant
    if (!rect_inside(res.close_rect, sh.header)) {
        res.failure_reason = "close button outside header";
        return res;
    }
    for (int i = 0; i < kHeaderTabCount; ++i) {
        if (!res.tab_visible[i])
            continue;
        const Rect& r = res.tab_rects[i];
        if (!rect_inside(r, sh.header)) {
            res.failure_reason = "tab " + std::to_string(i) + " ('" + res.effective_captions[i] + "') overflows header";
            return res;
        }
        if (r.x2 > res.close_rect.x1 - active_close_gap + 0.01f) {
            res.failure_reason = "tab " + std::to_string(i) + " intrudes into close button margin";
            return res;
        }
        if (!button_fits_caption(r, res.effective_captions[i], kButtonPad)) {
            res.failure_reason = "tab " + std::to_string(i) + " ('" + res.effective_captions[i] +
                                 "') violates BUTTON_PAD=46";
            return res;
        }
        if (rects_overlap(r, res.close_rect)) {
            res.failure_reason = "tab " + std::to_string(i) + " overlaps close button";
            return res;
        }
        if (res.subtitle_visible && rects_overlap(r, res.subtitle_rect)) {
            res.failure_reason = "tab " + std::to_string(i) + " overlaps subtitle";
            return res;
        }
        for (int j = i + 1; j < kHeaderTabCount; ++j) {
            if (res.tab_visible[j] && rects_overlap(r, res.tab_rects[j])) {
                res.failure_reason = "tabs " + std::to_string(i) + " and " + std::to_string(j) + " overlap";
                return res;
            }
        }
    }
    if (res.subtitle_visible && !rect_inside(res.subtitle_rect, sh.header)) {
        res.failure_reason = "subtitle outside header";
        return res;
    }

    res.ok = true;
    return res;
}

// -----------------------------------------------------------------------------
// Pure Filtering, Sorting, Paging & Selection State Machine
// -----------------------------------------------------------------------------

// UTF-8 lowercase supporting ASCII and Cyrillic (U+0401, U+0410..U+042F) for case-insensitive search.
inline std::string utf8_lower(const std::string& s)
{
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        uint32_t cp = 0;
        const size_t step = tooltip_wrap::next_cp(s, i, cp);
        if (cp >= 'A' && cp <= 'Z') {
            out.push_back((char)(cp - 'A' + 'a'));
        } else if (cp >= 0x0410u && cp <= 0x042Fu) {
            cp += 0x20u;
            out.push_back((char)(0xC0u | (cp >> 6)));
            out.push_back((char)(0x80u | (cp & 0x3Fu)));
        } else if (cp == 0x0401u) { // Cyrillic Yo -> yo
            out.push_back((char)0xD1u);
            out.push_back((char)0x91u);
        } else {
            out.append(s, i, step);
        }
        i += step;
    }
    return out;
}

inline bool is_issue_entry(const ModUiEntry& e)
{
    if (e.status == ModRowStatus::Mismatch || e.status == ModRowStatus::Conflict ||
        e.status == ModRowStatus::Error || e.status == ModRowStatus::RestartRequired)
        return true;
    if (!e.conflict_reason.empty())
        return true;
    for (const auto& p : e.peers) {
        if (p.status_code == kPeerMissing || p.status_code == kPeerMismatch)
            return true;
    }
    return false;
}

inline bool matches_filter_cat(const ModUiEntry& e, ModFilterCat cat)
{
    switch (cat) {
    case ModFilterCat::All:      return true;
    case ModFilterCat::Sdk:      return e.kind == kModKindSdk;
    case ModFilterCat::Packages: return e.kind == kModKindPackage;
    case ModFilterCat::External: return e.kind == kModKindExternal;
    case ModFilterCat::Issues:   return is_issue_entry(e);
    default:                     return true;
    }
}

inline bool entry_matches_query(const ModUiEntry& e, const std::string& lowered_query)
{
    if (lowered_query.empty())
        return true;
    if (utf8_lower(e.name).find(lowered_query) != std::string::npos)
        return true;
    if (utf8_lower(e.id).find(lowered_query) != std::string::npos)
        return true;
    if (utf8_lower(e.author).find(lowered_query) != std::string::npos)
        return true;
    if (utf8_lower(e.description).find(lowered_query) != std::string::npos)
        return true;
    return false;
}

inline std::vector<int> filter_entries(const std::vector<ModUiEntry>& entries, ModFilterCat filter_cat,
                                       const std::string& search_query)
{
    std::vector<int> out;
    out.reserve(entries.size());
    const std::string q = utf8_lower(search_query);
    for (int i = 0; i < (int)entries.size(); ++i) {
        if (matches_filter_cat(entries[i], filter_cat) && entry_matches_query(entries[i], q))
            out.push_back(i);
    }
    return out;
}

inline int entry_sort_rank(const ModUiEntry& e)
{
    if (e.status == ModRowStatus::Error || e.status == ModRowStatus::Conflict || e.status == ModRowStatus::Mismatch)
        return 0;
    if (is_issue_entry(e))
        return 1;
    if (e.kind == kModKindSdk)
        return 2;
    if (e.kind == kModKindPackage)
        return 3;
    return 4;
}

inline void sort_filtered_indices(const std::vector<ModUiEntry>& entries, std::vector<int>& indices)
{
    std::stable_sort(indices.begin(), indices.end(), [&](int a, int b) {
        const auto& ea = entries[(size_t)a];
        const auto& eb = entries[(size_t)b];
        const int ra = entry_sort_rank(ea);
        const int rb = entry_sort_rank(eb);
        if (ra != rb)
            return ra < rb;
        const std::string na = utf8_lower(ea.name.empty() ? ea.id : ea.name);
        const std::string nb = utf8_lower(eb.name.empty() ? eb.id : eb.name);
        if (na != nb)
            return na < nb;
        return ea.id < eb.id;
    });
}

inline int page_count(int total, int per_page)
{
    if (per_page <= 0 || total <= 0)
        return 1;
    return (total + per_page - 1) / per_page;
}

inline int clamp_page(int first_idx, int total, int per_page)
{
    if (per_page <= 0 || total <= 0)
        return 0;
    const int pages = page_count(total, per_page);
    int page = first_idx <= 0 ? 0 : (first_idx / per_page);
    page = std::clamp(page, 0, pages - 1);
    return page * per_page;
}

inline int current_page_1based(int first_idx, int total, int per_page)
{
    if (per_page <= 0 || total <= 0)
        return 1;
    const int clamped = clamp_page(first_idx, total, per_page);
    return (clamped / per_page) + 1;
}

inline int step_page(int first_idx, int delta_pages, int total, int per_page)
{
    if (per_page <= 0 || total <= 0)
        return 0;
    const int clamped = clamp_page(first_idx, total, per_page);
    const int target = clamped + delta_pages * per_page;
    return clamp_page(target, total, per_page);
}

// Mouse wheel paging: positive wheel_delta scrolls toward earlier pages (-1), negative toward later pages (+1).
inline int apply_wheel_page(int first_idx, int wheel_delta, int total, int per_page)
{
    if (wheel_delta == 0)
        return clamp_page(first_idx, total, per_page);
    return step_page(first_idx, wheel_delta > 0 ? -1 : 1, total, per_page);
}

struct ModsViewSlice {
    std::vector<int> filtered;
    int first_idx = 0;
    int visible_count = 0;
    int page = 1;
    int pages = 1;
    int selected_entry_idx = -1;
    int selected_visible_row = -1;
};

struct ModsViewState {
    ModFilterCat filter = ModFilterCat::All;
    std::string search;
    int first_idx = 0;
    std::string selected_id;

    void reset()
    {
        filter = ModFilterCat::All;
        search.clear();
        first_idx = 0;
        selected_id.clear();
    }

    void set_filter(ModFilterCat cat)
    {
        if (filter != cat) {
            filter = cat;
            first_idx = 0;
        }
    }

    void set_search(const std::string& q)
    {
        if (search != q) {
            search = q;
            first_idx = 0;
        }
    }

    void select_id(const std::string& id) { selected_id = id; }

    void step(int delta_pages, int total, int per_page)
    {
        first_idx = step_page(first_idx, delta_pages, total, per_page);
    }

    void wheel(int wheel_delta, int total, int per_page)
    {
        first_idx = apply_wheel_page(first_idx, wheel_delta, total, per_page);
    }

    ModsViewSlice reconcile(const std::vector<ModUiEntry>& entries, int per_page, bool sort_rows = false)
    {
        ModsViewSlice sl;
        sl.filtered = filter_entries(entries, filter, search);
        if (sort_rows)
            sort_filtered_indices(entries, sl.filtered);

        const int total = (int)sl.filtered.size();
        first_idx = clamp_page(first_idx, total, per_page);
        sl.first_idx = first_idx;
        sl.pages = page_count(total, per_page);
        sl.page = current_page_1based(first_idx, total, per_page);
        sl.visible_count = (per_page > 0 && total > first_idx)
                               ? std::min(per_page, total - first_idx)
                               : 0;

        int found_pos = -1;
        if (!selected_id.empty()) {
            for (int i = 0; i < total; ++i) {
                if (entries[(size_t)sl.filtered[(size_t)i]].id == selected_id) {
                    found_pos = i;
                    break;
                }
            }
        }
        if (found_pos < 0 && sl.visible_count > 0) {
            found_pos = first_idx;
            selected_id = entries[(size_t)sl.filtered[(size_t)found_pos]].id;
        } else if (found_pos < 0) {
            selected_id.clear();
        }

        if (found_pos >= 0) {
            sl.selected_entry_idx = sl.filtered[(size_t)found_pos];
            if (found_pos >= first_idx && found_pos < first_idx + sl.visible_count)
                sl.selected_visible_row = found_pos - first_idx;
        }
        return sl;
    }
};

// -----------------------------------------------------------------------------
// Memory Health, Status Badges, Peer Matrix, Options & Tooltips
// -----------------------------------------------------------------------------

// Thresholds:
//   2 = critical (<180 MB free or <64 MB largest contiguous block)
//   1 = warn     (<350 MB free or >80% used)
//   0 = ok       otherwise
inline int compute_mem_severity(const MemHealthUi& mem)
{
    if (mem.free_mb < 180 || mem.largest_block_mb < 64)
        return kMemCritical;
    if (mem.free_mb < 350 || (mem.limit_mb > 0 && (int64_t)mem.used_mb * 100 > (int64_t)mem.limit_mb * 80))
        return kMemWarn;
    return kMemOk;
}

inline MemHealthUi make_mem_health(int used_mb, int limit_mb, int free_mb, int largest_block_mb, bool laa_enabled)
{
    MemHealthUi m;
    m.used_mb = std::max(0, used_mb);
    m.limit_mb = std::max(0, limit_mb);
    m.free_mb = std::max(0, free_mb);
    m.largest_block_mb = std::max(0, largest_block_mb);
    m.laa_enabled = laa_enabled;
    m.severity = compute_mem_severity(m);
    return m;
}

inline SemanticColor mem_severity_color(int severity)
{
    if (severity >= kMemCritical)
        return SemanticColor::Red;
    if (severity == kMemWarn)
        return SemanticColor::Amber;
    return SemanticColor::Green;
}

inline void recompute_snapshot_counts(ModsSnapshot& snap)
{
    snap.total_sdk = 0;
    snap.total_packages = 0;
    snap.total_external = 0;
    snap.issue_count = 0;
    for (const auto& e : snap.entries) {
        if (e.kind == kModKindSdk)
            snap.total_sdk++;
        else if (e.kind == kModKindPackage)
            snap.total_packages++;
        else
            snap.total_external++;
        if (is_issue_entry(e))
            snap.issue_count++;
    }
    snap.mem.severity = compute_mem_severity(snap.mem);
}

// Format concise 32-bit virtual address space bar label, e.g.:
//   "32-bit VA 1.4/4.0 GB [4GB OK]"
//   "32-bit VA 1.6/2.0 GB [NO 4GB PATCH!]"
//   "32-bit VA 3.8/4.0 GB [LOW VA]"
inline std::string format_mem_health(const MemHealthUi& mem,
                                     const std::string& ram_prefix = "32-bit VA",
                                     const std::string& gb_unit = "GB",
                                     const std::string& ok_tag = "4GB OK",
                                     const std::string& no_laa_tag = "NO 4GB PATCH!",
                                     const std::string& warn_tag = "LOW VA",
                                     const std::string& crit_tag = "CRITICAL VA!")
{
    const int sev = compute_mem_severity(mem);
    const double used_gb = (double)std::max(0, mem.used_mb) / 1024.0;
    const double limit_gb = (double)std::max(1, mem.limit_mb) / 1024.0;
    const std::string& tag = !mem.laa_enabled
                                 ? (sev >= kMemCritical ? crit_tag : no_laa_tag)
                                 : (sev >= kMemCritical ? crit_tag : (sev == kMemWarn ? warn_tag : ok_tag));
    char buf[160];
    std::snprintf(buf, sizeof(buf), "%s %.1f/%.1f %s [%s]",
                  ram_prefix.c_str(), used_gb, limit_gb, gb_unit.c_str(), tag.c_str());
    return std::string(buf);
}

struct BadgeLabels {
    std::string active = "Active";
    std::string synced = "Synced";
    std::string pending = "Pending";
    std::string disabled = "Disabled";
    std::string client_only = "Client-Only";
    std::string restart_req = "Restart req.";
    std::string mismatch = "Mismatch";
    std::string conflict = "Conflict";
    std::string error = "Error";
    std::string external = "External";
};

struct PeerLabels {
    std::string ok = "OK";
    std::string optional = "Client-Only";
    std::string missing = "Missing";
    std::string required = "Required";
    std::string extra = "Extra";
    std::string mismatch = "Mismatch";
    std::string hash_mismatch = "Hash mismatch";
    std::string pending = "Pending";
    std::string unknown = "Unknown";
};

struct TooltipLabels {
    std::string by = "by";
    std::string conflict = "Conflict: ";
    std::string peers = "Peers: ";
    std::string hash = "Hash: ";
    std::string tier_client = "Client-Only";
    std::string tier_optional = "Optional";
    std::string tier_required = "Required";
};

struct BadgeInfo {
    std::string text;
    SemanticColor color = SemanticColor::Dim;
};

inline bool all_peers_ok(const ModUiEntry& entry)
{
    if (entry.peers.empty())
        return false;
    for (const auto& p : entry.peers) {
        if (p.status_code != kPeerOk)
            return false;
    }
    return true;
}

inline bool any_peer_pending(const ModUiEntry& entry)
{
    for (const auto& p : entry.peers) {
        if (p.status_code == kPeerPending)
            return true;
    }
    return false;
}

inline SemanticColor format_badge_color(const ModUiEntry& entry, bool in_session = false)
{
    switch (entry.status) {
    case ModRowStatus::Active:
        if (in_session && !all_peers_ok(entry) && any_peer_pending(entry))
            return SemanticColor::Blue;
        return SemanticColor::Green;
    case ModRowStatus::Disabled:        return SemanticColor::Dim;
    case ModRowStatus::ClientOnly:      return SemanticColor::Gold;
    case ModRowStatus::RestartRequired: return SemanticColor::Amber;
    case ModRowStatus::Mismatch:        return SemanticColor::Red;
    case ModRowStatus::Conflict:        return SemanticColor::Red;
    case ModRowStatus::Error:           return SemanticColor::Red;
    case ModRowStatus::ExternalInfo:    return SemanticColor::Blue;
    default:                            return SemanticColor::Dim;
    }
}

// Visual P1-4: show "Synced" ONLY when in_session && !entry.peers.empty() && every peer is kPeerOk;
// otherwise show "Pending" (if any peer is kPeerPending) or "Active".
inline std::string format_badge_text(const ModUiEntry& entry, bool in_session = false,
                                     const BadgeLabels& labels = {})
{
    switch (entry.status) {
    case ModRowStatus::Active:
        if (in_session && all_peers_ok(entry))
            return entry.tier == kTierRequired ? labels.synced : labels.active;
        if (in_session && any_peer_pending(entry))
            return labels.pending;
        return labels.active;
    case ModRowStatus::Disabled:        return labels.disabled;
    case ModRowStatus::ClientOnly:      return labels.client_only;
    case ModRowStatus::RestartRequired: return labels.restart_req;
    case ModRowStatus::Mismatch:        return labels.mismatch;
    case ModRowStatus::Conflict:        return labels.conflict;
    case ModRowStatus::Error:           return labels.error;
    case ModRowStatus::ExternalInfo:    return labels.external;
    default:                            return labels.disabled;
    }
}

inline std::string format_badge_text(const ModUiEntry& entry, const BadgeLabels& labels)
{
    return format_badge_text(entry, false, labels);
}

inline BadgeInfo format_badge(const ModUiEntry& entry, bool in_session = false,
                              const BadgeLabels& labels = {})
{
    return {format_badge_text(entry, in_session, labels), format_badge_color(entry, in_session)};
}

inline BadgeInfo format_badge(const ModUiEntry& entry, const BadgeLabels& labels)
{
    return format_badge(entry, false, labels);
}

inline SemanticColor peer_status_color(int status_code)
{
    switch (status_code) {
    case kPeerOk:       return SemanticColor::Green;
    case kPeerOptional: return SemanticColor::Gold;
    case kPeerMissing:  return SemanticColor::Red;
    case kPeerMismatch: return SemanticColor::Red;
    case kPeerPending:  return SemanticColor::Blue;
    default:            return SemanticColor::Dim;
    }
}

// Visual P1-3: semantic color for compact detail bar status line (never dim grey on mismatch/missing!).
inline SemanticColor compact_detail_meta_color(const ModUiEntry& entry)
{
    if (!entry.conflict_reason.empty() || entry.status == ModRowStatus::Mismatch ||
        entry.status == ModRowStatus::Conflict || entry.status == ModRowStatus::Error)
        return SemanticColor::Red;
    for (const auto& p : entry.peers) {
        if (p.status_code == kPeerMissing || p.status_code == kPeerMismatch)
            return SemanticColor::Red;
    }
    if (entry.status == ModRowStatus::RestartRequired)
        return SemanticColor::Amber;
    if (!entry.peers.empty()) {
        if (all_peers_ok(entry))
            return SemanticColor::Green;
        if (any_peer_pending(entry))
            return SemanticColor::Blue;
        for (const auto& p : entry.peers) {
            if (p.status_code == kPeerOptional)
                return SemanticColor::Gold;
        }
    }
    if (entry.tier == kTierOptional)
        return SemanticColor::Gold;
    return SemanticColor::Dim;
}

// Visual P1-6: localized peer formatting from status_code + version_note (with legacy detail fallback).
inline std::string format_peer_entry(const ModPeerEntry& peer, const PeerLabels& labels)
{
    auto detail_suffix = [&]() -> std::string {
        const size_t col = peer.detail.find(": ");
        if (col != std::string::npos)
            return peer.detail.substr(col + 2);
        return peer.detail;
    };
    const std::string& note = peer.version_note;
    const std::string suf = detail_suffix();

    std::string status_str;
    switch (peer.mismatch_kind) {
    case PeerMismatchKind::LocalMissing:
        status_str = (peer.status_code == kPeerOptional) ? labels.optional : labels.required;
        if (!note.empty() && note != "missing") {
            status_str += " ";
            status_str += note;
        }
        break;
    case PeerMismatchKind::PeerMissing:
        status_str = labels.missing;
        if (!note.empty() && note != "missing") {
            status_str += " ";
            status_str += note;
        }
        break;
    case PeerMismatchKind::PeerExtra:
        status_str = labels.extra;
        if (!note.empty() && note != "extra") {
            status_str += " ";
            status_str += note;
        }
        break;
    case PeerMismatchKind::HashDiff:
        status_str = labels.hash_mismatch;
        break;
    case PeerMismatchKind::VersionDiff:
        status_str = !note.empty() ? (labels.mismatch + " (" + note + ")") : labels.mismatch;
        break;
    case PeerMismatchKind::None:
    default:
        switch (peer.status_code) {
        case kPeerOk:
            status_str = labels.ok;
            break;
        case kPeerPending:
            status_str = labels.pending;
            break;
        case kPeerOptional:
            if (note == "missing" || suf == "Missing" || suf.rfind("Missing ", 0) == 0)
                status_str = labels.missing;
            else if (note == "extra" || suf == "Extra")
                status_str = labels.extra;
            else
                status_str = labels.optional;
            break;
        case kPeerMissing:
            if (suf.rfind("Required", 0) == 0) {
                status_str = labels.required;
                if (!note.empty() && note != "missing") {
                    status_str += " ";
                    status_str += note;
                }
            } else {
                status_str = labels.missing;
                if (!note.empty() && note != "missing") {
                    status_str += " ";
                    status_str += note;
                } else if (suf.rfind("Missing ", 0) == 0 && suf.size() > 8) {
                    status_str += " ";
                    status_str += suf.substr(8);
                }
            }
            break;
        case kPeerMismatch:
            if (note == "hash" || suf.find("Hash mismatch") != std::string::npos) {
                status_str = labels.hash_mismatch;
            } else if (note == "extra" || suf == "Extra") {
                status_str = labels.extra;
            } else if (!note.empty()) {
                status_str = labels.mismatch + " (" + note + ")";
            } else if (suf.size() > 1 && suf[0] == 'v' && std::isdigit((unsigned char)suf[1])) {
                status_str = labels.mismatch + " (" + suf + ")";
            } else {
                status_str = labels.mismatch;
            }
            break;
        default:
            status_str = labels.unknown;
            break;
        }
        break;
    }

    if (peer.peer_name.empty())
        return status_str;
    return peer.peer_name + ": " + status_str;
}

inline std::string format_peer_entry(const ModPeerEntry& peer)
{
    if (!peer.detail.empty()) {
        if (!peer.peer_name.empty() && peer.detail.rfind(peer.peer_name, 0) != 0)
            return peer.peer_name + ": " + peer.detail;
        return peer.detail;
    }
    return format_peer_entry(peer, PeerLabels{});
}

inline std::string format_option_value(const ModUiOption& opt,
                                       const std::string& on_lbl = "On",
                                       const std::string& off_lbl = "Off")
{
    if (opt.kind == kOptToggle)
        return opt.value != 0 ? on_lbl : off_lbl;
    if (opt.kind == kOptChoice) {
        if (opt.value >= 0 && opt.value < (int)opt.choices.size())
            return opt.choices[(size_t)opt.value];
        return std::to_string(opt.value);
    }
    const int lo = std::min(opt.min_val, opt.max_val);
    const int hi = std::max(opt.min_val, opt.max_val);
    // Visual P1-9: make integer stepper affordance and upper limit unmistakable.
    return "< " + std::to_string(std::clamp(opt.value, lo, hi)) + " / " + std::to_string(hi) + " >";
}

inline std::string format_copy_modlist(const ModsSnapshot& snap, const BadgeLabels& labels = {})
{
    std::string out = "SporeCoop Mod List (" + format_mem_health(snap.mem) + ")\n";
    for (const auto& e : snap.entries) {
        out += "- ";
        out += e.name.empty() ? e.id : e.name;
        out += format_version_suffix(e.version);
        out += " [";
        out += format_badge_text(e, snap.in_session, labels);
        if (!e.hash_short.empty()) {
            out += ", ";
            out += e.hash_short;
        }
        out += "]\n";
    }
    return out;
}

// -----------------------------------------------------------------------------
// Row Identity Input Builder for coop_ui::LockedClickController (BUG-2234)
// -----------------------------------------------------------------------------

// Mirrors coop_ui::RowIdentityInput field layout without creating a header cycle with coop_ui.h.
struct ModRowIdentitySpec {
    std::string text;
    std::string button;
    std::string tooltip;
    bool clickable = false;
};

inline std::string make_mod_row_id_token(const ModUiEntry& e)
{
    return e.id + "@" + e.version + "|k=" + std::to_string(e.kind) +
           "|e=" + (e.enabled ? "1" : "0") +
           "|s=" + std::to_string((int)e.status) +
           "|r=" + (e.restart_needed ? "1" : "0") +
           "|t=" + (e.toggleable ? "1" : "0");
}

// Build RowIdentityInput records (use RowInput = coop_ui::RowIdentityInput when calling
// coop_ui::compute_row_identities) so ANY change to page offset, category filter, search query,
// visible mod id/state, or button caption invalidates a pending locked-click fallback.
template <class RowInput = ModRowIdentitySpec>
inline std::vector<RowInput> build_row_identity_input(
    int first_idx,
    ModFilterCat filter_cat,
    const std::string& search,
    const std::vector<std::string>& visible_ids,
    const std::vector<std::string>& visible_buttons = {},
    const std::vector<bool>& visible_clickable = {})
{
    std::vector<RowInput> out;
    out.reserve(visible_ids.size());
    const std::string ctx = "|f=" + std::to_string((int)filter_cat) +
                            "|p=" + std::to_string(first_idx) +
                            "|q=" + utf8_lower(search);
    for (size_t i = 0; i < visible_ids.size(); ++i) {
        RowInput r;
        // Keep text non-indented (no leading space) so compute_row_identities treats each mod row independently.
        r.text = "mod:" + visible_ids[i] + ctx;
        r.button = i < visible_buttons.size() ? visible_buttons[i] : std::string("action");
        r.clickable = i < visible_clickable.size() ? visible_clickable[i] : true;
        out.push_back(std::move(r));
    }
    return out;
}

// -----------------------------------------------------------------------------
// Compact-Mode Hover Tooltip Formatter (via tooltip_wrap::wrap)
// -----------------------------------------------------------------------------

inline std::vector<std::string> format_mod_tooltip_lines(const ModUiEntry& entry,
                                                         float max_px = 360.f,
                                                         int max_lines = 8,
                                                         bool* truncated = nullptr,
                                                         bool in_session = false,
                                                         const BadgeLabels& badge_labels = {},
                                                         const TooltipLabels& tip_labels = {},
                                                         const PeerLabels& peer_labels = {})
{
    const std::string& tier_lbl = entry.tier == kTierRequired   ? tip_labels.tier_required
                                  : entry.tier == kTierOptional ? tip_labels.tier_optional
                                                                : tip_labels.tier_client;
    std::string raw;
    raw += entry.name.empty() ? entry.id : entry.name;
    raw += format_version_suffix(entry.version);
    if (!entry.author.empty()) {
        raw += " ";
        raw += tip_labels.by;
        raw += " ";
        raw += entry.author;
    }
    raw += " [";
    raw += format_badge_text(entry, in_session, badge_labels);
    if (!tier_lbl.empty() && tier_lbl != format_badge_text(entry, in_session, badge_labels)) {
        raw += " | ";
        raw += tier_lbl;
    }
    raw += "]";

    if (!entry.conflict_reason.empty()) {
        raw += "\n";
        raw += tip_labels.conflict;
        raw += entry.conflict_reason;
    }
    if (!entry.peers.empty()) {
        raw += "\n";
        raw += tip_labels.peers;
        for (size_t i = 0; i < entry.peers.size(); ++i) {
            if (i > 0)
                raw += ", ";
            raw += format_peer_entry(entry.peers[i], peer_labels);
        }
    }
    if (!entry.hash_short.empty() || !entry.path_hint.empty()) {
        raw += "\n";
        if (!entry.hash_short.empty()) {
            raw += tip_labels.hash;
            raw += entry.hash_short;
        }
        if (!entry.path_hint.empty()) {
            if (!entry.hash_short.empty())
                raw += " | ";
            raw += entry.path_hint;
        }
    }
    if (!entry.description.empty()) {
        raw += "\n";
        raw += entry.description;
    }
    return tooltip_wrap::wrap(raw, max_px, max_lines, truncated);
}

inline std::string format_mod_tooltip(const ModUiEntry& entry,
                                      float max_px = 360.f,
                                      int max_lines = 8,
                                      bool* truncated = nullptr,
                                      bool in_session = false,
                                      const BadgeLabels& badge_labels = {},
                                      const TooltipLabels& tip_labels = {},
                                      const PeerLabels& peer_labels = {})
{
    const auto lines = format_mod_tooltip_lines(entry, max_px, max_lines, truncated, in_session,
                                                badge_labels, tip_labels, peer_labels);
    std::string joined;
    for (size_t i = 0; i < lines.size(); ++i) {
        if (i > 0)
            joined.push_back('\n');
        joined += lines[i];
    }
    return joined;
}

} // namespace coop_ui::mods_layout
