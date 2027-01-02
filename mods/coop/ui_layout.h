// Portable responsive geometry, smooth fade animation, creation gallery filtering/paging,
// and session rule presets for the fullscreen Cosmic Glass F9 interface.
// Host-testable with zero Win32 / UTFWin dependencies (tests/ui_input_tests.cpp).
#pragma once

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "settings_core.h"

namespace ui_layout {

struct Box {
    float x1 = 0.f, y1 = 0.f, x2 = 0.f, y2 = 0.f;
    float w() const { return x2 - x1; }
    float h() const { return y2 - y1; }
};

struct ShellMetrics {
    float sw = 1440.f, sh = 1080.f;
    Box shell;
    Box header;
    Box body;
    Box footer;
    Box lobby_left;
    Box lobby_right;
    bool two_col = true;
    bool compact = false;
    int gal_cols = 4;
    int gal_rows = 3;
    int gal_per_page = 12;
};

inline ShellMetrics compute_shell(int screen_w, int screen_h)
{
    ShellMetrics m;
    m.sw = (float)(screen_w > 0 ? screen_w : 1440);
    m.sh = (float)(screen_h > 0 ? screen_h : 1080);
    const float w = std::min(m.sw - (m.sw >= 840.f ? 32.f : 8.f),
                             std::clamp(m.sw * 0.90f, 760.f, 1320.f));
    const float h = std::min(m.sh - (m.sh >= 640.f ? 28.f : 8.f),
                             std::clamp(m.sh * 0.90f, 576.f, 860.f));
    const float x = std::floor(std::max(0.f, (m.sw - w) * 0.5f));
    const float y = std::floor(std::max(0.f, (m.sh - h) * 0.5f));
    m.shell = {x, y, x + std::floor(w), y + std::floor(h)};
    m.compact = (m.shell.h() < 620.f || m.shell.w() < 940.f);
    m.two_col = (m.shell.w() >= 960.f && m.shell.h() >= 620.f);

    const bool tall = (m.shell.h() >= 720.f);
    const float pad_x = m.compact ? 18.f : 26.f;
    const float hdr_h = m.compact ? 50.f : (tall ? 62.f : 52.f);
    const float foot_h = m.compact ? 38.f : (tall ? 44.f : 38.f);
    const float hdr_pad = m.compact ? 8.f : (tall ? 12.f : 8.f);
    const float foot_pad = m.compact ? 6.f : (tall ? 10.f : 8.f);
    const float body_gap = m.compact ? 8.f : (tall ? 12.f : 8.f);
    m.header = {m.shell.x1 + pad_x, m.shell.y1 + hdr_pad,
                m.shell.x2 - pad_x, m.shell.y1 + hdr_pad + hdr_h};
    m.footer = {m.shell.x1 + pad_x, m.shell.y2 - foot_h - foot_pad,
                m.shell.x2 - pad_x, m.shell.y2 - foot_pad};
    m.body = {m.shell.x1 + pad_x, m.header.y2 + body_gap,
              m.shell.x2 - pad_x, m.footer.y1 - body_gap};

    if (m.two_col) {
        const float gap = 18.f;
        const float lw = std::floor((m.body.w() - gap) * 0.60f);
        m.lobby_left = {m.body.x1, m.body.y1, m.body.x1 + lw, m.body.y2};
        m.lobby_right = {m.lobby_left.x2 + gap, m.body.y1, m.body.x2, m.body.y2};
    } else {
        m.lobby_left = m.body;
        m.lobby_right = m.body;
    }

    m.gal_cols = m.shell.w() >= 1100.f ? 4 : (m.shell.w() >= 860.f ? 3 : 2);
    m.gal_rows = m.body.h() >= 470.f ? 3 : 2;
    m.gal_per_page = m.gal_cols * m.gal_rows;
    return m;
}

inline int adaptive_gallery_rows(int total, int cols, int max_rows)
{
    if (cols <= 0 || max_rows <= 0)
        return 1;
    if (total > 0 && total <= cols * max_rows)
        return std::clamp((total + cols - 1) / cols, std::min(2, max_rows), max_rows);
    return max_rows;
}

inline Box gallery_card_rect(const Box& grid, int cols, int rows, int idx, float gap = 12.f)
{
    if (cols <= 0 || rows <= 0 || idx < 0)
        return {};
    const int r = idx / cols;
    const int c = idx % cols;
    const float cw = std::floor((grid.w() - gap * (float)(cols - 1)) / (float)cols);
    const float ch = std::floor((grid.h() - gap * (float)(rows - 1)) / (float)rows);
    const float x = grid.x1 + (float)c * (cw + gap);
    const float y = grid.y1 + (float)r * (ch + gap);
    return {x, y, x + cw, y + ch};
}

// Glass opacity presets (0 = Light, 1 = Medium, 2 = Deep) -> ARGB shade color multiplier for scrim & shell.
inline uint32_t scrim_shade(int opacity_level, float fade = 1.f)
{
    static constexpr uint8_t kBase[3] = {0xAEu, 0xDCu, 0xF2u};
    const int idx = std::clamp(opacity_level, 0, 2);
    const float clamped = std::clamp(fade, 0.f, 1.f);
    const uint32_t a = (uint32_t)std::lround((float)kBase[idx] * clamped);
    return (a << 24) | 0x00FFFFFFu;
}

inline uint32_t shell_shade(int opacity_level, float fade = 1.f)
{
    static constexpr uint8_t kBase[3] = {0xDCu, 0xECu, 0xF9u};
    const int idx = std::clamp(opacity_level, 0, 2);
    const float clamped = std::clamp(fade, 0.f, 1.f);
    const uint32_t a = (uint32_t)std::lround((float)kBase[idx] * clamped);
    return (a << 24) | 0x00FFFFFFu;
}

// Unified right-side Cosmic Glass HUD card backdrop & toast card shade multipliers (0=Light, 1=Medium, 2=Deep).
// Calibrated so the HUD glass backdrop and docked toast glass match visually across all 3 opacity presets.
inline uint32_t hud_shade(int opacity_level, float fade = 1.f)
{
    static constexpr uint8_t kBase[3] = {0xC4u, 0xE6u, 0xFAu};
    const int idx = std::clamp(opacity_level, 0, 2);
    const float clamped = std::clamp(fade, 0.f, 1.f);
    const uint32_t a = (uint32_t)std::lround((float)kBase[idx] * clamped);
    return (a << 24) | 0x00FFFFFFu;
}

inline uint32_t toast_shade(int opacity_level, float fade = 1.f)
{
    static constexpr uint8_t kBase[3] = {0xD0u, 0xE8u, 0xFCu};
    const int idx = std::clamp(opacity_level, 0, 2);
    const float clamped = std::clamp(fade, 0.f, 1.f);
    const uint32_t a = (uint32_t)std::lround((float)kBase[idx] * clamped);
    return (a << 24) | 0x00FFFFFFu;
}

// Smooth cubic ease-out open animation (instant when animations are disabled or snapped).
struct FadeAnim {
    static constexpr double kOpenDur = 0.16;
    double opened_at = -10.0;
    bool active = false;

