// Co-op user interface built from Spore's own UI: a "Co-op" item in the main menu, a "Report a problem" item
// in the game's pause menu and a game dialog in steps (0.7.12 F1, docs/08-ui.md#ui-window-steps): the
// connect steps (first start: the name; Host or Join; Host: the port; Join: the games on the network and an
// address or host name), the lobby (players, colour, stage, ping, ready, chat, world transfer, the host's
// address), the session settings page (settings_core.h rows by group) and, in the Space stage, "space" (the
// rows of the space features, space_ext.h). docs/08-ui.md.
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "typed_text.h"
#include "ui_mods_layout.h"

namespace coop_ui {

// Discord #help UX fix (leandrocrl): only show the Lobby starter-tier creation warning when the Host's
// current stage mode can actually block starter-tier creations (Cell for ck == 1; Menu or Creature for
// ck == 0; never Tribe/Civ/Space/Adventure where creation_exceeds_live_tier() never blocks).
inline bool starter_warn_host_mode_allows(uint32_t host_mode, int kind)
{
    if (kind == 1) // Cell
        return host_mode == 0x1654C00u; // modes::kCell
    if (kind == 0) // Creature
        return host_mode == 0x2CCD1D2u || host_mode == 0x1654C01u; // modes::kMenu || modes::kCreature
    return false;
}

// Both the HUD and F9 compare places only when this mode has a world.
inline bool can_compare_worlds(bool has_adapter, uint32_t local_mode, uint32_t peer_mode)
{
    return has_adapter && local_mode == peer_mode;
}

inline bool show_adventure_join(int role, bool voting, bool offered)
{
    return (role == 1 || role == 2) && !voting && offered;
}

// Guest lobby after network progress disappears and before a stage adapter takes over.
inline const char* guest_world_status_key(bool loading, bool load_queued, bool left_space)
{
    if (loading || load_queued)
        return "Loading";
    if (left_space)
        return "Left Space to the galaxy menu - load a Space save or ask the host to click Send my world";
    return "Waiting for the host's world...";
}

// Pure occlusion & focus helpers for locked F9 clicks/typing when a native Spore modal overlaps F9.
inline bool modal_rect_contains_point(int cx, int cy, float x1, float y1, float x2, float y2)
{
    if (!(x2 > x1) || !(y2 > y1))
        return false;
    return (float)cx >= x1 && (float)cx < x2 && (float)cy >= y1 && (float)cy < y2;
}

// BUG-2240: Click-through modals (e.g. full-screen CRG_ClaimNest caption wrapper with kFlagIgnoreMouse 0x10)
// and hidden windows (!kFlagVisible 0x01) do not themselves intercept mouse clicks at (cx, cy).
inline bool modal_window_occludes_point(int cx, int cy, uint32_t win_flags, float x1, float y1, float x2, float y2)
{
    constexpr uint32_t kVisible = 0x01u;
    constexpr uint32_t kIgnoreMouse = 0x10u;
    if ((win_flags & kVisible) == 0 || (win_flags & kIgnoreMouse) != 0)
        return false;
    return modal_rect_contains_point(cx, cy, x1, y1, x2, y2);
}

// BUG-2262 (W1B1-16): visible, non-empty, interactive (!kFlagIgnoreMouse) native modal window check.
inline bool modal_window_is_interactive(uint32_t win_flags, float x1, float y1, float x2, float y2)
{
    constexpr uint32_t kVisible = 0x01u;
    constexpr uint32_t kIgnoreMouse = 0x10u;
    if ((win_flags & kVisible) == 0 || (win_flags & kIgnoreMouse) != 0)
        return false;
    return (x2 > x1) && (y2 > y1);
}

// BUG-2262 (W1B1-16): temporarily hide auto-opened F9 (vote_auto) while an interactive native Spore modal
// is visible so native dialogs never overlap F9 or lose clicks; manually opened F9 stays usable.
inline bool should_yield_to_native_modal(bool dialog_open, bool vote_auto, bool interactive_native_modal,
                                         bool fix_on = true)
{
    return fix_on && dialog_open && vote_auto && interactive_native_modal;
}

// BUG-2262 (W1B1-14): edge-triggered yield when Spore's fullscreen History transitions false -> true.
// While History remains open (true -> true), explicit F9 toggle still opens F9 if desired.
struct HistoryYieldState {
    bool prev_history_up = false;

    void reset() { prev_history_up = false; }

