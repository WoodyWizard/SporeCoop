// Portable geometry and content model for the unified Cosmic Glass Co-op HUD + Notification dock.
// Keeps the compact HUD status card and docked notification cards aligned on one right-side column.
// Host-testable with zero Win32 / UTFWin dependencies (tests/ui_input_tests.cpp).
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace hud_dock {

constexpr float kDockW = 400.f;
constexpr float kMinDockW = 240.f;
constexpr float kRightMargin = 18.f;
constexpr float kTopY = 58.f;   // <= 120 so find layout distinguishes HUD card from notification cards below
constexpr float kDockGap = 4.f; // tight seam connecting HUD header card and docked notification cards
constexpr float kHeaderH = 26.f;
constexpr float kRowH = 20.f;
constexpr float kFooterH = 19.f;
constexpr float kPadBottom = 6.f;
constexpr size_t kMaxPlayers = 8;
constexpr size_t kMaxFooterLines = 2;

struct PlayerItem {
    uint8_t id = 0;
    std::string name;
    std::string stage; // e.g. "Creature", "Space", "Creature Editor", "Creature, other world"
    uint32_t dot_color = 0xFF8CD0FFu;
    bool me = false;
    bool highlight_stage = false; // true for editor / other world
    bool operator==(const PlayerItem&) const = default;
};

struct FooterLine {
    std::string text;
    uint32_t color = 0xFF8CE8B8u;
    bool operator==(const FooterLine&) const = default;
};

struct HudSnapshot {
    bool visible = false;
    bool is_host = false;
    bool connected = false;
    int role = 0; // 0 none/echo, 1 host, 2 guest
    uint32_t status_dot = 0xFF5CE6A0u;
    std::string title; // e.g. "CO-OP - Host 1/4" or "CO-OP - Guest 2/4"
    std::string hint;  // e.g. "F9"
    std::vector<PlayerItem> players;
    std::vector<FooterLine> footer;
    float right_inset = 0.f;
    int glass_opacity = 1; // 0=Light, 1=Medium, 2=Deep
    int screen_w = 0;      // triggers automatic HUD dock re-anchoring on video mode change
    bool operator==(const HudSnapshot&) const = default;
};

struct HudRect {
    float x = 0.f, y = 0.f, w = 0.f, h = 0.f;
    float right() const { return x + w; }
    float bottom() const { return y + h; }
};

inline float dock_width(float sw, float right_inset)
{
    const float rmargin = kRightMargin + std::max(0.f, right_inset);
    return std::min(kDockW, std::max(kMinDockW, sw - kRightMargin - rmargin));
}

inline float dock_x(float sw, float card_w, float right_inset)
{
    const float rmargin = kRightMargin + std::max(0.f, right_inset);
    return std::max(kRightMargin, sw - card_w - rmargin);
}

// Allocate horizontal glyph budgets for a player row (left name + right stage tag) dynamically from
// actual measured widths so long localized stage tags (e.g. "Civilization, other world",
// "Цивилизация, другой мир", "Редактор приключений") are never truncated when the name fits cleanly.
inline void row_budgets(float card_w, float name_px, float stage_px, float& out_name_room, float& out_stage_room)
{
    // Visual glyph span inside card_w: left rail ~41 px (dot + label pad), right rail ~12 px, middle gap 12 px
    const float total = std::max(140.f, card_w - 65.f);
    if (stage_px <= 0.f) {
        out_name_room = total;
        out_stage_room = 0.f;
        return;
    }
    if (name_px + stage_px <= total) {
        out_name_room = name_px;
        out_stage_room = stage_px;
        return;
    }
    const float min_name = std::min(name_px, std::max(84.f, total * 0.32f));
    const float avail_stage = std::max(72.f, total - min_name);
    out_stage_room = std::min(stage_px, avail_stage);
    out_name_room = std::max(60.f, total - out_stage_room);
}

inline HudRect compute_rect(const HudSnapshot& s, float sw)
{
    if (!s.visible || s.title.empty())
        return {};
    const float w = dock_width(sw, s.right_inset);
    const float x = dock_x(sw, w, s.right_inset);
    const size_t n_players = std::min(s.players.size(), kMaxPlayers);
    const size_t n_footer = std::min(s.footer.size(), kMaxFooterLines);
    float h = kHeaderH + 4.f; // header + subtle divider
    h += (float)n_players * kRowH;
    if (n_footer > 0)
        h += 5.f + (float)n_footer * kFooterH;
    h += kPadBottom;
    return {x, kTopY, w, h};
}

} // namespace hud_dock
