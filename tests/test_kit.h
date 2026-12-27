#pragma once
// Shared C++20 unit test kit (portable Linux host + 32-bit Windows MinGW).
#include <cinttypes>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace tkit {

inline int g_fail = 0;
inline int g_checks = 0;
inline int g_max_fail_log = 200; // 0 = unlimited
inline thread_local int64_t g_case_idx = -1;

struct CaseScope {
    int64_t prev;
    explicit CaseScope(size_t idx) : prev(g_case_idx) { g_case_idx = (int64_t)idx; }
    ~CaseScope() { g_case_idx = prev; }
    CaseScope(const CaseScope&) = delete;
    CaseScope& operator=(const CaseScope&) = delete;
};

template <class T>
inline void print_val(const T& v)
{
    using D = std::decay_t<T>;
    if constexpr (std::is_same_v<D, bool>) {
        std::printf("%s", v ? "true" : "false");
    } else if constexpr (std::is_same_v<D, char>) {
        std::printf("'%c' (%d)", (v >= 32 && v < 127) ? v : '?', (int)(unsigned char)v);
    } else if constexpr (std::is_integral_v<D>) {
        if constexpr (std::is_signed_v<D>)
            std::printf("%" PRId64, (int64_t)v);
        else
            std::printf("%" PRIu64, (uint64_t)v);
    } else if constexpr (std::is_floating_point_v<D>) {
        std::printf("%.9g", (double)v);
    } else if constexpr (std::is_enum_v<D>) {
        using U = std::underlying_type_t<D>;
        print_val(static_cast<U>(v));
    } else if constexpr (std::is_same_v<D, std::string>) {
        std::printf("\"%s\"", v.c_str());
    } else if constexpr (std::is_same_v<D, std::string_view>) {
        std::printf("\"%.*s\"", (int)v.size(), v.data());
    } else if constexpr (std::is_same_v<D, const char*> || std::is_same_v<D, char*>) {
        if (v)
            std::printf("\"%s\"", v);
        else
            std::printf("nullptr");
    } else if constexpr (std::is_pointer_v<D> || std::is_same_v<D, std::nullptr_t>) {
        std::printf("%p", (const void*)v);
    } else {
        std::printf("<val>");
    }
}

inline bool log_fail_head(const char* file, int line, const char* expr, bool has_msg)
{
    g_fail++;
    if (g_max_fail_log > 0 && g_fail > g_max_fail_log)
        return false;
    if (g_case_idx >= 0)
        std::printf("  FAIL %s:%d [case #%" PRId64 "]: %s%s", file, line, g_case_idx, expr, has_msg ? ": " : "\n");
    else
        std::printf("  FAIL %s:%d: %s%s", file, line, expr, has_msg ? ": " : "\n");
    return true;
}

inline void log_msg(const char* s)
{
    std::printf("%s\n", s ? s : "");
}

template <class... Args>
inline void log_msg(const char* fmt, Args... args)
{
    std::printf(fmt, args...);
    std::printf("\n");
}

template <class A, class B>
inline bool eq_val(const A& a, const B& b)
{
    using DA = std::decay_t<A>;
    using DB = std::decay_t<B>;
    constexpr bool int_a = std::is_integral_v<DA> && !std::is_same_v<DA, bool> && !std::is_same_v<DA, char> &&
                           !std::is_same_v<DA, signed char> && !std::is_same_v<DA, unsigned char> &&
                           !std::is_same_v<DA, wchar_t>;
    constexpr bool int_b = std::is_integral_v<DB> && !std::is_same_v<DB, bool> && !std::is_same_v<DB, char> &&
                           !std::is_same_v<DB, signed char> && !std::is_same_v<DB, unsigned char> &&
                           !std::is_same_v<DB, wchar_t>;
    if constexpr (int_a && int_b && std::is_signed_v<DA> != std::is_signed_v<DB>)
        return std::cmp_equal(a, b);
    else
        return a == b;
}

