// Portable identity of a game noun. The engine-backed lookup lives in game.cpp (see game.h).
#pragma once

#include <cstdint>

namespace game {

struct LiveRef {
    void* p = nullptr;
    uint32_t serial = 0; // its cGameData::mID when it was taken
    uint32_t noun = 0;
    explicit operator bool() const { return p != nullptr; }
};
LiveRef live_ref(void* obj, uint32_t noun = 0); // {} unless obj is listed (with that noun) now
bool alive(const LiveRef& r);                    // r.p is listed with r.noun now and is the same object (serial)
inline void* live(const LiveRef& r) { return alive(r) ? r.p : nullptr; }

} // namespace game
