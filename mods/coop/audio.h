// The game's audio commands, recorded for tests (`coop.audio`, BUG-0568; audio.cpp)
// and observed/replayed for 0x03CDD1A9 procedural audio properties (BUG-1985, BUG-1986).
#pragma once

#include <cstdint>

#include "sporekit.h"

namespace audio {

void init(const SkHost* host, SkMod* mod);

// Fast-path observer for AudioSystem command 0x03CDD1A9 (SetInt 0x034753A7 = prop_hash,
// SetFloat 0x034753AA = val) without enabling full coop.audio recording.
using PropObserver = void (*)(uint32_t prop_hash, float val);
void set_prop_observer(PropObserver cb);

// Submit a 0x03CDD1A9 procedural audio property update via Audio::AudioSystem::Get().
// Observer callbacks are suppressed while set_property runs so replays never loop.
bool set_property(uint32_t prop_hash, float val);

} // namespace audio
