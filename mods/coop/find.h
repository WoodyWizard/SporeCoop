// F2 of 0.7.12 "Find each other" (docs/08-ui.md#ui-find-each-other, BUG-0764): the player colours, the arrows at
// the screen edge to the partners off screen, the partners on the game's minimap. The portable rules are in
// find_core.h.
//
//   * colours: the host keeps the table (find_core.h Colors) and sends it (MSG_COLORS) on every join, leave and
//     change; every name tag, arrow, minimap triangle and chat name of a player is drawn in its colour. A player
//     picks one with request_color() (the lobby, `coop.find color <name>`); a guest's pick goes to the host,
//     which refuses one another player has;
//   * arrows: coop.cpp hands the partners' positions in this stage to draw_arrows() every overlay pass (Cell and
//     Creature: the partner's creature, Tribe: its chief, Civ: where it plays (its pointer) else its capital,
//     Space: its ship); gated by the setting all.partner_arrows (off in Rivals mode);
//   * minimap: Creature and Tribe (all.partner_map).
#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace pfind {

// BUG-2261 (W1A-16): screen-bounds check and per-frame 1:1 mutual exclusion between off-screen
// player edge arrows and world-space "player" nametags.
inline bool screen_point_in_bounds(float sx, float sy, int sw, int sh)
{
    if (sw <= 0 || sh <= 0)
        return false;
    return std::isfinite(sx) && std::isfinite(sy) && sx >= 0.f && sy >= 0.f && sx < (float)sw && sy < (float)sh;
}

struct PlayerLabelDeduper {
    std::array<bool, 256> arrow_ids{};

    void begin_frame() { arrow_ids.fill(false); }
    void note_arrow(uint8_t id) { arrow_ids[id] = true; }
    bool has_arrow(uint8_t id) const { return arrow_ids[id]; }

    bool allow_world_tag(const char* kind, uint8_t id, float sx, float sy, int sw, int sh, bool fix_on = true) const
    {
        if (!fix_on)
            return true;
        if (kind && std::strcmp(kind, "player") == 0) {
            if (arrow_ids[id])
                return false;
            if (!screen_point_in_bounds(sx, sy, sw, sh))
                return false;
        }
        return true;
    }
};

} // namespace pfind

#ifndef PFIND_PORTABLE_ONLY

#include <functional>
#include <string>
#include <vector>

#include "find_core.h"
#include "net/session.h"
#include "sporekit.h"

namespace pfind {

struct Ctx {
    net::Session* sess = nullptr;
    std::function<void(const std::string&)> feed;
};

void init(const SkHost* host, SkMod* mod, Ctx ctx);

// ---- colours (the API the lobby calls) ----
uint32_t color_of(uint8_t id);  // ARGB of player id (a player without one yet: by its id)
int color_index(uint8_t id);    // palette index, -1 none yet
uint32_t my_color();
// pick colour idx (findx::kPalette) for this player: the host (or alone) takes it now, a guest asks the host (its
// table answers); false and *why when the colour is not one or another player has it
bool request_color(int idx, std::string* why = nullptr);
const findx::Colors& colors();  // the table in force here
uint32_t colors_changes();      // grows on every change of the table (the lobby redraws)

void on_session_start();        // hosting or joining: a new table (the host takes its colour)
void on_player_join(uint8_t id);
void on_player_leave(uint8_t id);
void on_connected();            // guest: the wanted colour goes to the host
void on_message(uint8_t type, uint8_t from, net::Reader& r);
void on_session_end();

// ---- arrows ----
struct Target {
    uint8_t id;
    std::string name;
    float pos[3];
    bool flat = false;      // Cell: the plane's world (no planet)
    std::string what;       // "" or a suffix of the label ("chief", "capital", ...)
};
// inside the overlay pass: one arrow per target off screen; me: the own avatar's position (the distance and the
// way to a partner behind the camera), nullptr when none. Returns the number of arrows drawn.
int draw_arrows(const std::vector<Target>& targets, const float* me);
// the overlay pass hands the same positions to the minimap (every frame); its update runs outside the frame
void set_map_targets(const std::vector<Target>& targets, uint32_t mode);
void tick(double now);          // every frame: the minimap update is scheduled outside the frame
bool arrows_on();               // the setting (with Rivals) and the twin switch
bool map_on();

// tests (BUG-0907): the name labels the overlay drew over the world in its last pass (`coop.find labels`): kind
// "player" (a partner's creature, cell, ship or pointer), "chief" / "member" (Tribe), "city" / "vehicle" (Civ), the
// player it names, the text, where on the screen and the world point it stands for
void labels_begin();
void note_label(const char* kind, uint8_t id, const std::string& text, const float sc[2], const float world[3]);

// BUG-0949 (find.layout): the world labels of an overlay pass are placed together: kept apart from each other and off
// the game's UI windows (findx::layout). tag() queues a name tag (centred on sx, its text's top at sy - 10) in the
// colour of player id; draw_arrows queues its arrows; labels_flush() places and draws them (the end of the overlay's
// label part). Off: each label is drawn where it falls (0.7.12). prio: lower first (keeps its place best).
void tag(const char* kind, uint8_t id, const std::string& text, float sx, float sy, const float world[3], int prio);
bool has_arrow_this_frame(uint8_t id);
void labels_flush();
void set_status_rect(int x0, int y0, int x1, int y1); // the co-op status block of the last pass (a HUD box too)
void hud_tick(double now);                           // every frame: the UI windows' boxes are read outside the frame
bool layout_on();
extern bool g_layout_fix;
// tests (BUG-0949): made-up partners (`coop.find ghost <id> <x> <y> <z> [name]`, `coop.find ghost clear`): an arrow
// when off screen, a name tag at the point when on it, through the same path as a real partner's
const std::vector<Target>& ghosts();

int command(void*, int argc, const char* const* argv, SkOut* out); // coop.find
std::string status();           // a line for coop.status

extern bool g_test_rivals;      // tests: this game reads as in the Rivals mode
extern bool g_arrows_fix;       // find.arrows (BUG-0764): off = no arrows (0.7.11)
extern bool g_map_fix;          // find.map (BUG-0764): off = no partners on the minimap (0.7.11)
extern bool g_colors_fix;          // find.colors (BUG-0764): off = each game picks colours by itself (0.7.11 had none)
extern bool g_placed_fix;          // find.placed (BUG-0939): off = a partner without a place in this world is a target too
extern bool g_no_double_label_fix; // hud.no_double_player_label (BUG-2261): off = legacy double arrow + clamped nametag

} // namespace pfind
#endif // !PFIND_PORTABLE_ONLY
