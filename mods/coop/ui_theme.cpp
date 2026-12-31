#include "ui_theme.h"

#include <list>
#include <map>
#include <utility>

namespace ui_theme {

static Chrome g_chrome;

// Bounded LRU cache of loaded Sporepedia creation thumbnail Image* objects (avoids disk/DBPF thrash on gallery refresh).
struct ThumbKey {
    uint32_t inst = 0;
    uint32_t group = 0;
    bool operator<(const ThumbKey& o) const
    {
        return inst != o.inst ? inst < o.inst : group < o.group;
    }
};
static constexpr size_t kThumbCacheCap = 64;
static std::list<ThumbKey> g_thumb_lru;
struct ThumbEntry {
    void* img = nullptr; // owned ref, or nullptr for negative cache
    std::list<ThumbKey>::iterator lru_it;
};
static std::map<ThumbKey, ThumbEntry> g_thumb_cache;

static void* load_pkg_png(const char* name)
{
    return sui::image(sui::fnv(name), 0x2F7D0004u, sui::fnv("sporecoop"));
}

static void rel(void*& p)
{
    if (p) {
        if (sui::g_release_fix)
            sui::release(p);
        p = nullptr;
    }
}

static void* make_9slice_1(const char* name, float bx = 0.25f, float by = 0.25f)
{
    void* img = load_pkg_png(name);
    if (!img)
        return nullptr;
    void* drw = sui::std_drawable_9slice_states(img, img, img, img, bx, by);
    if (drw)
        sui::add_ref(drw); // hold g_chrome ownership ref (StdDrawable ctor starts at ref=0)
    rel(img);
    return drw;
}

static void* make_9slice_4(const char* n, const char* d, const char* h, const char* p,
                           float bx = 0.25f, float by = 0.25f)
{
    void* in = load_pkg_png(n);
    if (!in)
        return nullptr;
    void* id = d ? load_pkg_png(d) : nullptr;
    void* ih = h ? load_pkg_png(h) : nullptr;
    void* ip = p ? load_pkg_png(p) : nullptr;
    void* drw = sui::std_drawable_9slice_states(in, id, ih, ip, bx, by);
    if (drw)
        sui::add_ref(drw); // hold g_chrome ownership ref (StdDrawable ctor starts at ref=0)
    rel(in);
    rel(id);
    rel(ih);
    rel(ip);
    return drw;
}

static void* make_stretch_1(const char* name)
{
    void* img = load_pkg_png(name);
    if (!img)
        return nullptr;
    void* drw = sui::std_drawable_stretch(img);
    if (drw)
        sui::add_ref(drw); // hold g_chrome ownership ref (StdDrawable ctor starts at ref=0)
    rel(img);
    return drw;
}

const Chrome& ensure()
{
    if (g_chrome.loaded)
        return g_chrome;
    g_chrome.scrim = make_stretch_1("glass_scrim");
    g_chrome.shell = make_9slice_1("glass_shell", 0.25f, 0.25f);
    g_chrome.card = make_9slice_1("glass_card", 0.25f, 0.25f);
    g_chrome.card_gold = make_9slice_1("glass_card_gold", 0.25f, 0.25f);
    g_chrome.card_hover = make_9slice_1("glass_card_hover", 0.25f, 0.25f);
    g_chrome.card_locked = make_9slice_1("glass_card_locked", 0.25f, 0.25f);
    g_chrome.input = make_9slice_1("glass_input", 0.25f, 0.25f);
    g_chrome.divider = make_stretch_1("glass_divider");
    g_chrome.btn_gold = make_9slice_4("btn_gold_n", "btn_gold_d", "btn_gold_h", "btn_gold_p", 0.25f, 0.25f);
    g_chrome.btn_blue = make_9slice_4("btn_blue_n", "btn_blue_d", "btn_blue_h", "btn_blue_p", 0.25f, 0.25f);
    g_chrome.btn_red = make_9slice_4("btn_red_n", "btn_red_d", "btn_red_h", "btn_red_p", 0.25f, 0.25f);
    g_chrome.tab_on = make_9slice_4("tab_on", "tab_off_n", "tab_on", "tab_on", 0.25f, 0.25f);
    g_chrome.tab_off = make_9slice_4("tab_off_n", "tab_off_n", "tab_off_h", "tab_on", 0.25f, 0.25f);
    g_chrome.toggle_on = make_9slice_4("toggle_on_n", "toggle_dis", "toggle_on_h", "toggle_on_n", 0.29f, 0.25f);
    g_chrome.toggle_off = make_9slice_4("toggle_off_n", "toggle_dis", "toggle_off_h", "toggle_off_n", 0.29f, 0.25f);
    g_chrome.toggle_dis = make_9slice_1("toggle_dis", 0.29f, 0.25f);
    g_chrome.btn_close = make_9slice_4("btn_close_n", "btn_close_n", "btn_close_h", "btn_close_p", 0.25f, 0.25f);
    g_chrome.swatch = make_9slice_1("swatch_chip", 0.25f, 0.25f);
    g_chrome.card_btn_idle = make_9slice_4("glass_card", "glass_card", "glass_card_hover", "glass_card_gold", 0.25f, 0.25f);
    g_chrome.card_btn_sel = make_9slice_4("glass_card_gold", "glass_card_gold", "glass_card_gold", "glass_card_gold", 0.25f, 0.25f);
    g_chrome.card_btn_locked = make_9slice_4("glass_card_locked", "glass_card_locked", "glass_card_locked", "glass_card_locked", 0.25f, 0.25f);
    g_chrome.img_thumb_world = load_pkg_png("thumb_world");
    g_chrome.img_thumb_empty = load_pkg_png("thumb_empty");
    g_chrome.loaded = true;
    return g_chrome;
}

void shutdown()
{
    for (auto& [k, e] : g_thumb_cache) {
        (void)k;
        rel(e.img);
    }
    g_thumb_cache.clear();
    g_thumb_lru.clear();

    rel(g_chrome.scrim);
    rel(g_chrome.shell);
    rel(g_chrome.card);
    rel(g_chrome.card_gold);
    rel(g_chrome.card_hover);
    rel(g_chrome.card_locked);
    rel(g_chrome.input);
    rel(g_chrome.divider);
    rel(g_chrome.btn_gold);
    rel(g_chrome.btn_blue);
    rel(g_chrome.btn_red);
    rel(g_chrome.tab_on);
    rel(g_chrome.tab_off);
    rel(g_chrome.toggle_on);
    rel(g_chrome.toggle_off);
    rel(g_chrome.toggle_dis);
    rel(g_chrome.btn_close);
    rel(g_chrome.swatch);
    rel(g_chrome.card_btn_idle);
    rel(g_chrome.card_btn_sel);
    rel(g_chrome.card_btn_locked);
    rel(g_chrome.img_thumb_world);
    rel(g_chrome.img_thumb_empty);
    g_chrome.loaded = false;
}

void style_button(sui::Win w, BtnStyle style)
{
    if (!w)
        return;
    const Chrome& ch = ensure();
    void* drw = nullptr;
    uint32_t idle = 0xFFF4F9FFu, hover = 0xFFFFFFFFu, pressed = 0xFFDCEBFFu, dis = 0xFF7B8CA3u;
    switch (style) {
    case BtnStyle::Gold:
        drw = ch.btn_gold;
        idle = 0xFFFFFFFFu;
        hover = 0xFFFFFFFFu;
        pressed = 0xFFFFEED0u;
        dis = 0xFF8C97A8u;
        break;
    case BtnStyle::Blue:
        drw = ch.btn_blue;
        idle = 0xFFEAF6FFu;
        hover = 0xFFFFFFFFu;
        pressed = 0xFFC5E4FFu;
        dis = 0xFF70839Cu;
        break;
    case BtnStyle::Red:
        drw = ch.btn_red;
        idle = 0xFFFFECEEu;
        hover = 0xFFFFFFFFu;
        pressed = 0xFFFFCCD2u;
        dis = 0xFF8E7478u;
        break;
    case BtnStyle::TabOn:
        drw = ch.tab_on;
        idle = 0xFFFFDF7Au;
        hover = 0xFFFFEEB0u;
        pressed = 0xFFFFDF7Au;
        dis = 0xFF8A9AB0u;
        break;
    case BtnStyle::TabOff:
        drw = ch.tab_off;
        idle = 0xFFB8D4F0u;
        hover = 0xFFFFFFFFu;
        pressed = 0xFFFFDF7Au;
        dis = 0xFF6B7F98u;
        break;
    case BtnStyle::ToggleOn:
        drw = ch.toggle_on;
        idle = 0xFFF2FFFBu;
        hover = 0xFFFFFFFFu;
        pressed = 0xFFD8FFF0u;
        dis = 0xFF7F91A6u;
        break;
    case BtnStyle::ToggleOff:
        drw = ch.toggle_off;
        idle = 0xFFC2D6ECu;
        hover = 0xFFFFFFFFu;
        pressed = 0xFFAEC8E4u;
        dis = 0xFF7F91A6u;
        break;
    case BtnStyle::ToggleDisabled:
        drw = ch.toggle_dis;
        idle = 0xFF8899AEu;
        hover = 0xFF8899AEu;
        pressed = 0xFF8899AEu;
        dis = 0xFF8899AEu;
        break;
    case BtnStyle::Close:
        drw = ch.btn_close;
        idle = 0x00FFFFFFu;
        hover = 0x00FFFFFFu;
        pressed = 0x00FFFFFFu;
        dis = 0x00FFFFFFu;
        break;
    case BtnStyle::CardIdle:
        drw = ch.card_btn_idle;
        idle = 0xFFEAF5FFu;
        hover = 0xFFFFFFFFu;
        pressed = 0xFFFFDF7Au;
        dis = 0xFF7F91A6u;
        break;
    case BtnStyle::CardSelected:
        drw = ch.card_btn_sel;
        idle = 0xFFFFE285u;
        hover = 0xFFFFEEB0u;
        pressed = 0xFFFFE285u;
        dis = 0xFF8F9FB2u;
        break;
    case BtnStyle::CardLocked:
        drw = ch.card_btn_locked;
        idle = 0xFFFFA59Eu;
        hover = 0xFFFFBCB6u;
        pressed = 0xFFFFA59Eu;
        dis = 0xFF9C7678u;
        break;
    case BtnStyle::Swatch:
        drw = ch.swatch;
        idle = 0x00FFFFFFu;
        hover = 0x00FFFFFFu;
        pressed = 0x00FFFFFFu;
        dis = 0x00FFFFFFu;
        break;
    }
    if (drw && sui::drawable(w) != drw)
        sui::set_drawable(w, drw);
    sui::set_button_colors(w, idle, hover, pressed, dis);
}

static void* cached_thumb(uint32_t inst, uint32_t group)
{
    if (!inst)
        return nullptr;
    ThumbKey key{inst, group};
    auto it = g_thumb_cache.find(key);
    if (it != g_thumb_cache.end()) {
        g_thumb_lru.splice(g_thumb_lru.begin(), g_thumb_lru, it->second.lru_it);
        return it->second.img;
    }
    void* img = sui::creation_thumbnail(inst, group);
    while (g_thumb_cache.size() >= kThumbCacheCap && !g_thumb_lru.empty()) {
        ThumbKey evict = g_thumb_lru.back();
        g_thumb_lru.pop_back();
        auto eit = g_thumb_cache.find(evict);
        if (eit != g_thumb_cache.end()) {
            rel(eit->second.img);
            g_thumb_cache.erase(eit);
        }
    }
    g_thumb_lru.push_front(key);
    g_thumb_cache[key] = ThumbEntry{img, g_thumb_lru.begin()};
    return img;
}

void set_thumb_image(sui::Win w, void*& slot_drw, uint32_t inst, uint32_t group, bool world_default)
{
    if (!w)
        return;
    const Chrome& ch = ensure();
    void* img = nullptr;
    if (world_default) {
        img = ch.img_thumb_world;
    } else if (inst) {
        img = cached_thumb(inst, group);
    }
    if (!img)
        img = ch.img_thumb_empty;
    if (!slot_drw) {
        slot_drw = sui::std_drawable_stretch(img);
        if (slot_drw) {
            sui::add_ref(slot_drw); // hold caller ref matching release_thumb_drawable()
            sui::set_drawable(w, slot_drw);
        }
    } else {
        sui::std_drawable_set_all(slot_drw, img);
    }
}

void release_thumb_drawable(void*& slot_drw)
{
    rel(slot_drw);
}

} // namespace ui_theme
