// BUG-2034: Runtime hooks and live overlay crash-safety guards for zero-pause multiplayer.
#pragma once

#include <cstdint>
#include <string>

struct SkHost;
struct SkMod;

namespace pause_guard {

void init(const SkHost* host, SkMod* mod);
void tick(double now);
bool no_mp_pause_enabled();
bool any_planner_open();
bool civ_editor_return_pause_pending();
bool consume_civ_editor_return_pause(bool planner_open);
int suppressed_of(uint32_t reason);
void set_trace(bool on);
bool trace_enabled();
std::string status();

// Pre-mutation crash-safety hooks (called BEFORE destroying/transferring objects while cCommunityEditor
// or cCommManager may be open live without a pause).
void before_object_destroyed(void* obj, uint32_t noun);
void before_city_owner_change(void* city);

// Thread-local RAII scope guards for distinguishing exact caller contexts without fragile return addresses.
void push_planner_op();
void pop_planner_op();
void push_suppressed_resume();
void pop_suppressed_resume();
void push_gameplay_ui();
void pop_gameplay_ui();
void push_save_game();
void pop_save_game();

struct ScopedPlannerOp {
    ScopedPlannerOp() { push_planner_op(); }
    ~ScopedPlannerOp() { pop_planner_op(); }
    ScopedPlannerOp(const ScopedPlannerOp&) = delete;
    ScopedPlannerOp& operator=(const ScopedPlannerOp&) = delete;
};

struct ScopedSuppressedResume {
    ScopedSuppressedResume() { push_suppressed_resume(); }
    ~ScopedSuppressedResume() { pop_suppressed_resume(); }
    ScopedSuppressedResume(const ScopedSuppressedResume&) = delete;
    ScopedSuppressedResume& operator=(const ScopedSuppressedResume&) = delete;
};

struct ScopedGameplayUi {
    bool active = true;
    explicit ScopedGameplayUi(bool on = true) : active(on) { if (active) push_gameplay_ui(); }
    ~ScopedGameplayUi() { if (active) pop_gameplay_ui(); }
    ScopedGameplayUi(const ScopedGameplayUi&) = delete;
    ScopedGameplayUi& operator=(const ScopedGameplayUi&) = delete;
};

struct ScopedSaveGame {
    ScopedSaveGame() { push_save_game(); }
    ~ScopedSaveGame() { pop_save_game(); }
    ScopedSaveGame(const ScopedSaveGame&) = delete;
    ScopedSaveGame& operator=(const ScopedSaveGame&) = delete;
};

} // namespace pause_guard
