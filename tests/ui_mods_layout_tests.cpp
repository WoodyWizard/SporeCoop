// Host unit tests for Cosmic Glass F9 "Mods" Tab pure layout geometry, 6-tab responsive header
// width verification across 7 resolutions x 5 locales, filtering/paging/selection state machine,
// 32-bit memory/LAA severity formatting, badges/peers/tooltips, and LockedClickController
// stale-click protection (BUG-2234).
#define COOP_UI_PURE_HELPERS_ONLY
#include "coop_ui.h"
#undef COOP_UI_PURE_HELPERS_ONLY
#include "ui_mods_layout.h"

#include <array>
#include <cstdio>
#include <deque>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

static int g_fail = 0;
#define CHECK(c)                                                                \
    do {                                                                        \
        if (!(c)) {                                                             \
            std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);          \
            g_fail++;                                                           \
        }                                                                       \
    } while (0)

#define CHECK_MSG(c, fmt, ...)                                                  \
    do {                                                                        \
        if (!(c)) {                                                             \
            std::printf("  FAIL %s:%d: " fmt "\n", __FILE__, __LINE__,          \
                        ##__VA_ARGS__);                                         \
            g_fail++;                                                           \
        }                                                                       \
    } while (0)

namespace {

using namespace coop_ui::mods_layout;

struct LocalePack {
    const char* code;
    int header_pad;
    int body_pad;
    std::array<std::string, kFilterCount> filters;
    std::array<std::string, kFilterCount> filters_issues;
    ModsButtonCaptions caps;
    std::array<std::string, kHeaderTabCount> header_plain;
    std::array<std::string, kHeaderTabCount> header_badge;
    std::array<std::string, kHeaderTabCount> header_alert;
    std::array<std::string, kHeaderTabCount> header_race;
};

static const std::array<LocalePack, 5>& locale_packs()
{
    // Code P2-7: test the EXACT shipped captions ("Co-op SDK", "< Lobby", "Кооп SDK", "联机 SDK",
    // "Issues (1)", "Mods (1!)", "Проверка: Предупр.") across all resolutions and all 5 locales.
    static const std::array<LocalePack, 5> kPacks = {{
        {
            "EN", 52, 50,
            {"All", "Co-op SDK", "Packages", "External", "Issues"},
            {"All", "Co-op SDK", "Packages", "External", "Issues (1)"},
            {"< Lobby", "Search:", "Disabled", "Policy: Warn", "Rescan", "Copy", "Folder", "<", ">", "< 0 / 50 >", "Options"},
            {"Lobby", "Creations", "Mods", "Settings (12)", "Rivals", "Space"},
            {"Lobby", "Creations", "Mods (9)", "Settings (12)", "Rivals", "Space"},
            {"Lobby", "Creations", "Mods (1!)", "Settings (12)", "Rivals", "Space"},
            {"Lobby", "Creations", "Mods (9)", "Settings (12)", "Race", "Space"},
        },
        {
            "RU", 56, 52,
            {"Все", "Кооп SDK", "Пакеты", "Внешние", "Проблемы"},
            {"Все", "Кооп SDK", "Пакеты", "Внешние", "Проблемы (1)"},
            {"< Лобби", "Поиск:", "Откл.", "Проверка: Предупр.", "Обновить", "Копировать", "Папка", "<", ">", "< 0 / 50 >", "< Список"},
            {"Лобби", "Творения", "Моды", "Настройки (12)", "Соперники", "Космос"},
            {"Лобби", "Творения", "Моды (9)", "Настройки (12)", "Соперники", "Космос"},
            {"Лобби", "Творения", "Моды (1!)", "Настройки (12)", "Соперники", "Космос"},
            {"Лобби", "Творения", "Моды (9)", "Настройки (12)", "Гонка", "Космос"},
        },
        {
            "HU", 56, 52,
            {"Összes", "Co-op SDK", "Csomagok", "Külső", "Hibák"},
            {"Összes", "Co-op SDK", "Csomagok", "Külső", "Hibák (1)"},
            {"< Lobbi", "Keresés:", "Kikapcs.", "Mód: Figyelmez.", "Frissítés", "Másolás", "Mappa", "<", ">", "< 0 / 50 >", "Részletek"},
            {"Lobbi", "Alkotások", "Modok", "Beállítások (12)", "Riválisok", "Űr"},
            {"Lobbi", "Alkotások", "Modok (9)", "Beállítások (12)", "Riválisok", "Űr"},
            {"Lobbi", "Alkotások", "Modok (1!)", "Beállítások (12)", "Riválisok", "Űr"},
            {"Lobbi", "Alkotások", "Modok (9)", "Beállítások (12)", "Verseny", "Űr"},
        },
        {
            "ES", 56, 52,
            {"Todos", "Co-op SDK", "Paquetes", "Externos", "Problemas"},
            {"Todos", "Co-op SDK", "Paquetes", "Externos", "Problemas (1)"},
            {"< Volver", "Buscar:", "Desact.", "Política: Estricta", "Reescanear", "Copiar", "Carpeta", "<", ">", "< 0 / 50 >", "Opciones"},
            {"Sala", "Creaciones", "Mods", "Ajustes (12)", "Rivales", "Espacio"},
            {"Sala", "Creaciones", "Mods (9)", "Ajustes (12)", "Rivales", "Espacio"},
            {"Sala", "Creaciones", "Mods (1!)", "Ajustes (12)", "Rivales", "Espacio"},
            {"Sala", "Creaciones", "Mods (9)", "Ajustes (12)", "Carrera", "Espacio"},
        },
        {
            "ZH", 56, 52,
            {"全部", "联机 SDK", "资源包", "外部", "问题"},
            {"全部", "联机 SDK", "资源包", "外部", "问题 (1)"},
            {"< 返回大厅", "搜索:", "已禁用", "策略: 警告", "重新扫描", "复制", "目录", "<", ">", "< 0 / 50 >", "< 列表"},
            {"大厅", "作品库", "模组", "设置 (12)", "对手", "太空阶段"},
            {"大厅", "作品库", "模组 (9)", "设置 (12)", "对手", "太空阶段"},
            {"大厅", "作品库", "模组 (1!)", "设置 (12)", "对手", "太空阶段"},
            {"大厅", "作品库", "模组 (9)", "设置 (12)", "竞速", "太空阶段"},
        },
    }};
    return kPacks;
}

struct NamedRect {
    std::string name;
    Rect r;
};

static void assert_no_pairwise_overlap(const std::vector<NamedRect>& items, const char* ctx)
{
    for (size_t i = 0; i < items.size(); ++i) {
        CHECK_MSG(rect_valid(items[i].r), "%s: invalid rect %s (%.1f,%.1f)-(%.1f,%.1f)",
                  ctx, items[i].name.c_str(), items[i].r.x1, items[i].r.y1, items[i].r.x2, items[i].r.y2);
        for (size_t j = i + 1; j < items.size(); ++j) {
            CHECK_MSG(!rects_overlap(items[i].r, items[j].r),
                      "%s: overlap between %s (%.1f,%.1f)-(%.1f,%.1f) and %s (%.1f,%.1f)-(%.1f,%.1f)",
                      ctx, items[i].name.c_str(), items[i].r.x1, items[i].r.y1, items[i].r.x2, items[i].r.y2,
                      items[j].name.c_str(), items[j].r.x1, items[j].r.y1, items[j].r.x2, items[j].r.y2);
        }
    }
}

static void test_geometry_primitives_calibration()
{
    std::printf("geometry primitives: positive & negative calibration\n");
    Rect a{10.f, 10.f, 100.f, 40.f};
    Rect b{90.f, 20.f, 150.f, 50.f};
    Rect c{100.f, 10.f, 180.f, 40.f};
    Rect outer{0.f, 0.f, 200.f, 100.f};
    Rect overflow{180.f, 10.f, 205.f, 40.f};

    CHECK(rects_overlap(a, b));
    CHECK(!rects_overlap(a, c)); // touching edge is not overlap
    CHECK(rect_inside(a, outer));
    CHECK(!rect_inside(overflow, outer));
    CHECK(button_fits_caption({0.f, 0.f, 100.f, 30.f}, "Mods"));
    CHECK(!button_fits_caption({0.f, 0.f, 70.f, 30.f}, "Settings (12)"));
}

static void test_compute_mods_layout_all_resolutions_and_locales()
{
    std::printf("compute_mods_layout: 8 resolutions x 5 locales bounds, overlaps, BUTTON_PAD=46, and compact inspector\n");

    const std::pair<int, int> kRes[] = {
        {800, 600}, {1024, 768}, {1280, 720}, {960, 640},
        {1440, 1080}, {1920, 1080}, {2560, 1440}, {3840, 2160},
    };

    for (const auto& res : kRes) {
        const ui_layout::ShellMetrics sh = ui_layout::compute_shell(res.first, res.second);
        const bool expect_two_col = (sh.body.w() >= 900.f && sh.body.h() >= 450.f);
        for (const auto& lp : locale_packs()) {
            const std::array<std::string, kFilterCount>* fsets[2] = {&lp.filters, &lp.filters_issues};
            for (int fmode = 0; fmode < 2; ++fmode) {
                const auto& flist = *fsets[fmode];
                for (int comp_insp = 0; comp_insp <= (expect_two_col ? 0 : 1); ++comp_insp) {
                    char ctx[128];
                    std::snprintf(ctx, sizeof(ctx), "%dx%d/%s/f%d/ci%d",
                                  res.first, res.second, lp.code, fmode, comp_insp);

                    const ModsLayout lo = compute_mods_layout(
                        sh, flist, lp.body_pad, lp.caps, kMaxDetailPeers, kMaxDescLines, true, comp_insp != 0);
                    CHECK_MSG(lo.row_count >= kMinRows && lo.row_count <= kMaxRows,
                              "%s: row_count=%d out of [%d,%d]", ctx, lo.row_count, kMinRows, kMaxRows);
                    CHECK_MSG(lo.two_col == expect_two_col, "%s: two_col mismatch", ctx);
                    CHECK_MSG(lo.compact_inspector == (!expect_two_col && comp_insp != 0),
                              "%s: compact_inspector flag mismatch", ctx);

                    // Visual P0-2: 1280x720 MUST render full two-column inspector (not compact fallback).
                    if (res.first == 1280 && res.second == 720) {
                        CHECK_MSG(lo.two_col, "%s: 1280x720 must enable two-column Mods Inspector", ctx);
                        if (fmode == 0 && std::string(lp.code) == "EN")
                            CHECK_MSG(!lo.toolbar_two_rows, "%s: 1280x720 EN toolbar must stay 1-row", ctx);
                    }
                    // Visual P2-5: narrow 2-row toolbar MUST left-align filter pills with Back button.
                    if (lo.toolbar_two_rows) {
                        CHECK_MSG(std::fabs(lo.filter_pills[0].x1 - lo.back_btn.x1) < 0.5f,
                                  "%s: row-2 filter pills must left-align with back_btn", ctx);
                    }

                    // Top-level structural regions inside sh.body
                    std::vector<NamedRect> top_siblings;
                    top_siblings.push_back({"back_btn", lo.back_btn});
                    top_siblings.push_back({"search_lbl", lo.search_lbl});
                    top_siblings.push_back({"search_box", lo.search_box});
                    for (int i = 0; i < kFilterCount; ++i)
                        top_siblings.push_back({"filter_pill_" + std::to_string(i), lo.filter_pills[i]});
                    if (!lo.compact_inspector)
                        top_siblings.push_back({"list_area", lo.list_area});
                    top_siblings.push_back({"detail_card", lo.detail_card});
                    top_siblings.push_back({"mem_lbl", lo.mem_lbl});
                    top_siblings.push_back({"policy_btn", lo.policy_btn});
                    top_siblings.push_back({"rescan_btn", lo.rescan_btn});
                    top_siblings.push_back({"copy_btn", lo.copy_btn});
                    top_siblings.push_back({"folder_btn", lo.folder_btn});
                    top_siblings.push_back({"prev_btn", lo.prev_btn});
                    top_siblings.push_back({"page_lbl", lo.page_lbl});
                    top_siblings.push_back({"next_btn", lo.next_btn});

                    for (const auto& nr : top_siblings)
                        CHECK_MSG(rect_inside(nr.r, sh.body), "%s: %s outside sh.body", ctx, nr.name.c_str());
                    assert_no_pairwise_overlap(top_siblings, ctx);

                    // Wide vs compact geometry contracts
                    if (lo.two_col) {
                        CHECK_MSG(lo.list_area.x2 + 11.5f <= lo.detail_card.x1, "%s: wide column gap < 12", ctx);
                        const float total_cols = lo.list_area.w() + lo.detail_card.w();
                        const float left_ratio = lo.list_area.w() / total_cols;
                        CHECK_MSG(left_ratio >= 0.55f && left_ratio <= 0.61f,
                                  "%s: unexpected wide split ratio %.3f", ctx, left_ratio);
                    } else if (!lo.compact_inspector) {
                        CHECK_MSG(lo.list_area.y2 < lo.detail_card.y1, "%s: compact detail must sit below list", ctx);
                        CHECK_MSG(lo.detail_card.h() >= 54.f, "%s: compact detail bar < 54px (Visual P1-3)", ctx);
                        CHECK_MSG(std::fabs(lo.list_area.w() - lo.detail_card.w()) < 1.f,
                                  "%s: compact list and detail bar should align full width", ctx);
                        CHECK_MSG(rect_inside(lo.compact_opts_btn, lo.detail_card),
                                  "%s: compact_opts_btn outside detail_card", ctx);
                        CHECK_MSG(button_fits_caption(lo.compact_opts_btn, lp.caps.options, kButtonPad),
                                  "%s: compact_opts_btn clips '%s'", ctx, lp.caps.options.c_str());
                    }

                    // Empty-state 2-line rects strictly inside list_area and disjoint (Visual P0-4)
                    if (!lo.compact_inspector) {
                        CHECK_MSG(rect_inside(lo.empty_title, lo.list_area), "%s: empty_title outside list_area", ctx);
                        CHECK_MSG(rect_inside(lo.empty_sub, lo.list_area), "%s: empty_sub outside list_area", ctx);
                        CHECK_MSG(!rects_overlap(lo.empty_title, lo.empty_sub), "%s: empty_title/sub overlap", ctx);
                    }

                    // Collect ALL leaf interactive/text controls across the entire page and verify zero overlaps
                    std::vector<NamedRect> leaf_controls;
                    leaf_controls.push_back({"back_btn", lo.back_btn});
                    leaf_controls.push_back({"search_lbl", lo.search_lbl});
                    leaf_controls.push_back({"search_box", lo.search_box});
                    for (int i = 0; i < kFilterCount; ++i)
                        leaf_controls.push_back({"filter_pill_" + std::to_string(i), lo.filter_pills[i]});
                    leaf_controls.push_back({"mem_lbl", lo.mem_lbl});
                    leaf_controls.push_back({"policy_btn", lo.policy_btn});
                    leaf_controls.push_back({"rescan_btn", lo.rescan_btn});
                    leaf_controls.push_back({"copy_btn", lo.copy_btn});
                    leaf_controls.push_back({"folder_btn", lo.folder_btn});
                    leaf_controls.push_back({"prev_btn", lo.prev_btn});
                    leaf_controls.push_back({"page_lbl", lo.page_lbl});
                    leaf_controls.push_back({"next_btn", lo.next_btn});

                    // List rows (when not hidden by compact inspector): strictly inside list_area,
                    // zero overlap, uniform action_btn width, and row_act_h <= 28.f (Visual P1-1!)
                    if (!lo.compact_inspector) {
                        std::vector<NamedRect> row_bgs;
                        const float first_act_w = lo.rows[0].action_btn.w();
                        for (int i = 0; i < lo.row_count; ++i) {
                            const auto& rr = lo.rows[i];
                            CHECK_MSG(rect_inside(rr.row_bg, lo.list_area), "%s: row_bg[%d] outside list_area", ctx, i);
                            CHECK_MSG(rect_inside(rr.name_lbl, rr.row_bg), "%s: name_lbl[%d] outside row_bg", ctx, i);
                            CHECK_MSG(rect_inside(rr.badge_lbl, rr.row_bg), "%s: badge_lbl[%d] outside row_bg", ctx, i);
                            CHECK_MSG(rect_inside(rr.action_btn, rr.row_bg), "%s: action_btn[%d] outside row_bg", ctx, i);
                            CHECK_MSG(rr.action_btn.h() <= 28.01f && rr.action_btn.h() >= 22.f,
                                      "%s: action_btn[%d] height %.1f must be in [22, 28] (Visual P1-1)",
                                      ctx, i, rr.action_btn.h());
                            CHECK_MSG(std::fabs(rr.action_btn.w() - first_act_w) < 0.01f,
                                      "%s: non-uniform action_btn width at row %d", ctx, i);
                            CHECK_MSG(button_fits_caption(rr.action_btn, lp.caps.row_action, kButtonPad),
                                      "%s: action_btn[%d] clips '%s'", ctx, i, lp.caps.row_action.c_str());

                            // Right-aligned row badge strictly stays inside badge_lbl and flushes to badge_lbl.x2 (Visual P1-7)
                            const Rect rb = align_right_label_rect(rr.badge_lbl, "Mismatch");
                            CHECK_MSG(rect_inside(rb, rr.badge_lbl) && std::fabs(rb.x2 - rr.badge_lbl.x2) < 0.01f,
                                      "%s: right-aligned badge[%d] invalid", ctx, i);

                            row_bgs.push_back({"row_bg_" + std::to_string(i), rr.row_bg});
                            leaf_controls.push_back({"name_" + std::to_string(i), rr.name_lbl});
                            leaf_controls.push_back({"badge_" + std::to_string(i), rr.badge_lbl});
                            leaf_controls.push_back({"act_" + std::to_string(i), rr.action_btn});
                        }
                        assert_no_pairwise_overlap(row_bgs, ctx);
                    }

                    // Inspector / Detail panel children strictly inside detail_card
                    std::vector<NamedRect> detail_items;
                    detail_items.push_back({"detail_title", lo.detail_title});
                    detail_items.push_back({"detail_meta", lo.detail_meta});
                    if (!lo.two_col)
                        detail_items.push_back({"compact_opts_btn", lo.compact_opts_btn});
                    if (lo.two_col || lo.compact_inspector) {
                        for (int li = 0; li < lo.detail_desc_count; ++li)
                            detail_items.push_back({"detail_desc_" + std::to_string(li), lo.detail_desc_lines[li]});
                        detail_items.push_back({"detail_meta_sub", lo.detail_meta_sub});
                        if (lo.two_col)
                            detail_items.push_back({"detail_peers_hdr", lo.detail_peers_hdr});
                        for (int p = 0; p < lo.detail_peer_count; ++p)
                            detail_items.push_back({"detail_peer_" + std::to_string(p), lo.detail_peers[p]});
                        detail_items.push_back({"detail_opts_div", lo.detail_opts_div});
                        detail_items.push_back({"detail_opts_hdr", lo.detail_opts_hdr});
                        detail_items.push_back({"detail_opt_prev", lo.detail_opt_prev});
                        detail_items.push_back({"detail_opt_page", lo.detail_opt_page});
                        detail_items.push_back({"detail_opt_next", lo.detail_opt_next});
                        CHECK_MSG(button_fits_caption(lo.detail_opt_prev, "<", 6.f), "%s: detail_opt_prev clips '<'", ctx);
                        CHECK_MSG(button_fits_caption(lo.detail_opt_next, ">", 6.f), "%s: detail_opt_next clips '>'", ctx);
                        for (int k = 0; k < kMaxDetailOpts; ++k) {
                            detail_items.push_back({"detail_opt_lbl_" + std::to_string(k), lo.detail_opt_lbl[k]});
                            detail_items.push_back({"detail_opt_btn_" + std::to_string(k), lo.detail_opt_btn[k]});
                            CHECK_MSG(lo.detail_opt_btn[k].h() <= 28.01f && lo.detail_opt_btn[k].h() >= 20.f,
                                      "%s: detail_opt_btn[%d] height %.1f must be in [20, 28]",
                                      ctx, k, lo.detail_opt_btn[k].h());
                            CHECK_MSG(button_fits_caption(lo.detail_opt_btn[k], lp.caps.opt_action, kButtonPad),
                                      "%s: detail_opt_btn[%d] clips '%s'", ctx, k, lp.caps.opt_action.c_str());
                        }
                    }
                    for (const auto& di : detail_items) {
                        CHECK_MSG(rect_inside(di.r, lo.detail_card), "%s: %s outside detail_card", ctx, di.name.c_str());
                        leaf_controls.push_back(di);
                    }
                    assert_no_pairwise_overlap(leaf_controls, ctx);

                    // Every button caption fits with BUTTON_PAD = 46 across all 5 locales
                    CHECK_MSG(button_fits_caption(lo.back_btn, lp.caps.back, kButtonPad),
                              "%s: back_btn clips '%s'", ctx, lp.caps.back.c_str());
                    for (int i = 0; i < kFilterCount; ++i) {
                        CHECK_MSG(button_fits_caption(lo.filter_pills[i], flist[i], kButtonPad),
                                  "%s: filter_pill[%d] clips '%s' (need=%.1f, w=%.1f)",
                                  ctx, i, flist[i].c_str(), caption_width(flist[i]) + kButtonPad,
                                  lo.filter_pills[i].w());
                    }
                    CHECK_MSG(button_fits_caption(lo.policy_btn, lp.caps.policy, kButtonPad),
                              "%s: policy_btn clips '%s'", ctx, lp.caps.policy.c_str());
                    CHECK_MSG(button_fits_caption(lo.rescan_btn, lp.caps.rescan, kButtonPad),
                              "%s: rescan_btn clips '%s'", ctx, lp.caps.rescan.c_str());
                    CHECK_MSG(button_fits_caption(lo.copy_btn, lp.caps.copy, kButtonPad),
                              "%s: copy_btn clips '%s'", ctx, lp.caps.copy.c_str());
                    CHECK_MSG(button_fits_caption(lo.folder_btn, lp.caps.folder, kButtonPad),
                              "%s: folder_btn clips '%s'", ctx, lp.caps.folder.c_str());
                    CHECK_MSG(button_fits_caption(lo.prev_btn, lp.caps.prev, kButtonPad),
                              "%s: prev_btn clips '%s'", ctx, lp.caps.prev.c_str());
                    CHECK_MSG(button_fits_caption(lo.next_btn, lp.caps.next, kButtonPad),
                              "%s: next_btn clips '%s'", ctx, lp.caps.next.c_str());

                    // Memory health label fits the worst-case non-LAA warning string without clipping
                    const std::string worst_mem = format_mem_health(make_mem_health(1638, 2048, 410, 180, false));
                    CHECK_MSG(text_width(worst_mem) <= lo.mem_lbl.w() + 0.01f,
                              "%s: mem_lbl (w=%.1f) too narrow for '%s' (need=%.1f)",
                              ctx, lo.mem_lbl.w(), worst_mem.c_str(), text_width(worst_mem));

                    // VIS-B-14: compact 800x600 inspector option buttons MUST stay >= 26 px tall (no 23 px squish).
                    if (res.first == 800 && res.second == 600 && lo.compact_inspector) {
                        for (int k = 0; k < kMaxDetailOpts; ++k) {
                            CHECK_MSG(lo.detail_opt_btn[k].h() >= 26.f,
                                      "%s: compact inspector option[%d] height %.1f < 26 px",
                                      ctx, k, lo.detail_opt_btn[k].h());
                        }
                    }
                }
            }
        }
    }

    // VIS-B-17: opening/closing compact Inspector at 800x600 MUST preserve row_count (stable background pagination!)
    {
        const auto sh800 = ui_layout::compute_shell(800, 600);
        const auto& en = locale_packs()[0];
        const auto lo_list = compute_mods_layout(sh800, en.filters, en.body_pad, en.caps, 1, 3, true, false);
        const auto lo_insp = compute_mods_layout(sh800, en.filters, en.body_pad, en.caps, 1, 3, true, true);
        CHECK(!lo_list.two_col && !lo_insp.two_col);
        CHECK_MSG(lo_list.row_count == lo_insp.row_count,
                  "800x600 compact row_count drifted on inspector open (%d vs %d)",
                  lo_list.row_count, lo_insp.row_count);
    }

    // P0-6 / VIS-B-10: toggle-only option pill width MUST be strictly narrower than "Change"/"Изменить" width!
    {
        const auto sh720 = ui_layout::compute_shell(1280, 720);
        const auto& ru = locale_packs()[1];
        auto caps_toggle = ru.caps;
        caps_toggle.opt_action = "Выкл";
        auto caps_change = ru.caps;
        caps_change.opt_action = "Изменить";
        const auto lo_tog = compute_mods_layout(sh720, ru.filters, ru.body_pad, caps_toggle, 1, 3, true, false);
        const auto lo_chg = compute_mods_layout(sh720, ru.filters, ru.body_pad, caps_change, 1, 3, true, false);
        CHECK_MSG(lo_tog.detail_opt_btn[0].w() < lo_chg.detail_opt_btn[0].w() - 25.f,
                  "toggle option width (%.1f) must be much narrower than Change width (%.1f)",
                  lo_tog.detail_opt_btn[0].w(), lo_chg.detail_opt_btn[0].w());
        CHECK_MSG(lo_tog.detail_opt_lbl[0].w() > lo_chg.detail_opt_lbl[0].w() + 25.f,
                  "toggle option label room (%.1f) must expand over Change (%.1f)",
                  lo_tog.detail_opt_lbl[0].w(), lo_chg.detail_opt_lbl[0].w());
    }

    // Verify 3-arg default call signature compiles and yields valid layout, and dynamic peer height shrinks chasm
    {
        const auto sh = ui_layout::compute_shell(1440, 1080);
        const auto lo4 = compute_mods_layout(sh, {"All", "Co-op SDK", "Packages", "External", "Issues"}, 52);
        const auto lo1 = compute_mods_layout(sh, {"All", "Co-op SDK", "Packages", "External", "Issues"}, 52, {}, 1, 3, true);
        CHECK(lo4.two_col && !lo4.toolbar_two_rows && !lo4.footer_split);
        CHECK(lo4.row_count == kMaxRows);
        CHECK(lo1.detail_opts_hdr.y1 < lo4.detail_opts_hdr.y1 - 60.f); // Visual P2-2: dynamic peer rows eliminate dead chasm
        CHECK(rect_inside(lo4.detail_card, sh.body));
        CHECK(rect_inside(lo4.list_area, sh.body));
    }
}

static void test_verify_header_tabs_fit_all_resolutions_and_locales()
{
    std::printf("verify_header_tabs_fit: 7 resolutions x 5 locales x (Mods, Mods (9), Mods (1!), Race)\n");

    const std::pair<int, int> kRes[] = {
        {800, 600}, {1024, 768}, {1280, 720}, {1440, 1080},
        {1920, 1080}, {2560, 1440}, {3840, 2160},
    };

    for (const auto& res : kRes) {
        const auto sh = ui_layout::compute_shell(res.first, res.second);
        for (const auto& lp : locale_packs()) {
            const std::pair<const char*, const std::array<std::string, kHeaderTabCount>*> variants[] = {
                {"plain", &lp.header_plain},
                {"badge", &lp.header_badge},
                {"alert", &lp.header_alert},
                {"race",  &lp.header_race},
            };
            for (const auto& v : variants) {
                const auto r = verify_header_tabs_fit(sh, *v.second, lp.header_pad);
                CHECK_MSG(r.ok, "%dx%d/%s/%s failed: %s",
                          res.first, res.second, lp.code, v.first, r.failure_reason.c_str());
                if (sh.compact)
                    CHECK(!r.tab_visible[0]); // Lobby hidden in compact mode
                else
                    CHECK(r.tab_visible[0]);  // All 6 tabs visible in wide mode
                // From 1024x768 upward, full captions (including both Mods (9) and Settings (12)) fit without fallback!
                if (res.first >= 1024) {
                    CHECK_MSG(!r.used_compact_caption, "%dx%d/%s/%s unexpectedly dropped badge suffix",
                              res.first, res.second, lp.code, v.first);
                    CHECK_MSG(!r.used_tight_spacing, "%dx%d/%s/%s unexpectedly needed tight spacing",
                              res.first, res.second, lp.code, v.first);
                }
                if (res.first >= 1280) {
                    CHECK_MSG(r.subtitle_visible, "%dx%d/%s/%s subtitle should stay visible",
                              res.first, res.second, lp.code, v.first);
                }
                for (int i = 0; i < kHeaderTabCount; ++i) {
                    if (!r.tab_visible[i])
                        continue;
                    CHECK(rect_inside(r.tab_rects[i], sh.header));
                    CHECK(button_fits_caption(r.tab_rects[i], r.effective_captions[i], kButtonPad));
                }
            }
        }
    }

    // Negative calibration: disabling compact fallback on 800x600 RU with both Settings (12) + Mods (9) MUST report failure,
    // and absurdly oversized captions MUST fail even with fallback enabled.
    {
        const auto sh800 = ui_layout::compute_shell(800, 600);
        const auto& ru = locale_packs()[1];
        const auto strict_fail = verify_header_tabs_fit(sh800, ru.header_badge, ru.header_pad,
                                                        {true, true, true, true, true, true},
                                                        /*allow_compact_fallback=*/false);
        CHECK(!strict_fail.ok);
        CHECK(!strict_fail.failure_reason.empty());

        const auto fallback_ok = verify_header_tabs_fit(sh800, ru.header_badge, ru.header_pad,
                                                        {true, true, true, true, true, true},
                                                        /*allow_compact_fallback=*/true);
        CHECK(fallback_ok.ok);
        CHECK(fallback_ok.used_compact_caption);
        // Mods (9) badge is preserved even at 800x600 RU when Settings (12) drops its count suffix!
        CHECK(fallback_ok.effective_captions[2] == "Моды (9)");
        CHECK(fallback_ok.effective_captions[3] == "Настройки");

        const std::array<std::string, kHeaderTabCount> huge = {
            "Lobby", "ExtremelyLongTabCaptionAlpha", "ExtremelyLongTabCaptionBeta",
            "ExtremelyLongTabCaptionGamma", "ExtremelyLongTabCaptionDelta", "ExtremelyLongTabCaptionOmega"
        };
        const auto impossible = verify_header_tabs_fit(sh800, huge, 52, {true, true, true, true, true, true}, true);
        CHECK(!impossible.ok);
        CHECK(!impossible.failure_reason.empty());
    }
}

static std::vector<ModUiEntry> make_sample_mods()
{
    std::vector<ModUiEntry> out;

    ModUiEntry sdk_ok;
    sdk_ok.id = "woody.shared_radar";
    sdk_ok.name = "Shared Radar";
    sdk_ok.version = "1.2.0";
    sdk_ok.author = "WoodyWizard";
    sdk_ok.description = "Shows ally beacons across Space star systems.";
    sdk_ok.kind = kModKindSdk;
    sdk_ok.tier = kTierRequired;
    sdk_ok.status = ModRowStatus::Active;
    sdk_ok.enabled = true;
    sdk_ok.toggleable = true;
    sdk_ok.hash_short = "a1b2c3d4";
    sdk_ok.peers = {{"Host", kPeerOk, "Host: OK"}, {"Bob", kPeerOk, "Bob: OK"}};
    sdk_ok.options = {
        {"show_beacons", "Show Beacons", "Draw ally radar beacons", kOptToggle, 1, 0, 1, {}, false, true},
        {"ping_style", "Ping Style", "Beacon visual style", kOptChoice, 1, 0, 2, {"Pulse", "Ring", "Icon"}, true, true},
        {"range_pc", "Range (pc)", "Maximum detection radius", kOptIntRange, 15, 5, 40, {}, true, true},
    };
    out.push_back(sdk_ok);

    ModUiEntry sdk_conflict;
    sdk_conflict.id = "luci.spainter_weather";
    sdk_conflict.name = "Spainter Weather";
    sdk_conflict.version = "0.9.4";
    sdk_conflict.author = "Luci";
    sdk_conflict.description = "Volumetric clouds and dynamic planet storms.";
    sdk_conflict.kind = kModKindSdk;
    sdk_conflict.tier = kTierRequired;
    sdk_conflict.status = ModRowStatus::Mismatch;
    sdk_conflict.enabled = true;
    sdk_conflict.conflict_reason = "Bob is missing v0.9.4";
    sdk_conflict.claims = {"planet.weather"};
    sdk_conflict.peers = {{"Host", kPeerOk, "Host: OK"}, {"Bob", kPeerMissing, "Bob: Missing v0.9.4"}};
    out.push_back(sdk_conflict);

    ModUiEntry pkg_bp2;
    pkg_bp2.id = "pkg.bp2_data";
    pkg_bp2.name = "BP2_Data.package";
    pkg_bp2.version = "1.0";
    pkg_bp2.author = "Maxis";
    pkg_bp2.description = "Dr Pepper Bot Parts content pack.";
    pkg_bp2.kind = kModKindPackage;
    pkg_bp2.tier = kTierRequired;
    pkg_bp2.status = ModRowStatus::RestartRequired;
    pkg_bp2.enabled = false;
    pkg_bp2.restart_needed = true;
    pkg_bp2.hash_short = "deadbeef";
    pkg_bp2.path_hint = "DataEP1/BP2_Data.package";
    out.push_back(pkg_bp2);

    ModUiEntry ext_ribo;
    ext_ribo.id = "ext.ribosome";
    ext_ribo.name = "Ribosome Loader";
    ext_ribo.version = "0.1.3";
    ext_ribo.author = "NoahBPeterson";
    ext_ribo.description = "Luau script extender and graphics layers (version.dll).";
    ext_ribo.kind = kModKindExternal;
    ext_ribo.tier = kTierClientOnly;
    ext_ribo.status = ModRowStatus::ExternalInfo;
    ext_ribo.enabled = true;
    ext_ribo.toggleable = false;
    ext_ribo.path_hint = "SporebinEP1/version.dll";
    out.push_back(ext_ribo);

    ModUiEntry sdk_ru;
    sdk_ru.id = "atlas.hd_textures";
    sdk_ru.name = "Текстуры Космоса";
    sdk_ru.version = "2.0";
    sdk_ru.author = "Атлас";
    sdk_ru.description = "Улучшенные текстуры планет и облаков.";
    sdk_ru.kind = kModKindPackage;
    sdk_ru.tier = kTierClientOnly;
    sdk_ru.status = ModRowStatus::ClientOnly;
    sdk_ru.enabled = true;
    out.push_back(sdk_ru);

    return out;
}

static void test_filtering_sorting_paging_and_view_state()
{
    std::printf("filtering, sorting, paging, wheel-paging, and ModsViewState selection\n");

    const auto mods = make_sample_mods();

    // Category filters
    CHECK(filter_entries(mods, ModFilterCat::All, "").size() == 5);
    auto sdk = filter_entries(mods, ModFilterCat::Sdk, "");
    CHECK(sdk.size() == 2 && sdk[0] == 0 && sdk[1] == 1);
    auto pkgs = filter_entries(mods, ModFilterCat::Packages, "");
    CHECK(pkgs.size() == 2 && pkgs[0] == 2 && pkgs[1] == 4);
    auto ext = filter_entries(mods, ModFilterCat::External, "");
    CHECK(ext.size() == 1 && ext[0] == 3);
    auto issues = filter_entries(mods, ModFilterCat::Issues, "");
    CHECK(issues.size() == 2 && issues[0] == 1 && issues[1] == 2); // Mismatch + RestartRequired

    // Case-insensitive search across name, id, author, description (ASCII & Cyrillic)
    auto q_name = filter_entries(mods, ModFilterCat::All, "RADAR");
    CHECK(q_name.size() == 1 && q_name[0] == 0);
    auto q_id = filter_entries(mods, ModFilterCat::All, "BP2_DATA");
    CHECK(q_id.size() == 1 && q_id[0] == 2);
    auto q_author = filter_entries(mods, ModFilterCat::All, "noahbpeterson");
    CHECK(q_author.size() == 1 && q_author[0] == 3);
    auto q_desc = filter_entries(mods, ModFilterCat::All, "VOLUMETRIC");
    CHECK(q_desc.size() == 1 && q_desc[0] == 1);
    auto q_cyr = filter_entries(mods, ModFilterCat::All, "текстуры космоса");
    CHECK(q_cyr.size() == 1 && q_cyr[0] == 4);
    auto q_cyr_author = filter_entries(mods, ModFilterCat::All, "АТЛАС");
    CHECK(q_cyr_author.size() == 1 && q_cyr_author[0] == 4);
    auto q_none = filter_entries(mods, ModFilterCat::All, "nonexistent_xyz");
    CHECK(q_none.empty());

    // Priority sort: Mismatch/Conflict/Error (0) -> other issues (1) -> SDK (2) -> Package (3) -> External (4)
    {
        auto idx = filter_entries(mods, ModFilterCat::All, "");
        sort_filtered_indices(mods, idx);
        CHECK(idx.size() == 5);
        CHECK(idx[0] == 1); // Mismatch
        CHECK(idx[1] == 2); // RestartRequired
        CHECK(idx[2] == 0); // SDK
        CHECK(idx[3] == 4); // Package
        CHECK(idx[4] == 3); // External
    }

    // Empty list, page_count, clamp_page, step_page, wheel-paging
    CHECK(page_count(0, 6) == 1);
    CHECK(page_count(6, 6) == 1);
    CHECK(page_count(7, 6) == 2);
    CHECK(page_count(18, 6) == 3);
    CHECK(page_count(19, 6) == 4);
    CHECK(page_count(10, 0) == 1);

    CHECK(clamp_page(-12, 19, 6) == 0);
    CHECK(clamp_page(0, 19, 6) == 0);
    CHECK(clamp_page(7, 19, 6) == 6);
    CHECK(clamp_page(18, 19, 6) == 18);
    CHECK(clamp_page(99, 19, 6) == 18);
    CHECK(clamp_page(6, 0, 6) == 0);

    CHECK(current_page_1based(0, 19, 6) == 1);
    CHECK(current_page_1based(6, 19, 6) == 2);
    CHECK(current_page_1based(18, 19, 6) == 4);

    // Wheel-paging: negative delta scrolls down (+1 page), positive scrolls up (-1 page)
    CHECK(apply_wheel_page(0, -120, 19, 6) == 6);
    CHECK(apply_wheel_page(6, -120, 19, 6) == 12);
    CHECK(apply_wheel_page(18, -120, 19, 6) == 18); // clamped at last page
    CHECK(apply_wheel_page(12, 120, 19, 6) == 6);
    CHECK(apply_wheel_page(0, 120, 19, 6) == 0);    // clamped at first page
    CHECK(apply_wheel_page(6, 0, 19, 6) == 6);      // zero delta = no-op
    CHECK(apply_wheel_page(6, -120, 0, 6) == 0);    // empty list

    // ModsViewState selection & reconciliation
    {
        ModsViewState st;
        auto sl0 = st.reconcile(mods, 2);
        CHECK(sl0.filtered.size() == 5 && sl0.visible_count == 2 && sl0.page == 1 && sl0.pages == 3);
        CHECK(sl0.selected_entry_idx == 0 && sl0.selected_visible_row == 0);
        CHECK(st.selected_id == "woody.shared_radar");

        // Select item on page 2, flip page, verify selection stays preserved
        st.select_id("pkg.bp2_data");
        st.wheel(-120, 5, 2);
        auto sl1 = st.reconcile(mods, 2);
        CHECK(sl1.first_idx == 2 && sl1.page == 2);
        CHECK(sl1.selected_entry_idx == 2 && sl1.selected_visible_row == 0);

        // Switching filter resets page to 0 and auto-selects first matching item when previous selection is filtered out
        st.set_filter(ModFilterCat::External);
        auto sl2 = st.reconcile(mods, 2);
        CHECK(sl2.first_idx == 0 && sl2.visible_count == 1);
        CHECK(sl2.selected_entry_idx == 3 && st.selected_id == "ext.ribosome");

        // Empty search result clears selection cleanly
        st.set_search("zzzz_no_match");
        auto sl3 = st.reconcile(mods, 2);
        CHECK(sl3.filtered.empty() && sl3.visible_count == 0);
        CHECK(sl3.selected_entry_idx == -1 && sl3.selected_visible_row == -1 && st.selected_id.empty());
    }
}

static void test_memory_badges_peers_options_and_tooltips()
{
    std::printf("memory/LAA thresholds, badges, peer matrix, options, copy modlist, and tooltips\n");

    // Memory severity thresholds:
    //   0=ok, 1=warn (<350 MB free or >80% used), 2=critical (<180 MB free or <64 MB largest block)
    {
        auto ok_laa = make_mem_health(1434, 4096, 2662, 1200, true);
        CHECK(ok_laa.severity == kMemOk);
        CHECK(mem_severity_color(ok_laa.severity) == SemanticColor::Green);
        const std::string s_ok = format_mem_health(ok_laa);
        CHECK(s_ok == "32-bit VA 1.4/4.0 GB [4GB OK]");
        CHECK(s_ok.find("\xE2\x80\x94") == std::string::npos);

        // Exact boundary 80.0% used + 350 MB free + 64 MB largest block -> still OK
        auto edge_ok = make_mem_health(1600, 2000, 350, 64, true);
        CHECK(edge_ok.severity == kMemOk);

        // >80% used -> warn
        auto warn_pct = make_mem_health(1601, 2000, 399, 256, true);
        CHECK(warn_pct.severity == kMemWarn);
        CHECK(mem_severity_color(warn_pct.severity) == SemanticColor::Amber);
        CHECK(format_mem_health(warn_pct).find("[LOW VA]") != std::string::npos);

        // <350 MB free (exact boundary 349 MB) -> warn
        auto warn_free = make_mem_health(1500, 4096, 349, 128, true);
        CHECK(warn_free.severity == kMemWarn);

        // No 4GB patch (2048 MB limit, 1.6 GB used, 400 MB free -> warn or ok, shows [NO 4GB PATCH!])
        auto no_laa = make_mem_health(1638, 2048, 410, 180, false);
        CHECK(no_laa.severity == kMemOk);
        CHECK(format_mem_health(no_laa) == "32-bit VA 1.6/2.0 GB [NO 4GB PATCH!]");

        // <180 MB free (179 MB) -> critical
        auto crit_free = make_mem_health(3917, 4096, 179, 100, true);
        CHECK(crit_free.severity == kMemCritical);
        CHECK(mem_severity_color(crit_free.severity) == SemanticColor::Red);
        CHECK(format_mem_health(crit_free).find("[CRITICAL VA!]") != std::string::npos);

        // <64 MB largest block (63 MB) -> critical even when total free_mb >= 350 (fragmentation!)
        auto crit_frag = make_mem_health(1500, 4096, 800, 63, true);
        CHECK(crit_frag.severity == kMemCritical);
    }

    // All 8 ModRowStatus badges, pre-join Active vs Synced/Pending (Visual P1-4), and semantic colors
    {
        ModUiEntry e;
        e.tier = kTierRequired;
        e.status = ModRowStatus::Active;
        // Pre-join / solo host with empty peers MUST display "Active" (never contradictory "Synced"!)
        CHECK(format_badge_text(e, false) == "Active" && format_badge_color(e, false) == SemanticColor::Green);
        CHECK(format_badge_text(e, true) == "Active" && format_badge_color(e, true) == SemanticColor::Green);
        // Pending peer manifest shows "Pending" in Blue
        e.peers = {{"Bob", kPeerPending, "Bob: Pending", ""}};
        CHECK(format_badge_text(e, true) == "Pending" && format_badge_color(e, true) == SemanticColor::Blue);
        // All peers verified OK in session -> Required mod shows "Synced" in Green
        e.peers = {{"Bob", kPeerOk, "Bob: OK", ""}};
        CHECK(format_badge_text(e, true) == "Synced" && format_badge_color(e, true) == SemanticColor::Green);
        // Optional mod with all peers OK still shows "Active" in Green
        e.tier = kTierOptional;
        CHECK(format_badge_text(e, true) == "Active" && format_badge_color(e, true) == SemanticColor::Green);

        e.status = ModRowStatus::Disabled;
        CHECK(format_badge_text(e) == "Disabled" && format_badge_color(e) == SemanticColor::Dim);
        e.status = ModRowStatus::ClientOnly;
        CHECK(format_badge_text(e) == "Client-Only" && format_badge_color(e) == SemanticColor::Gold);
        e.status = ModRowStatus::RestartRequired;
        CHECK(format_badge_text(e) == "Restart req." && format_badge_color(e) == SemanticColor::Amber);
        e.status = ModRowStatus::Mismatch;
        CHECK(format_badge_text(e) == "Mismatch" && format_badge_color(e) == SemanticColor::Red);
        e.status = ModRowStatus::Conflict;
        CHECK(format_badge_text(e) == "Conflict" && format_badge_color(e) == SemanticColor::Red);
        e.status = ModRowStatus::Error;
        CHECK(format_badge_text(e) == "Error" && format_badge_color(e) == SemanticColor::Red);
        e.status = ModRowStatus::ExternalInfo;
        CHECK(format_badge_text(e) == "External" && format_badge_color(e) == SemanticColor::Blue);

        CHECK(semantic_argb(SemanticColor::Green) == 0xFF8CF08Cu);
        CHECK(semantic_argb(SemanticColor::Gold) == 0xFFFFCC4Du);
        CHECK(semantic_argb(SemanticColor::Blue) == 0xFF7AD4FFu);
        CHECK(semantic_argb(SemanticColor::Red) == 0xFFFF7A6Au);
        CHECK(semantic_argb(SemanticColor::Amber) == 0xFFFF9A3Cu);
        CHECK(semantic_argb(SemanticColor::Dim) == 0xFF9DB8CCu);
    }

    // Peer formatting (EN + localized RU), compact detail color (Visual P1-3), options (Visual P1-9), copy modlist
    {
        CHECK(format_peer_entry({"Host", kPeerOk, "", ""}) == "Host: OK");
        CHECK(format_peer_entry({"Bob", kPeerMissing, "Missing v1.2", ""}) == "Bob: Missing v1.2");
        CHECK(format_peer_entry({"Bob", kPeerMissing, "Bob: Missing v1.2", ""}) == "Bob: Missing v1.2");

        // Visual P1-6: localized RU peer formatting strips English leakage even with legacy detail strings
        PeerLabels ru_peers;
        ru_peers.ok = "ОК";
        ru_peers.optional = "Клиент";
        ru_peers.missing = "Нет мода";
        ru_peers.extra = "Лишний";
        ru_peers.mismatch = "Расхожд.";
        ru_peers.hash_mismatch = "Разные файлы";
        ru_peers.pending = "Ожидание";
        CHECK(format_peer_entry({"Bob", kPeerOk, "Bob: OK", ""}, ru_peers) == "Bob: ОК");
        CHECK(format_peer_entry({"Bob", kPeerMissing, "Bob: Missing", ""}, ru_peers) == "Bob: Нет мода");
        CHECK(format_peer_entry({"Bob", kPeerMismatch, "Bob: Hash mismatch", "hash"}, ru_peers) == "Bob: Разные файлы");
        CHECK(format_peer_entry({"Bob", kPeerMismatch, "Bob: v2.0", "v2.0"}, ru_peers) == "Bob: Расхожд. (v2.0)");
        CHECK(format_peer_entry({"Bob", kPeerPending, "Bob: Pending", ""}, ru_peers) == "Bob: Ожидание");

        CHECK(peer_status_color(kPeerOk) == SemanticColor::Green);
        CHECK(peer_status_color(kPeerOptional) == SemanticColor::Gold);
        CHECK(peer_status_color(kPeerMissing) == SemanticColor::Red);
        CHECK(peer_status_color(kPeerMismatch) == SemanticColor::Red);
        CHECK(peer_status_color(kPeerPending) == SemanticColor::Blue);

        ModsSnapshot snap;
        snap.in_session = true;
        snap.entries = make_sample_mods();
        snap.mem = make_mem_health(1434, 4096, 2662, 1200, true);
        recompute_snapshot_counts(snap);
        CHECK(snap.total_sdk == 2);
        CHECK(snap.total_packages == 2);
        CHECK(snap.total_external == 1);
        CHECK(snap.issue_count == 2);
        CHECK(snap.mem.severity == kMemOk);

        // Visual P1-3: compact detail meta color reflects mismatch/OK/optional semantically
        CHECK(compact_detail_meta_color(snap.entries[0]) == SemanticColor::Green);
        CHECK(compact_detail_meta_color(snap.entries[1]) == SemanticColor::Red);
        CHECK(compact_detail_meta_color(snap.entries[2]) == SemanticColor::Amber);

        // Visual P1-9: kOptIntRange renders "< val / max >" stepper affordance
        const auto& opts = snap.entries[0].options;
        CHECK(format_option_value(opts[0]) == "On");
        CHECK(format_option_value(opts[1]) == "Ring");
        CHECK(format_option_value(opts[2]) == "< 15 / 40 >");
        ModUiOption clamped = opts[2];
        clamped.value = 999;
        CHECK(format_option_value(clamped) == "< 40 / 40 >");

        const std::string copied = format_copy_modlist(snap);
        CHECK(copied.find("Shared Radar v1.2.0 [Synced, a1b2c3d4]") != std::string::npos);
        CHECK(copied.find("32-bit VA 1.4/4.0 GB [4GB OK]") != std::string::npos);
        CHECK(copied.find("\xE2\x80\x94") == std::string::npos);
    }

    // P1-2 / VIS-B-07: format_version_suffix NEVER prepends "v" to non-digit words ("vinstalled", "vloaded", "vv")
    {
        CHECK(format_version_suffix("") == "");
        CHECK(format_version_suffix("installed") == "");
        CHECK(format_version_suffix("loaded") == "");
        CHECK(format_version_suffix("external") == "");
        CHECK(format_version_suffix("vinstalled") == "");
        CHECK(format_version_suffix("1.0.0") == " v1.0.0");
        CHECK(format_version_suffix("0.8.99") == " v0.8.99");
        CHECK(format_version_suffix("v1.2.3") == " v1.2.3");
        CHECK(format_version_suffix("V2.0") == " V2.0");

        std::string fn = "DarkInjection_9r.";
        strip_trailing_ellipsis_chars(fn);
        CHECK(fn == "DarkInjection_9r");
        std::string sp = "Mod Name . . ";
        strip_trailing_ellipsis_chars(sp);
        CHECK(sp == "Mod Name");
    }

    // P1-23: Choice options with > 10 entries paginate cleanly so EVERY entry (0..31) is directly reachable!
    {
        auto pg10 = compute_choice_dropdown_page(10, 0, 10);
        CHECK(!pg10.paginated && pg10.item_count == 10 && pg10.total_slots == 10);

        for (int total : {11, 12, 20, 32}) {
            std::vector<bool> seen((size_t)total, false);
            const auto first_pg = compute_choice_dropdown_page(total, 0, 10);
            CHECK(first_pg.paginated && first_pg.pages >= 2);
            for (int p = 0; p < first_pg.pages; ++p) {
                const auto pg = compute_choice_dropdown_page(total, p, 10);
                CHECK(pg.total_slots <= 10);
                CHECK(pg.prev_slot == pg.item_count && pg.next_slot == pg.item_count + 1);
                for (int i = 0; i < pg.item_count; ++i) {
                    const int abs_i = pg.first_idx + i;
                    CHECK(abs_i >= 0 && abs_i < total);
                    seen[(size_t)abs_i] = true;
                }
            }
            for (int idx = 0; idx < total; ++idx)
                CHECK_MSG(seen[(size_t)idx], "choice %d of %d unreachable in paginated dropdown", idx, total);
        }
    }

    // P1-24 + REA-B-02: Integer option steps cleanly by +1 / -1 wrapping lo..hi, and independent
    // '<' / '0 / 50' / '>' stepper rects never overlap or exceed detail_opt_btn bounds!
    {
        int v = 0;
        for (int expected = 1; expected <= 50; ++expected) {
            v = step_int_option(v, 0, 50, +1);
            CHECK(v == expected);
        }
        CHECK(step_int_option(50, 0, 50, +1) == 0);   // wrap high -> low
        CHECK(step_int_option(0, 0, 50, -1) == 50);   // wrap low -> high
        CHECK(step_int_option(25, 0, 50, -1) == 24);
        CHECK(step_int_option(7, 7, 7, +1) == 7);

        const Rect obr{1020.f, 456.f, 1162.f, 482.f};
        Rect dec_r, val_r, inc_r;
        split_int_stepper_rects(obr, dec_r, val_r, inc_r);
        CHECK(rect_inside(dec_r, obr) && rect_inside(val_r, obr) && rect_inside(inc_r, obr));
        CHECK(!rects_overlap(dec_r, val_r) && !rects_overlap(val_r, inc_r) && !rects_overlap(dec_r, inc_r));
        CHECK(dec_r.w() >= 28.f && dec_r.w() <= 60.f && inc_r.w() >= 28.f && inc_r.w() <= 60.f);
        CHECK(val_r.w() >= caption_width("50 / 50") + 8.f);
    }

    // REA-B-07: Structured PeerMismatchKind renders exact direction and cause (no inverted Alice: Missing!)
    {
        PeerLabels pl;
        ModPeerEntry lm{"Alice", kPeerMissing, "Alice: Required v1.0.0", "v1.0.0", PeerMismatchKind::LocalMissing, true};
        CHECK(format_peer_entry(lm, pl) == "Alice: Required v1.0.0");
        ModPeerEntry lm_opt{"Alice", kPeerOptional, "Alice: Optional v1.0.0", "v1.0.0", PeerMismatchKind::LocalMissing, false};
        CHECK(format_peer_entry(lm_opt, pl) == "Alice: Client-Only v1.0.0");
        ModPeerEntry pm{"Bob", kPeerMissing, "Bob: Missing", "", PeerMismatchKind::PeerMissing, false};
        CHECK(format_peer_entry(pm, pl) == "Bob: Missing");
        ModPeerEntry pe{"Bob", kPeerMismatch, "Bob: Extra", "", PeerMismatchKind::PeerExtra, false};
        CHECK(format_peer_entry(pe, pl) == "Bob: Extra");
        ModPeerEntry hd{"Bob", kPeerMismatch, "Bob: Hash mismatch", "hash", PeerMismatchKind::HashDiff, true};
        CHECK(format_peer_entry(hd, pl) == "Bob: Hash mismatch");
        ModPeerEntry vd{"Bob", kPeerMismatch, "Bob: v1.2", "v1.2", PeerMismatchKind::VersionDiff, true};
        CHECK(format_peer_entry(vd, pl) == "Bob: Mismatch (v1.2)");
    }

    // Gemini P1-4: EN row action width sized from Loaded/Info must be strictly narrower than unused "Disabled"
    {
        const auto sh = ui_layout::compute_shell(1280, 720);
        const std::array<std::string, kFilterCount> fl = {"All", "Co-op SDK", "Packages", "External", "Issues"};
        ModsButtonCaptions c_loaded;
        c_loaded.row_action = "Loaded";
        ModsButtonCaptions c_dis;
        c_dis.row_action = "Disabled";
        const auto lo_l = compute_mods_layout(sh, fl, 50, c_loaded);
        const auto lo_d = compute_mods_layout(sh, fl, 50, c_dis);
        ModsButtonCaptions c_info;
        c_info.row_action = "Info";
        const auto lo_i = compute_mods_layout(sh, fl, 50, c_info);
        CHECK_MSG(lo_l.rows[0].action_btn.w() <= lo_d.rows[0].action_btn.w() - 10.f,
                  "Loaded action width %.1f should be >= 10px narrower than Disabled %.1f",
                  lo_l.rows[0].action_btn.w(), lo_d.rows[0].action_btn.w());
        CHECK_MSG(lo_i.rows[0].action_btn.w() <= 88.f,
                  "Info action width %.1f should stay compact <= 88px", lo_i.rows[0].action_btn.w());
    }

    // Hover tooltip wrapping & 5-locale localization via tooltip_wrap::wrap (Visual P1-6)
    {
        auto mods = make_sample_mods();
        ModUiEntry& m = mods[1];
        m.description = "Volumetric clouds, procedural rivers, dynamic planet weather, and persistent terrain decals "
                        "synchronized across all players in the session.";
        bool trunc = false;
        const float max_px = 300.f;
        const auto lines = format_mod_tooltip_lines(m, max_px, 6, &trunc, true);
        CHECK(!lines.empty() && lines.size() <= 6);
        for (const auto& ln : lines)
            CHECK_MSG(tooltip_wrap::measure(ln) <= max_px + 0.01f,
                      "tooltip line exceeds %.1f px: '%s' (%.1f)", max_px, ln.c_str(), tooltip_wrap::measure(ln));
        const std::string flat = format_mod_tooltip(m, max_px, 6, nullptr, true);
        CHECK(flat.find("Spainter Weather") != std::string::npos);
        CHECK(flat.find("Conflict:") != std::string::npos);
        CHECK(flat.find("Peers:") != std::string::npos);
        CHECK(flat.find("\xE2\x80\x94") == std::string::npos);
        CHECK(trunc);

        // Russian tooltip contains ZERO hardcoded English labels ("by", "Conflict:", "Peers:", "Mismatch", "Missing")
        BadgeLabels ru_b;
        ru_b.mismatch = "Расхожд.";
        TooltipLabels ru_t;
        ru_t.by = "от";
        ru_t.conflict = "Конфликт: ";
        ru_t.peers = "Игроки: ";
        ru_t.hash = "Хэш: ";
        ru_t.tier_required = "Обязательный";
        PeerLabels ru_p;
        ru_p.ok = "ОК";
        ru_p.missing = "Нет мода";
        const std::string ru_tip = format_mod_tooltip(m, 420.f, 8, nullptr, true, ru_b, ru_t, ru_p);
        CHECK(ru_tip.find(" от ") != std::string::npos);
        CHECK(ru_tip.find("Расхожд.") != std::string::npos);
        CHECK(ru_tip.find("Конфликт: ") != std::string::npos);
        CHECK(ru_tip.find("Игроки: ") != std::string::npos);
        CHECK(ru_tip.find("Нет мода") != std::string::npos);
        CHECK(ru_tip.find(" by ") == std::string::npos);
        CHECK(ru_tip.find("Conflict:") == std::string::npos);
        CHECK(ru_tip.find("Peers:") == std::string::npos);
        CHECK(ru_tip.find("Missing") == std::string::npos);

        // CJK tooltip wrapping strictly respects max_px
        ModUiEntry zh_mod;
        zh_mod.id = "zh.galaxy";
        zh_mod.name = "银河扩展模组";
        zh_mod.version = "2.1";
        zh_mod.description = "支持多人联机同步星球天气、自定义部件与银河冒险任务的综合模组扩展包。";
        zh_mod.status = ModRowStatus::Active;
        const auto zh_lines = format_mod_tooltip_lines(zh_mod, 240.f, 6);
        CHECK(!zh_lines.empty() && zh_lines.size() <= 6);
        for (const auto& ln : zh_lines)
            CHECK(tooltip_wrap::measure(ln) <= 240.01f);
    }
}

struct FakeWidget {
    coop_ui::LockedClickRect box;
    std::string caption;
    bool visible = true;
    bool enabled = true;
};

struct FakeClickEnv {
    coop_ui::LockedClickController* ctl = nullptr;
    int click_x = 0, click_y = 0;
    std::vector<FakeWidget*> buttons;
    std::map<void*, std::function<void()>> actions;
    std::deque<std::function<void()>> outside_queue;

    void add_button(FakeWidget* w, std::function<void()> fn)
    {
        buttons.push_back(w);
        actions[w] = std::move(fn);
    }
    void flush_outside()
    {
        while (!outside_queue.empty()) {
            auto fn = std::move(outside_queue.front());
            outside_queue.pop_front();
            fn();
        }
    }

    bool mouse_fix() const { return true; }
    bool dialog_open() const { return true; }
    bool root_visible() const { return true; }
    bool clicks_locked() const { return true; }
    bool dropdown_open() const { return false; }
    void last_click(int& cx, int& cy) const { cx = click_x; cy = click_y; }
    bool modal_occludes(int, int) const { return false; }
    void* hit_dropdown_option(int, int) const { return nullptr; }
    bool dropdown_bg_contains(int, int) const { return false; }
    void request_close_dropdown() {}
    bool has_button(void* w) const { return actions.find(w) != actions.end(); }
    std::function<void()> button_action(void* w) const
    {
        auto it = actions.find(w);
        return it != actions.end() ? it->second : std::function<void()>{};
    }
    double native_click_at(void*) const { return -1.0; }
    bool widget_visible(void* w) const { return w && static_cast<FakeWidget*>(w)->visible; }
    bool widget_enabled(void* w) const { return w && static_cast<FakeWidget*>(w)->enabled; }
    std::string widget_caption(void* w) const { return w ? static_cast<FakeWidget*>(w)->caption : std::string{}; }
    bool is_vote_button(void*) const { return false; }
    bool is_recipient_button(void*) const { return false; }
    void on_fallback_log(void*) const {}
    bool post_click_request(coop_ui::LockedClickRequest req)
    {
        outside_queue.push_back([this, req = std::move(req)]() mutable {
            ctl->execute(req, *this);
        });
        return true;
    }
    void* hit_button(int cx, int cy, bool) const
    {
        for (FakeWidget* w : buttons) {
            if (has_button(w) && w->visible && w->enabled && w->box.contains(cx, cy))
                return w;
        }
        return nullptr;
    }
};

static void test_locked_click_row_identity_protection()
{
    std::printf("LockedClickController + build_row_identity_input: BUG-2234 stale-click invalidation\n");

    auto run_case = [](int mode) -> std::string {
        FakeClickEnv env;
        coop_ui::LockedClickController ctl;
        env.ctl = &ctl;

        FakeWidget btn0{{0.f, 0.f, 140.f, 30.f}, "Disable"};
        std::string active_target;
        std::string executed;

        env.add_button(&btn0, [&] {
            executed += active_target;
        });

        auto bind = [&](int first_idx, ModFilterCat cat, const std::string& search,
                        const std::vector<std::string>& visible_ids, const std::string& cap,
                        const std::string& target) {
            auto inputs = build_row_identity_input<coop_ui::RowIdentityInput>(
                first_idx, cat, search, visible_ids, {cap}, {true});
            auto ids = coop_ui::compute_row_identities("mods", first_idx, (int)cat, inputs);
            active_target = target;
            btn0.caption = cap;
            ctl.set_binding(&btn0, ids.empty() ? std::string{} : ids[0]);
        };

        auto mods = make_sample_mods();
        const std::string tok0 = make_mod_row_id_token(mods[0]);
        const std::string tok1 = make_mod_row_id_token(mods[1]);

        bind(0, ModFilterCat::All, "", {tok0}, "Disable", "A");
        env.click_x = 40;
        env.click_y = 15;
        ctl.tick(true, 1.00, env);
        CHECK(ctl.has_pending());

        if (mode == 0) {
            // Control: identical redraw keeps pending click alive -> executes A
            bind(0, ModFilterCat::All, "", {tok0}, "Disable", "A");
        } else if (mode == 1) {
            // Filter category changes while click waits -> cancels pending click
            bind(0, ModFilterCat::Sdk, "", {tok0}, "Disable", "A");
        } else if (mode == 2) {
            // Search query changes while click waits -> cancels pending click
            bind(0, ModFilterCat::All, "radar", {tok0}, "Disable", "A");
        } else if (mode == 3) {
            // Page offset changes while click waits -> cancels pending click
            bind(6, ModFilterCat::All, "", {tok0}, "Disable", "A");
        } else if (mode == 4) {
            // List shifts to a different mod with the EXACT same button caption "Disable" -> cancels
            bind(0, ModFilterCat::All, "", {tok1}, "Disable", "B");
        } else if (mode == 5) {
            // Same mod flips enabled state (token changes) -> cancels
            mods[0].enabled = false;
            mods[0].status = ModRowStatus::Disabled;
            bind(0, ModFilterCat::All, "", {make_mod_row_id_token(mods[0])}, "Enable", "A_dis");
        } else if (mode == 6) {
            // Post-schedule replacement BEFORE outside-frame drain -> queued request retires cleanly!
            bind(0, ModFilterCat::All, "", {tok0}, "Disable", "A");
            ctl.tick(false, 1.51, env);
            bind(0, ModFilterCat::All, "", {tok1}, "Disable", "B");
            env.flush_outside();
            return executed;
        }

        ctl.tick(false, 1.51, env);
        env.flush_outside();
        return executed;
    };

    CHECK(run_case(0) == "A");    // unchanged redraw executes once
    CHECK(run_case(1).empty());   // filter change cancels
    CHECK(run_case(2).empty());   // search change cancels
    CHECK(run_case(3).empty());   // page change cancels
    CHECK(run_case(4).empty());   // mod reassignment cancels
    CHECK(run_case(5).empty());   // enabled/status change cancels
    CHECK(run_case(6).empty());   // post-schedule replacement before drain cancels
}

} // namespace

int main()
{
    test_geometry_primitives_calibration();
    test_compute_mods_layout_all_resolutions_and_locales();
    test_verify_header_tabs_fit_all_resolutions_and_locales();
    test_filtering_sorting_paging_and_view_state();
    test_memory_badges_peers_options_and_tooltips();
    test_locked_click_row_identity_protection();

    std::printf("%s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