    void start(double now, bool animate)
    {
        if (!animate) {
            active = false;
            opened_at = -10.0;
            return;
        }
        opened_at = now;
        active = true;
    }

    void snap()
    {
        active = false;
        opened_at = -10.0;
    }

    float progress(double now)
    {
        if (!active)
            return 1.f;
        const double dt = now - opened_at;
        if (dt >= kOpenDur || dt < 0.0) {
            active = false;
            return 1.f;
        }
        const float t = (float)(dt / kOpenDur);
        const float inv = 1.f - t;
        return 1.f - inv * inv * inv;
    }
};

// Stage mode ID -> default Creations Gallery category index:
// 0 = Cells, 1 = Creatures, 2 = Spaceships, 3 = Civ Models, 4 = Outfits & Captains
inline int default_gallery_cat(uint32_t mode_id, int& out_sub_slot)
{
    out_sub_slot = 0;
    if (mode_id == 0x1654C00u) // Cell
        return 0;
    if (mode_id == 0x1654C01u) // Creature
        return 1;
    if (mode_id == 0x1654C02u) // Tribe
        return 4;
    if (mode_id == 0x1654C04u) // Civilization
        return 3;
    if (mode_id == 0x1654C05u) // Space
        return 2;
    if (mode_id == 0x1654C06u) { // Adventure -> Captain
        out_sub_slot = 1;
        return 4;
    }
    return 1;
}

inline std::string ascii_lower(const std::string& s)
{
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s)
        out.push_back((char)std::tolower(c));
    return out;
}

