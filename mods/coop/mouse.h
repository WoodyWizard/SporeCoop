// Primary-button clicks on the game window, taken from the window's own messages (BUG-0090,
// BUG-0145). Polling GetAsyncKeyState(VK_LBUTTON) read the physical left button, wherever the
// cursor and the focus were: a click in another window over the game clicked our galaxy-map tags,
// and with swapped mouse buttons the player's primary click did nothing while the secondary one
// (camera drags) did. WM_LBUTTONDOWN is the logical primary button and only reaches the game
// window when the click is on it. A thread hook (WH_GETMESSAGE) on the game's main thread sees it
// as the game takes it from its queue; the tests' input.click posts the same message.
#pragma once

#include <cstdint>
#include <string>

namespace mouse {

// tests: false = the old polling of the physical left button (coop.space map clickfix 0)
extern bool g_fix;

// install the hook (main thread; again after a hot reload). Safe to call every frame.
void install(const void* game_window);
// remove it (on_unload: the hook procedure lives in this DLL)
void shutdown();
// primary clicks seen so far; a consumer keeps the last value it handled
uint32_t clicks();
// BUG-0482: the characters (WM_CHAR) the game window took from its queue since the last call, and
// forget them; main thread (the hook runs on the thread that pumps the game's messages)
// BUG-0551: *after_click (if given) gets those that came after the last primary click, when there was one
// since the last call (a stalled frame takes the click and the typing after it at once)
std::u16string take_chars(std::u16string* after_click = nullptr);
// BUG-0551: the mod's own click (the "game saved" box's OK, world.cpp) is announced: the next primary click
// at (x, y) within 5 s is the mod's, and last_click_own() says so
void own_click(int x, int y);
bool last_click_own();
// where the last one was, in the game window's client pixels
void last_click(int& x, int& y);
// current game window client area size in pixels (false when window handle is unavailable)
bool client_size(int& w, int& h);

// BUG-0713 (class BUG-0429: mod input read globally): the one way the mod reads a key or the pointer. A key counts
// when the game window took its WM_KEYDOWN / WM_SYSKEYDOWN (not the auto-repeat), so a key pressed while another
// program has the focus does nothing; the pointer is where the last WM_MOUSEMOVE over the game window put it.
// `coop.fix input.window off` (g_window_input false): the callers poll GetAsyncKeyState / GetCursorPos as before.
extern bool g_window_input;
// presses of `vk` the game window took so far (a consumer keeps the last value it handled)
uint32_t key_presses(int vk);
// a new press of `vk` since `seen` (updated): the edge a consumer acts on
bool key_pressed(int vk, uint32_t& seen);
// the last mouse move over the game window, client pixels (false before the first one)
bool last_move(int& x, int& y);
// tests (BUG-1457): forget it (last_move false until the next move)
void forget_move();

// BUG-0866: wheel handler for WM_MOUSEWHEEL on the game window (delta = wheel delta, keys = low word of wParam).
// Return true to swallow the message (converted to WM_NULL).
using WheelFn = bool (*)(int delta, uint16_t keys);
void set_wheel_handler(WheelFn fn);
void set_ui_wheel_handler(WheelFn fn); // Checked before g_wheel_fn so open F9 menus scroll without zooming the game camera.

// BUG-1591: key handler for WM_KEYDOWN / WM_SYSKEYDOWN on the game window (vk = virtual key, down = true).
// Return true to swallow the keypress (and its matching WM_KEYUP / Escape WM_CHAR, converted to WM_NULL).
using KeyFn = bool (*)(int vk, bool down);
void set_key_handler(KeyFn fn);

} // namespace mouse
