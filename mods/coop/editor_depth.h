// Creature editor depth handle (BUG-0871): pushes details and weapons in or out along the skin normal.
#pragma once

namespace editor_depth {

// Pure input guards for cEditor::OnMouseDown / OnMouseMove (verified EP1 cEditor +0x397/+0x148/+0x34).
inline bool can_start_depth_drag(bool input_disabled, bool has_active_manipulator, int mouse_button_down)
{
    return !input_disabled && !has_active_manipulator && mouse_button_down == 0;
}

inline bool should_clear_depth_drag(bool dragging, bool lbutton_down, bool input_disabled,
                                    bool has_active_manipulator, bool modal_up)
{
    if (!dragging)
        return false;
    return !lbutton_down || input_disabled || has_active_manipulator || modal_up;
}

} // namespace editor_depth

#ifndef EDITOR_DEPTH_PURE_HELPERS_ONLY

#include <string>
#include <vector>

#include "sporekit.h"

namespace editor_depth {

bool init(const SkHost* host, SkMod* mod);
void tick();
void draw();
void shutdown();
std::string debug(const std::vector<std::string>& args);

} // namespace editor_depth

#endif // EDITOR_DEPTH_PURE_HELPERS_ONLY
