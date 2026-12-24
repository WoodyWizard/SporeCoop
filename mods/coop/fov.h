// Wider third-person FOV in Creature and Galactic Adventures (BUG-0866, BUG-1884).
// Local only (no network traffic). Shares the App::cCameraManager::Update hook with test_view.cpp
// (with legacy BeginUpdate/EndUpdate/GetCameraToPoint hooks kept for `coop.fix creature.fov_update off`).
#pragma once

#include <cmath>
#include <cstdint>

#include "fov_logic.h"

namespace fov {

// Pure restoration rule for Update-scoped FOV widening:
// - Exact match (cur == applied): restore saved stock `base`.
// - SetAspectRatio x-only mutation (cur.y == applied.y, cur.x != applied.x): compute stock x for the new aspect
//   ratio as cur.x * (base.y / applied.y) and restore base.y so FOV never compounds after resize/aspect updates.
// - Otherwise (y changed externally): return false and do not overwrite native projection changes.
inline bool resolve_restore_window(fov_logic::ViewWindow cur, fov_logic::ViewWindow base,
                                   fov_logic::ViewWindow applied, fov_logic::ViewWindow& out)
{
    if (!std::isfinite(cur.x) || !std::isfinite(cur.y) || !(cur.x > 0.f) || !(cur.y > 0.f))
        return false;
    if (!std::isfinite(base.x) || !std::isfinite(base.y) || !(base.x > 0.f) || !(base.y > 0.f))
        return false;
    if (!std::isfinite(applied.x) || !std::isfinite(applied.y) || !(applied.x > 0.f) || !(applied.y > 0.f))
        return false;
    if (cur.x == applied.x && cur.y == applied.y) {
        out = base;
        return true;
    }
    if (cur.y == applied.y) {
        float stock_x = cur.x * (base.y / applied.y);
        if (std::isfinite(stock_x) && stock_x > 0.f) {
            out = {stock_x, base.y};
            return true;
        }
    }
    return false;
}

} // namespace fov

#ifndef FOV_PURE_HELPERS_ONLY

#include <functional>
#include <string>

#include "sporekit.h"

namespace fov {

void init(const SkHost* host, SkMod* mod, std::function<void(const std::string&)> feed);
void tick(uint32_t mode);
void shutdown();

int step();            // current FOV step 0..6 (+3 deg per step)
int set_step(int s);   // set and clamp step 0..6; returns applied step
int cycle_step();      // UI helper: 0 -> 1 -> ... -> 6 -> 0
bool active_now();     // true when Creature/Adventure follow camera is widened
int command(void*, int argc, const char* const* argv, SkOut* out);

// Shared App::cCameraManager::Update hook callbacks invoked by test_view.cpp (BUG-1884).
void before_camera_update(void* mgr);
void after_camera_update(void* mgr);
// Restore stock view window immediately if currently widened (e.g. before coop.view overrides FOV).
void restore_now();

} // namespace fov

#endif // FOV_PURE_HELPERS_ONLY
