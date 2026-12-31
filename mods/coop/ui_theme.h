// Cosmic Glass UTFWin theme drawables and bounded Sporepedia creation thumbnail cache.
// All functions must be called outside IDirect3DDevice9::Present.
#pragma once

#include <cstdint>

#include "sui.h"

namespace ui_theme {

enum class BtnStyle {
    Gold,
    Blue,
    Red,
    TabOn,
    TabOff,
    ToggleOn,
    ToggleOff,
    ToggleDisabled,
    Close,
    CardIdle,
    CardSelected,
    CardLocked,
    Swatch,
};

struct Chrome {
    void* scrim = nullptr;
    void* shell = nullptr;
    void* card = nullptr;
    void* card_gold = nullptr;
    void* card_hover = nullptr;
    void* card_locked = nullptr;
    void* input = nullptr;
    void* divider = nullptr;
    void* btn_gold = nullptr;
    void* btn_blue = nullptr;
    void* btn_red = nullptr;
    void* tab_on = nullptr;
    void* tab_off = nullptr;
    void* toggle_on = nullptr;
    void* toggle_off = nullptr;
    void* toggle_dis = nullptr;
    void* btn_close = nullptr;
    void* swatch = nullptr;
    void* card_btn_idle = nullptr;
    void* card_btn_sel = nullptr;
    void* card_btn_locked = nullptr;
    void* img_thumb_world = nullptr;
    void* img_thumb_empty = nullptr;
    bool loaded = false;
};

// Load (or return cached) Cosmic Glass drawables from Data/SporeCoop.package.
const Chrome& ensure();
// Release cached drawables and creation thumbnails on mod unload or hot reload.
void shutdown();
// Style a button window with Cosmic Glass multi-state 9-slice drawable and high-contrast per-state colors.
void style_button(sui::Win w, BtnStyle style);
// Update a thumbnail window's stretch StdDrawable to display Sporepedia PNG {inst, group},
// or the cosmic world emblem (`world_default`) / empty placeholder when unavailable.
void set_thumb_image(sui::Win w, void*& slot_drw, uint32_t inst, uint32_t group, bool world_default);
// Release a thumbnail slot's StdDrawable safely.
void release_thumb_drawable(void*& slot_drw);

} // namespace ui_theme