template <class Range, class Fn>
inline void run_cases(const Range& cases, Fn&& fn)
{
    size_t idx = 0;
    for (const auto& c : cases) {
        CaseScope scope(idx);
        if constexpr (std::is_invocable_v<Fn, const decltype(c)&, size_t>)
            fn(c, idx);
        else
            fn(c);
        ++idx;
    }
}

template <class T, size_t N, class Fn>
inline void run_cases(const T (&cases)[N], Fn&& fn)
{
    for (size_t i = 0; i < N; ++i) {
        CaseScope scope(i);
        if constexpr (std::is_invocable_v<Fn, const T&, size_t>)
            fn(cases[i], i);
        else
            fn(cases[i]);
    }
}

struct TestEntry {
    const char* name;
    void (*fn)();
};

template <size_t N>
inline void run_all(const TestEntry (&tests)[N])
{
    for (size_t i = 0; i < N; ++i)
        tests[i].fn();
}

inline int summary(const char* label = nullptr)
{
    if (label && *label) {
        if (g_fail)
            std::printf("%s: FAILED (%d of %d checks)\n", label, g_fail, g_checks);
        else
            std::printf("%s: ALL OK (%d checks)\n", label, g_checks);
    } else {
        if (g_fail)
            std::printf("FAILED (%d)\n", g_fail);
        else
            std::printf("ALL OK\n");
    }
    return g_fail ? 1 : 0;
}

inline float nan_f32() { return std::numeric_limits<float>::quiet_NaN(); }
inline float inf_f32() { return std::numeric_limits<float>::infinity(); }
inline double nan_f64() { return std::numeric_limits<double>::quiet_NaN(); }
inline double inf_f64() { return std::numeric_limits<double>::infinity(); }

} // namespace tkit

#define CHECK(cond, ...)                                                                        \
    do {                                                                                        \
        ::tkit::g_checks++;                                                                     \
        if (!(cond)) {                                                                          \
            if (::tkit::log_fail_head(__FILE__, __LINE__, #cond, false __VA_OPT__(|| true))) {  \
                __VA_OPT__(::tkit::log_msg(__VA_ARGS__);)                                       \
            }                                                                                   \
        }                                                                                       \
    } while (0)

#define CHECK_EQ(a, b, ...)                                                                     \
    do {                                                                                        \
        const auto& tkit_a_ = (a);                                                              \
        const auto& tkit_b_ = (b);                                                              \
        ::tkit::g_checks++;                                                                     \
        if (!::tkit::eq_val(tkit_a_, tkit_b_)) {                                                \
            if (::tkit::log_fail_head(__FILE__, __LINE__, #a " == " #b, true)) {                \
                std::printf("got ");                                                            \
                ::tkit::print_val(tkit_a_);                                                     \
                std::printf(", want ");                                                         \
                ::tkit::print_val(tkit_b_);                                                     \
                __VA_OPT__(std::printf(" | "); ::tkit::log_msg(__VA_ARGS__);)                   \
                if (!(false __VA_OPT__(|| true)))                                               \
                    std::printf("\n");                                                          \
            }                                                                                   \
        }                                                                                       \
    } while (0)

#define CHECK_NEAR(a, b, eps, ...)                                                              \
    do {                                                                                        \
        double tkit_a_ = static_cast<double>(a);                                                \
        double tkit_b_ = static_cast<double>(b);                                                \
        double tkit_e_ = static_cast<double>(eps);                                              \
        ::tkit::g_checks++;                                                                     \
        if (!(std::fabs(tkit_a_ - tkit_b_) <= tkit_e_)) {                                       \
            if (::tkit::log_fail_head(__FILE__, __LINE__, #a " ~= " #b, true)) {                \
                std::printf("got %.9g, want %.9g (eps %.9g)", tkit_a_, tkit_b_, tkit_e_);       \
                __VA_OPT__(std::printf(" | "); ::tkit::log_msg(__VA_ARGS__);)                   \
                if (!(false __VA_OPT__(|| true)))                                               \
                    std::printf("\n");                                                          \
            }                                                                                   \
        }                                                                                       \
    } while (0)
