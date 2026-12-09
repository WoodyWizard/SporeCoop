// Helpers for calling into SporeApp.exe (MSVC 2008, x86) from mingw/clang code.
//
// Game classes are NOT mirrored as C++ classes (vtable/ABI differences). Instead:
//   * fields are read by offset:           field<float>(obj, 0x1C)
//   * non-virtual methods by address:      thiscall<int>(addr, obj, args...)
//   * virtual methods by vtable index:     vcall<int>(obj, index, args...)
// Methods returning structs by value use MSVC's hidden return pointer, passed
// right after `this`: declare them explicitly as thiscall<T*>(addr, obj, &ret, ...).
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstdint>
#include <cstring>

#include "readable_cache.hpp"

#define SK_THISCALL __attribute__((thiscall))
#define SK_STDCALL __attribute__((stdcall))
#define SK_CDECL __attribute__((cdecl))

namespace skg {

// A14 (CORE-6): a mod may install a probe that sees every game call made through the helpers below with the game
// function's address (coop's game.cpp counts the calls made off the game's main thread, mods/coop/off_main.h). One
// copy per module (an inline variable of this header); null, the default, costs a load and a branch per call.
using CallProbe = void (*)(uintptr_t fn);
inline CallProbe call_probe = nullptr;

template <typename T>
inline T& field(void* obj, uintptr_t off)
{
    return *reinterpret_cast<T*>(reinterpret_cast<uint8_t*>(obj) + off);
}

template <typename T>
inline T* ptr_add(void* obj, intptr_t off)
{
    return reinterpret_cast<T*>(reinterpret_cast<uint8_t*>(obj) + off);
}

template <typename R, typename... A>
inline R thiscall(uintptr_t addr, void* self, A... a)
{
    using F = R(SK_THISCALL*)(void*, A...);
    if (call_probe)
        call_probe(addr);
    return reinterpret_cast<F>(addr)(self, a...);
}

template <typename R, typename... A>
inline R cdecl_call(uintptr_t addr, A... a)
{
    using F = R(SK_CDECL*)(A...);
    if (call_probe)
        call_probe(addr);
    return reinterpret_cast<F>(addr)(a...);
}

template <typename R, typename... A>
inline R stdcall_call(uintptr_t addr, A... a)
{
    using F = R(SK_STDCALL*)(A...);
    if (call_probe)
        call_probe(addr);
    return reinterpret_cast<F>(addr)(a...);
}

inline void** vtable(void* obj) { return *reinterpret_cast<void***>(obj); }

template <typename R, typename... A>
inline R vcall(void* self, int index, A... a)
{
    using F = R(SK_THISCALL*)(void*, A...);
    if (call_probe)
        call_probe(reinterpret_cast<uintptr_t>(vtable(self)[index]));
    return reinterpret_cast<F>(vtable(self)[index])(self, a...);
}

// ---- common math types (layout-compatible with Spore's Math::) ----
struct Vector3 {
    float x, y, z;
};
struct Quaternion {
    float x, y, z, w;
};
struct ResourceKey {
    uint32_t instance, type, group;
};

// BUG-0791 (measurement & scoped cache): readable_calls counts actual VirtualQuery syscalls of this module;
// readable_cache_hits counts checks answered from an active thread-local ReadRegionScope without a syscall;
// readable_extra adds N extra VirtualQuery calls per real query for slow-Windows cost simulation.
inline volatile LONG readable_calls = 0;
inline volatile LONG readable_cache_hits = 0;
inline int readable_extra = 0;

inline ReadRegionCache& thread_readable_cache()
{
    static thread_local ReadRegionCache cache{};
    return cache;
}

inline ReadRegionCache*& active_readable_cache()
{
    static thread_local ReadRegionCache* ptr = nullptr;
    return ptr;
}

// Clear the current thread's active region cache (must be called whenever memory may be freed or reprotected).
inline void invalidate_readable_cache()
{
    if (ReadRegionCache* c = active_readable_cache())
        c->clear();
}

// Reset root frame state in case a previous frame unwound via Win32 SEH without running ~ReadRegionScope().
inline void reset_readable_cache_root()
{
    thread_readable_cache().clear();
    active_readable_cache() = nullptr;
}

// RAII scope enabling a thread-local 256-region MEM_COMMIT cache for skg::readable() on the current thread.
// Uses TLS storage rather than a stack object so Win32 SEH unwinds past on_frame can never leave a dangling pointer.
// Nested scopes reuse the outer cache; unscoped calls always invoke VirtualQuery directly.
struct ReadRegionScope {
    ReadRegionCache* prev = nullptr;
    bool owned = false;

    explicit ReadRegionScope(bool enabled = true)
    {
        if (!enabled)
            return;
        prev = active_readable_cache();
        if (!prev) {
            ReadRegionCache& c = thread_readable_cache();
            c.clear();
            active_readable_cache() = &c;
            owned = true;
        }
    }
    ~ReadRegionScope()
    {
        if (owned)
            active_readable_cache() = prev;
    }
    ReadRegionScope(const ReadRegionScope&) = delete;
    ReadRegionScope& operator=(const ReadRegionScope&) = delete;
};

// Basic memory sanity check before dereferencing game pointers from tools.
inline bool readable(const void* p, size_t n)
{
    if (n == 0)
        return true;
    ReadRegionCache* cache = active_readable_cache();
    bool from_cache = false;
    bool ok = check_readable_span(
        reinterpret_cast<uintptr_t>(p), n, cache,
        [&](uintptr_t a, uintptr_t& out_base, uintptr_t& out_end) -> bool {
            MEMORY_BASIC_INFORMATION mbi;
            InterlockedIncrement(&readable_calls);
            for (int i = 0; i < readable_extra; i++)
                VirtualQuery(reinterpret_cast<const void*>(a), &mbi, sizeof mbi);
            if (!VirtualQuery(reinterpret_cast<const void*>(a), &mbi, sizeof mbi) || mbi.State != MEM_COMMIT)
                return false;
            DWORD pr = mbi.Protect & 0xFF;
            if (pr == PAGE_NOACCESS || pr == PAGE_EXECUTE || (mbi.Protect & PAGE_GUARD))
                return false;
            out_base = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
            out_end = out_base + mbi.RegionSize;
            return true;
        },
        &from_cache);
    if (from_cache)
        InterlockedIncrement(&readable_cache_hits);
    return ok;
}

} // namespace skg
