# Spore ModAPI (MSVC) Bridge Example

Drop-in template showing how an existing 32-bit MSVC Spore ModAPI SDK mod integrates with SporeCoop with zero `.lib` link dependency.

## Integration Steps

1. Copy `sdk/include/sporecoop_mod_sdk.h` and `sdk/include/sporecoop_mod.hpp` into your ModAPI project include directory.
2. Add `modapi_coop_bridge_example.cpp` (or adapt `MyModCoopBridge`) into your Visual Studio project.
3. Call `modapi_bridge_example::g_coop_bridge.init()` in your ModAPI `Initialize()` function, and `g_coop_bridge.shutdown()` in `Dispose()`.

## Key Properties

- **Single-player safe:** `sc::Bridge::try_connect(SC_MOD_ABI_VERSION)` probes `GetModuleHandleA("coop.dll")` + `GetProcAddress("sporecoop_get_api")` and returns an empty bridge cleanly when SporeCoop is not installed.
- **Cross-compiler ABI safe:** All calls cross the DLL boundary strictly through C99 POD structs and `__cdecl` function pointers. No STL/EASTL containers or exceptions cross between MSVC and MinGW-Clang heaps.
- **Host-authoritative pattern:** Guests send RPC requests (`kOpSpaceToolRequest`) to Host; Host validates, applies, and broadcasts confirmed results (`kOpSpaceToolConfirmed`).
- **Present()-safe mutations:** Use `bridge_.post_outside_frame(...)` before calling UTFWin or DBPF/rendering APIs from network handlers.
