// SporeCoop CompatHub - D3D9 Coexistence, Autosave Guard, 4GB LAA Monitor & Molecular Bridge
//
// 100% standalone 32-bit SDK v1.1 translation unit (ZERO mods/coop/* includes).
// Activates ONLY when matching system shims are detected:
//   - SHIM_AUTOSAVE_GUARD (+ opts.autosave_guard) -> api->autosave_inhibit
//   - SHIM_MEM_LAA_WARN   (+ opts.laa_warn)       -> api->get_memory_status warning
//   - SHIM_D3D9_GUARD / SHIM_RIBOSOME             -> SC_HOOK_D3D_RESET + hook collision tracking
//   - SHIM_MOLECULAR                              -> SC_HOOK_STAGE_CHANGE + SC_HOOK_CELL_STEP / MODEL_KEY

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include <cstdint>
#include <cstdio>
#include <string>

#include "compathub_shims.h"

namespace compathub::shim_d3d_sys {

namespace {

constexpr double kMemPollIntervalSec = 30.0;

struct D3dSysState {
    CompatHubRuntime* rt                  = nullptr;
    bool              alive               = false;
    uint32_t          mask                = 0u;

    bool want_autosave   = false;
    bool want_laa_warn   = false;
    bool want_d3d        = false;
    bool want_molecular  = false;

    bool     autosave_inhibited  = false;
    bool     warned_no_laa       = false;
    uint32_t warned_mem_severity = SC_MEM_OK;
    double   last_mem_poll_sec   = -60.0;

    ScHookHandle h_d3d_reset   = SC_HOOK_HANDLE_INVALID;
    ScHookHandle h_stage_chg   = SC_HOOK_HANDLE_INVALID;
    ScHookHandle h_cell_step   = SC_HOOK_HANDLE_INVALID;
    ScHookHandle h_cell_model  = SC_HOOK_HANDLE_INVALID;