template <class Item>
inline std::vector<int> filter_model_indices(const std::vector<Item>& items, const std::string& query)
{
    std::vector<int> out;
    const std::string q = ascii_lower(query);
    out.reserve(items.size());
    for (int i = 0; i < (int)items.size(); i++) {
        if (q.empty() || ascii_lower(items[i].name).find(q) != std::string::npos)
            out.push_back(i);
    }
    return out;
}

inline int clamp_page_first(int first, int total, int per_page)
{
    if (per_page <= 0 || total <= 0)
        return 0;
    const int pages = std::max(1, (total + per_page - 1) / per_page);
    int page = first / per_page;
    page = std::clamp(page, 0, pages - 1);
    return page * per_page;
}

inline const char* civ_slot_label(int slot)
{
    static const char* const kLabels[13] = {
        "Military Land", "Religious Land", "Economic Land",
        "Military Sea", "Religious Sea", "Economic Sea",
        "Military Air", "Religious Air", "Economic Air",
        "City Hall", "House", "Factory", "Entertainment",
    };
    return (slot >= 0 && slot < 13) ? kLabels[slot] : kLabels[0];
}

// Settings category filter IDs (0 = All, 1 = Gameplay, 2 = Stages, 3 = Display & UI, 4 = Network & Library)
enum SettingsTab : int {
    kSetTabAll = 0,
    kSetTabGameplay = 1,
    kSetTabStages = 2,
    kSetTabDisplay = 3,
    kSetTabNetwork = 4,
    kSetTabCount = 5
};

// Pure Settings category filter tab layout: sizes every tab from its measured caption width + BUTTON_PAD (46 px)
// with zero hard width clamping so no tab ever wraps mid-word. Drops the filter strip onto a dedicated row below
// the title when title + 5 tabs exceed the available card width (e.g. narrow 800x600 or verbose locales).
struct SettingsTabsLayout {
    bool two_rows = false;
    Box title_rect;
    Box tab_rects[kSetTabCount];
    float bottom_y = 0.f;
};

inline SettingsTabsLayout compute_settings_tabs_layout(float sx1, float sx2, float top_y, float tab_h,
                                                       const float cap_widths[kSetTabCount], float title_min_w,
                                                       float pref_pad = 50.f, float min_pad = 46.f, float gap = 6.f)
{
    SettingsTabsLayout out;
    const float iw = std::max(1.f, sx2 - sx1);
    float w[kSetTabCount];
    float mw[kSetTabCount];
    float pref_sum = gap * (float)(kSetTabCount - 1);
    float min_sum = pref_sum;
    for (int i = 0; i < kSetTabCount; ++i) {
        mw[i] = std::max(60.f, std::ceil(cap_widths[i] + min_pad));
        w[i] = std::max(64.f, std::ceil(cap_widths[i] + std::max(min_pad, pref_pad)));
        pref_sum += w[i];
        min_sum += mw[i];
    }
    auto shrink_to = [&](float max_w) {
        float tot = gap * (float)(kSetTabCount - 1);
        for (int i = 0; i < kSetTabCount; ++i)
            tot += w[i];
        if (tot <= max_w)
            return;
        const float excess = tot - min_sum;
        if (excess <= 0.f) {
            for (int i = 0; i < kSetTabCount; ++i)
                w[i] = mw[i];
            return;
        }
        const float cut = std::min(excess, tot - max_w);
        const float keep = std::max(0.f, (excess - cut) / excess);
        for (int i = 0; i < kSetTabCount; ++i)
            w[i] = mw[i] + std::floor((w[i] - mw[i]) * keep);
    };

    const float one_row_avail = iw - title_min_w - 10.f;
    if (min_sum <= one_row_avail) {
        out.two_rows = false;
        shrink_to(one_row_avail);
        float tx = sx2;
        for (int i = kSetTabCount - 1; i >= 0; --i) {
            tx -= w[i];
            out.tab_rects[i] = {tx, top_y, tx + w[i], top_y + tab_h};
            tx -= gap;
        }
        const float title_x2 = std::max(sx1 + 80.f, out.tab_rects[0].x1 - 8.f);
        out.title_rect = {sx1, top_y + 2.f, title_x2, top_y + tab_h};
        out.bottom_y = top_y + tab_h;
    } else {
        out.two_rows = true;
        out.title_rect = {sx1, top_y, sx2, top_y + 24.f};
        const float y2 = top_y + 26.f;
        shrink_to(iw);
        float tot = gap * (float)(kSetTabCount - 1);
        for (int i = 0; i < kSetTabCount; ++i)
            tot += w[i];
        if (tot > iw) {
            // Ultra-narrow viewport fallback: tighten gap to 3px before touching widths.
            const float tight_gap = 3.f;
            float tx = sx1;
            for (int i = 0; i < kSetTabCount; ++i) {
                out.tab_rects[i] = {tx, y2, tx + w[i], y2 + tab_h};
                tx += w[i] + tight_gap;
            }
        } else {
            float tx = sx1;
            for (int i = 0; i < kSetTabCount; ++i) {
                out.tab_rects[i] = {tx, y2, tx + w[i], y2 + tab_h};
                tx += w[i] + gap;
            }
        }
        out.bottom_y = y2 + tab_h;
    }
    return out;
}

