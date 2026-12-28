// E1 (BUG-1149): the persistence backend of a Space kept store (space_kept.h KeptStore) in the per-player store on the
// host's disk (store.h, player_store.h). One record per player key of the feature (`feature` v`ver`): read into the
// KeptStore when the Space world opens (restore(): the player's next join gets it back as after a rejoin), written from
// it at every save of the game. docs/01-architecture.md#arch-player-store.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "space_kept.h"
#include "store.h"

namespace kept_disk {

template <class T>
struct Backend {
    const char* feature;
    uint16_t ver;
    std::function<std::vector<uint8_t>(const T&)> encode;
    std::function<bool(const std::vector<uint8_t>&, T&)> decode;
    uint32_t serial = 0; // the store (store::serial) the KeptStore holds the values of; 0 none
    uint32_t read = 0, skipped = 0, written = 0;
    std::string world;   // full normalized "<slot>/<planet>" bound to the KeptStore (BUG-2127)
    uint32_t epoch = 0;  // Space world_epoch bound to the KeptStore

    // the host in Space, every frame after KeptStore::world(): `emptied` = it returned true (another Space world).
    // The values of the store opened now go into the KeptStore (once per verified (world, serial, epoch)).
    spacekept::SyncOutcome sync(spacekept::KeptStore<T>& st, bool emptied, bool in_space, uint32_t cur_epoch = 0)
    {
        return spacekept::disk_sync_from(*this, st, store::world(), store::serial(), emptied, in_space, cur_epoch);
    }
    // the game saves: the KeptStore's values into the store, if they match this verified store's slot and open serial
    bool save(spacekept::KeptStore<T>& st, pstore::Store& s, int64_t now, bool drop_empty)
    {
        return spacekept::disk_save_to(*this, st, s, store::world(), store::serial(), now, drop_empty);
    }
    std::string status() const
    {
        return std::string(feature) + " v" + std::to_string(ver) + ": world " + (world.empty() ? "-" : world) +
               " store " + std::to_string(serial) + " read " + std::to_string(read) + " skipped " +
               std::to_string(skipped) + " written " + std::to_string(written);
    }
};

} // namespace kept_disk
