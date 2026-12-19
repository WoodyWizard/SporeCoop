// coop.view: fixed camera override for test screenshots and shared App::cCameraManager::Update hook
// (shared with fov.cpp so MinHook never creates duplicate hooks on 0x007C6440; BUG-1884).
#pragma once

#include "sporekit.h"

namespace testview {

void init(const SkHost* host, SkMod* mod);
// Ensure the single shared App::cCameraManager::Update hook is installed; returns true when hooked.
bool ensure_camera_update_hook(const SkHost* host = nullptr, SkMod* mod = nullptr);
// True while coop.view is actively overriding the perspective FOV (g_on && g_fov > 0).
bool overriding_fov();

} // namespace testview
