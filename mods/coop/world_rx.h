// Portable guest assembly of an ordered world transfer. Slot selection and disk writes stay in world.cpp.
#pragma once

#include <algorithm>
#include <map>
#include <set>
#ifdef _WIN32
#include <windows.h>
#endif

#include "net/protocol.h"
#include "slotfs.h"
#include "world_path.h"
#include "world_resume.h"

namespace world_rx {

struct Transfer {
    struct File : slotfs::File {
        uint32_t expected = 0;
    };

    bool active = false;
    net::WorldOffer offer;
    std::map<uint16_t, File> files;
    // Match the destination filesystem while retaining the original bytes for the CRC.
#ifdef _WIN32
    struct PathLess {
        bool operator()(const std::wstring& a, const std::wstring& b) const
        {
            return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_LESS_THAN;
        }
    };
    std::set<std::wstring, PathLess> paths;
#else
    std::set<std::string> paths;
#endif
    uint32_t declared = 0;
    uint32_t received = 0;
    uint64_t t0 = 0;

    bool begin(net::Reader& r, uint64_t now)
    {
        *this = {};
        t0 = now;
        active = offer.read(r) && offer.total_size <= slotfs::kMaxWorldBytes &&
                 offer.file_count != 0 && offer.file_count <= slotfs::kMaxWorldFiles;
        return active;
    }

    bool add_file(const net::WorldFile& wf, bool devices)
    {
        if (!active || wf.index >= offer.file_count || wf.size > offer.total_size - declared ||
            !world_path::safe_rel(wf.path, devices))
            return false;
        // A repeated index must never recycle declared bytes while retaining the vector capacity.
        if (files.count(wf.index))
            return false;
        std::string path = wf.path;
        std::replace(path.begin(), path.end(), '/', '\\');
#ifdef _WIN32
        if (!paths.insert(slotfs::widen(path)).second)
#else
        for (auto& c : path)
            if (c >= 'A' && c <= 'Z')
                c += 'a' - 'A';
        if (!paths.insert(path).second)
#endif
            return false;
        auto it = files.try_emplace(wf.index).first;
        it->second.rel = wf.path;
        it->second.expected = wf.size;
        declared += wf.size;
        return true;
    }

    bool append(const net::WorldChunk& ch)
    {
        auto it = files.find(ch.index);
        if (it == files.end())
            return false;
        auto& f = it->second;
        // Reliable delivery is ordered. No zero-filled gaps, overwritten bytes or duplicate progress.
        if (ch.offset != f.data.size() || ch.data.size() > f.expected - f.data.size())
            return false;
        const size_t end = f.data.size() + ch.data.size();
        if (end > f.data.capacity())
            f.data.reserve(std::min<size_t>(f.expected, std::max(end, 2 * f.data.capacity())));
        f.data.insert(f.data.end(), ch.data.begin(), ch.data.end());
        received += (uint32_t)ch.data.size();
        return true;
    }

    bool read_done(net::Reader& r, world_resume::WorldDone& done) const
    {
        // Legacy peers send just the id. A present receipt must be complete.
        if ((r.left() > 4 && r.left() < 12) || !done.read(r))
            return false;
        return active ? (!done.resumed() && done.world_id == offer.world_id) : done.resumed();
    }

    bool complete() const
    {
        // received <= declared <= total, and no file can contribute more than its declared size.
        return active && files.size() == offer.file_count && received == offer.total_size;
    }
};

} // namespace world_rx
