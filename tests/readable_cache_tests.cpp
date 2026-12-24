// Unit tests for skg::ReadRegionCache & skg::check_readable_span (BUG-0791).
#include "readable_cache.hpp"

#include <cassert>
#include <cstdio>
#include <vector>

namespace {

struct FakeRegion {
    uintptr_t base;
    uintptr_t end; // exclusive; 0 means wraps to end of address space
    bool readable;
};

struct FakeOS {
    std::vector<FakeRegion> regions;
    int queries = 0;

    bool query(uintptr_t a, uintptr_t& out_base, uintptr_t& out_end)
    {
        queries++;
        for (const auto& r : regions) {
            if (a >= r.base && (r.end == 0 || a < r.end)) {
                if (!r.readable)
                    return false;
                out_base = r.base;
                out_end = r.end;
                return true;
            }
        }
        return false;
    }
};

void test_basic_cache_and_unscoped()
{
    FakeOS os{{{0x10000, 0x20000, true}}, 0};
    auto q = [&](uintptr_t a, uintptr_t& b, uintptr_t& e) { return os.query(a, b, e); };

    // Unscoped: every check hits OS.
    bool cached = true;
    for (int i = 0; i < 10; i++) {
        assert(skg::check_readable_span(0x10000 + i * 16, 4, nullptr, q, &cached));
        assert(!cached);
    }
    assert(os.queries == 10);

    // Scoped: first check queries OS, rest hit cache.
    os.queries = 0;
    skg::ReadRegionCache cache;
    assert(skg::check_readable_span(0x10000, 4, &cache, q, &cached));
    assert(!cached);
    assert(os.queries == 1);

    for (int i = 0; i < 2500; i++) {
        assert(skg::check_readable_span(0x10000 + (i % 4096) * 4, 4, &cache, q, &cached));
        assert(cached);
    }
    assert(os.queries == 1);
}

void test_cross_region_and_guard_page()
{
    FakeOS os{{
                  {0x10000, 0x11000, true},
                  {0x11000, 0x12000, true},
                  {0x12000, 0x13000, false}, // guard / noaccess
              },
              0};
    auto q = [&](uintptr_t a, uintptr_t& b, uintptr_t& e) { return os.query(a, b, e); };
    skg::ReadRegionCache cache;
    bool cached = false;

    // Span across two readable regions: 2 queries on first call, 0 on second.
    assert(skg::check_readable_span(0x10F00, 0x200, &cache, q, &cached));
    assert(!cached);
    assert(os.queries == 2);

    assert(skg::check_readable_span(0x10F00, 0x200, &cache, q, &cached));
    assert(cached);
    assert(os.queries == 2);

    // Span crossing into guard page must fail, and guard page must not be cached as readable.
    assert(!skg::check_readable_span(0x11F00, 0x200, &cache, q, &cached));
    assert(os.queries == 3); // 0x11000 hit cache, 0x12000 queried OS and failed

    // Newly committed region mid-scope must succeed (negative results are never cached).
    os.regions[2].readable = true;
    assert(skg::check_readable_span(0x11F00, 0x200, &cache, q, &cached));
    assert(os.queries == 4);
    assert(skg::check_readable_span(0x12000, 0x100, &cache, q, &cached));
    assert(cached);
    assert(os.queries == 4);
}

void test_invalidation_on_free_or_protect()
{
    FakeOS os{{{0x40000, 0x50000, true}}, 0};
    auto q = [&](uintptr_t a, uintptr_t& b, uintptr_t& e) { return os.query(a, b, e); };
    skg::ReadRegionCache cache;
    bool cached = false;

    assert(skg::check_readable_span(0x41000, 0x30, &cache, q, &cached));
    assert(os.queries == 1);

    // Simulate VirtualFree / VirtualProtect + invalidate_readable_cache() on destroy.
    os.regions[0].readable = false;
    cache.clear();
    assert(!skg::check_readable_span(0x41000, 0x30, &cache, q, &cached));
    assert(os.queries == 2);
}

void test_more_than_64_regions_eviction()
{
    constexpr uintptr_t kCap = skg::ReadRegionCache::kCap;
    constexpr uintptr_t kTotal = kCap * 2;
    FakeOS os;
    for (uintptr_t i = 0; i < kTotal; i++)
        os.regions.push_back({0x100000 + i * 0x10000, 0x100000 + (i + 1) * 0x10000, true});
    auto q = [&](uintptr_t a, uintptr_t& b, uintptr_t& e) { return os.query(a, b, e); };
    skg::ReadRegionCache cache;
    bool cached = false;

    for (uintptr_t i = 0; i < kTotal; i++) {
        assert(skg::check_readable_span(0x100000 + i * 0x10000 + 8, 16, &cache, q, &cached));
    }
    assert(os.queries == (int)kTotal);
    assert(cache.count == kCap);

    // Most recent kCap regions should all hit cache.
    int before = os.queries;
    for (uintptr_t i = kCap; i < kTotal; i++) {
        assert(skg::check_readable_span(0x100000 + i * 0x10000 + 8, 16, &cache, q, &cached));
        assert(cached);
    }
    assert(os.queries == before);
}

void test_edge_cases_zero_overflow_top_and_bogus()
{
    FakeOS os{{{0x10000, 0x20000, true}}, 0};
    auto q = [&](uintptr_t a, uintptr_t& b, uintptr_t& e) { return os.query(a, b, e); };
    skg::ReadRegionCache cache;

    // Zero size returns true without querying OS.
    assert(skg::check_readable_span(0, 0, &cache, q));
    assert(os.queries == 0);

    // Overflow past top of address space returns false without querying OS.
    const uintptr_t top = ~uintptr_t(0);
    assert(!skg::check_readable_span(top - 3, 8, &cache, q));
    assert(os.queries == 0);

    // Exact top page ending at wrap-around 0.
    const uintptr_t top_page = top - 0xFFF;
    os.regions.push_back({top_page, 0, true});
    bool cached = false;
    assert(skg::check_readable_span(top_page, 0x1000, &cache, q, &cached));
    assert(os.queries == 1);
    assert(skg::check_readable_span(top_page + 0x100, 0x100, &cache, q, &cached));
    assert(cached);
    assert(os.queries == 1);

    // Defensive: bogus OS region where end <= a returns false (no infinite loop).
    auto bogus = [](uintptr_t a, uintptr_t& b, uintptr_t& e) {
        b = a;
        e = a;
        return true;
    };
    assert(!skg::check_readable_span(0x80000, 16, &cache, bogus));
}

void test_generation_invalidation_on_virtual_free()
{
    FakeOS os{{{0x60000, 0x70000, true}, {0x90000, 0xA0000, true}}, 0};
    auto q = [&](uintptr_t a, uintptr_t& b, uintptr_t& e) { return os.query(a, b, e); };
    skg::ReadRegionCache cache_a, cache_b;
    bool cached = false;

    assert(skg::check_readable_span(0x61000, 0x40, &cache_a, q, &cached));
    assert(!cached);
    assert(skg::check_readable_span(0x61000, 0x40, &cache_b, q, &cached));
    assert(!cached);
    assert(os.queries == 2);

    // Both caches serve positive hits before VirtualFree.
    assert(skg::check_readable_span(0x62000, 0x40, &cache_a, q, &cached));
    assert(cached);
    assert(skg::check_readable_span(0x62000, 0x40, &cache_b, q, &cached));
    assert(cached);
    assert(os.queries == 2);

    // Simulate mid-frame VirtualFree(MEM_DECOMMIT | MEM_RELEASE) on another thread (LightMemPool::Trim).
    os.regions[0].readable = false;
    skg::bump_readable_cache_generation();

    // Both frame-wide caches MUST immediately drop stale positive MEM_COMMIT hits and re-query OS.
    assert(!skg::check_readable_span(0x62000, 0x40, &cache_a, q, &cached));
    assert(!cached);
    assert(!skg::check_readable_span(0x62000, 0x40, &cache_b, q, &cached));
    assert(!cached);
    assert(os.queries == 4);

    // Remaining live region still queries and caches cleanly under the new generation.
    assert(skg::check_readable_span(0x91000, 0x20, &cache_a, q, &cached));
    assert(!cached);
    assert(skg::check_readable_span(0x91000, 0x20, &cache_a, q, &cached));
    assert(cached);
    assert(os.queries == 5);
}

void test_invalidate_range()
{
    skg::ReadRegionCache cache;
    cache.insert(0x10000, 0x20000);
    cache.insert(0x30000, 0x40000);
    cache.insert(0x50000, 0x60000);
    assert(cache.count == 3);

    // Non-overlapping range preserves all entries.
    cache.invalidate_range(0x20000, 0x10000);
    assert(cache.count == 3);

    // Partial overlap evicts only the overlapping entry.
    cache.invalidate_range(0x35000, 0x2000);
    assert(cache.count == 2);
    uintptr_t end = 0;
    assert(cache.find(0x15000, end) && end == 0x20000);
    assert(!cache.find(0x35000, end));
    assert(cache.find(0x55000, end) && end == 0x60000);

    // MEM_RELEASE with size == 0 conservatively clears all cached entries.
    cache.invalidate_range(0x10000, 0);
    assert(cache.count == 0);

    // Address wrap-around also clears conservatively.
    cache.insert(0x10000, 0x20000);
    cache.invalidate_range(~uintptr_t(0) - 0x10, 0x100);
    assert(cache.count == 0);
}

} // namespace

int main()
{
    test_basic_cache_and_unscoped();
    test_cross_region_and_guard_page();
    test_invalidation_on_free_or_protect();
    test_more_than_64_regions_eviction();
    test_edge_cases_zero_overflow_top_and_bogus();
    test_generation_invalidation_on_virtual_free();
    test_invalidate_range();
    std::printf("readable_cache_tests: ALL OK\n");
    return 0;
}
