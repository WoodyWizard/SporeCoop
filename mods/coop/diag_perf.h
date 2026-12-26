// Portable lossless per-minute frame-time histogram and on_frame() phase breakdown (BUG-1996).
// Replaces fixed-cap sample vectors (kFtCap = 6000) that dropped tail frames at 120/144/240 FPS
// and ran std::sort repeatedly per percentile. O(1) per sample, zero heap allocations, 100% frame
// coverage, unconditional exact absolute max, and single-pass P50/P95/P99 extraction.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>

namespace diag_perf {

struct Summary {
    uint64_t count = 0;
    double avg_ms = 0.0;
    double p50_ms = 0.0;
    double p95_ms = 0.0;
    double p99_ms = 0.0;
    double max_ms = 0.0;
    uint32_t over50 = 0;
    uint32_t over200 = 0;
};

class MsHistogram {
public:
    // Multi-band bucket layout covering [0, 60000] ms with sub-0.05 ms precision in the hot range:
    //   Band 0: [0, 10)       ms @ 0.05 ms -> 200 buckets (mod_tick & per-phase timings)
    //   Band 1: [10, 50)      ms @ 0.50 ms ->  80 buckets (20..100 FPS frame times)
    //   Band 2: [50, 250)     ms @ 2.00 ms -> 100 buckets (moderate hitches / spikes)
    //   Band 3: [250, 2000)   ms @ 25.0 ms ->  70 buckets (long hitches)
    //   Band 4: [2000, 60000) ms @ 250  ms -> 232 buckets (extreme stalls)
    //   Overflow: >= 60000 ms              ->   1 bucket
    static constexpr size_t kB0 = 200;
    static constexpr size_t kB1 = 80;
    static constexpr size_t kB2 = 100;
    static constexpr size_t kB3 = 70;
    static constexpr size_t kB4 = 232;
    static constexpr size_t kBuckets = kB0 + kB1 + kB2 + kB3 + kB4 + 1;

    void reset()
    {
        buckets_.fill(0);
        count_ = 0;
        sum_ms_ = 0.0;
        abs_max_ms_ = 0.0;
        over50_ = 0;
        over200_ = 0;
    }

    void record(double ms)
    {
        if (!std::isfinite(ms) || ms < 0.0 || ms > 3600000.0)
            return;
        count_++;
        sum_ms_ += ms;
        if (ms > abs_max_ms_)
            abs_max_ms_ = ms;
        if (ms > 50.0)
            over50_++;
        if (ms > 200.0)
            over200_++;
        buckets_[bucket_of(ms)]++;
    }

    bool empty() const { return count_ == 0; }
    uint64_t count() const { return count_; }
    double abs_max_ms() const { return abs_max_ms_; }

    // Single-pass summary computing avg, P50, P95, P99, and exact unconditional max with zero sorting.
    Summary summarize() const
    {
        Summary s{};
        if (count_ == 0)
            return s;
        s.count = count_;
        s.avg_ms = sum_ms_ / (double)count_;
        s.max_ms = abs_max_ms_;
        s.over50 = over50_;
        s.over200 = over200_;

        const uint64_t t50 = rank_of(0.50);
        const uint64_t t95 = rank_of(0.95);
        const uint64_t t99 = rank_of(0.99);
        bool got50 = false, got95 = false, got99 = false;
        uint64_t acc = 0;
        for (size_t i = 0; i < kBuckets; i++) {
            uint32_t c = buckets_[i];
            if (!c)
                continue;
            acc += c;
            double v = std::min(bucket_value(i), abs_max_ms_);
            if (!got50 && acc >= t50) {
                s.p50_ms = v;
                got50 = true;
            }
            if (!got95 && acc >= t95) {
                s.p95_ms = v;
                got95 = true;
            }
            if (!got99 && acc >= t99) {
                s.p99_ms = v;
                got99 = true;
                break;
            }
        }
        return s;
    }

private:
    uint64_t rank_of(double q) const
    {
        // Nearest-rank index (1-based) matching idx = q * (n - 1) on sorted samples.
        return 1u + (uint64_t)(q * (double)(count_ - 1));
    }

    static size_t bucket_of(double ms)
    {
        if (ms < 10.0)
            return (size_t)(ms * 20.0);
        if (ms < 50.0)
            return kB0 + (size_t)((ms - 10.0) * 2.0);
        if (ms < 250.0)
            return kB0 + kB1 + (size_t)((ms - 50.0) * 0.5);
        if (ms < 2000.0)
            return kB0 + kB1 + kB2 + (size_t)((ms - 250.0) / 25.0);
        if (ms < 60000.0)
            return kB0 + kB1 + kB2 + kB3 + (size_t)((ms - 2000.0) / 250.0);
        return kBuckets - 1;
    }

    // Midpoint of bucket i (clamped against abs_max_ms_ by caller so percentiles never exceed max).
    static double bucket_value(size_t i)
    {
        if (i < kB0)
            return ((double)i + 0.5) * 0.05;
        i -= kB0;
        if (i < kB1)
            return 10.0 + ((double)i + 0.5) * 0.5;
        i -= kB1;
        if (i < kB2)
            return 50.0 + ((double)i + 0.5) * 2.0;
        i -= kB2;
        if (i < kB3)
            return 250.0 + ((double)i + 0.5) * 25.0;
        i -= kB3;
        if (i < kB4)
            return 2000.0 + ((double)i + 0.5) * 250.0;
        return 60000.0;
    }

