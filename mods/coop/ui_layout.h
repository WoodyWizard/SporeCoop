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