    bool should_close_dialog(bool history_up, bool dialog_open, bool fix_on = true)
    {
        const bool rising = history_up && !prev_history_up;
        prev_history_up = history_up;
        return fix_on && rising && dialog_open;
    }
};

// BUG-2262 (W1B1-13): stage-specific editor labels for HUD player list and F9 Lobby rows.
inline bool is_editor_stage_mode(uint32_t mode)
{
    return mode == 0x1654C00u || mode == 0x1654C01u || mode == 0x1654C02u ||
           mode == 0x1654C04u || mode == 0x1654C05u || mode == 0x1654C10u;
}

inline const char* hud_mode_label_key(uint32_t mode, uint32_t last_stage = 0)
{
    switch (mode) {
    case 0x1654C00u: return "Cell";
    case 0x1654C01u: return "Creature";
    case 0x1654C02u: return "Tribe";
    case 0x1654C04u: return "Civilization";
    case 0x1654C05u: return "Space";
    case 0x1654C06u:
    case 0x00DBDBA1u:
        switch (last_stage) {
        case 0x1654C00u: return "Cell Editor";
        case 0x1654C01u: return "Creature Editor";
        case 0x1654C02u: return "Tribe Editor";
        case 0x1654C04u: return "Civ Editor";
        case 0x1654C05u: return "Space Editor";
        case 0x1654C10u: return "Adventure Editor";
        default: return "Editor";
        }
    case 0x1654C08u: return "Loading";
    case 0x1654C10u: return "Adventure";
    case 0x2CCD1D2u: return "Galaxy menu";
    case 0u: return "-";
    default: return "other";
    }
}

inline bool should_suppress_locked_edit(bool native_modal_focused, bool click_occluded_by_modal)
{
    return native_modal_focused || click_occluded_by_modal;
}

// F9 and automatic vote prompts share the same reusable dialog.
struct DialogState {
    void (*reset_name)();
    bool open = false;
    bool vote_auto = false;
    bool raise = true;
    bool name_pending = false;

    // An explicit request unmasks the address unless streamer mode is enabled.
    // A vote arriving in an already open dialog preserves the user's choice.
    bool request(bool on, bool vote = false)
    {
        if (!vote || !open)
            vote_auto = vote && on;
        if (on == open)
            return false;
        open = on;
        name_pending = on;
        if (on)
            raise = true;
        return true;
    }

    // Only the outside-frame refresh may call ITextEdit. A stage re-raise or
    // a periodic refresh must preserve any typing since the dialog opened.
    void refresh_name()
    {
        if (!name_pending)
            return;
        name_pending = false;
        reset_name();
    }
};

// Portable F9 input-lock fallback click controller (BUG-0273, BUG-1962, BUG-1965, BUG-2235, BUG-2234).
struct LockedClickRect {
    float x1 = 0.f, y1 = 0.f, x2 = 0.f, y2 = 0.f;
    bool contains(int cx, int cy) const
    {
        return (float)cx >= x1 && (float)cx < x2 && (float)cy >= y1 && (float)cy < y2;
    }
};

struct RowIdentityInput {
    std::string text;
    std::string button;
    std::string tooltip;
    bool clickable = false;
};

// Normalize only ", MM:SS" contract countdown suffixes so a 1-second timer tick does not cancel a click on the same row.
inline std::string normalize_row_identity_text(const std::string& s)
{
    std::string out = s;
    for (size_t i = 0; i + 7 <= out.size(); ++i) {
        if (out[i] == ',' && out[i + 1] == ' ' &&
            out[i + 2] >= '0' && out[i + 2] <= '9' &&
            out[i + 3] >= '0' && out[i + 3] <= '9' &&
            out[i + 4] == ':' &&
            out[i + 5] >= '0' && out[i + 5] <= '9' &&
            out[i + 6] >= '0' && out[i + 6] <= '9' &&
            (i + 7 == out.size() || out[i + 7] == ' ')) {
            out[i + 2] = 'M';
            out[i + 3] = 'M';
            out[i + 5] = 'S';
            out[i + 6] = 'S';
        }
    }
    return out;
}

// Compute a stable logical identity per row across a dynamic page (Space, Rivals).
// Indented sub-rows inherit all enclosing less-indented parent rows so identical child labels
// (e.g. "  (declined by itself after 2 minutes) | Decline" or "    Turn vs Bob | Turn (30)")
// are invalidated whenever their parent offer or faction changes.
inline std::vector<std::string> compute_row_identities(const char* scope, int page_first, int submode,
                                                       const std::vector<RowIdentityInput>& rows)
{
    std::vector<std::string> out(rows.size());
    std::vector<std::pair<size_t, std::string>> ancestors;
    for (size_t k = 0; k < rows.size(); ++k) {
        size_t indent = 0;
        while (indent < rows[k].text.size() && rows[k].text[indent] == ' ')
            ++indent;
        std::string norm = normalize_row_identity_text(rows[k].text);
        while (!ancestors.empty() && ancestors.back().first >= indent)
            ancestors.pop_back();
        if (rows[k].clickable) {
            std::string id = std::string(scope ? scope : "") + ":" + std::to_string(submode) + ":" +
                             std::to_string(page_first) + ":" + std::to_string(k);
            for (const auto& anc : ancestors) {
                id += '\n';
                id += anc.second;
            }
            id += '\n';
            id += norm;
            id += '\n';
            id += rows[k].button;
            if (!rows[k].tooltip.empty()) {
                id += '\n';
                id += rows[k].tooltip;
            }
            out[k] = std::move(id);
        }
        ancestors.emplace_back(indent, std::move(norm));
    }
    return out;
}

// V3-B-01 / REA-B-02: Convert HWND client click coordinates (mouse::last_click) into UTFWin root coordinates
// (sui::screen_rect) when D3D9/HWND client size diverges from UTFWin's 0xFFFFFFF0 root after resolution changes.
inline void scale_client_to_utfwin(int& cx, int& cy, int client_w, int client_h, float root_w, float root_h)
{
    if (client_w > 0 && client_h > 0 && root_w > 0.f && root_h > 0.f) {
        cx = (int)std::lround((double)cx * (double)root_w / (double)client_w);
        cy = (int)std::lround((double)cy * (double)root_h / (double)client_h);
    }
}

struct LockedClickRequest {
    void* widget = nullptr;
    std::function<void()> fn;
    double clicked_at = 0.0;
    uint64_t dialog_gen = 0;
    uint64_t binding_gen = 0;
    bool voting = false;
    unsigned vote_generation = 0;
    bool check_recipient_caption = false;
    std::string recipient_caption;
};

struct LockedClickController {
    static constexpr double kWaitSeconds = 0.5;