    std::array<uint32_t, kBuckets> buckets_{};
    uint64_t count_ = 0;
    double sum_ms_ = 0.0;
    double abs_max_ms_ = 0.0;
    uint32_t over50_ = 0;
    uint32_t over200_ = 0;
};

enum class Phase : uint8_t {
    Networking = 0,
    NPC,
    Tribe,
    Civ,
    Space,
    Social,
    UI,
    World,
    Count
};

inline const char* phase_name(Phase p)
{
    switch (p) {
    case Phase::Networking: return "Networking";
    case Phase::NPC:        return "NPC";
    case Phase::Tribe:      return "Tribe";
    case Phase::Civ:        return "Civ";
    case Phase::Space:      return "Space";
    case Phase::Social:     return "Social";
    case Phase::UI:         return "UI";
    case Phase::World:      return "World";
    default:                return "Other";
    }
}

inline const char* phase_tag(Phase p)
{
    switch (p) {
    case Phase::Networking: return "net";
    case Phase::NPC:        return "npc";
    case Phase::Tribe:      return "tribe";
    case Phase::Civ:        return "civ";
    case Phase::Space:      return "space";
    case Phase::Social:     return "social";
    case Phase::UI:         return "ui";
    case Phase::World:      return "world";
    default:                return "other";
    }
}

class PhaseTracker {
public:
    static constexpr size_t kCount = (size_t)Phase::Count;
    static constexpr size_t kMaxStack = 16;

    void reset()
    {
        for (auto& h : hist_)
            h.reset();
        frame_ms_.fill(0.0);
        frame_active_.fill(false);
        stack_depth_ = 0;
    }

    void begin_frame()
    {
        frame_ms_.fill(0.0);
        frame_active_.fill(false);
        stack_depth_ = 0;
    }

    // Nesting-aware per-frame accumulation: child phases (NPC, Social, Tribe, Civ, Space) are
    // subtracted from their enclosing parent phase (World), and multiple spans of the same phase
    // within one frame sum into a single per-frame sample committed by commit_frame().
    void enter_phase(Phase p, double t_sec)
    {
        if (stack_depth_ < kMaxStack)
            stack_[stack_depth_] = {p, t_sec, 0.0};
        stack_depth_++;
    }

    void leave_phase(Phase p, double t_sec)
    {
        if (stack_depth_ == 0)
            return;
        stack_depth_--;
        if (stack_depth_ >= kMaxStack)
            return;
        const FrameSpan sp = stack_[stack_depth_];
        double total_ms = (t_sec - sp.t0) * 1000.0;
        if (!std::isfinite(total_ms) || total_ms < 0.0)
            total_ms = 0.0;
        double self_ms = std::max(0.0, total_ms - sp.child_ms);
        size_t idx = (size_t)p;
        if (idx < kCount) {
            frame_ms_[idx] += self_ms;
            frame_active_[idx] = true;
        }
        if (stack_depth_ > 0)
            stack_[stack_depth_ - 1].child_ms += total_ms;
    }

    void commit_frame()
    {
        for (size_t i = 0; i < kCount; i++) {
            if (frame_active_[i])
                hist_[i].record(frame_ms_[i]);
        }
        frame_ms_.fill(0.0);
        frame_active_.fill(false);
        stack_depth_ = 0;
    }

    void record(Phase p, double ms)
    {
        size_t idx = (size_t)p;
        if (idx < kCount)
            hist_[idx].record(ms);
    }

    Summary summary(Phase p) const
    {
        size_t idx = (size_t)p;
        return idx < kCount ? hist_[idx].summarize() : Summary{};
    }

    bool any() const
    {
        for (const auto& h : hist_)
            if (!h.empty())
                return true;
        return false;
    }

    // Compact one-line summary for per-minute support logs:
    // "net 0.12/0.35/1.20 npc 0.42/1.20/4.50 ..." (avg/p99/max ms)
    std::string format_log_line() const
    {
        std::string out;
        char b[96];
        for (size_t i = 0; i < kCount; i++) {
            if (hist_[i].empty())
                continue;
            Summary s = hist_[i].summarize();
            snprintf(b, sizeof b, "%s%s %.2f/%.2f/%.2f", out.empty() ? "" : " ", phase_tag((Phase)i), s.avg_ms,
                     s.p99_ms, s.max_ms);
            out += b;
        }
        return out;
    }

    // Human-readable table for `coop.diag perf` console output.
    std::string format_table() const
    {
        std::string out = "phases (ms): module | avg | p99 | max | n\n";
        char b[128];
        for (size_t i = 0; i < kCount; i++) {
            Summary s = hist_[i].summarize();
            if (s.count == 0)
                continue;
            snprintf(b, sizeof b, "  %-10s %6.2f  %6.2f  %6.2f  (n=%llu)\n", phase_name((Phase)i), s.avg_ms,
                     s.p99_ms, s.max_ms, (unsigned long long)s.count);
            out += b;
        }
        return out;
    }

private:
    struct FrameSpan {
        Phase phase = Phase::Networking;
        double t0 = 0.0;
        double child_ms = 0.0;
    };
    std::array<MsHistogram, kCount> hist_{};
    std::array<double, kCount> frame_ms_{};
    std::array<bool, kCount> frame_active_{};
    std::array<FrameSpan, kMaxStack> stack_{};
    size_t stack_depth_ = 0;
};

} // namespace diag_perf
