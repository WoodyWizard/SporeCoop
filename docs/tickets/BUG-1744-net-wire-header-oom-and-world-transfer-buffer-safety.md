---
id: BUG-1744
title: "32-bit OOM & Buffer Safety: Untrusted Wire Pre-Allocations, World-Share g_out Memory Retention, 0-Byte Chunk memcpy UB, and static ViaMenu Race"
status: fixed
kind: crash
stage: All
reported: 2026-12-10
source: Swarm Deep Bug & Cluster Audit (v0.8.7.2, Core, Netcode, World, Creations & Save-Strip, Wave 1 + Wave 2 Verified)
role: both
versions: 0.8.7.2
fixed_in: 0.8.7.3
branch: main
commits: 74d67ba3
tests: make test, rivals_cell, rivals_creature, rivals_tribe, rivals_civ, rivals_space, adventure_duo, adv_editor
switch:
signature:
docs:
related: BUG-0047, BUG-0847, BUG-1699, BUG-1702
---

## Report
Independent source verification confirmed 3 memory-exhaustion and buffer-safety bugs affecting the 32-bit x86 Spore process:
1. **[HIGH] `mods/coop/net/dbpf.cpp:135-137`, `mods/coop/world.cpp:3267`, `mods/coop/net/sreport.h:445`, `mods/coop/net/validate.h:39` (`CN-04`):** Four wire decoders trust header-declared byte lengths and allocate the full contiguous buffer immediately BEFORE verifying that corresponding payload bytes exist, with no `std::bad_alloc` guard:
   - `dbpf.cpp:135-137` (`refpack_decode`): a 6-byte RefPack header declaring `size = 64 MiB` immediately executes `out.reserve(size)` before decoding a single control code.
   - `world.cpp:3267` (`MSG_WORLD_FILE`): a 12-byte file header declaring `wf.size` up to `kMaxWorldBytes` (128 MiB) immediately executes `f.data.resize(wf.size)` before any `MSG_WORLD_CHUNK` arrives (Host -> Guest).
   - `sreport.h:445` (`on_answer`): a guest `kAnswer` header declaring `a.size` up to `kMaxReport` (25 MiB) immediately executes `g->data.reserve(a.size)` across up to 3 guests (75 MiB) before pieces arrive.
   - `validate.h:39` (`chunk_add`): a single valid final chunk (as small as 1 byte) carrying `total` up to `max_total` (4-8 MiB per `{owner, kind}` slot) immediately executes `rx.data.assign(total, 0)`.
   In Spore's fragmented 32-bit virtual address space (~2-3.5 GB), crafted or corrupted headers trigger immediate `std::bad_alloc` process termination.
2. **[HIGH] `mods/coop/world.cpp:1450-1455, 2617-2619, 2850-2852, 2879, 2914-2915` (`CN-10`):** Every `Out` transfer pushed into `g_out` owns a full 20-50 MB `std::vector<File> files` copy of the save slot. When a share is replaced (L1452), cancelled on peer leave (L2619, L2851), or finishes queueing (L2879), the code sets `o.done = true` WITHOUT clearing `o.files`. Because `g_out` only pops finished entries from the front (`while (!g_out.empty() && g_out.front().done) g_out.pop_front();` at L2914-2915), any slow WAN peer at `g_out.front()` pins hundreds of megabytes of dead `o.files` buffers from other peers/reconnects behind it in 32-bit VA space until allocation fails.
3. **[MEDIUM] `mods/coop/world.cpp:2024-2036, 3275-3277` (`CN-20`):**
   - At `world.cpp:3276`, `memcpy(it->second.data.data() + ch.offset, ch.data.data(), ch.data.size());` runs without checking `if (!ch.data.empty())`. When transferring a 0-byte file (`f.data.size() == 0`, L2902 sends a 0-byte `MSG_WORLD_CHUNK`), both `.data()` pointers may be `nullptr`, invoking C++ undefined behavior (`memcpy(nullptr, nullptr, 0)`).
   - At `world.cpp:2024-2036`, `load_tick()` copies `g_via_menu` into a `static ViaMenu v` and schedules `H->run_outside_frame([](void*) { load_now(v.slot, v.planet, err); }, nullptr)`. If a second load queues before the outside-frame task drains (e.g. multiple `Present` frames before the message loop pumps), `static ViaMenu v` is overwritten in place.

## Root cause
Parsers pre-sized contiguous `std::vector` buffers directly from unverified wire lengths; `world::g_out` used front-only lazy cleanup without releasing `o.files` on completion/cancellation; and `world.cpp` omitted an empty-chunk guard and heap/value-owned task payload for `run_outside_frame`.

## Fix
- Cap initial `reserve()` in `refpack_decode` (`dbpf.cpp:137`) and `sreport::on_answer` (`sreport.h:445`) to `std::min<size_t>(declared, 65536)` and grow incrementally as bytes arrive.
- Grow `world.cpp:3267` file buffers incrementally on chunk arrival (validating against declared `wf.size` and `offer.total_size`) and in `validate.h:39` avoid eager zero-filling up to `max_total` on a single trailing chunk (e.g. require monotonic/bounded growth or chunk-offset cap relative to received chunks), and guard wire decode entrypoints against `std::bad_alloc`.
- In `world.cpp`, immediately call `o.files.clear(); o.files.shrink_to_fit();` whenever setting `o.done = true`, erase completed entries from anywhere in `g_out`, and consider storing immutable share snapshots in `std::shared_ptr<const std::vector<File>>` when multiple peers share the same save.
- Guard `world.cpp:3276` with `if (!ch.data.empty())`, and pass a heap-allocated `new ViaMenu(std::move(v))` (freed inside the task) to `H->run_outside_frame` at L2030.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (16/16 live SPORE-lab multi-stage suite (20261210-200837, 20261210-201856), 0 faults).
- Unit & fuzzer tests (`tests/fuzz_decoders.cpp`, `tests/validate_tests.cpp`, `tests/core_tests.cpp`) under ASan/UBSan:
  1. 6-byte RefPack header claiming 64 MiB, 1-byte `chunk_add` claiming 8 MiB, `sreport::on_answer` claiming 25 MiB, and 0-byte `MSG_WORLD_CHUNK` (zero UBSan errors, bounded initial allocation).
  2. Multi-peer `g_out` simulation where `g_out[0]` stalls while `g_out[1..N]` complete/cancel, verifying live buffer memory drops immediately.

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