    struct ButtonBinding {
        std::string identity;
        uint64_t generation = 1;
    };

    void* pending_btn = nullptr;
    double pending_at = 0.0;
    uint64_t pending_dialog_gen = 0;
    uint64_t pending_binding_gen = 0;
    bool pending_voting = false;
    unsigned pending_vote_gen = 0;
    bool pending_check_recipient = false;
    std::string pending_recipient_caption;

    uint64_t dialog_gen = 1;
    unsigned vote_generation = 0;
    unsigned shown_vote_generation = 0;
    unsigned locked_clicks = 0;
    unsigned locked_native = 0;
    std::map<void*, ButtonBinding> bindings;

    bool has_pending() const { return pending_btn != nullptr; }

    void clear_pending()
    {
        pending_btn = nullptr;
        pending_at = 0.0;
        pending_dialog_gen = 0;
        pending_binding_gen = 0;
        pending_voting = false;
        pending_vote_gen = 0;
        pending_check_recipient = false;
        pending_recipient_caption.clear();
    }

    void cancel_dialog()
    {
        ++dialog_gen;
        clear_pending();
    }

    void reset_bindings()
    {
        bindings.clear();
        cancel_dialog();
    }

    // Update the logical action identity shown on a dynamic button widget.
    // Unchanged redraws preserve generation; any logical change or removal increments generation
    // and cancels an in-flight fallback click on that widget.
    void set_binding(void* w, std::string identity)
    {
        if (!w)
            return;
        auto it = bindings.find(w);
        if (it == bindings.end()) {
            bindings.emplace(w, ButtonBinding{std::move(identity), 1});
            return;
        }
        if (it->second.identity != identity) {
            it->second.identity = std::move(identity);
            ++it->second.generation;
            if (pending_btn == w)
                clear_pending();
        }
    }

    uint64_t binding_gen_of(void* w) const
    {
        auto it = bindings.find(w);
        return it != bindings.end() ? it->second.generation : 0;
    }

    template <class IsVoteFn>
    void on_vote_changed(IsVoteFn&& is_vote_btn)
    {
        ++vote_generation;
        if (pending_btn && (pending_voting || is_vote_btn(pending_btn)))
            clear_pending();
    }

    void mark_vote_shown() { shown_vote_generation = vote_generation; }

    template <class Env>
    bool execute(const LockedClickRequest& req, Env& env)
    {
        if (!req.widget || !req.fn)
            return false;
        if (req.dialog_gen != dialog_gen)
            return false;
        if (req.binding_gen != binding_gen_of(req.widget))
            return false;
        if (!env.dialog_open() || !env.root_visible())
            return false;
        double nat = env.native_click_at(req.widget);
        if (nat >= 0.0 && nat >= req.clicked_at - 0.05) {
            locked_native++;
            return false;
        }
        if (!env.has_button(req.widget) || !env.widget_visible(req.widget) || !env.widget_enabled(req.widget))
            return false;
        if (req.voting && req.vote_generation != vote_generation)
            return false;
        if (req.check_recipient_caption && req.recipient_caption != env.widget_caption(req.widget))
            return false;
        locked_clicks++;
        req.fn();
        return true;
    }