// Pure compact-Lobby geometry helpers (800x600 safety: zero creature/< overlap and zero chat_down/cup_next overlap).
struct CompactCreationRowLayout {
    Box label_rect;
    Box prev_rect;
    Box next_rect;
    Box browse_rect;
};

inline CompactCreationRowLayout compute_compact_creation_row(float sx1, float sx2, float by, float bh,
                                                             float browse_cap_w, bool show_browse, bool show_arrows)
{
    CompactCreationRowLayout r;
    const float max_bw = std::max(126.f, std::floor((sx2 - sx1) * 0.45f));
    const float bw = show_browse ? std::min(max_bw, std::max(126.f, std::ceil(browse_cap_w + 52.f))) : 0.f;
    float left_edge = sx2;
    if (show_browse) {
        r.browse_rect = {sx2 - bw, by, sx2, by + bh};
        left_edge = r.browse_rect.x1;
    }
    if (show_arrows) {
        const float gap_r = show_browse ? 6.f : 0.f;
        r.next_rect = {left_edge - gap_r - 34.f, by, left_edge - gap_r, by + bh};
        r.prev_rect = {r.next_rect.x1 - 6.f - 34.f, by, r.next_rect.x1 - 6.f, by + bh};
        left_edge = r.prev_rect.x1;
    }
    const float lbl_x2 = (show_browse || show_arrows) ? std::max(sx1 + 60.f, left_edge - 8.f) : sx2;
    r.label_rect = {sx1, by + 2.f, lbl_x2, by + bh};
    return r;
}

inline float compact_chat_down_y1(float body_y1, bool two_rows)
{
    // cup_next occupies [body_y1 + 274, body_y1 + 298]; keep chat_down (26px tall) >= 6px above cup_next.
    return body_y1 + (two_rows ? 242.f : 266.f);
}

// Pure Creations Gallery header layout (REA-A-01 / Gemini P0-1):
// NEVER scales any of the 5 category pills below caption_width + min_pad (46 px).
// On wide/720p screens where all 5 pills fit Row 1, places Search cleanly right-aligned on Row 2 opposite
// the count/lock summary (zero vertical height lost, zero mid-word wrapping in all 5 locales).
// On narrow screens (800x600) where all 5 pills exceed iw, wraps pills cleanly onto 2 rows (0..2 + Search on Row 1,
// 3..4 on Row 2) and advances status/grid below Row 2.
struct GalleryHeaderLayout {
    static constexpr int kCatCount = 5;
    bool tabs_two_rows = false;
    bool search_on_row2 = false;
    Box tab_rects[kCatCount];
    Box search_lbl_rect;
    Box search_box_rect;
    float status_y = 0.f;
    float status_max_x2 = 0.f;
    float grid_top_y = 0.f;
};

