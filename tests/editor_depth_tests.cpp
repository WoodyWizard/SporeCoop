// Native unit tests for the Creature editor depth handle pure logic (editor_depth_logic.h, BUG-0871).
#define EDITOR_DEPTH_PURE_HELPERS_ONLY
#include "editor_depth.h"
#undef EDITOR_DEPTH_PURE_HELPERS_ONLY
#include "editor_depth_logic.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace editor_depth;

static int g_fail = 0;

static void check(bool cond, const char* msg, int line)
{
    if (!cond) {
        fprintf(stderr, "FAIL line %d: %s\n", line, msg);
        g_fail++;
    }
}
#define CK(c) check((c), #c, __LINE__)
#define NEAR(a, b, eps) check(std::fabs((a) - (b)) <= (eps), #a " ~= " #b, __LINE__)

static void test_eligibility()
{
    // Ear / eye / mouth / weapon / detail: all exclusion flags false -> eligible
    CK(part_eligible(false, false, false, false, false, false));
    // Spine vertebra
    CK(!part_eligible(true, false, false, false, false, false));
    // Limb connectors
    CK(!part_eligible(false, true, false, false, false, false));
    CK(!part_eligible(false, false, true, false, false, false));
    // Capabilities: limb, hand, foot
    CK(!part_eligible(false, false, false, true, false, false));
    CK(!part_eligible(false, false, false, false, true, false));
    CK(!part_eligible(false, false, false, false, false, true));

    // P1-48: bit 0 is modelOrientToSurfaces (detail part stays eligible!), bit 7 is modelIsVertebra,
    // bit 31 is modelHasBallConnector, bit 32 is modelHasSocketConnector (word[1] bit 0).
    uint32_t detail_orient[2] = {1u << kAttrOrientToSurfaces, 0u};
    CK(rigblock_bit_set(detail_orient, kAttrOrientToSurfaces));
    CK(!rigblock_bit_set(detail_orient, kAttrIsVertebra));
    CK(part_eligible(rigblock_bit_set(detail_orient, kAttrIsVertebra),
                     rigblock_bit_set(detail_orient, kAttrHasBallConnector),
                     rigblock_bit_set(detail_orient, kAttrHasSocketConnector), false, false, false));

    uint32_t vertebra_bits[2] = {1u << kAttrIsVertebra, 0u};
    CK(rigblock_bit_set(vertebra_bits, kAttrIsVertebra));
    CK(!part_eligible(rigblock_bit_set(vertebra_bits, kAttrIsVertebra), false, false, false, false, false));

    uint32_t ball_bits[2] = {1u << 31u, 0u};
    CK(rigblock_bit_set(ball_bits, kAttrHasBallConnector));
    CK(!rigblock_bit_set(ball_bits, kAttrHasSocketConnector));

    uint32_t socket_bits[2] = {0u, 1u << 0u};
    CK(rigblock_bit_set(socket_bits, kAttrHasSocketConnector));
    CK(!rigblock_bit_set(socket_bits, kAttrHasBallConnector));
    CK(!rigblock_bit_set(socket_bits, 60u));
    CK(!rigblock_bit_set(nullptr, kAttrIsVertebra));
}

