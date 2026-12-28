// Portable guest assembly of an ordered world transfer. Slot selection and disk writes stay in world.cpp.
#pragma once

#include <algorithm>
#include <cstring>
#include <map>

#include "net/protocol.h"
#include "slotfs.h"
#include "world_path.h"
#include "world_resume.h"

namespace world_rx {

struct Transfer {
    bool active = false;
    net::WorldOffer offer;
    std::map<uint16_t, slotfs::File> files;
    std::map<uint16_t, uint32_t> expected;
    uint32_t received = 0;
    uint64_t t0 = 0;

    bool begin(net::Reader& r, uint64_t now)
    {
        *this = {};
        t0 = now;
        active = offer.read(r) && offer.total_size <= slotfs::kMaxWorldBytes &&
                 offer.file_count <= slotfs::kMaxWorldFiles;
        return active;
    }

    bool add_file(const net::WorldFile& wf, bool devices)
    {
        uint64_t sum = wf.size;
        for (auto& [i, sz] : expected)
            if (i != wf.index)
                sum += sz;
        if (!world_path::safe_rel(wf.path, devices) || wf.index >= offer.file_count || sum > offer.total_size)
            return false;
        expected[wf.index] = wf.size;
        slotfs::File& f = files[wf.index];
        f.rel = wf.path;
        f.data.clear();
        f.data.reserve(std::min<size_t>(wf.size, 65536));
        return true;
    }

    bool append(const net::WorldChunk& ch)
    {
        auto it = files.find(ch.index);
        auto eit = expected.find(ch.index);
        if (it == files.end() || eit == expected.end() ||
            (uint64_t)ch.offset + ch.data.size() > eit->second || ch.offset > it->second.data.size() + 65536)
            return false;
        size_t end = (size_t)ch.offset + ch.data.size();
        if (end > it->second.data.size())
            it->second.data.resize(end, 0);
        if (!ch.data.empty())
            memcpy(it->second.data.data() + ch.offset, ch.data.data(), ch.data.size());
        received += (uint32_t)ch.data.size();
        return true;
    }

    bool read_done(net::Reader& r, world_resume::WorldDone& done) const
    {
        done.read(r);
        return active;
    }
};

} // namespace world_rx
