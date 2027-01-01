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
                             std::clamp(m.sh * 0.88f, 576.f, 860.f));
    const float x = std::floor(std::max(0.f, (m.sw - w) * 0.5f));
    const float y = std::floor(std::max(0.f, (m.sh - h) * 0.5f));
    m.shell = {x, y, x + std::floor(w), y + std::floor(h)};
    m.compact = (m.shell.h() < 670.f || m.shell.w() < 940.f);
    m.two_col = (m.shell.w() >= 960.f && m.shell.h() >= 640.f);

    const float pad_x = m.compact ? 18.f : 26.f;
    const float hdr_h = m.compact ? 50.f : 62.f;
    const float foot_h = m.compact ? 38.f : 44.f;
    m.header = {m.shell.x1 + pad_x, m.shell.y1 + (m.compact ? 8.f : 12.f),
                m.shell.x2 - pad_x, m.shell.y1 + (m.compact ? 8.f : 12.f) + hdr_h};
    m.footer = {m.shell.x1 + pad_x, m.shell.y2 - foot_h - (m.compact ? 6.f : 10.f),
                m.shell.x2 - pad_x, m.shell.y2 - (m.compact ? 6.f : 10.f)};
    m.body = {m.shell.x1 + pad_x, m.header.y2 + (m.compact ? 8.f : 12.f),
              m.shell.x2 - pad_x, m.footer.y1 - (m.compact ? 8.f : 12.f)};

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
    static constexpr uint8_t kBase[3] = {0x98u, 0xCAu, 0xEAu};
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
