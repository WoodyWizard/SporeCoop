// SporeKit internal declarations (not part of the mod ABI).
#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "../sdk/include/sporekit.h"

#define SK_VERSION "0.3.20"

// ---- SkMod (opaque for mods) ----
struct SkMod {
    std::string name;       // file stem, e.g. "coop"
    std::wstring src_path;  // mods\coop.dll
    std::wstring live_path; // shadow copy actually loaded
    HMODULE module = nullptr;
    const SkModInfo* info = nullptr;
    bool builtin = false; // sporekit itself
    int generation = 0;
};

namespace sk {

// log.cpp
void log_init(const std::wstring& path);
void logf(SkMod* mod, int level, const char* fmt, ...) SK_PRINTF(3, 4);
void logv(SkMod* mod, int level, const char* fmt, va_list ap) SK_PRINTF(3, 0);
std::vector<std::string> log_tail(size_t n);
extern int g_log_level;
void log_session_clock(double offset, int on); // "[s <now + offset>]" in every line (on = 0: none)
bool log_session_time(double& t);               // false: no session clock
std::string mask_paths(const std::string& s);   // the game folder, user and home folders as tokens

// util
std::string narrow(const std::wstring& w);
std::wstring widen(const std::string& s);
std::wstring to_windows_path(const std::string& p); // "/home/x" -> "Z:\home\x"
std::string json_escape(const std::string& s);
double now_seconds();

// paths/config (main.cpp)
extern SkMod g_kit_mod;
const std::wstring& game_dir();  // ...\SporebinEP1 (no trailing slash)
const std::wstring& mods_dirw(); // ...\SporebinEP1\mods
int instance_id();
bool dev_mode();
int ini_int(const std::wstring& file, const char* section, const char* key, int def);
std::string ini_str(const std::wstring& file, const char* section, const char* key,
                    const char* def);
bool ini_set_str(const std::wstring& file, const char* section, const char* key, const char* value);

// sha256.cpp
std::string sha256_file_hex(const std::wstring& path);
std::string pe_code_sha256_hex(const std::wstring& path); // code and data, without header and resources
std::string pe_data_sha256_hex(const std::wstring& path); // every section but .text/.bind/.rsrc (packed exes)
std::string mem_text_sha256_hex(HMODULE mod, uintptr_t preferred_base); // .text in memory, relocations undone

// symbols.cpp
bool symbols_load(); // picks file by exe hash
// a packed exe (Steam DRM) whose data is that of a known build: symbols wait for the unpacked
// code (symbols_try_unpacked from the first call of the game's own code)
bool symbols_pending();
bool symbols_try_unpacked(); // true: the code in memory is the build's, its symbols are loaded
// BUG-1125: "" or the message for a game build that is known and not supported (GOG 2016): no symbols, no mods
const char* unsupported_build_text();
uintptr_t sym(const char* name);
uintptr_t image_base();
uintptr_t rebase(uintptr_t va);
std::string exe_sha256();
std::string symbols_build(); // exe_sha256 of the build whose symbol files are loaded
const char* symbols_build_cstr(); // stable pointer for SkHost::symbols_build ("" when no symbols loaded)
std::string symbols_file_name();
size_t symbols_count();
std::vector<std::pair<std::string, uintptr_t>> symbols_find(const std::string& needle,
                                                            size_t limit);
std::string symbols_reverse(uintptr_t addr); // "Name+0x10" or ""

// hooks.cpp
bool hooks_init();
void hooks_mark_post_init_ready();
bool hooks_has_deferred_ready();
void hooks_flush_deferred();
int hook_create(SkMod* mod, void* target, void* detour, void** original);
int hook_enable(SkMod* mod, void* target, int enable);
int hook_remove(SkMod* mod, void* target);
int hooks_remove_all(SkMod* mod); // the count removed
std::vector<std::string> hooks_describe();

// events.cpp
int subscribe(SkMod* mod, int event, SkEventFn fn, void* user);
void unsubscribe(SkMod* mod, int event, SkEventFn fn, void* user);
void unsubscribe_all(SkMod* mod);
void fire(int event, void* arg);
void events_cut_off(uintptr_t sp); // BUG-1758: unwind recovery for SEH cut-off inside fire()

// tasks / main thread (console.cpp)
void run_on_main(std::function<void()> fn);
void pump_main_tasks(); // called on main thread every frame
void run_after_frames(int frames, std::function<void()> fn);
void run_outside_frame(std::function<void()> fn);
void run_on_main_in_frame(std::function<void()> fn); // tests: only a frame's pump runs it (BUG-0966)
enum : int { SK_CMD_FRAME_ONLY = 0x100 };            // SporeKit's own test commands: run_on_main_in_frame // main thread, from the window procedure
// the same for a mod's task: `code` is the mod's function, so an unload can drop what it queued
void run_on_main_from(const void* code, std::function<void()> fn);
void run_outside_frame_from(const void* code, std::function<void()> fn);
void run_outside_frame_owned_from(SkTaskFn fn, SkTaskDestroyFn destroy, void* user);
size_t drop_tasks_in(uintptr_t lo, uintptr_t hi); // queued mod tasks whose code is in [lo, hi)
void pump_outside_tasks();
void outside_tasks_resume(uintptr_t sp = 0); // BUG-0672 / BUG-2219: frame/loop boundary resets budget and posts coalesced wake
bool in_frame(); // inside the Present hook
DWORD main_thread_id();
void set_main_thread();

// console.cpp
struct Out {
    std::string text;
};
// append printf output to a command's output (BUG-0388: up to 1 MB per call, kit.fix longout)
void out_vappend(Out* o, const char* fmt, va_list ap) SK_PRINTF(2, 0);
bool console_start(int port);
int command_add(SkMod* mod, const char* name, const char* help, SkCommandFn fn, void* user,
                int flags);
void commands_remove_all(SkMod* mod);
// BUG-1018: wait (at most ms) until no command of the mod runs on another thread; false (and why) when they still do
// or one runs on the main thread around the caller (kit.fix cmdkeep)
bool commands_wait_idle(SkMod* mod, DWORD ms, std::string& why);
int command_exec_line(const std::string& line, std::string& out, bool from_main);
std::vector<std::string> split_args(const std::string& line);
std::vector<std::pair<std::string, std::string>> commands_list();

// commands.cpp
void register_builtin_commands();

// d3d9hook.cpp
bool d3d9_install();
void* d3d_device();
void* game_window();
uint64_t frame_index();
double fps();
void frame_from_game_loop();          // after App::Canvas::Tick: the frame when Present is lost
const char* frame_source();           // "Present" / "game loop (...)" for info
void set_frame_source_mode(bool loop); // tests: true = ignore Present, frames from the game loop
void request_screenshot(const std::wstring& path, std::function<void(bool, std::string)> done);

// reportshot.cpp: screenshots for report archives (docs/02-modkit.md#modkit-report-shots)
int report_shot_request(const char* tag, const char* caption, char* out, int cap); // main thread; caption NULL: remove all
int report_shot_pending();
int report_shot_clear();
void report_shot_on_present(void* dev); // the Present hook, after the overlay
void report_shot_tick();                // every frame
void report_shot_boot();
std::vector<std::pair<std::wstring, std::string>> report_shot_files(); // full path, name in the archive
std::string report_shots_text(bool crash);                             // the report's "== Screenshots"
void overlay_text(int x, int y, uint32_t argb, const char* utf8);
void overlay_tris(const float* xy, int n, uint32_t argb); // since 0.3.15: n filled triangles (6 floats each)
int world_to_screen(const float* w, float* out);
// gamehooks.cpp, BUG-0948: the viewer as the game drew the frame (copied at its first SetTransform(VIEW) after a Present)
void drawn_view_take();
void drawn_view_drop();
void drawn_view_measure();                // the overlay pass: how far the viewer moved since the copy (kit.cam)
std::string drawn_view_text(bool reset);  // kit.cam
int world_to_screen_drawn(const float* w, float* out);
std::string drawn_cam_command(const char* arg); // d3d9hook.cpp: kit.cam [reset]
void screen_size(int* w, int* h);

// gamehooks.cpp
bool gamehooks_install();
uint32_t game_mode_id();
uint32_t game_mode_cached();   // BUG-1022: the mode as the main thread last read it (reports off the main thread)
void game_mode_cache_tick();   // main thread, every few frames
const char* game_mode_name(uint32_t id);
bool cheat_exec(const char* line);

// mods.cpp
void mods_load_all();
bool mod_reload(const std::string& name, std::string& err);
bool mod_unload(const std::string& name, std::string& err);
bool mod_load(const std::string& name, std::string& err);
std::vector<SkMod*> mods_list();
std::string mods_line(); // BUG-1022: "name version  ..." of the loaded mods, a copy under a lock (any thread)
void mods_shutdown();
extern SkHost g_host;

// input.cpp
bool input_key(int vk, const char* mode);
bool input_text(const std::string& utf8);
bool input_click(int x, int y, int button, bool release_cursor = false); // release: the real mouse again after the button-up (BUG-0804)
bool input_drag(int x1, int y1, int x2, int y2, int button);
bool input_move(int x, int y);
// press or release a mouse button and keep it held (steering by holding the button: cell stage)
bool input_button(int x, int y, int button, bool down);
bool input_wheel(int x, int y, int notches); // notches > 0: away from the user (zoom in)

// uiproc.cpp
void* ui_winproc_new(SkMod* mod, SkUiMsgFn fn, void* user, int event_flags);
void ui_winproc_disable(void* proc);
void ui_winprocs_disable_mod(SkMod* mod);

// png.cpp
bool png_write_rgb(const std::wstring& path, int w, int h, const uint8_t* rgb);

// instance.cpp
void instance_install();

// probe.cpp
std::string probe_add(uintptr_t addr);
std::string probe_report(bool clear);
void probe_clear_all();
std::string ftrace_set(const std::string& substr);

// exceptions.cpp (more below)
void exceptions_pump(); // every frame: SK_EV_FAULT for a fault caught in SporeKit / mod code
bool exceptions_last(EXCEPTION_RECORD* er, CONTEXT* ctx, double* t, DWORD* tid = nullptr); // the last fault seen (copies)
bool exceptions_stack_overflow(EXCEPTION_RECORD* er, CONTEXT* ctx, DWORD* tid, double* t); // BUG-0056
// zip.cpp
struct ZipEntry {
    std::string name; // UTF-8, '/' separated
    std::vector<uint8_t> data;
};
bool zip_write(const std::wstring& path, const std::vector<ZipEntry>& entries); // stored entries
bool read_file_tail(const std::wstring& path, size_t cap, std::vector<uint8_t>& out);
// diag.cpp
std::string diag_write_bundle(const char* reason); // report + logs + crash files + settings as one .zip
std::string diag_write_bundle_with(const char* reason, const std::string& existing_report);
void diag_read_last_problem();  // at boot: the previous run's problem (logs\last-problem.txt)
const char* diag_last_problem(); // "<what>\n<zip path>" or ""
const char* build_name();     // "GOG 2024", "Steam (the GOG 2024 code)", ...
std::string diag_env();       // the environment, several lines
std::string foreign_hooks();  // overlays / wrappers / ModAPI loaded in the game
// fault_tid: the thread that faulted (0 = unknown: the current thread, as for hang reports)
std::string diag_write_report(const char* reason, EXCEPTION_POINTERS* ep, DWORD fault_tid = 0); // path of the .txt
std::string diag_logs_dir();
void diag_context(SkMod* mod, const char* (*fn)(void*), void* user);
void diag_context_remove(SkMod* mod);
void diag_headline(SkMod* mod, const char* text); // a block at the top of reports (session summary)
std::string diag_headline_text();
// diag_files.cpp: other mods, extra / changed game files and packages (computed once, cached)
const std::string& diag_files_text();
void diag_install();          // the crash filter, ExitProcess log
void diag_after_device();     // GPU and other hooks into the log (once)
void diag_hang_report(const char* why);
void diag_dialog_report(const char* why); // BUG-0925: an error dialog of the C runtime on the main thread (once per run)
void diag_offstack_report(EXCEPTION_POINTERS* ep); // BUG-0956: the dispatch of this fault will fail (once per run)
void diag_storm_report(const char* why); // BUG-0676: one fault caught in every frame (once per run)
void diag_init_failed(int result);      // BUG-0521: App::cSporeApp::Init returned 0 (the game ends) // the watchdog: no frames while focused (once per run)
void diag_crash_test(const char* where); // tests: "thread" (unhandled) | "main"
// watchdog.cpp
void watchdog_start();
void watchdog_mark(const char* stage);
void watchdog_loop_tick();           // after every App::Canvas::Tick: the game loop is alive (BUG-0347)
std::string watchdog_dump_now();
void watchdog_dialog_test_report(bool on); // tests (kit.test.dialog report)
void watchdog_stack_here();                // the main thread, from its window procedure (WM_SK_STACK)

// cheats.cpp
int cheat_register(const char* keyword, const char* devkit_prefix, const char* desc);
void cheats_flush_pending();
void cheats_register_builtin();

// exceptions.cpp
void exceptions_install();
std::string exceptions_report();
void exceptions_clear();

// window message used to run main-thread tasks when no frames are presented
#define WM_SK_PUMP (WM_APP + 0x5C0)
#define WM_SK_PUMP_OUT (WM_APP + 0x5C1)
#define WM_SK_STACK (WM_APP + 0x5C2) // BUG-0925: the main thread logs its own call chain (watchdog_stack_here)

// focus.cpp
void focus_install_hooks();
void focus_attach_window(void* hwnd);
void wheel_seen(uint32_t& wparam, uint32_t& count); // tests (BUG-0859): the last WM_MOUSEWHEEL the game's window got
bool background_mode();
void set_background_mode(bool on, bool persist = false);
int vsync_mode();
int set_vsync_mode(int mode, bool persist = true);
void vcursor_set(int x, int y); // client coords, activates the virtual cursor
void vcursor_tick();            // auto-release after inactivity
void vcursor_hold(bool on);     // a held button keeps the virtual cursor active
void vcursor_release();         // BUG-0804: back to the real mouse now (unless a button is held)
bool vcursor_state(int& x, int& y, bool& virt); // the point GetCursorPos gives the game (client coords)
void place_test_window();
void apply_frame_limit();
std::string present_intervals(bool reset); // BUG-0779: Present interval statistic since the last reset (console)
void d3d9_note_function(const char* what, const void* p); // log the module of a hooked d3d9 function
int frame_limit_now();          // kFrameLimitMS in the game now (-1: not readable yet)
int frame_limit_own();          // the game's own value as SporeKit keeps it (BUG-0779)
unsigned frame_limit_changes(); // changes of the value by another program / the game seen
void set_frame_limit(int ms);    // console: frame.limit <ms> (33 = the game's own, 0 = none)        // test runs: lift the game's 30 fps cap ([sporekit] test_frame_ms)       // test runs: move the game window to a secondary monitor
int frame_target_now();                  // BUG-0865: 0 = auto, 1..360 = active fps cap
int set_frame_target(int fps, bool persist = true);
const char* frame_target_timer_kind();   // "high-res" / "timer" / "sleep" / "none"
void pace_frame_target();                // called at start of frame_common
bool borderless_enabled();               // BUG-0865: configured borderless state
bool borderless_applied();               // whether borders are currently stripped
bool borderless_video_windowed();        // last D3D9 Windowed flag
void borderless_video_mode(bool windowed);
bool set_borderless(bool on, bool persist = true);
void maintain_borderless();              // called outside the frame when borderless needs apply/restore
void maintain_borderless_if_needed();    // cheap check from frame_common (queues outside-frame work)
std::string borderless_status();         // console: window.borderless status line

// fixes.cpp: fixes with a switch for tests (`kit.fix <name> 0|1`): 1 (default) = fixed, 0 = the old
// behaviour, so a test can show that it still catches the bug. Plain atomics: readable from an
// exception handler without locks or allocation.
struct KitFix {
    const char* name;
    const char* what;
    volatile LONG on;
};
extern KitFix g_fix_taskdrop;    // BUG-0860: dropped tasks are destroyed outside the task lock
extern KitFix g_fix_outpump;     // BUG-0672: outside tasks wait for the frame's end, no repost loop in the game's message pump
extern KitFix g_fix_frameunwind; // BUG-0667: a frame cut off by a caught fault does not stop the later ones
extern KitFix g_fix_offstack;  // BUG-0956: a fault with the stack pointer off its thread's stack writes its report from the logger
extern KitFix g_fix_faultstorm; // BUG-0676: a fault caught in every frame is named once and writes one report
extern KitFix g_fix_longout;   // BUG-0388: a command's printf output is not cut at 8 KB
extern KitFix g_fix_stackdump; // BUG-0050: copy a suspended thread's stack, resume, then format
extern KitFix g_fix_cheatwait; // BUG-0065: commands that wait for the main thread refuse to run on it
extern KitFix g_fix_reentry;   // BUG-0115: the fault logger and the log are not re-entered by a fault
extern KitFix g_fix_hookkeep;  // BUG-0132: removed hooks keep their trampolines, a grace before FreeLibrary
extern KitFix g_fix_stackov;   // BUG-0056: a stack overflow is reported by a thread that waits beforehand
extern KitFix g_fix_crashsafe; // BUG-0127: a failed step of a crash report does not end the game
extern KitFix g_fix_hookpark;  // BUG-0202: hooks switch a stub, the function's code is written once
extern KitFix g_fix_hookfirst; // BUG-0403: a hook made after boot writes its jmp while no thread is in the bytes
extern KitFix g_fix_hookorig;  // BUG-0398: a new hook's original is set before its jump goes live
extern KitFix g_fix_iniutf;    // BUG-0142: settings with non-ASCII text are kept in UTF-16
extern KitFix g_fix_iniencode; // BUG-0245: UTF-16 BE converted, unknown encodings left alone
extern KitFix g_fix_inilock;   // BUG-0245: a named mutex per settings file; no "????" writes
extern KitFix g_fix_exitwait;  // BUG-0243: the exit waits for an update's file swaps
extern KitFix g_fix_crashtid;  // BUG-0248: a crash report names the faulting thread
extern KitFix g_fix_initfail;  // BUG-0521: a failed start of the game is reported and explained
extern KitFix g_fix_dialognote; // BUG-0925: a dialog on the main thread is named in the log (text, stack, report)
extern KitFix g_fix_hangloop;  // BUG-0347: no frames while the game loop runs (minimized) is not a hang
extern KitFix g_fix_framelimit; // BUG-0779: a frame limit set by another program is kept, not written back
extern KitFix g_fix_presentlost; // BUG-0653: a hitch over 2 s is not Present lost (game loop passes without Present needed)
extern KitFix g_fix_drawncam;  // BUG-0948: the overlay projects with the camera the frame was drawn with
extern KitFix g_fix_logprune;  // BUG-0137: old crash reports, dumps, reports and archives are removed
extern KitFix g_fix_stackvq;   // BUG-0880: no VirtualQuery while a thread is suspended (stack bounds from its TEB first)
extern KitFix g_fix_wheelmk;   // BUG-0859: the virtual wheel carries the held keys and buttons (MK_SHIFT, MK_CONTROL, ...)
extern KitFix g_fix_presentunwind; // BUG-1024: a fault caught inside Present does not leave the depth set
extern KitFix g_fix_taskcut;   // BUG-0966: a command task cut off by a caught fault is answered
extern KitFix g_fix_crashcopy; // BUG-1020: the crash report thread works on copies of the record and registers
extern KitFix g_fix_reportsafe; // BUG-1022: reports off the main thread use the cached mode and lock the mod list
extern KitFix g_fix_vehbounds; // BUG-1028: the fault logger's stack reads stay inside the readable region
extern KitFix g_fix_trireset;  // BUG-1026: the overlay state block is reset on a new device, retried after a Reset
extern KitFix g_fix_cmdkeep;   // BUG-1018: a mod's image is freed only after its running console commands returned
extern KitFix g_fix_postinit;  // BUG-1021: SK_EV_POST_INIT is not fired after a failed cSporeApp::Init
extern KitFix g_fix_offstackcap; // BUG-1520 (KIT-13): the off-stack check also after the logger's dedup and its cap
extern KitFix g_fix_reportzip;   // BUG-1521 (KIT-21): report archives written to .part, never over another of the second
extern KitFix g_fix_frametarget; // BUG-0865: live 1-360 fps cap with high-resolution waitable timer pacing
extern KitFix g_fix_borderless;  // BUG-0865: borderless windowed mode (strip WS_OVERLAPPEDWINDOW, fit monitor rect, restore WINDOWPLACEMENT)
// BUG-1033: a module's file name, "" when GetModuleFileNameW fails (a module unloaded meanwhile) or cuts the path;
// the callers' stack buffers were used whatever the call returned
inline std::wstring module_path(HMODULE m)
{
    wchar_t p[MAX_PATH];
    DWORD n = GetModuleFileNameW(m, p, MAX_PATH);
    return n && n < MAX_PATH ? std::wstring(p, n) : std::wstring();
}
inline bool fixed(const KitFix& f) { return f.on != 0; }
KitFix* kit_fix_find(const char* name);
std::vector<KitFix*> kit_fixes();

// per-thread flags (a TLS slot: no allocation, safe in an exception handler), BUG-0115
enum : uintptr_t {
    SK_TF_IN_LOG = 1, // inside the log's locked part
    SK_TF_IN_EXC = 2, // inside the exception logger or a holder of its lock
};
uintptr_t thread_flags();
void thread_flags_set(uintptr_t f, bool on);
struct ThreadFlag {
    uintptr_t f;
    bool was;
    explicit ThreadFlag(uintptr_t f_) : f(f_), was((thread_flags() & f_) != 0) { thread_flags_set(f, true); }
    ~ThreadFlag() { if (!was) thread_flags_set(f, false); }
};

// watchdog.cpp: a copy of a thread's registers and stack, taken while it is suspended for as short
// as possible (nothing that allocates or locks runs while it is suspended), BUG-0050
struct ThreadSnap {
    CONTEXT c;
    uint32_t esp;
    int n; // dwords copied from esp up
    int vq_suspended; // BUG-0880: VirtualQuery calls made while the thread was suspended (0 with kit.fix stackvq)
    uint32_t words[4096];
};
// suspends tid, copies, resumes; false (and why) for the calling thread itself or a failure.
// while_suspended: called before the resume (the old behaviour for kit.fix stackdump 0)
// (a plain function pointer: nothing may allocate on the way between the caller and the suspend)
bool thread_snapshot(DWORD tid, ThreadSnap& s, std::string* why, void (*while_suspended)(void*) = nullptr,
                     void* ctx = nullptr);
// calls a lambda through thread_snapshot's function pointer
template <class F> void call_lambda(void* f) { (*(F*)f)(); }
// test commands (kit.test ...): force the conditions of BUG-0050 / 0115 / 0132
void log_fault_test();
void exceptions_fault_test();
std::string exceptions_edge_test(); // kit.test.vehedge (BUG-1028)
void hooks_churn_test(int rounds, int threads, std::string& out, bool nogate = false);
void hooks_new_test(int rounds, int threads, std::string& out, bool split = false); // BUG-0398 / 0403 (split)
std::string hooks_live_stats(); // BUG-0403
void* test_fault_page(); // a PAGE_NOACCESS page whose first access is repaired by a test handler
void test_fault_null(); // an access violation nobody repairs (the game's handler catches it), BUG-1024 / BUG-0966
std::string present_fault_command(const char* arg); // kit.test.presentfault (BUG-1024)
std::string tri_test_command(const char* arg);      // kit.test.tri (BUG-1026)
void command_tasks_cut_off(uintptr_t sp);           // BUG-0966: answer console tasks a caught fault cut off

} // namespace sk

#define SKLOG(level, ...) ::sk::logf(&::sk::g_kit_mod, level, __VA_ARGS__)
