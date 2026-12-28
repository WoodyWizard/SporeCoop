// Unified stored-entry ZIP writer (method 0, UTF-8 names flag 0x0800, DOS timestamps).
// Shared by mods/coop/net/sreport.h (session report archives) and sporekit/zip.cpp (problem report bundles).
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "sc_crypto.hpp"

namespace sc {

// Read the file again after its CRC scan. Read reports the actual byte count,
// including zero on EOF, and returns false on I/O failure.
template <class Read, class Sink>
bool stream_file_exact(uint32_t remaining, Read read, Sink sink)
{
    uint8_t buf[65536];
    while (remaining) {
        const uint32_t want = std::min<uint32_t>(sizeof buf, remaining);
        uint32_t got = 0;
        if (!read(buf, want, got) || !got || got > want || !sink(buf, got))
            return false;
        remaining -= got;
    }
    uint32_t extra = 0;
    return read(buf, 1, extra) && extra == 0;
}

class ZipOut {
public:
    std::function<bool(const uint8_t*, size_t)> out; // appends to the output; false = write failure
    uint16_t dtime = 0, ddate = 0x21;                // DOS time / date of every entry
    bool ok = true;

    using Stream = std::function<bool(const std::function<bool(const uint8_t*, size_t)>&)>;

    bool add_stream(const std::string& name, uint32_t size, uint32_t crc, const Stream& stream_fn)
    {
        return write_entry(name, size, crc, stream_fn, true);
    }

private:
    bool write_entry(const std::string& name, uint32_t size, uint32_t crc, const Stream& stream_fn, bool verify)
    {
        if (!ok || size > 0xFFFFFFF0u || count_ >= 0xFFFF || !out || name.size() > 0xFFFFu)
            return ok = false;
        const uint64_t next_offset = (uint64_t)offset_ + 30ull + (uint64_t)name.size() + (uint64_t)size;
        if (next_offset > 0xFFFFFFFFull)
            return ok = false;
        std::vector<uint8_t> h;
        put32(h, 0x04034B50);
        put16(h, 20);
        put16(h, 0x0800); // UTF-8 names
        put16(h, 0);      // stored
        put16(h, dtime);
        put16(h, ddate);
        put32(h, crc);
        put32(h, size);
        put32(h, size);
        put16(h, (uint32_t)name.size());
        put16(h, 0);
        h.insert(h.end(), name.begin(), name.end());
        put32(central_, 0x02014B50);
        put16(central_, 20);
        put16(central_, 20);
        put16(central_, 0x0800);
        put16(central_, 0);
        put16(central_, dtime);
        put16(central_, ddate);
        put32(central_, crc);
        put32(central_, size);
        put32(central_, size);
        put16(central_, (uint32_t)name.size());
        put16(central_, 0);
        put16(central_, 0);
        put16(central_, 0);
        put16(central_, 0);
        put32(central_, 0);
        put32(central_, offset_);
        central_.insert(central_.end(), name.begin(), name.end());
        if (!out(h.data(), h.size()))
            return ok = false;
        // A file can change between the CRC scan and the streaming read. Verify those bytes
        // incrementally. add() already computed the CRC over its in-memory source.
        size_t sent = 0;
        uint32_t actual = 0;
        auto sink = [&](const uint8_t* p, size_t n) -> bool {
            if (!ok || !n)
                return ok;
            if (!p || n > size - sent || !out(p, n))
                return ok = false;
            if (verify)
                actual = sc::crc32_update(actual, p, n);
            sent += n;
            return true;
        };
        if (!stream_fn || !stream_fn(sink) || !ok || sent != size || (verify && actual != crc))
            return ok = false;
        offset_ = (uint32_t)next_offset;
        count_++;
        return ok;
    }

public:
    bool add(const std::string& name, const uint8_t* data, size_t n)
    {
        if (!ok || (n && !data) || n > 0xFFFFFFF0u || count_ >= 0xFFFF)
            return ok = false;
        uint32_t crc = sc::crc32(data, n), size = (uint32_t)n;
        return write_entry(name, size, crc, [&](const auto& sink) { return sink(data, n); }, false);
    }

    bool finish()
    {
        if (!ok || central_.size() > 0xFFFFFFFFull)
            return ok = false;
        std::vector<uint8_t> e;
        put32(e, 0x06054B50);
        put16(e, 0);
        put16(e, 0);
        put16(e, count_);
        put16(e, count_);
        put32(e, (uint32_t)central_.size());
        put32(e, offset_);
        put16(e, 0);
        ok = out(central_.data(), central_.size()) && out(e.data(), e.size());
        return ok;
    }

    uint32_t bytes() const { return offset_; }
    unsigned entries() const { return count_; }

private:
    std::vector<uint8_t> central_;
    uint32_t offset_ = 0;
    unsigned count_ = 0;

    static void put16(std::vector<uint8_t>& o, uint32_t v)
    {
        o.push_back((uint8_t)v);
        o.push_back((uint8_t)(v >> 8));
    }
    static void put32(std::vector<uint8_t>& o, uint32_t v)
    {
        put16(o, v & 0xFFFF);
        put16(o, v >> 16);
    }
};

} // namespace sc