    template <class Env>
    void tick(bool clicked, double now, Env& env)
    {
        if (pending_btn && now - pending_at >= kWaitSeconds) {
            void* w = pending_btn;
            double at = pending_at;
            uint64_t dgen = pending_dialog_gen;
            uint64_t bgen = pending_binding_gen;
            bool voting = pending_voting;
            unsigned vgen = pending_vote_gen;
            bool check_recip = pending_check_recipient;
            std::string cap = std::move(pending_recipient_caption);
            clear_pending();

            double nat = env.native_click_at(w);
            if (nat >= 0.0 && nat >= at - 0.05) {
                locked_native++;
            } else if (dgen == dialog_gen && bgen == binding_gen_of(w) &&
                       (!voting || vgen == vote_generation) && env.has_button(w) &&
                       env.dialog_open() && env.root_visible() && env.widget_visible(w) && env.widget_enabled(w)) {
                if (check_recip && cap != env.widget_caption(w))
                    return;
                std::function<void()> fn = env.button_action(w);
                if (fn) {
                    env.on_fallback_log(w);
                    LockedClickRequest req;
                    req.widget = w;
                    req.fn = std::move(fn);
                    req.clicked_at = at;
                    req.dialog_gen = dgen;
                    req.binding_gen = bgen;
                    req.voting = voting;
                    req.vote_generation = vgen;
                    req.check_recipient_caption = check_recip;
                    req.recipient_caption = std::move(cap);
                    env.post_click_request(std::move(req));
                }
            }
        }
        if (!clicked || !env.mouse_fix() || !env.dialog_open() || !env.root_visible() || pending_btn ||
            !env.clicks_locked())
            return;
        int cx = 0, cy = 0;
        env.last_click(cx, cy);
        if (env.modal_occludes(cx, cy))
            return;
        if (env.dropdown_open()) {
            void* hit = env.hit_dropdown_option(cx, cy);
            if (hit) {
                pending_btn = hit;
                pending_at = now;
                pending_dialog_gen = dialog_gen;
                pending_binding_gen = binding_gen_of(hit);
                pending_voting = false;
                pending_vote_gen = vote_generation;
                pending_check_recipient = false;
                pending_recipient_caption.clear();
                return;
            }
            if (!env.dropdown_bg_contains(cx, cy))
                env.request_close_dropdown();
            return;
        }
        void* hit = env.hit_button(cx, cy, vote_generation != shown_vote_generation);
        if (hit) {
            pending_btn = hit;
            pending_at = now;
            pending_dialog_gen = dialog_gen;
            pending_binding_gen = binding_gen_of(hit);
            pending_voting = env.is_vote_button(hit);
            pending_vote_gen = vote_generation;
            pending_check_recipient = env.is_recipient_button(hit);
            pending_recipient_caption = env.widget_caption(hit);
        }
    }
};

// Portable F9 input-lock typing controller (BUG-0482, BUG-0551, BUG-1027, BUG-2236).
struct LockedEditBatch {
    uint64_t id = 0;
    uint64_t dialog_gen = 0;
    void* target = nullptr;
    std::u16string chars;
};

struct LockedEditController {
    void* active_edit = nullptr;
    uint64_t dialog_gen = 1;
    uint64_t next_batch_id = 1;
    unsigned locked_typed = 0;
    std::map<void*, std::string> expected_text;
    std::deque<LockedEditBatch> pending_batches;

    void cancel_dialog()
    {
        ++dialog_gen;
        active_edit = nullptr;
        expected_text.clear();
        pending_batches.clear();
    }

    bool has_pending_for(void* w) const
    {
        for (const auto& b : pending_batches)
            if (b.target == w && b.dialog_gen == dialog_gen)
                return true;
        return false;
    }

    void erase_pending_for(void* w)
    {
        for (auto it = pending_batches.begin(); it != pending_batches.end();) {
            if (it->target == w)
                it = pending_batches.erase(it);
            else
                ++it;
        }
    }

    template <class Env>
    void enqueue(void* target, const std::u16string& chars, Env& env)
    {
        if (!target || chars.empty())
            return;
        if (!pending_batches.empty()) {
            auto& back = pending_batches.back();
            if (back.target == target && back.dialog_gen == dialog_gen &&
                back.chars.find(u'\r') == std::u16string::npos) {
                back.chars += chars;
                return;
            }
        }
        uint64_t id = next_batch_id++;
        uint64_t gen = dialog_gen;
        pending_batches.push_back({id, gen, target, chars});
        if (!env.post_edit_batch(id, gen))
            pending_batches.pop_back();
    }

