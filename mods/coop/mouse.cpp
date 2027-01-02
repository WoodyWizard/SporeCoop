// Primary-button clicks on the game window (mouse.h).
#include "mouse.h"
#include "fixes.h"

#include <windows.h>
#include <string>

namespace mouse {

bool g_fix = true;
COOP_FIX("map.click", "BUG-0090 BUG-0145", g_fix, "space: map name tags react only to clicks in the game window");
static HHOOK g_hook;
static HWND g_wnd;
static volatile uint32_t g_clicks;
static volatile int g_x, g_y;
static std::u16string g_chars; // BUG-0482: WM_CHAR seen since the last take_chars (main thread)
static size_t g_click_pos = std::u16string::npos; // BUG-0551: where in g_chars the last click came
static bool g_own_armed, g_last_own;
static int g_own_x, g_own_y;
static ULONGLONG g_own_until;
// BUG-0713 (class BUG-0429): the keys the game window took from its queue (WM_KEYDOWN / WM_SYSKEYDOWN without
// the auto-repeat bit) and the last mouse move over it
static volatile uint32_t g_key_presses[256];
static volatile int g_move_x, g_move_y;
static volatile bool g_moved;
static WheelFn g_wheel_fn;
static WheelFn g_ui_wheel_fn;
static KeyFn g_key_fn;
static bool g_swallow_keyup[256];

bool g_window_input = true;
COOP_FIX("input.window", "BUG-0429 BUG-0713", g_window_input,
         "F9, the social digits and the Civ marker read input only from the game window's own messages");

static bool ours(HWND w)
{
    return w && g_wnd && (w == g_wnd || IsChild(g_wnd, w));
}

static LRESULT CALLBACK proc(int code, WPARAM wp, LPARAM lp)
{
    if (code == HC_ACTION && wp == PM_REMOVE && lp) {
        const MSG* m = (const MSG*)lp;
        if ((m->message == WM_LBUTTONDOWN || m->message == WM_LBUTTONDBLCLK) && ours(m->hwnd)) {
            POINT p{(short)LOWORD(m->lParam), (short)HIWORD(m->lParam)};
            if (m->hwnd != g_wnd)
                MapWindowPoints(m->hwnd, g_wnd, &p, 1);
            g_x = p.x;
            g_y = p.y;
            g_clicks = g_clicks + 1;
            g_click_pos = g_chars.size();
            g_last_own = g_own_armed && p.x == g_own_x && p.y == g_own_y && GetTickCount64() < g_own_until;
            if (g_last_own)
                g_own_armed = false;
        }
        if ((m->message == WM_KEYDOWN || m->message == WM_SYSKEYDOWN) && m->wParam < 256 && ours(m->hwnd)) {
            bool repeat = (m->lParam & (1 << 30)) != 0;
            if (!repeat) {
                if (g_key_fn && g_key_fn((int)m->wParam, true)) {
                    g_swallow_keyup[m->wParam] = true;
                    ((MSG*)lp)->message = WM_NULL;
                    return CallNextHookEx(g_hook, code, wp, lp);
                }
                // BUG-1759: clear any stale latch left behind by focus loss before WM_KEYUP arrived
                g_swallow_keyup[m->wParam] = false;
                g_key_presses[m->wParam] = g_key_presses[m->wParam] + 1;
            } else if (g_swallow_keyup[m->wParam]) {
                ((MSG*)lp)->message = WM_NULL;
                return CallNextHookEx(g_hook, code, wp, lp);
            }
        }
        if ((m->message == WM_KEYUP || m->message == WM_SYSKEYUP) && m->wParam < 256 && ours(m->hwnd) &&
            g_swallow_keyup[m->wParam]) {
            g_swallow_keyup[m->wParam] = false;
            ((MSG*)lp)->message = WM_NULL;
            return CallNextHookEx(g_hook, code, wp, lp);
        }
        if (m->message == WM_MOUSEMOVE && ours(m->hwnd)) {
            POINT p{(short)LOWORD(m->lParam), (short)HIWORD(m->lParam)};
            if (m->hwnd != g_wnd)
                MapWindowPoints(m->hwnd, g_wnd, &p, 1);
            g_move_x = p.x;
            g_move_y = p.y;
            g_moved = true;
        }
        if (m->message == WM_CHAR && ours(m->hwnd)) {
            if (m->wParam == VK_ESCAPE && g_swallow_keyup[VK_ESCAPE]) {
                ((MSG*)lp)->message = WM_NULL;
                return CallNextHookEx(g_hook, code, wp, lp);
            }
            if (g_chars.size() < 256)
                g_chars.push_back((char16_t)m->wParam);
        }
        if (m->message == WM_MOUSEWHEEL && ours(m->hwnd) && (g_ui_wheel_fn || g_wheel_fn)) {
            int delta = (short)HIWORD(m->wParam);
            uint16_t keys = (uint16_t)LOWORD(m->wParam);
            if ((g_ui_wheel_fn && g_ui_wheel_fn(delta, keys)) || (g_wheel_fn && g_wheel_fn(delta, keys)))
                ((MSG*)lp)->message = WM_NULL;
        }
    }
    return CallNextHookEx(g_hook, code, wp, lp);
}

void install(const void* game_window)
{
    if (!game_window)
        return;
    g_wnd = (HWND)game_window;
    if (g_hook)
        return;
    g_hook = SetWindowsHookExW(WH_GETMESSAGE, proc, nullptr, GetCurrentThreadId());
}

void shutdown()
{
    g_wheel_fn = nullptr;
    g_ui_wheel_fn = nullptr;
    g_key_fn = nullptr;
    memset(g_swallow_keyup, 0, sizeof g_swallow_keyup);
    if (g_hook)
        UnhookWindowsHookEx(g_hook);
    g_hook = nullptr;
}

void set_wheel_handler(WheelFn fn) { g_wheel_fn = fn; }
void set_ui_wheel_handler(WheelFn fn) { g_ui_wheel_fn = fn; }
void set_key_handler(KeyFn fn) { g_key_fn = fn; }

uint32_t clicks() { return g_clicks; }

uint32_t key_presses(int vk) { return vk >= 0 && vk < 256 ? g_key_presses[vk] : 0; }

bool key_pressed(int vk, uint32_t& seen)
{
    uint32_t n = key_presses(vk);
    bool r = n != seen;
    seen = n;
    return r;
}

bool last_move(int& x, int& y)
{
    if (!g_moved)
        return false;
    x = g_move_x;
    y = g_move_y;
    return true;
}

void forget_move() { g_moved = false; }

std::u16string take_chars(std::u16string* after_click)
{
    if (after_click)
        *after_click = g_click_pos != std::u16string::npos && g_click_pos < g_chars.size() ? g_chars.substr(g_click_pos)
                                                                                         : std::u16string();
    g_click_pos = std::u16string::npos;
    std::u16string r;
    r.swap(g_chars);
    return r;
}

void own_click(int x, int y)
{
    g_own_x = x;
    g_own_y = y;
    g_own_until = GetTickCount64() + 5000;
    g_own_armed = true;
}

bool last_click_own() { return g_last_own; }

void last_click(int& x, int& y)
{
    x = g_x;
    y = g_y;
}

bool client_size(int& w, int& h)
{
    if (!g_wnd)
        return false;
    RECT rc{};
    if (!GetClientRect(g_wnd, &rc))
        return false;
    w = (int)(rc.right - rc.left);
    h = (int)(rc.bottom - rc.top);
    return w > 0 && h > 0;
}

} // namespace mouse