inline GalleryHeaderLayout compute_gallery_header_layout(float gx1, float gx2, float gy1, float tab_h,
                                                         const float cap_widths[GalleryHeaderLayout::kCatCount],
                                                         float search_lbl_w, float pref_search_w = 168.f,
                                                         float pref_pad = 50.f, float min_pad = 46.f,
                                                         float gap = 6.f)
{
    GalleryHeaderLayout out;
    const float iw = std::max(1.f, gx2 - gx1);
    const float slw = std::max(54.f, std::ceil(search_lbl_w));
    float w[GalleryHeaderLayout::kCatCount];
    float mw[GalleryHeaderLayout::kCatCount];
    float pref_sum = gap * (float)(GalleryHeaderLayout::kCatCount - 1);
    float min_sum = pref_sum;
    for (int i = 0; i < GalleryHeaderLayout::kCatCount; ++i) {
        mw[i] = std::max(60.f, std::ceil(cap_widths[i] + min_pad));
        w[i] = std::max(72.f, std::ceil(cap_widths[i] + std::max(min_pad, pref_pad)));
        pref_sum += w[i];
        min_sum += mw[i];
    }

    auto shrink_range = [&](int lo, int hi, float max_w) {
        const int cnt = hi - lo;
        float tot = gap * (float)std::max(0, cnt - 1);
        float msum = tot;
        for (int i = lo; i < hi; ++i) {
            tot += w[i];
            msum += mw[i];
        }
        if (tot <= max_w)
            return;
        const float excess = tot - msum;
        if (excess <= 0.f) {
            for (int i = lo; i < hi; ++i)
                w[i] = mw[i];
            return;
        }
        const float cut = std::min(excess, tot - max_w);
        const float keep = std::max(0.f, (excess - cut) / excess);
        for (int i = lo; i < hi; ++i)
            w[i] = mw[i] + std::floor((w[i] - mw[i]) * keep);
    };

    if (min_sum <= iw) {
        // Row 1: all 5 category tabs cleanly un-wrapped with >= min_pad (46 px) padding.
        // Row 2: left-aligned sub/status + right-aligned Search: [box].
        out.tabs_two_rows = false;
        out.search_on_row2 = true;
        shrink_range(0, GalleryHeaderLayout::kCatCount, iw);
        float tx = gx1;
        for (int i = 0; i < GalleryHeaderLayout::kCatCount; ++i) {
            out.tab_rects[i] = {tx, gy1, tx + w[i], gy1 + tab_h};
            tx += w[i] + gap;
        }
        const float sy = gy1 + tab_h + 8.f;
        const float sw = std::clamp(pref_search_w, 148.f, std::max(148.f, iw * 0.22f));
        const float sbox_x1 = gx2 - sw;
        const float slbl_x1 = sbox_x1 - 8.f - slw;
        out.search_box_rect = {sbox_x1, sy, gx2, sy + 28.f};
        out.search_lbl_rect = {slbl_x1, sy + 2.f, sbox_x1 - 8.f, sy + 26.f};
        out.status_y = sy;
        out.status_max_x2 = std::max(gx1 + 120.f, slbl_x1 - 12.f);
        out.grid_top_y = sy + 36.f;
    } else {
        // Narrow viewport (e.g. 800x600): Row 1 holds tabs 0..2 + right-aligned Search; Row 2 holds tabs 3..4;
        // Row 3 holds full-width sub/status above card grid.
        out.tabs_two_rows = true;
        out.search_on_row2 = false;
        const float row1_tabs_min = mw[0] + mw[1] + mw[2] + 2.f * gap;
        const float max_sw = std::max(120.f, iw - row1_tabs_min - 12.f - slw - 8.f);
        const float sw = std::min(pref_search_w, max_sw);
        const float sbox_x1 = gx2 - sw;
        const float slbl_x1 = sbox_x1 - 8.f - slw;
        shrink_range(0, 3, std::max(row1_tabs_min, slbl_x1 - 10.f - gx1));
        float tx = gx1;
        for (int i = 0; i < 3; ++i) {
            out.tab_rects[i] = {tx, gy1, tx + w[i], gy1 + tab_h};
            tx += w[i] + gap;
        }
        out.search_box_rect = {sbox_x1, gy1 + 1.f, gx2, gy1 + tab_h - 1.f};
        out.search_lbl_rect = {slbl_x1, gy1 + 3.f, sbox_x1 - 8.f, gy1 + tab_h - 2.f};

        const float y2 = gy1 + tab_h + 6.f;
        shrink_range(3, GalleryHeaderLayout::kCatCount, iw);
        tx = gx1;
        for (int i = 3; i < GalleryHeaderLayout::kCatCount; ++i) {
            out.tab_rects[i] = {tx, y2, tx + w[i], y2 + tab_h};
            tx += w[i] + gap;
        }
        out.status_y = y2 + tab_h + 6.f;
        out.status_max_x2 = gx2;
        out.grid_top_y = out.status_y + 32.f;
    }
    return out;
}