static void test_spine_distance_and_normal()
{
    std::vector<Vec3> spine = {{0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, {0.0f, 2.0f, 0.0f}};
    Vec3 closest{};
    float d = distance_to_spine({0.6f, 0.5f, 0.0f}, spine, &closest);
    NEAR(d, 0.6f, 1e-4f);
    NEAR(closest.x, 0.0f, 1e-4f);
    NEAR(closest.y, 0.5f, 1e-4f);
    NEAR(closest.z, 0.0f, 1e-4f);

    // Endpoint clamping
    float d2 = distance_to_spine({0.0f, 3.0f, 0.0f}, spine, &closest);
    NEAR(d2, 1.0f, 1e-4f);
    NEAR(closest.y, 2.0f, 1e-4f);

    // Single vertebra
    std::vector<Vec3> one = {{0.0f, 1.0f, 0.0f}};
    NEAR(distance_to_spine({0.3f, 1.4f, 0.0f}, one), 0.5f, 1e-4f);

    // Empty spine fallback
    std::vector<Vec3> empty;
    NEAR(distance_to_spine({1.0f, 0.0f, 0.0f}, empty), 0.5f, 1e-4f);

    // Outward normal from EditorRigblock +0xA8 pin frame: 2nd row negated
    float pin[9] = {
        0.0f, 1.0f, 0.0f,
        -0.6f, -0.8f, 0.0f, // 2nd row -> negated is (+0.6, +0.8, 0)
        0.0f, 0.0f, 1.0f,
    };
    Vec3 n = outward_normal(pin, {0.6f, 0.5f, 0.0f}, spine);
    NEAR(n.x, 0.6f, 1e-4f);
    NEAR(n.y, 0.8f, 1e-4f);
    NEAR(n.z, 0.0f, 1e-4f);

    // Fallback when pin frame 2nd row is zero
    float zero_pin[9] = {};
    Vec3 nf = outward_normal(zero_pin, {0.6f, 0.5f, 0.0f}, spine);
    NEAR(nf.x, 1.0f, 1e-4f);
    NEAR(nf.y, 0.0f, 1e-4f);
    NEAR(nf.z, 0.0f, 1e-4f);
}

static void test_limits_and_mirror()
{
    // Depth-bound outward limit: 0.3 * 0.4 = 0.12 < 0.2 * 1.0 = 0.20
    DepthLimits l1 = compute_limits(0.4f, 1.0f);
    NEAR(l1.max_offset, 0.12f, 1e-4f);
    NEAR(l1.min_offset, -0.30f, 1e-4f); // 0.75 * 0.4 -> stays >= 0.25 * 0.4 = 0.10 from spine

    // Scale-bound outward limit: 0.3 * 2.0 = 0.60 > 0.2 * 0.5 = 0.10
    DepthLimits l2 = compute_limits(2.0f, 0.5f);
    NEAR(l2.max_offset, 0.10f, 1e-4f);
    NEAR(l2.min_offset, -1.50f, 1e-4f);

    // Handle world position: 0.18 * scale out along normal
    Vec3 hp = handle_world_pos({1.0f, 2.0f, 3.0f}, {0.0f, 1.0f, 0.0f}, 2.0f);
    NEAR(hp.x, 1.0f, 1e-4f);
    NEAR(hp.y, 2.36f, 1e-4f);
    NEAR(hp.z, 3.0f, 1e-4f);

    // Mirror across X=0 plane
    Vec3 d = mirror_delta({0.1f, -0.05f, 0.02f});
    NEAR(d.x, -0.1f, 1e-5f);
    NEAR(d.y, -0.05f, 1e-5f);
    NEAR(d.z, 0.02f, 1e-5f);

    Vec3 mp = mirror_pos({0.45f, 1.2f, -0.3f});
    NEAR(mp.x, -0.45f, 1e-5f);
    NEAR(mp.y, 1.2f, 1e-5f);
    NEAR(mp.z, -0.3f, 1e-5f);
}

static void test_drag_and_tracker()
{
    // Drag along projected screen axis: axis (50, 0) for 0.25 world units -> +25 px = +0.125 world units
    NEAR(drag_delta(25.0f, 10.0f, 50.0f, 0.0f, 0.25f), 0.125f, 1e-4f);
    NEAR(drag_delta(-50.0f, 0.0f, 50.0f, 0.0f, 0.25f), -0.25f, 1e-4f);
    // Fallback axis uses handle_world_offset(scale) = 0.18 * scale instead of hardcoded 0.25 (BUG-1741)
    NEAR(handle_world_offset(2.0f), 0.36f, 1e-5f);
    NEAR(handle_world_offset(0.0f), 0.18f, 1e-5f);
    NEAR(drag_delta(50.0f, 0.0f, 50.0f, 0.0f, handle_world_offset(2.0f)), 0.36f, 1e-4f);
    // Degenerate projected axis (< 2 px) returns 0
    NEAR(drag_delta(30.0f, 30.0f, 0.5f, 0.5f, 0.25f), 0.0f, 1e-5f);

    // Tracker preserves baseline across consecutive drags and clamps to limits
    DepthTracker tr;
    Vec3 norm{1.0f, 0.0f, 0.0f};
    CK(tr.sync(0x1000, 0xABCD, {0.5f, 1.0f, 0.0f}, 0.5f));
    DepthLimits lim = compute_limits(tr.base_depth, 1.0f); // [-0.375, +0.15]
    Vec3 out{};
    float applied = tr.apply(0.50f, norm, lim, out);
    NEAR(applied, 0.15f, 1e-4f);
    NEAR(out.x, 0.65f, 1e-4f);
    // Same part at our written position -> does NOT re-baseline
    CK(!tr.sync(0x1000, 0xABCD, out, 0.65f));
    NEAR(tr.base_depth, 0.5f, 1e-4f);

    // Push inward past limit -> clamps to -0.375
    applied = tr.apply(-1.0f, norm, lim, out);
    NEAR(applied, -0.375f, 1e-4f);
    NEAR(out.x, 0.125f, 1e-4f);

    // External move (e.g. Undo back to 0.5) -> re-baselines
    CK(tr.sync(0x1000, 0xABCD, {0.5f, 1.0f, 0.0f}, 0.5f));
    NEAR(tr.offset, 0.0f, 1e-5f);
}

static void test_cube_geometry_and_colors()
{
    Vec3 verts[8], normals[6];
    Vec3 center{0.5f, 1.0f, -0.2f};
    Vec3 axis = normalize_or({0.3f, 0.7f, -0.5f}, {0.0f, 1.0f, 0.0f});
    float half = 0.04f;
    build_cube(center, axis, half, verts, normals);

    // Every corner is at distance sqrt(3) * half from center
    float expected_r = std::sqrt(3.0f) * half;
    for (int i = 0; i < 8; ++i)
        NEAR(len(verts[i] - center), expected_r, 1e-5f);

    // Every face quad in kCubeFaces must have outward-CCW winding matching normals[f]
    for (int f = 0; f < 6; ++f) {
        const auto& idx = kCubeFaces[f];
        Vec3 e1 = verts[idx[1]] - verts[idx[0]];
        Vec3 e2 = verts[idx[2]] - verts[idx[0]];
        Vec3 n = normalize_or(cross(e1, e2), {0, 0, 0});
        NEAR(dot(n, normals[f]), 1.0f, 1e-4f);
    }

    // Colours differ by state and stay valid opaque/translucent ARGB
    uint32_t c_def = cube_face_color(kDefault, 0.5f);
    uint32_t c_hov = cube_face_color(kHover, 0.5f);
    uint32_t c_hld = cube_face_color(kHeld, 0.5f);
    CK(c_def != c_hov && c_hov != c_hld && c_def != c_hld);
    CK((c_def >> 24) == 0xE8u);
    // Held orange has R > G > B
    CK(((c_hld >> 16) & 0xFF) > ((c_hld >> 8) & 0xFF));
    CK(((c_hld >> 8) & 0xFF) > (c_hld & 0xFF));
}

static void test_cube_metrics_and_hit_consistency()
{
    // cube_hit_radius clamping [12, 36] and non-finite fallback (Bug #8)
    NEAR(cube_hit_radius(0.0f), 12.0f, 1e-5f);
    NEAR(cube_hit_radius(4.0f), 12.0f, 1e-5f);  // 4 * 0.65 + 6 = 8.6 -> 12
    NEAR(cube_hit_radius(20.0f), 19.0f, 1e-5f); // 20 * 0.65 + 6 = 19
    NEAR(cube_hit_radius(46.0f), 35.9f, 1e-4f);
    NEAR(cube_hit_radius(80.0f), 36.0f, 1e-5f); // clamped at 36
    NEAR(cube_hit_radius(NAN), kDefaultHitRadius, 1e-5f);
    NEAR(cube_hit_radius(INFINITY), kDefaultHitRadius, 1e-5f);

    // cube_ppu edge cases and valid spans
    NEAR(cube_ppu(42.0f, 0.035f), 600.0f, 1e-3f);
    NEAR(cube_ppu(1.0f, 0.035f), 0.0f, 1e-5f);
    NEAR(cube_ppu(42.0f, 0.0f), 0.0f, 1e-5f);
    NEAR(cube_ppu(NAN, 0.035f), 0.0f, 1e-5f);

    // Zoomed-in cube with span=40 -> hit_radius=32 > 14: clicking/hovering at 14 < dist <= 32 MUST hit!
    const float large_span = 40.0f;
    const float hr = cube_hit_radius(large_span);
    NEAR(hr, 32.0f, 1e-5f);
    CK(hit_test_handle(125.0f, 100.0f, 100.0f, 100.0f, hr)); // dist = 25 (14 < 25 <= 32)
    CK(hit_test_handle(132.0f, 100.0f, 100.0f, 100.0f, hr)); // dist = 32 (boundary)
    CK(!hit_test_handle(133.0f, 100.0f, 100.0f, 100.0f, hr)); // dist = 33 (outside)
    // With 2D diamond fallback (editor.depth_cube off), hit_radius stays 14.0f
    CK(!hit_test_handle(125.0f, 100.0f, 100.0f, 100.0f, kDefaultHitRadius));

    // Fresh cube_ppu computed before compute_drag_axis() drives fallback drag scaling on frame 1
    float ppu = cube_ppu(large_span, 0.035f);
    DragAxis ax = compute_drag_axis(100.0f, 100.0f, 100.5f, 100.5f, true, ppu, kAxisWorldStep);
    CK(ax.fallback);
    NEAR(ax.dy_px, -ppu, 1e-3f);
}

static void test_input_guards_and_capture_loss()
{
    // Only allow starting depth drag when input is enabled, no manipulator is active, and no mouse button is down
    CK(can_start_depth_drag(false, false, 0));
    CK(!can_start_depth_drag(true, false, 0));
    CK(!can_start_depth_drag(false, true, 0));
    CK(!can_start_depth_drag(false, false, 0x3E8));
    CK(!can_start_depth_drag(true, true, 0x3E8));

    // Clear stuck drag on lost LBUTTON capture, input disabled, active manipulator, or modal dialog
    CK(!should_clear_depth_drag(false, false, true, true, true));
    CK(!should_clear_depth_drag(true, true, false, false, false));
    CK(should_clear_depth_drag(true, false, false, false, false));
    CK(should_clear_depth_drag(true, true, true, false, false));
    CK(should_clear_depth_drag(true, true, false, true, false));
    CK(should_clear_depth_drag(true, true, false, false, true));

    // CORE-04: h_OnMouseUp passes check_button=false so physical LBUTTON release does NOT cancel drag before
    // CommitEditHistory, while modal / input_disabled / active manipulator STILL cancel drag safely.
    CK(!should_clear_depth_drag(true, false, false, false, false, false));
    CK(should_clear_depth_drag(true, false, true, false, false, false));
    CK(should_clear_depth_drag(true, false, false, true, false, false));
    CK(should_clear_depth_drag(true, false, false, false, true, false));

    // CORE-04: deferred commit triggers only when dragging && moved && button released with no modal/manipulator/lock.
    CK(should_defer_commit_on_button_up(true, true, false, false, false, false));
    CK(!should_defer_commit_on_button_up(false, true, false, false, false, false));
    CK(!should_defer_commit_on_button_up(true, false, false, false, false, false));
    CK(!should_defer_commit_on_button_up(true, true, true, false, false, false));
    CK(!should_defer_commit_on_button_up(true, true, false, true, false, false));
    CK(!should_defer_commit_on_button_up(true, true, false, false, true, false));
    CK(!should_defer_commit_on_button_up(true, true, false, false, false, true));

    // CORE-04: left-handed SM_SWAPBUTTON mapping (VK_LBUTTON=0x01, VK_RBUTTON=0x02)
    CK(primary_mouse_button_vk(false) == 0x01);
    CK(primary_mouse_button_vk(true) == 0x02);
}

int main()
{
    test_eligibility();
    test_spine_distance_and_normal();
    test_limits_and_mirror();
    test_drag_and_tracker();
    test_cube_geometry_and_colors();
    test_cube_metrics_and_hit_consistency();
    test_input_guards_and_capture_loss();
    if (g_fail) {
        fprintf(stderr, "editor_depth_tests: %d FAILED\n", g_fail);
        return 1;
    }
    printf("editor_depth_tests: all passed\n");
    return 0;
}