    template <class Env>
    bool apply_batch(uint64_t id, uint64_t gen, Env& env)
    {
        if (gen != dialog_gen)
            return false;
        auto it = pending_batches.end();
        for (auto cur = pending_batches.begin(); cur != pending_batches.end(); ++cur) {
            if (cur->id == id) {
                it = cur;
                break;
            }
        }
        if (it == pending_batches.end())
            return false;
        LockedEditBatch batch = std::move(*it);
        pending_batches.erase(it);

        if (batch.dialog_gen != dialog_gen)
            return false;
        if (!env.has_edit(batch.target)) {
            if (active_edit == batch.target)
                active_edit = nullptr;
            expected_text.erase(batch.target);
            erase_pending_for(batch.target);
            return false;
        }
        if (!env.dialog_open() || !env.root_up() || !env.edit_visible(batch.target) || !env.edit_enabled(batch.target)) {
            if (active_edit != batch.target && !has_pending_for(batch.target))
                expected_text.erase(batch.target);
            return false;
        }
        auto exp = expected_text.find(batch.target);
        std::string t = env.edit_text(batch.target);
        if (exp == expected_text.end() || t != exp->second) {
            // The game modified this edit natively (it owns keyboard focus): never overwrite or double-type.
            if (active_edit == batch.target)
                active_edit = nullptr;
            expected_text.erase(batch.target);
            erase_pending_for(batch.target);
            return false;
        }
        int max_len = env.edit_max_len(batch.target);
        bool enter = false;
        t = typed_text::apply(t, batch.chars, max_len, enter, locked_typed);
        env.set_edit_text(batch.target, t);
        expected_text[batch.target] = env.edit_text(batch.target);
        if (enter) {
            env.on_edit_enter(batch.target);
            if (gen == dialog_gen && env.has_edit(batch.target) && env.is_chat_edit(batch.target))
                expected_text[batch.target] = env.edit_text(batch.target);
        }
        if (gen == dialog_gen && active_edit != batch.target && !has_pending_for(batch.target))
            expected_text.erase(batch.target);
        return true;
    }

    template <class Env>
    void tick(bool clicked, Env& env)
    {
        std::u16string after;
        std::u16string chars = env.take_chars(&after);
        const bool modal_focused = env.native_modal_holds_focus();
        if (modal_focused) {
            void* prev = active_edit;
            active_edit = nullptr;
            if (prev && !has_pending_for(prev))
                expected_text.erase(prev);
            return;
        }
        if (clicked && active_edit && env.last_click_own())
            clicked = false;
        if (clicked) {
            // Characters typed earlier in the same stalled frame belonged to the previously focused edit.
            if (active_edit && env.dialog_open() && env.root_up() && chars.size() > after.size())
                enqueue(active_edit, chars.substr(0, chars.size() - after.size()), env);
            void* prev = active_edit;
            active_edit = nullptr;
            if (prev && !has_pending_for(prev))
                expected_text.erase(prev);
            if (env.mouse_fix() && env.dialog_open() && !env.dropdown_open() && env.root_visible() &&
                env.clicks_locked()) {
                int cx = 0, cy = 0;
                env.last_click(cx, cy);
                const bool occluded = env.modal_occludes(cx, cy);
                if (!should_suppress_locked_edit(modal_focused, occluded)) {
                    if (void* hit = env.hit_edit(cx, cy)) {
                        active_edit = hit;
                        if (!has_pending_for(hit))
                            expected_text[hit] = env.edit_text(hit);
                        env.on_edit_focus_log(hit);
                    }
                }
            }
            if (!active_edit || after.empty())
                return;
            chars = after;
        }
        if (!active_edit || chars.empty())
            return;
        if (!env.dialog_open() || !env.root_up()) {
            void* prev = active_edit;
            active_edit = nullptr;
            if (prev && !has_pending_for(prev))
                expected_text.erase(prev);
            return;
        }
        enqueue(active_edit, chars, env);
    }
};

} // namespace coop_ui

#ifndef COOP_UI_PURE_HELPERS_ONLY

#include <functional>
#include <string>
#include <vector>

#include "chat_state.h"
#include "sporekit.h"