// Pure host LAN endpoint formatter (REA-B-04 / Gemini P1-1):
// Never slices an IPv4/IPv6:port endpoint mid-address! Normalizes ",  " -> ", ", falls back from verbose prefix
// to compact prefix first, and if multiple endpoints still exceed max_text_w, renders whole endpoints + " (+N)".
template <class WidthFn>
inline std::string format_whole_endpoints_line(const std::string& long_pfx, const std::string& short_pfx,
                                               const std::string& raw_addr, float max_text_w, WidthFn&& width_fn)
{
    std::vector<std::string> eps;
    size_t pos = 0;
    while (pos < raw_addr.size()) {
        size_t comma = raw_addr.find(',', pos);
        std::string tok = (comma == std::string::npos) ? raw_addr.substr(pos) : raw_addr.substr(pos, comma - pos);
        size_t s = 0;
        while (s < tok.size() && std::isspace((unsigned char)tok[s]))
            ++s;
        size_t e = tok.size();
        while (e > s && std::isspace((unsigned char)tok[e - 1]))
            --e;
        if (e > s)
            eps.push_back(tok.substr(s, e - s));
        if (comma == std::string::npos)
            break;
        pos = comma + 1;
    }
    if (eps.empty())
        return {};

    auto join_eps = [&](size_t count) {
        std::string out;
        for (size_t i = 0; i < count; ++i) {
            if (i > 0)
                out += ", ";
            out += eps[i];
        }
        if (count < eps.size())
            out += " (+" + std::to_string(eps.size() - count) + ")";
        return out;
    };

    const std::string all = join_eps(eps.size());
    if (width_fn(long_pfx + all) <= max_text_w)
        return long_pfx + all;
    if (!short_pfx.empty() && width_fn(short_pfx + all) <= max_text_w)
        return short_pfx + all;

    const std::string& use_pfx = !short_pfx.empty() ? short_pfx : long_pfx;
    for (size_t k = eps.size() - 1; k >= 1; --k) {
        std::string cand = use_pfx + join_eps(k);
        if (width_fn(cand) <= max_text_w)
            return cand;
    }
    // Always preserve at least the full 1st endpoint without mid-IP truncation.
    return use_pfx + eps[0] + (eps.size() > 1 ? (" (+" + std::to_string(eps.size() - 1) + ")") : std::string());
}

// Host session rule presets (applied through settings::can_set so locked in-play settings stay respected).
enum RulePresetId : int {
    kPresetClassic = 0,
    kPresetHardcore = 1,
    kPresetRivals = 2,
    kPresetCasual = 3,
    kPresetCount = 4
};

struct PresetChange {
    settings::Id id;
    int value;
};

inline std::vector<PresetChange> preset_changes(RulePresetId preset)
{
    std::vector<PresetChange> out;
    // Start from built-in defaults for all settings::kCount entries
    out.reserve(settings::kCount);
    for (int i = 0; i < settings::kCount; i++)
        out.push_back({(settings::Id)i, settings::kDefs[i].def});

    auto set = [&](settings::Id id, int v) {
        out[(size_t)id].value = std::clamp(v, settings::kDefs[id].min, settings::kDefs[id].max);
    };

    switch (preset) {
    case kPresetClassic:
        // Balanced co-op defaults (built-in kDefs defaults)
        break;
    case kPresetHardcore:
        set(settings::kPartyDifficulty, 4); // 200% (or highest auto/fixed hard tier)
        set(settings::kFriendlyFire, 1);
        set(settings::kPackRescue, 0);
        set(settings::kRevive, 0);
        set(settings::kCellKnockout, 0);
        set(settings::kCellRespawn, 0);
        set(settings::kSpaceDisable, 0);
        set(settings::kCivOwnMoney, 1);
        break;
    case kPresetRivals:
        set(settings::kFriendlyFire, 1);
        set(settings::kSpaceRivals, 1);
        set(settings::kCivOwnMoney, 1);
        set(settings::kSharedDna, 0);
        set(settings::kDnaPace, 0);
        set(settings::kCreatureMode, 0);
        break;
    case kPresetCasual:
        set(settings::kPartyDifficulty, 0); // 100% solo baseline
        set(settings::kFriendlyFire, 0);
        set(settings::kDnaPace, 0);         // full 100% DNA/food per player
        set(settings::kPackRescue, 1);
        set(settings::kRevive, 1);
        set(settings::kPackHeal, 1);
        set(settings::kCellRegen, 1);
        set(settings::kCellKnockout, 1);
        set(settings::kCellRespawn, 1);
        set(settings::kSpaceDisable, 1);
        break;
    default:
        break;
    }
    return out;
}

} // namespace ui_layout
