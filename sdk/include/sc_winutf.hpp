// Unified Win32 UTF-8 / UTF-16 string conversion helpers.
#pragma once

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace sc {

static_assert(sizeof(wchar_t) == 2 && sizeof(char16_t) == 2, "Win32 UTF-16 expects 16-bit wchar_t and char16_t");

inline std::wstring widen_cp(std::string_view s, UINT cp, DWORD flags = 0)
{
    if (s.empty())
        return {};
    int n = MultiByteToWideChar(cp, flags, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0)
        return {};
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(cp, flags, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

inline std::wstring widen(std::string_view s)
{
    return widen_cp(s, CP_UTF8, 0);
}

inline std::string narrow(std::wstring_view w)
{
    if (w.empty())
        return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0)
        return {};
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

inline std::u16string widen16(std::string_view s)
{
    if (s.empty())
        return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0)
        return {};
    std::u16string out(static_cast<size_t>(n), u'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()),
                        reinterpret_cast<wchar_t*>(out.data()), n);
    return out;
}

inline std::string narrow16(const uint16_t* p, size_t n)
{
    if (!p || n == 0)
        return {};
    int need = WideCharToMultiByte(CP_UTF8, 0, reinterpret_cast<const wchar_t*>(p), static_cast<int>(n),
                                   nullptr, 0, nullptr, nullptr);
    if (need <= 0)
        return {};
    std::string out(static_cast<size_t>(need), '\0');
    WideCharToMultiByte(CP_UTF8, 0, reinterpret_cast<const wchar_t*>(p), static_cast<int>(n),
                        out.data(), need, nullptr, nullptr);
    return out;
}

inline std::string narrow16(const uint16_t* cstr)
{
    if (!cstr || !*cstr)
        return {};
    size_t n = 0;
    while (cstr[n])
        n++;
    return narrow16(cstr, n);
}

inline std::string narrow16(const char16_t* p, size_t n)
{
    return narrow16(reinterpret_cast<const uint16_t*>(p), n);
}

inline std::string narrow16(const char16_t* cstr)
{
    return narrow16(reinterpret_cast<const uint16_t*>(cstr));
}

} // namespace sc

#endif // _WIN32
