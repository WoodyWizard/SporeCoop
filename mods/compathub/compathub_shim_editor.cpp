// SporeCoop CompatHub - Editor, Serialization & Part Fallback Shim
//
// 100% standalone 32-bit SDK v1.1 translation unit (ZERO mods/coop/* includes).
// Activates ONLY the specific hooks whose bitflags are matched in summary.active_shims:
//   - SHIM_EDITOR_VALIDATION -> SC_HOOK_VALIDATION_POLICY
//   - SHIM_EDITOR_SERIALIZE  -> SC_HOOK_CREATION_SERIALIZE
//   - SHIM_PART_FALLBACK     -> SC_HOOK_PART_SUBSTITUTE + part_register_fallback_hint

#include <cstdint>
#include <cstdio>
#include <string>

#include "compathub_shims.h"

namespace compathub::shim_editor {

namespace {

// Defensive sanity ceilings so malformed/corrupt peer payloads never crash skinbake or editors.
constexpr uint32_t kMaxComplexityMetric = 4096u;
constexpr uint32_t kMaxScaleMetric      = 10000u;
constexpr uint32_t kMaxBoneGraphMetric  = 512u;
constexpr uint32_t kLargePayloadWarn    = 512u * 1024u;

// Known cosmetic/invisible/effect/shader part fallback hints registered on demand.
struct KnownPartHint {
    uint32_t instance;
    uint32_t group;
    uint32_t flags;
};

constexpr KnownPartHint kKnownPartHints[] = {
    // Dark Injection invisible limbs / utility connectors (safer to omit than substitute a horn)
    {0x04A3F110u, 0x40626000u, SC_PART_HINT_INVISIBLE | SC_PART_HINT_OMIT_ON_FALLBACK},
    {0x04A3F111u, 0x40626000u, SC_PART_HINT_INVISIBLE | SC_PART_HINT_OMIT_ON_FALLBACK},
    // Floating particle / glow effect accessories
    {0x0619D201u, 0x40626000u, SC_PART_HINT_EFFECT | SC_PART_HINT_OMIT_ON_FALLBACK},
    {0x0619D202u, 0x40626000u, SC_PART_HINT_EFFECT | SC_PART_HINT_OMIT_ON_FALLBACK},
    // Custom fur / metallic / integument shader overlays
    {0x0741C301u, 0x40626000u, SC_PART_HINT_CUSTOM_SHADER | SC_PART_HINT_OMIT_ON_FALLBACK},
    {0x0741C302u, 0x40626000u, SC_PART_HINT_CUSTOM_SHADER | SC_PART_HINT_OMIT_ON_FALLBACK},
};

struct EditorState {
    CompatHubRuntime* rt                  = nullptr;
    bool              alive               = false;
    bool              active_val          = false;
    bool              active_ser          = false;
    bool              active_part         = false;
    bool              hints_registered    = false;
    bool              warned_large_blob   = false;

    ScHookHandle h_validation = SC_HOOK_HANDLE_INVALID;
    ScHookHandle h_serialize  = SC_HOOK_HANDLE_INVALID;
    ScHookHandle h_part_sub   = SC_HOOK_HANDLE_INVALID;