namespace coop_ui {

uint32_t host_stage_mode_now(); // defined in session_glue.cpp: host's current game mode id (0 if unknown)

constexpr int kSpiceGiftLimit = 10; // F9 sends at most this many units of the first stack.

struct PlayerRow {
    uint8_t id = 0;
    std::string name;
    std::string stage; // "Creature", "Space, other world", ...
    bool host = false, me = false, ready = false;
    int ping_ms = -1;
    uint32_t color = 0; // the player's colour (ARGB, F2 of 0.7.12 fills it); 0 = none yet (the lobby shows "-")
};

struct LanGame {
    std::string name, address, info;
    int players = 0, max_players = 0;
    bool locked = false; // BUG-0867: host requires a session password
};

struct SavedWorld {
    std::string slot, host, planet;
    bool own = false;
};

struct ModelEntry {
    uint32_t instance = 0;
    uint32_t type = 0;
    uint32_t group = 0;
    std::string name;
    bool selected = false;
    bool world_default = false;
    bool locked = false;
};

// what the UI needs from the mod (filled in coop.cpp)
struct Api {
    std::function<std::string()> name;
    std::function<void(const std::string&)> set_name;
    std::function<bool(const std::string& address, std::string& err)> join;
    std::function<bool(uint16_t port, std::string& err)> host;
    std::function<void()> leave;
    std::function<int()> role;        // 0 offline, 1 host, 2 guest
    std::function<bool()> connected;
    std::function<std::string()> session_line;
    std::function<std::vector<PlayerRow>()> players;
    // F2: the own colour's ">" in the lobby: the next palette colour (pfind::request_color); false and the reason in line
    // when it is refused (another player has it), else what happened ("Your colour: Blue", "Asked the host for Blue")
    std::function<bool(std::string& line)> color_next;
    std::function<std::string()> world_line; // transfer progress / hints, "" if nothing
    std::function<bool()> ready;
    std::function<void(bool)> set_ready;
    std::function<void()> share_world;
    std::function<bool()> can_start_vote_now;
    std::function<void()> start_vote_now;
    std::function<bool()> vote_active;
    // GD-66 (BUG-1818): "Not yet" / superweapon "Veto" action during active votes
    std::function<void()> vote_reject;
    std::function<bool()> vote_is_superweapon;
    std::function<unsigned()> vote_rejected_count;
    // WP-R1 (BUG-0794): stage transition vote next-stage mode preview and host toggle
    std::function<bool(std::string& label)> vote_next_stage_mode;
    std::function<void()> vote_toggle_next_stage;
    // BUG-0516 (guest): the host evolves without a vote and offers this guest its own editor: the seconds the
    // offer still holds (0 = none). The ready button then reads "Evolve now" and set_ready(true) takes the offer.
    std::function<int()> evolve_offer;
    // BUG-0597: what "Send my world" would do now: 0 send it, 1 no world loaded (a menu: the world goes
    // to everyone once the host plays), 2 nobody has joined
    std::function<int()> share_state;
    // BUG-1434 (0.7.17): a host without a game in the galaxy menu may continue the co-op world it played last: its
    // planet's name (false: none, then "Send my world" stays greyed out); resume_do loads it, `said` for the status
    std::function<bool(std::string& planet)> resume;
    std::function<bool(std::string& said)> resume_do;
    std::function<std::vector<SavedWorld>()> coop_worlds;
    std::function<bool(const std::string& slot, const std::string& planet, std::string& said)> resume_pick;
    std::function<bool(std::string& cur_slot)> non_default_slot;
    std::function<bool(std::string& said)> return_to_game0;
    // BUG-1607: guest in Galaxy Menu while host plays a Quick Play adventure locally available for 1-click launch
    std::function<bool(std::string& title)> join_adventure_offer;
    std::function<bool(std::string& err)> join_adventure_do;
    // own creation of the current stage: kind 0 creature / 1 cell / 2 ship, its name ("" = the
    // world's own), how many own creations of that kind exist; false = not shown. cycle: -1 / +1
    std::function<bool(int& kind, std::string& name, int& own)> creation;
    std::function<bool()> one_creature; // F5: a guest plays the host's creature (no arrows, no Evolve now)
    std::function<bool()> creation_premades; // BUG-1476: the choices are the game's three diet cells (no own cell)
    std::function<int()> lineage_box;         // BUG-1477: -1 hidden, 0 / 1 a guest's consent box (old cells as wild species)
    std::function<void()> lineage_toggle;
    std::function<void(int)> creation_cycle;
    // GD-06 (BUG-1818): non-empty localized reason when live Cell/Creature creation swap is locked
    std::function<std::string()> creation_locked_reason;
    // tribe / civilization: how many own units are selected (what: "member", "vehicle", "city"),
    // the partner they would go to; give_do gives them
    std::function<int(std::string& what, std::string& to)> give;
    std::function<void()> give_do;
    std::function<void()> give_cycle;  // the next other player as the recipient (BUG-0075)
    std::function<int()> give_choices; // how many players a gift can go to
    std::function<bool()> give_pick_space; // BUG-1050: Space shows the ">" picker too (coop.fix space.give_pick)
    // space: travel to a partner's star system (false = not possible now, else whose)
    std::function<bool(std::string& to)> jump;
    std::function<void()> jump_do;
    // a SporeCoop update (autoupdate.h): the line and the button text ("" = no button)
    std::function<bool(std::string& line, std::string& button)> update;
    std::function<void()> update_do;
    // civilization: the own role (0 none, 1 military, 2 economic, 3 religious); role_cycle(+1/-1)
    std::function<int()> civ_role;
    std::function<void(int)> civ_role_cycle;
    std::function<int()> civ_role_cooldown; // GD-58: remaining seconds on Civ Governor role change cooldown (0 if ready)
    // GD-39 (BUG-1818): Civ Together own-money Sporebucks transfer ($500 to selected partner)
    std::function<bool(std::string& to)> civ_send_money_to;
    std::function<bool(std::string& err)> civ_send_money_do;
    std::function<void(const std::string&)> say;
    std::function<const ChatState*()> chat_state; // BUG-2002: unified chat history + revision for wrap caching
    std::function<std::vector<LanGame>()> lan_games;
    std::function<void(bool)> lan_scan; // start/stop looking for games on the network
    std::function<std::vector<std::string>()> local_addresses;
    // BUG-0867: optional session password & recent servers list (never log or persist raw password)
    std::function<void(const std::string&)> set_password;
    std::function<bool()> has_password;
    std::function<std::vector<std::string>()> recent_servers;
    std::function<uint32_t()> mode; // game mode id
    std::function<std::string()> version_line; // "SporeCoop 0.7.2.1  -  GOG 2024" (window footer)
    std::function<std::string()> report;       // writes a problem report, returns its path ("" = cannot)
    // a screenshot for the report first: 1 requested, 0 not possible, -1 switched off (coop.ini)
    std::function<int()> report_shot;
    std::function<int()> report_shot_state;    // 1 being taken, 0 written, -1 failed
    // host: "Ask the players for their reports" (lobby and F9, any time; F4 of 0.7.12, BUG-0767). Returns the line the
    // window shows ("" = nothing to say); unset = the button says it is not available
    std::function<std::string()> ask_reports;
    // F4 (BUG-0767, sreport.h): the host asks the guests now (its "Report a problem" did too); the host's line about
    // the round ("" none); the guest's question (1: asked now, line = the question; 0: line = what happened to its
    // report) and its click
    std::function<bool()> report_round;
    std::function<std::string()> report_line;
    std::function<int(std::string& line)> report_prompt;
    std::function<void(bool send)> report_answer;
    // the lobby's address line: the host's "ip:port, ..." to give to friends, a guest's the host it joined
    std::function<std::string()> host_address;
    // local display settings (BUG-0865, BUG-0866): never synced over network
    std::function<int()> frame_target;
    std::function<int(int)> set_frame_target;
    std::function<bool()> borderless;
    std::function<bool(bool)> set_borderless;
    std::function<int()> fov_step;
    std::function<int()> cycle_fov;
    std::function<int(int)> set_fov_step;
    // extended local graphics, UI, network, and Shared Library settings
    std::function<int()> vsync;
    std::function<int(int)> set_vsync;
    std::function<bool()> background_mode;
    std::function<bool(bool)> set_background_mode;
    std::function<bool()> toasts;
    std::function<bool(bool)> set_toasts;
    std::function<bool()> hud_overlay;
    std::function<bool(bool)> set_hud_overlay;
    std::function<bool()> library_foreign;
    std::function<bool(bool)> set_library_foreign;
    std::function<bool()> auto_load_world;
    std::function<bool(bool)> set_auto_load_world;
    std::function<bool()> update_check;
    std::function<bool(bool)> set_update_check;
    std::function<int()> sync_check;
    std::function<int(int)> set_sync_check;
    std::function<bool()> report_shot_enabled;
    std::function<bool(bool)> set_report_shot_enabled;
    // Visual Creations & Models Gallery (Cells, Creatures, UFOs, Civ Vehicles/Buildings, Outfits & Captains)
    std::function<void(int kind, uint32_t& inst, uint32_t& group)> creation_thumb;
    std::function<std::vector<ModelEntry>(int cat, int sub_slot)> model_gallery;
    std::function<bool(int cat, int sub_slot, uint32_t inst, uint32_t type, uint32_t group, std::string& err)> model_pick;
    // Modding SDK & F9 Mod Manager (mods/coop/ui_mods_layout.h)
    std::function<mods_layout::ModsSnapshot()> mods_snapshot;
    std::function<bool(const std::string& id, bool enable, std::string& err)> mod_toggle;
    std::function<bool(int policy, std::string& err)> mod_set_policy;
    std::function<bool(const std::string& id, const std::string& key, int value, std::string& err)> mod_set_option;
    std::function<void()> mod_rescan;
    std::function<bool()> mod_copy_list;
    std::function<bool()> mod_open_folder;
    std::function<std::string(const std::string&)> localize_compat;
    uint16_t default_port = 0;
};

// BUG-1541: temporarily hide the co-op lobby window for one clean rendered frame when taking a report screenshot
bool defer_report_shot(const char* tag, const std::string& caption);
bool report_shot_deferred();

void init(const SkHost* host, SkMod* mod, Api api);
void tick();     // every frame (inside Present): only schedules UI work outside the frame
void open(bool on);
// BUG-1572: auto-open for a vote (superweapon / stage transition); masks host/peer IP addresses while auto-opened
void open_for_vote();
void on_history_visible(bool up); // BUG-2262 (W1B1-14): close F9 when Spore History transitions false -> true
void vote_changed(); // cancel deferred input for the previous vote or set of rules
void set_civ_role_reclaim(uint8_t reclaim_role, uint8_t rejected_from_none_mask); // BUG-2164
// tests (BUG-1139, the warm reset): the window closed and back on the lobby page, as at a cold start (a closed
// window keeps its page for the next F9)
void test_reset();
void test_hold_lobby(bool hold); // BUG-1965: keep the last displayed recipient through a leave
void open_lobby(); // open on the lobby page (not the settings / space page): a guest asked for its report
bool is_open();
// BUG-1572: streamer mode (hide IP addresses in lobby, host hint, LAN list, and recent servers; persisted in coop.ini)
bool hide_ip();
bool mask_ip_now(); // true when streamer mode is on or lobby auto-opened for a vote
void set_hide_ip(bool on);
// BUG-0599: the window covers (x, y) (screen pixels of the game window): hide it for `secs` so that a click of the
// mod there reaches the game's window under it (the "game saved" box's OK); false = not open or not there
bool step_aside(int x, int y, double secs);
int input_lock_now(); // the game's input lock count (cGameInputManager +0x110; > 0 = clicks are dropped)
bool game_modal_up(); // a modal window of the game is up (UTFWin window manager +0x82C: the pause menu, a box; not ours)
void shutdown(); // mod unload: hide our windows
std::string debug_state();
extern bool g_log_msgs; // debug: log UI messages reaching our handlers
extern bool g_lan_pages_fix; // tests: `coop.fix core.lan_pages off` lists the first three games only (BUG-0183)
extern bool g_status_fix; // tests: `coop.fix core.ui_status off` keeps the status of the last button (BUG-0104)
// the session was joined (connected) or ended (why): replaces the status line of the join
void session_event(bool connected, const std::string& why);
// BUG-1599: flash a transient notice/error on the F9 status line (visible in both UI and coop.uistate)
void flash_status(const std::string& text, bool error = false, double ttl = 5.0);
extern bool g_recenter_fix;  // tests: `coop.fix core.window_recenter off` keeps the first position (BUG-0113)
extern bool g_menu_drop_fix; // tests: `coop.fix core.menu_drop off` keeps the menu item pointer after the menu (BUG-0163)
// tests: the window goes back to its first start (the name step), as with no name chosen yet
void first_start();
// tests / layout shots (coop.uistate color <argb>): the lobby's colour of players without one (0 = "-")
void set_test_color(uint32_t argb);
void set_test_fullscreen(int v); // tests (BUG-1528): 1 / 0 the game counts as full screen or not, -1 its window decides
// README pictures (coop.uistate demo <address> <real port> <shown port>, `demo off`): a documentation address in
// place of the PC's own, the shown port in place of the real one in the window's texts
void set_demo(const std::string& addr, const std::string& from, const std::string& to);
// the text with the demo port in place of the real one (unchanged without `coop.uistate demo`)
std::string demo_text(std::string t);
// tests (coop.uistate widgets): every visible widget, `widget x1 y1 x2 y2 L|B <caption width> '<caption>'`
std::string widgets_state();
// tests (ui_golden's twin): a named control of coop.uistate moved by (dx, dy) or hidden until "off"
std::string test_nudge(const std::string& name, float dx, float dy, bool hide, float dw = 0);

// the dialog text font (0 until the co-op window was built once)
uint32_t text_font();
// Cosmic Glass opacity preset (0=Light, 1=Medium, 2=Deep), shared with the unified HUD + notification dock
int glass_opacity();
// the window speaks Russian (ui lang = ru, or auto on a Russian system)
bool russian();
void set_russian(bool ru); // tests (coop.uistate lang): the texts set from now on
// BUG-1575: 5-language UI (en, ru, hu, es, zh, or auto)
bool set_lang(const std::string& code);
std::string lang_code();

} // namespace coop_ui

#endif // COOP_UI_PURE_HELPERS_ONLY