    uint32_t d3d_before_resets   = 0u;
    uint32_t d3d_after_resets    = 0u;
    uint32_t d3d_last_w          = 0u;
    uint32_t d3d_last_h          = 0u;
    uint32_t hook_collisions     = 0u;
    uint32_t molecular_entries   = 0u;
    uint32_t cell_models_seen    = 0u;
    uint8_t  last_laa_enabled    = 1u;
    uint32_t last_free_va_mb     = 0u;
};

D3dSysState g;

void update_diag(CompatHubRuntime& rt)
{
    char buf[224] = {};
    std::snprintf(
        buf, sizeof(buf),
        "mask=0x%X autosave_inh=%u laa=%u(free=%uMB) d3d=%u/%u(%ux%u,col=%u) mol=%u/%u",
        static_cast<unsigned>(g.mask),
        g.autosave_inhibited ? 1u : 0u,
        static_cast<unsigned>(g.last_laa_enabled),
        static_cast<unsigned>(g.last_free_va_mb),
        static_cast<unsigned>(g.d3d_before_resets),
        static_cast<unsigned>(g.d3d_after_resets),
        static_cast<unsigned>(g.d3d_last_w),
        static_cast<unsigned>(g.d3d_last_h),
        static_cast<unsigned>(g.hook_collisions),
        static_cast<unsigned>(g.molecular_entries),
        static_cast<unsigned>(g.cell_models_seen));
    rt.diag_d3d_sys = buf;
    rt.notify_diag_changed();
}

void update_autosave_guard(CompatHubRuntime& rt)
{
    const bool should_inhibit =
        g.want_autosave &&
        ((rt.in_session && !rt.is_host) || (rt.current_stage == SC_STAGE_LOAD));

    if (should_inhibit == g.autosave_inhibited)
        return;

    if (rt.ready() && SC_SDK_HAS(rt.api, autosave_inhibit)) {
        const char* reason = should_inhibit ? "CompatHub: guest/sync session" : nullptr;
        if (rt.api->autosave_inhibit(rt.self, should_inhibit ? 1u : 0u, reason) == SC_OK) {
            g.autosave_inhibited = should_inhibit;
            if (SC_SDK_HAS(rt.api, log)) {
                rt.api->log(rt.self, SC_LOG_INFO,
                            "compathub.sys: autosave_inhibit=%u (%s)",
                            should_inhibit ? 1u : 0u,
                            should_inhibit ? "guest/load guard active" : "released");
            }
        }
    } else if (!should_inhibit) {
        g.autosave_inhibited = false;
    }
    if (g.mask != 0u)
        update_diag(rt);
}

void check_memory_and_laa(CompatHubRuntime& rt)
{
    if (!g.want_laa_warn || !rt.ready() || !SC_SDK_HAS(rt.api, get_memory_status))
        return;

    ScMemoryStatus ms{};
    ms.struct_size = static_cast<uint32_t>(sizeof(ms));
    if (rt.api->get_memory_status(&ms) != SC_OK)
        return;

    g.last_laa_enabled = ms.laa_enabled;
    g.last_free_va_mb = ms.free_va_mb;

    if (ms.laa_enabled == 0u && !g.warned_no_laa) {
        g.warned_no_laa = true;
        char msg[256] = {};
        bool ribosome_loaded = (g.mask & SHIM_RIBOSOME) != 0u;
#ifdef _WIN32
        if (!ribosome_loaded && GetModuleHandleW(L"ribosome.dll") != nullptr)
            ribosome_loaded = true;
#endif
        if (ribosome_loaded) {
            std::snprintf(
                msg, sizeof(msg),
                "CompatHub: heavy mods running at 2GB VA (%u MB free) alongside Ribosome; Ribosome may require an unpatched SporeApp.exe (do not apply 4GB LAA patch unless your Ribosome build supports it).",
                static_cast<unsigned>(ms.free_va_mb));
            rt.log_msg(SC_LOG_INFO, msg);
        } else {
            std::snprintf(
                msg, sizeof(msg),
                "CompatHub: heavy mods detected without 4GB LAA patch (%u MB VA total, %u MB free). Apply the 4GB patch to avoid crashes.",
                static_cast<unsigned>(ms.total_va_mb),
                static_cast<unsigned>(ms.free_va_mb));
            rt.notify(SC_NOTIFY_WARN, msg);
            rt.log_msg(SC_LOG_WARN, msg);
        }
    }

    if (ms.severity >= SC_MEM_WARN && ms.severity > g.warned_mem_severity) {
        g.warned_mem_severity = ms.severity;
        char msg[224] = {};
        std::snprintf(
            msg, sizeof(msg),
            "CompatHub: 32-bit memory %s (%u MB free, largest block %u MB of %u MB).",
            ms.severity >= SC_MEM_CRITICAL ? "CRITICAL" : "LOW",
            static_cast<unsigned>(ms.free_va_mb),
            static_cast<unsigned>(ms.largest_free_block_mb),
            static_cast<unsigned>(ms.total_va_mb));
        rt.notify(ms.severity >= SC_MEM_CRITICAL ? SC_NOTIFY_ERROR : SC_NOTIFY_WARN, msg);
        rt.log_msg(SC_LOG_WARN, msg);
    }

    update_diag(rt);
}

ScHookResult SC_CDECL on_d3d_reset(void* /*user*/, ScHookId /*hook_id*/, void* raw_ev)
{
    if (!g.alive || !g.want_d3d || !g.rt || !raw_ev)
        return SC_HOOK_CONTINUE;
    const auto* ev = static_cast<const ScEvD3dReset*>(raw_ev);
    if (ev->struct_size < sizeof(ScEvD3dReset))
        return SC_HOOK_CONTINUE;

    g.d3d_last_w = ev->width;
    g.d3d_last_h = ev->height;
    if (ev->phase == 0u)
        g.d3d_before_resets++;
    else if (ev->phase == 1u)
        g.d3d_after_resets++;

    if (SC_SDK_HAS(g.rt->api, get_hook_collision_count))
        g.hook_collisions = g.rt->api->get_hook_collision_count();

    if (ev->phase == 1u && SC_SDK_HAS(g.rt->api, log)) {
        const bool in_ov = SC_SDK_HAS(g.rt->api, d3d_inside_overlay) &&
                           g.rt->api->d3d_inside_overlay() != 0u;
        g.rt->api->log(g.rt->self, SC_LOG_INFO,
                       "compathub.sys: D3D9 reset #%u (%ux%u, collisions=%u, overlay=%u)",
                       static_cast<unsigned>(g.d3d_after_resets),
                       static_cast<unsigned>(ev->width),
                       static_cast<unsigned>(ev->height),
                       static_cast<unsigned>(g.hook_collisions),
                       in_ov ? 1u : 0u);
    }

    update_diag(*g.rt);
    return SC_HOOK_CONTINUE;
}

ScHookResult SC_CDECL on_molecular_stage_change(void* /*user*/, ScHookId /*hook_id*/, void* raw_ev)
{
    if (!g.alive || !g.want_molecular || !g.rt || !raw_ev)
        return SC_HOOK_CONTINUE;
    const auto* ev = static_cast<const ScEvStageChange*>(raw_ev);
    if (ev->struct_size < sizeof(ScEvStageChange))
        return SC_HOOK_CONTINUE;

    if (ev->new_stage == SC_STAGE_CELL) {
        g.molecular_entries++;
        if (SC_SDK_HAS(g.rt->api, log)) {
            g.rt->api->log(g.rt->self, SC_LOG_INFO,
                           "compathub.sys: Molecular/Cell transition (%u -> %u, raw=0x%X)",
                           static_cast<unsigned>(ev->prev_stage),
                           static_cast<unsigned>(ev->new_stage),
                           static_cast<unsigned>(ev->new_raw_mode));
        }
        update_diag(*g.rt);
    }
    return SC_HOOK_CONTINUE;
}

ScHookResult SC_CDECL on_molecular_cell_step(void* /*user*/, ScHookId /*hook_id*/, void* /*raw_ev*/)
{
    return SC_HOOK_CONTINUE;
}

ScHookResult SC_CDECL on_molecular_cell_model(void* /*user*/, ScHookId /*hook_id*/, void* raw_ev)
{
    if (!g.alive || !g.want_molecular || !g.rt || !raw_ev)
        return SC_HOOK_CONTINUE;
    const auto* ev = static_cast<const ScEvCellModelKey*>(raw_ev);
    if (ev->struct_size >= sizeof(ScEvCellModelKey))
        g.cell_models_seen++;
    return SC_HOOK_CONTINUE;
}

} // namespace

void init(CompatHubRuntime& rt)
{
    g = D3dSysState{};
    g.rt = &rt;
    g.alive = true;
    rt.diag_d3d_sys.clear();
}

void apply_matches(CompatHubRuntime& rt, const MatchSummary& summary)
{
    g.rt = &rt;
    constexpr uint32_t kSysShimMask =
        SHIM_D3D9_GUARD | SHIM_AUTOSAVE_GUARD | SHIM_MEM_LAA_WARN | SHIM_RIBOSOME | SHIM_MOLECULAR;

    const uint32_t active_mask = rt.active() ? (summary.active_shims & kSysShimMask) : 0u;
    g.mask = active_mask;

    g.want_autosave  = (active_mask & SHIM_AUTOSAVE_GUARD) != 0u && rt.opts.autosave_guard;
    g.want_laa_warn  = (active_mask & SHIM_MEM_LAA_WARN) != 0u && rt.opts.laa_warn;
    g.want_d3d       = (active_mask & (SHIM_D3D9_GUARD | SHIM_RIBOSOME)) != 0u;
    g.want_molecular = (active_mask & SHIM_MOLECULAR) != 0u;

    // 1. Autosave guard.
    update_autosave_guard(rt);

    // 2. D3D9 / Ribosome coexistence hook.
    if (g.want_d3d) {
        if (g.h_d3d_reset == SC_HOOK_HANDLE_INVALID)
            g.h_d3d_reset = rt.add_hook(SC_HOOK_D3D_RESET, kCompatHubFallbackPriority, &on_d3d_reset);
        if (SC_SDK_HAS(rt.api, get_hook_collision_count))
            g.hook_collisions = rt.api->get_hook_collision_count();
        if (has_shim(summary, SHIM_RIBOSOME) && SC_SDK_HAS(rt.api, log)) {
            rt.api->log(rt.self, SC_LOG_INFO,
                        "compathub.sys: Ribosome/D3D9 coexistence active (hook_collisions=%u)",
                        static_cast<unsigned>(g.hook_collisions));
        }
    } else {
        rt.remove_hook(g.h_d3d_reset);
    }

    // 3. Molecular Stage / early Cell hooks.
    if (g.want_molecular) {
        if (g.h_stage_chg == SC_HOOK_HANDLE_INVALID)
            g.h_stage_chg = rt.add_hook(SC_HOOK_STAGE_CHANGE, kCompatHubFallbackPriority, &on_molecular_stage_change);
        if (g.h_cell_step == SC_HOOK_HANDLE_INVALID)
            g.h_cell_step = rt.add_hook(SC_HOOK_CELL_STEP, kCompatHubFallbackPriority, &on_molecular_cell_step);
        if (g.h_cell_model == SC_HOOK_HANDLE_INVALID)
            g.h_cell_model = rt.add_hook(SC_HOOK_CELL_MODEL_KEY, kCompatHubFallbackPriority, &on_molecular_cell_model);
    } else {
        rt.remove_hook(g.h_stage_chg);
        rt.remove_hook(g.h_cell_step);
        rt.remove_hook(g.h_cell_model);
    }

    // 4. 4GB LAA & 32-bit VA memory health check.
    if (g.want_laa_warn)
        check_memory_and_laa(rt);

    if (active_mask != 0u) {
        update_diag(rt);
    } else {
        rt.diag_d3d_sys.clear();
        rt.notify_diag_changed();
    }
}

void on_tick(CompatHubRuntime& rt, double now_seconds, float /*dt_seconds*/)
{
    if (!g.alive || !g.want_laa_warn)
        return;
    if (now_seconds - g.last_mem_poll_sec < kMemPollIntervalSec)
        return;
    g.last_mem_poll_sec = now_seconds;
    check_memory_and_laa(rt);
}

bool on_net_message(CompatHubRuntime& /*rt*/, uint32_t /*from_peer_id*/, uint16_t /*opcode*/,
                    const uint8_t* /*data*/, uint32_t /*len*/, uint32_t /*flags*/)
{
    return false;
}

void on_session_change(CompatHubRuntime& rt, bool /*in_session*/, bool /*is_host*/,
                       uint32_t /*stage*/, uint32_t /*world_id*/)
{
    if (!g.alive)
        return;
    update_autosave_guard(rt);
}

void shutdown(CompatHubRuntime& rt)
{
    g.alive = false;
    g.want_autosave = false;
    if (g.autosave_inhibited) {
        if (rt.ready() && SC_SDK_HAS(rt.api, autosave_inhibit))
            rt.api->autosave_inhibit(rt.self, 0u, nullptr);
        g.autosave_inhibited = false;
    }
    rt.remove_hook(g.h_d3d_reset);
    rt.remove_hook(g.h_stage_chg);
    rt.remove_hook(g.h_cell_step);
    rt.remove_hook(g.h_cell_model);
    g.want_laa_warn = false;
    g.want_d3d = false;
    g.want_molecular = false;
    g.warned_no_laa = false;
    g.warned_mem_severity = SC_MEM_OK;
    g.mask = 0u;
    g.rt = nullptr;
    rt.diag_d3d_sys.clear();
}

} // namespace compathub::shim_d3d_sys