    uint32_t val_allowed      = 0u;
    uint32_t val_capped       = 0u;
    uint32_t ser_outbound     = 0u;
    uint32_t ser_inbound      = 0u;
    uint32_t ser_ext_flags    = 0u;
    uint32_t ser_max_bytes    = 0u;
    uint32_t parts_omitted    = 0u;
    uint32_t parts_observed   = 0u;
};

EditorState g;

void update_diag(CompatHubRuntime& rt)
{
    char buf[192] = {};
    std::snprintf(
        buf, sizeof(buf),
        "val=%u/%u ser=%u/%u(max=%uB,fl=0x%X) part_omit=%u/%u",
        static_cast<unsigned>(g.val_allowed),
        static_cast<unsigned>(g.val_capped),
        static_cast<unsigned>(g.ser_outbound),
        static_cast<unsigned>(g.ser_inbound),
        static_cast<unsigned>(g.ser_max_bytes),
        static_cast<unsigned>(g.ser_ext_flags),
        static_cast<unsigned>(g.parts_omitted),
        static_cast<unsigned>(g.parts_observed));
    rt.diag_editor = buf;
    rt.notify_diag_changed();
}

ScHookResult SC_CDECL on_validation_policy(void* /*user*/, ScHookId /*hook_id*/, void* raw_ev)
{
    if (!g.alive || !g.active_val || !g.rt || !raw_ev)
        return SC_HOOK_CONTINUE;
    auto* ev = static_cast<ScEvValidationPolicy*>(raw_ev);
    if (ev->struct_size < sizeof(ScEvValidationPolicy))
        return SC_HOOK_CONTINUE;

    // Fallback law (+500): respect an earlier native SDK mod that already allowed validation.
    if (ev->allow != 0u)
        return SC_HOOK_CONTINUE;

    if (!g.rt->opts.allow_force_save)
        return SC_HOOK_CONTINUE;

    bool permit = false;
    switch (ev->check_kind) {
    case 0u: // force_save
        permit = true;
        break;
    case 1u: // complexity
        permit = (ev->metric_value <= kMaxComplexityMetric);
        break;
    case 2u: // scale_bounds
        permit = (ev->metric_value <= kMaxScaleMetric);
        break;
    case 3u: // bone_graph
        permit = (ev->metric_value <= kMaxBoneGraphMetric);
        break;
    default:
        return SC_HOOK_CONTINUE;
    }

    if (permit) {
        if (ev->allow == 0u) {
            ev->allow = 1u;
            g.val_allowed++;
            update_diag(*g.rt);
            return SC_HOOK_MODIFIED;
        }
        return SC_HOOK_CONTINUE;
    }

    g.val_capped++;
    update_diag(*g.rt);
    return SC_HOOK_CONTINUE;
}

ScHookResult SC_CDECL on_creation_serialize(void* /*user*/, ScHookId /*hook_id*/, void* raw_ev)
{
    if (!g.alive || !g.active_ser || !g.rt || !raw_ev)
        return SC_HOOK_CONTINUE;
    const auto* ev = static_cast<const ScEvCreationSerialize*>(raw_ev);
    if (ev->struct_size < sizeof(ScEvCreationSerialize))
        return SC_HOOK_CONTINUE;

    if (ev->direction == 0u)
        g.ser_outbound++;
    else
        g.ser_inbound++;

    if (ev->data_len > g.ser_max_bytes)
        g.ser_max_bytes = ev->data_len;

    // Bit 0: has_acp_paint, Bit 1: has_unbounded_scale, Bit 2: force_saved.
    g.ser_ext_flags |= (ev->flags & 0x07u);

    if (ev->data_len > kLargePayloadWarn && !g.warned_large_blob) {
        g.warned_large_blob = true;
        if (SC_SDK_HAS(g.rt->api, log)) {
            g.rt->api->log(
                g.rt->self, SC_LOG_WARN,
                "compathub.editor: large modded creation payload (%u B, flags=0x%X, inst=0x%08X)",
                static_cast<unsigned>(ev->data_len),
                static_cast<unsigned>(ev->flags),
                static_cast<unsigned>(ev->creation_key.instance));
        }
    }

    update_diag(*g.rt);
    return SC_HOOK_CONTINUE;
}

ScHookResult SC_CDECL on_part_substitute(void* /*user*/, ScHookId /*hook_id*/, void* raw_ev)
{
    if (!g.alive || !g.active_part || !g.rt || !raw_ev)
        return SC_HOOK_CONTINUE;
    auto* ev = static_cast<ScEvPartSubstitute*>(raw_ev);
    if (ev->struct_size < sizeof(ScEvPartSubstitute))
        return SC_HOOK_CONTINUE;

    // Fallback law (+500): respect an earlier native SDK mod's replacement or omission decision.
    if (ev->replacement_part.instance != 0u || ev->omit_part != 0u)
        return SC_HOOK_CONTINUE;

    g.parts_observed++;
    constexpr uint32_t kOmitMask = SC_PART_HINT_INVISIBLE |
                                   SC_PART_HINT_EFFECT |
                                   SC_PART_HINT_CUSTOM_SHADER |
                                   SC_PART_HINT_OMIT_ON_FALLBACK;
    if ((ev->hint_flags & kOmitMask) != 0u && ev->omit_part == 0u) {
        ev->omit_part = 1u;
        g.parts_omitted++;
        update_diag(*g.rt);
        return SC_HOOK_MODIFIED;
    }

    update_diag(*g.rt);
    return SC_HOOK_CONTINUE;
}

void register_fallback_hints_once(CompatHubRuntime& rt)
{
    if (g.hints_registered || !rt.ready() || !SC_SDK_HAS(rt.api, part_register_fallback_hint))
        return;
    for (const auto& entry : kKnownPartHints) {
        ScPartFallbackHint hint{};
        hint.struct_size = static_cast<uint32_t>(sizeof(hint));
        hint.flags = entry.flags;
        hint.part_key = {entry.instance, 0u, entry.group};
        hint.fallback_key = {0u, 0u, 0u};
        rt.api->part_register_fallback_hint(rt.self, &hint);
    }
    g.hints_registered = true;
}

} // namespace

void init(CompatHubRuntime& rt)
{
    g = EditorState{};
    g.rt = &rt;
    g.alive = true;
    rt.diag_editor.clear();
}

void apply_matches(CompatHubRuntime& rt, const MatchSummary& summary)
{
    g.rt = &rt;
    const bool want_val  = rt.active() && has_shim(summary, SHIM_EDITOR_VALIDATION);
    const bool want_ser  = rt.active() && has_shim(summary, SHIM_EDITOR_SERIALIZE);
    const bool want_part = rt.active() && has_shim(summary, SHIM_PART_FALLBACK);

    if (want_val) {
        if (g.h_validation == SC_HOOK_HANDLE_INVALID)
            g.h_validation = rt.add_hook(SC_HOOK_VALIDATION_POLICY, kCompatHubFallbackPriority, &on_validation_policy);
    } else {
        rt.remove_hook(g.h_validation);
    }
    g.active_val = want_val;

    if (want_ser) {
        if (g.h_serialize == SC_HOOK_HANDLE_INVALID)
            g.h_serialize = rt.add_hook(SC_HOOK_CREATION_SERIALIZE, kCompatHubFallbackPriority, &on_creation_serialize);
    } else {
        rt.remove_hook(g.h_serialize);
    }
    g.active_ser = want_ser;

    if (want_part) {
        register_fallback_hints_once(rt);
        if (g.h_part_sub == SC_HOOK_HANDLE_INVALID)
            g.h_part_sub = rt.add_hook(SC_HOOK_PART_SUBSTITUTE, kCompatHubFallbackPriority, &on_part_substitute);
    } else {
        rt.remove_hook(g.h_part_sub);
    }
    g.active_part = want_part;

    if (want_val || want_ser || want_part) {
        update_diag(rt);
    } else {
        rt.diag_editor.clear();
        rt.notify_diag_changed();
    }
}

void on_tick(CompatHubRuntime& /*rt*/, double /*now_seconds*/, float /*dt_seconds*/)
{
}

bool on_net_message(CompatHubRuntime& /*rt*/, uint32_t /*from_peer_id*/, uint16_t /*opcode*/,
                    const uint8_t* /*data*/, uint32_t /*len*/, uint32_t /*flags*/)
{
    return false;
}

void on_session_change(CompatHubRuntime& rt, bool in_session, bool /*is_host*/,
                       uint32_t /*stage*/, uint32_t /*world_id*/)
{
    if (!in_session) {
        g.warned_large_blob = false;
        if (g.active_val || g.active_ser || g.active_part)
            update_diag(rt);
    }
}

void shutdown(CompatHubRuntime& rt)
{
    g.alive = false;
    rt.remove_hook(g.h_validation);
    rt.remove_hook(g.h_serialize);
    rt.remove_hook(g.h_part_sub);
    g.active_val = false;
    g.active_ser = false;
    g.active_part = false;
    g.hints_registered = false;
    g.rt = nullptr;
    rt.diag_editor.clear();
}

} // namespace compathub::shim_editor
