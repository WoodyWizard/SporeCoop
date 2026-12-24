// Portable bounded cache of readable committed memory regions [base, end) (BUG-0791).
// Used by skg::readable() on Windows inside synchronous read-only passes / on_frame to avoid
// thousands of redundant NtQueryVirtualMemory (VirtualQuery) syscalls per second on native Windows.
// Header-only, no Windows dependencies so native Linux unit tests exercise the exact same logic.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace skg {

// Global monotonic generation counter bumped on VirtualFree (MEM_DECOMMIT / MEM_RELEASE) from any
// thread so frame-wide ReadRegionScopes never serve stale positive MEM_COMMIT hits after mid-frame frees.
inline std::atomic<uint32_t>& readable_cache_generation()
{
    static std::atomic<uint32_t> gen{1u};
    return gen;
}

inline void bump_readable_cache_generation()
{
    readable_cache_generation().fetch_add(1u, std::memory_order_release);
}

struct ReadRegionCache {
    static constexpr size_t kCap = 256;
    struct Entry {
        uintptr_t base = 0;
        uintptr_t end = 0; // exclusive; 0 means wraps to end of address space (when base != 0)
    };

    Entry entries[kCap]{};
    uint16_t count = 0;
    uint16_t next = 0;
    uint16_t last = 0;
    uint32_t gen = 0;

    void clear()
    {
        count = 0;
        next = 0;
        last = 0;
    }

    void sync_generation(uint32_t cur_gen)
    {
        if (gen != cur_gen) {
            clear();
            gen = cur_gen;
        }
    }

    // Evict any cached region overlapping [start, start + size). When size == 0 (e.g. MEM_RELEASE
    // freeing an unknown-length allocation) or the range wraps, drop all entries conservatively.
    void invalidate_range(uintptr_t start, size_t size)
    {
        if (count == 0)
            return;
        if (size == 0) {
            clear();
            return;
        }
        uintptr_t range_end = start + size;
        if (range_end <= start) {
            clear();
            return;
        }
        uint16_t out = 0;
        for (uint16_t i = 0; i < count; i++) {
            const Entry& e = entries[i];
            const bool overlaps = (e.end == 0 || start < e.end) && (e.base < range_end);
            if (!overlaps)
                entries[out++] = e;
        }
        count = out;
        if (last >= count)
            last = 0;
        if (next >= kCap)
            next = 0;
    }

    // Look up address `a` in cached positive (readable MEM_COMMIT) regions.
    // On hit, writes region exclusive end to `region_end` and returns true.
    bool find(uintptr_t a, uintptr_t& region_end)
    {
        if (count == 0)
            return false;
        const Entry& e0 = entries[last];
        if (a >= e0.base && (e0.end == 0 || a < e0.end)) {
            region_end = e0.end;
            return true;
        }
        for (uint16_t i = 0; i < count; i++) {
            const Entry& e = entries[i];
            if (a >= e.base && (e.end == 0 || a < e.end)) {
                last = i;
                region_end = e.end;
                return true;
            }
        }
        return false;
    }

    void insert(uintptr_t base, uintptr_t end)
    {
        if (end != 0 && end <= base)
            return;
        for (uint16_t i = 0; i < count; i++) {
            if (entries[i].base == base) {
                entries[i].end = end;
                last = i;
                return;
            }
        }
        uint16_t idx = count < kCap ? count++ : (next++ & (kCap - 1));
        entries[idx] = {base, end};
        last = idx;
    }
};

// Verify every byte in [addr, addr + n) lies in readable committed memory.
// `query(uintptr_t a, uintptr_t& out_base, uintptr_t& out_end)` queries the OS for the region
// containing `a` and returns true iff that region is committed and readable (non-guard, non-NOACCESS).
// Only positive results are cached so newly allocated memory in the same scope is never falsely rejected.
template <typename QueryFn>
inline bool check_readable_span(uintptr_t addr, size_t n, ReadRegionCache* cache, QueryFn&& query,
                                bool* all_from_cache = nullptr)
{
    if (all_from_cache)
        *all_from_cache = false;
    if (n == 0)
        return true;
    uintptr_t end = addr + n;
    if (end < addr && end != 0) // address arithmetic overflow past top of address space
        return false;
    if (cache)
        cache->sync_generation(readable_cache_generation().load(std::memory_order_acquire));
    uintptr_t a = addr;
    bool queried = false;
    bool hit = false;
    for (;;) {
        uintptr_t r_end = 0;
        if (cache && cache->find(a, r_end)) {
            hit = true;
        } else {
            uintptr_t r_base = 0;
            queried = true;
            if (!query(a, r_base, r_end))
                return false;
            if (r_end != 0 && r_end <= a)
                return false; // defensive: avoid infinite loop if OS returns empty/misaligned region
            if (cache)
                cache->insert(r_base, r_end);
        }
        if (r_end == 0) {
            if (all_from_cache)
                *all_from_cache = hit && !queried;
            return true;
        }
        if (end != 0 && r_end >= end) {
            if (all_from_cache)
                *all_from_cache = hit && !queried;
            return true;
        }
        a = r_end;
    }
}

} // namespace skg
