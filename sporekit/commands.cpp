// Built-in devkit console commands.
#include "core.h"
#include "display_logic.h"

#include <cstdio>
#include <malloc.h>
#include <memory>
#include <mutex>

#include "../sdk/include/sporekit_game.hpp"

namespace sk {

// Shared RAII kernel Event wrapper so timeouts never leak or UAF a HANDLE captured by a queued task.
struct SharedEvent {
    HANDLE h = nullptr;
    explicit SharedEvent(HANDLE handle) : h(handle) {}
    ~SharedEvent()
    {
        if (h)
            CloseHandle(h);
    }
    SharedEvent(const SharedEvent&) = delete;
    SharedEvent& operator=(const SharedEvent&) = delete;
};

// BUG-0388: a command's printf output (SkHost::out_printf, outf) went through an 8 KB buffer and was cut there
// without a word: a test reading 300 track rows got the first 97 (coop.fleet track dump), and every other long
// dump (coop.track, coop.npctrack) lost rows the same way. Now one printf may give up to kMaxOutPiece bytes; a
// longer one is cut with a line that says so. `kit.fix longout 0`: the 8 KB cut (SporeKit 0.3.8).
constexpr int kMaxOutPiece = 1 << 20;
void out_vappend(Out* o, const char* fmt, va_list ap)
{
    char buf[8192];
    va_list ap2;
    va_copy(ap2, ap);
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    if (n > 0 && n < (int)sizeof buf)
        o->text.append(buf, n);
    else if (n > 0 && !g_fix_longout.on)
        o->text.append(buf, sizeof buf - 1);
    else if (n > 0) {
        size_t want = (size_t)std::min(n, kMaxOutPiece);
        std::string big(want + 1, '\0');
        vsnprintf(big.data(), big.size(), fmt, ap2);
        o->text.append(big.data(), want);
        if (n > kMaxOutPiece)
            o->text += "\n[output cut at 1 MB]\n";
    }
    va_end(ap2);
}

SK_PRINTF(2, 3) static void outf(SkOut* o, const char* fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    out_vappend(reinterpret_cast<Out*>(o), fmt, ap);
    va_end(ap);
}

// "0x1234", "1234" (hex), "Sym::Name", "Sym::Name+0x10"
static bool parse_addr(const char* s, uintptr_t& out)
{
    std::string str = s;
    uintptr_t add = 0;
    size_t plus = str.find('+');
    if (plus != std::string::npos && plus > 0) {
        add = strtoul(str.c_str() + plus + 1, nullptr, 0);
        str = str.substr(0, plus);
    }
    if (str.size() > 2 && str[0] == '0' && (str[1] == 'x' || str[1] == 'X')) {
        out = strtoul(str.c_str(), nullptr, 16) + add;
        return true;
    }
    bool hex = !str.empty();
    for (char c : str)
        if (!isxdigit((unsigned char)c))
            hex = false;
    if (hex) {
        out = strtoul(str.c_str(), nullptr, 16) + add;
        return true;
    }
    uintptr_t a = sym(str.c_str());
    if (!a)
        return false;
    out = a + add;
    return true;
}

#define NEED(n, usage)                                   \
    if (argc < (n)) {                                    \
        outf(o, "usage: %s", usage);                     \
        return 1;                                        \
    }

static int c_help(void*, int argc, const char* const* argv, SkOut* o)
{
    for (auto& [n, h] : commands_list())
        if (argc < 2 || n.find(argv[1]) != std::string::npos)
            outf(o, "%-18s %s\n", n.c_str(), h.c_str());
    return 0;
}

static int c_ping(void*, int, const char* const*, SkOut* o)
{
    outf(o, "pong");
    return 0;
}

static int c_info(void*, int, const char* const*, SkOut* o)
{
    uint32_t mode = game_mode_id();
    outf(o, "sporekit %s instance=%d pid=%lu\n", SK_VERSION, instance_id(), GetCurrentProcessId());
    outf(o, "exe sha256=%s base=0x%08X\n", exe_sha256().c_str(), (unsigned)image_base());
    outf(o, "symbols=%u files=%s\n", (unsigned)symbols_count(), symbols_file_name().c_str());
    if (symbols_count() && symbols_build() != exe_sha256())
        outf(o, "symbols of build %s (same code as this exe)\n", symbols_build().c_str());
    outf(o, "frame=%llu fps=%.1f device=%p hwnd=%p\n", (unsigned long long)frame_index(), fps(),
         d3d_device(), game_window());
    outf(o, "frames from: %s\n", frame_source());
    outf(o, "mode=0x%08X (%s)\n", mode, game_mode_name(mode));
    outf(o, "mods:");
    for (auto* m : mods_list())
        outf(o, " %s%s", m->name.c_str(), m->module ? "" : "(unloaded)");
    return 0;
}

static int c_frame(void*, int, const char* const*, SkOut* o)
{
    outf(o, "frame=%llu fps=%.1f limit=%d own=%d changes=%u target=%d", (unsigned long long)frame_index(), fps(),
         frame_limit_now(), frame_limit_own(), frame_limit_changes(), frame_target_now());
    return 0;
}

static int c_wait_frames(void*, int argc, const char* const* argv, SkOut* o)
{
    int n = argc > 1 ? atoi(argv[1]) : 1;
    int timeout_ms = argc > 2 ? atoi(argv[2]) : 30000;
    uint64_t target = frame_index() + n;
    DWORD t0 = GetTickCount();
    while (frame_index() < target) {
        if (GetTickCount() - t0 > (DWORD)timeout_ms) {
            outf(o, "timeout at frame %llu", (unsigned long long)frame_index());
            return 1;
        }
        Sleep(5);
    }
    outf(o, "frame=%llu", (unsigned long long)frame_index());
    return 0;
}

static int c_log(void*, int argc, const char* const* argv, SkOut* o)
{
    size_t n = argc > 1 ? (size_t)atoi(argv[1]) : 40;
    for (auto& l : log_tail(n))
        outf(o, "%s\n", l.c_str());
    return 0;
}

static int c_sym(void*, int argc, const char* const* argv, SkOut* o)
{
    NEED(2, "sym <name|addr>");
    uintptr_t a;
    if (parse_addr(argv[1], a)) {
        std::string r = symbols_reverse(a);
        outf(o, "0x%08X %s", (unsigned)a, r.c_str());
        return 0;
    }
    outf(o, "not found");
    return 1;
}

static int c_sym_reload(void*, int, const char* const*, SkOut* o)
{
    bool ok = symbols_load();
    outf(o, "%u symbols from %s (mods resolve symbols at load: mod.reload them)", (unsigned)symbols_count(),
         symbols_file_name().c_str());
    return ok ? 0 : 1;
}

static int c_sym_find(void*, int argc, const char* const* argv, SkOut* o)
{
    NEED(2, "sym.find <substring> [limit]");
    size_t lim = argc > 2 ? atoi(argv[2]) : 50;
    for (auto& [n, a] : symbols_find(argv[1], lim))
        outf(o, "0x%08X %s\n", (unsigned)a, n.c_str());
    return 0;
}

static int c_mem_read(void*, int argc, const char* const* argv, SkOut* o)
{
    NEED(2, "mem.read <addr> [len=64]");
    uintptr_t a;
    if (!parse_addr(argv[1], a)) { outf(o, "bad address"); return 1; }
    size_t len = argc > 2 ? strtoul(argv[2], nullptr, 0) : 64;
    if (len > 65536) len = 65536;
    if (!skg::readable((void*)a, len)) { outf(o, "unreadable 0x%08X", (unsigned)a); return 1; }
    const uint8_t* p = (const uint8_t*)a;
    for (size_t i = 0; i < len; i += 16) {
        outf(o, "%08X ", (unsigned)(a + i));
        for (size_t j = 0; j < 16 && i + j < len; j++)
            outf(o, " %02X", p[i + j]);
        outf(o, "\n");
    }
    return 0;
}

// committed private memory of the process, walked with VirtualQuery (read-only, any thread). Under
// Wine the `env` line reports the working set, which moves by tens of MB on its own (BUG-0241 test)
static int c_mem_commit(void*, int, const char* const*, SkOut* o)
{
    MEMORY_BASIC_INFORMATION mbi;
    uintptr_t a = 0;
    uint64_t priv = 0, all = 0;
    while (VirtualQuery((void*)a, &mbi, sizeof mbi) == sizeof mbi) {
        if (mbi.State == MEM_COMMIT) {
            all += mbi.RegionSize;
            if (mbi.Type == MEM_PRIVATE)
                priv += mbi.RegionSize;
        }
        uintptr_t next = (uintptr_t)mbi.BaseAddress + mbi.RegionSize;
        if (next <= a)
            break;
        a = next;
    }
    outf(o, "commit_private_kb=%llu commit_kb=%llu\n", (unsigned long long)(priv / 1024),
         (unsigned long long)(all / 1024));
    return 0;
}

static bool unsafe_commands_allowed()
{
    if (dev_mode())
        return true;
    static int allow_ini = -1;
    if (allow_ini < 0)
        allow_ini = ini_int(mods_dirw() + L"\\sporekit.ini", "sporekit", "allow_unsafe_commands", 0) != 0 ? 1 : 0;
    return allow_ini != 0;
}

static int c_mem_write(void*, int argc, const char* const* argv, SkOut* o)
{
    if (!unsafe_commands_allowed()) {
        outf(o, "mem.write is disabled outside dev/lab mode");
        return 1;
    }
    NEED(3, "mem.write <addr> <hexbytes>");
    uintptr_t a;
    if (!parse_addr(argv[1], a)) { outf(o, "bad address"); return 1; }
    std::string hx;
    for (int i = 2; i < argc; i++) hx += argv[i];
    std::vector<uint8_t> b;
    for (size_t i = 0; i + 1 < hx.size(); i += 2)
        b.push_back((uint8_t)strtoul(hx.substr(i, 2).c_str(), nullptr, 16));
    DWORD old;
    if (!VirtualProtect((void*)a, b.size(), PAGE_EXECUTE_READWRITE, &old)) { outf(o, "VirtualProtect failed"); return 1; }
    memcpy((void*)a, b.data(), b.size());
    VirtualProtect((void*)a, b.size(), old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)a, b.size());
    outf(o, "wrote %u bytes", (unsigned)b.size());
    return 0;
}

static int c_mem_ptr(void*, int argc, const char* const* argv, SkOut* o)
{
    NEED(2, "mem.ptr <addr> [off...]   (prints each dereference)");
    uintptr_t a;
    if (!parse_addr(argv[1], a)) { outf(o, "bad address"); return 1; }
    outf(o, "0x%08X\n", (unsigned)a);
    for (int i = 2; i < argc; i++) {
        if (!skg::readable((void*)a, 4)) { outf(o, "unreadable 0x%08X", (unsigned)a); return 1; }
        a = *(uintptr_t*)a + strtol(argv[i], nullptr, 0);
        outf(o, "-> 0x%08X %s\n", (unsigned)a, symbols_reverse(a).c_str());
    }
    return 0;
}

// call <addr> <cdecl|stdcall|thiscall> [args]  args: 123, 0x10, f:1.5, s:text, @addr(sym)
static int c_call(void*, int argc, const char* const* argv, SkOut* o)
{
    if (!unsafe_commands_allowed()) {
        outf(o, "call is disabled outside dev/lab mode");
        return 1;
    }
    NEED(3, "call <addr|sym> <cdecl|stdcall|thiscall> [args: 12 0x1 f:1.5 s:text @Sym]");
    uintptr_t a;
    if (!parse_addr(argv[1], a)) { outf(o, "bad address"); return 1; }
    std::string conv = argv[2];
    uint32_t v[8] = {0};
    std::vector<std::string> strs;
    strs.reserve(8);
    int n = 0;
    for (int i = 3; i < argc && n < 8; i++, n++) {
        const char* s = argv[i];
        if (!strncmp(s, "f:", 2)) {
            float f = (float)atof(s + 2);
            memcpy(&v[n], &f, 4);
        } else if (!strncmp(s, "s:", 2)) {
            strs.push_back(s + 2);
            v[n] = (uint32_t)(uintptr_t)strs.back().c_str();
        } else if (s[0] == '@') {
            uintptr_t x;
            if (!parse_addr(s + 1, x)) { outf(o, "bad arg %s", s); return 1; }
            v[n] = (uint32_t)x;
        } else
            v[n] = (uint32_t)strtoul(s, nullptr, 0);
    }
    uint32_t r;
    using namespace skg;
    if (conv == "thiscall") {
        if (n < 1) { outf(o, "thiscall needs this as first arg"); return 1; }
        void* t = (void*)(uintptr_t)v[0];
        switch (n - 1) {
        case 0: r = thiscall<uint32_t>(a, t); break;
        case 1: r = thiscall<uint32_t>(a, t, v[1]); break;
        case 2: r = thiscall<uint32_t>(a, t, v[1], v[2]); break;
        case 3: r = thiscall<uint32_t>(a, t, v[1], v[2], v[3]); break;
        case 4: r = thiscall<uint32_t>(a, t, v[1], v[2], v[3], v[4]); break;
        case 5: r = thiscall<uint32_t>(a, t, v[1], v[2], v[3], v[4], v[5]); break;
        case 6: r = thiscall<uint32_t>(a, t, v[1], v[2], v[3], v[4], v[5], v[6]); break;
        default: r = thiscall<uint32_t>(a, t, v[1], v[2], v[3], v[4], v[5], v[6], v[7]); break;
        }
    } else if (conv == "stdcall") {
        switch (n) {
        case 0: r = stdcall_call<uint32_t>(a); break;
        case 1: r = stdcall_call<uint32_t>(a, v[0]); break;
        case 2: r = stdcall_call<uint32_t>(a, v[0], v[1]); break;
        case 3: r = stdcall_call<uint32_t>(a, v[0], v[1], v[2]); break;
        case 4: r = stdcall_call<uint32_t>(a, v[0], v[1], v[2], v[3]); break;
        case 5: r = stdcall_call<uint32_t>(a, v[0], v[1], v[2], v[3], v[4]); break;
        case 6: r = stdcall_call<uint32_t>(a, v[0], v[1], v[2], v[3], v[4], v[5]); break;
        case 7: r = stdcall_call<uint32_t>(a, v[0], v[1], v[2], v[3], v[4], v[5], v[6]); break;
        default: r = stdcall_call<uint32_t>(a, v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7]); break;
        }
    } else {
        // cdecl: caller cleans, extra zero args are harmless
        r = cdecl_call<uint32_t>(a, v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7]);
    }
    outf(o, "eax=0x%08X (%d) %s", r, (int)r, symbols_reverse(r).c_str());
    return 0;
}

static int c_cheat(void*, int argc, const char* const* argv, SkOut* o)
{
    NEED(2, "cheat <text>");
    std::string line;
    for (int i = 1; i < argc; i++) {
        if (i > 1) line += ' ';
        line += argv[i];
    }
    bool ok = cheat_exec(line.c_str());
    outf(o, "cheat '%s' -> %s", line.c_str(), ok ? "true" : "false");
    return ok ? 0 : 1;
}

static int c_shot(void*, int argc, const char* const* argv, SkOut* o)
{
    std::wstring path;
    if (argc > 1) {
        if (!unsafe_commands_allowed()) {
            outf(o, "shot <path> is disabled outside dev/lab mode");
            return 1;
        }
        path = to_windows_path(argv[1]);
    } else {
        CreateDirectoryW((mods_dirw() + L"\\shots").c_str(), nullptr);
        SYSTEMTIME st;
        GetLocalTime(&st);
        wchar_t b[64];
        swprintf(b, 64, L"\\shots\\shot-%02d%02d%02d-%03d.png", st.wHour, st.wMinute, st.wSecond,
                 st.wMilliseconds);
        path = mods_dirw() + b;
    }
    if (!d3d_device()) { outf(o, "no D3D device yet"); return 1; }
    auto ev = std::make_shared<SharedEvent>(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!ev->h) { outf(o, "CreateEvent failed"); return 1; }
    auto res = std::make_shared<std::pair<bool, std::string>>(false, "");
    request_screenshot(path, [ev, res](bool ok, std::string msg) {
        res->first = ok;
        res->second = msg;
        SetEvent(ev->h);
    });
    if (WaitForSingleObject(ev->h, 15000) != WAIT_OBJECT_0) {
        outf(o, "timeout (no frames?)");
        return 1;
    }
    outf(o, "%s", res->second.c_str());
    return res->first ? 0 : 1;
}

static int c_key(void*, int argc, const char* const* argv, SkOut* o)
{
    NEED(2, "key <vk|name> [tap|down|up|elsewhere]");
    std::string k = argv[1];
    int vk = 0;
    struct { const char* n; int vk; } names[] = {
        {"esc", VK_ESCAPE}, {"enter", VK_RETURN}, {"space", VK_SPACE}, {"tab", VK_TAB},
        {"shift", VK_SHIFT}, {"ctrl", VK_CONTROL}, {"alt", VK_MENU}, {"left", VK_LEFT},
        {"right", VK_RIGHT}, {"up", VK_UP}, {"down", VK_DOWN}, {"back", VK_BACK},
        {"f1", VK_F1}, {"f2", VK_F2}, {"f3", VK_F3}, {"f4", VK_F4}, {"f5", VK_F5},
        {"f6", VK_F6}, {"f7", VK_F7}, {"f8", VK_F8}, {"f9", VK_F9}, {"f10", VK_F10}, {"f11", VK_F11},
        {"f12", VK_F12}, {"del", VK_DELETE}, {"home", VK_HOME}, {"end", VK_END}, {"backspace", VK_BACK}};
    for (auto& nm : names)
        if (k == nm.n) vk = nm.vk;
    if (!vk && k.size() == 1)
        vk = toupper((unsigned char)k[0]);
    if (!vk)
        vk = (int)strtoul(k.c_str(), nullptr, 0);
    bool ok = input_key(vk, argc > 2 ? argv[2] : "tap");
    outf(o, "key 0x%02X %s", vk, ok ? "sent" : "failed (no window?)");
    return ok ? 0 : 1;
}

static int c_window(void*, int argc, const char* const* argv, SkOut* o)
{
    HWND w = (HWND)game_window();
    if (!w) {
        outf(o, "no window");
        return 1;
    }
    if (argc > 1 && !strcmp(argv[1], "test"))
        place_test_window();
    else if (argc > 2)
        SetWindowPos(w, nullptr, atoi(argv[1]), atoi(argv[2]), 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    RECT r;
    GetWindowRect(w, &r);
    outf(o, "window %ld %ld %ld %ld", r.left, r.top, r.right, r.bottom);
    return 0;
}

static int c_text(void*, int argc, const char* const* argv, SkOut* o)
{
    NEED(2, "text <string>");
    bool ok = input_text(argv[1]);
    outf(o, ok ? "sent" : "failed");
    return ok ? 0 : 1;
}

static int c_click(void*, int argc, const char* const* argv, SkOut* o)
{
    NEED(3, "click <x> <y> [left|right|middle] [release]");
    int b = argc > 3 ? (!strcmp(argv[3], "right") ? 1 : (!strcmp(argv[3], "middle") ? 2 : 0)) : 0;
    bool release = argc > 4 && !strcmp(argv[4], "release"); // BUG-0804: the real mouse again after the click
    bool ok = input_click(atoi(argv[1]), atoi(argv[2]), b, release);
    outf(o, ok ? "clicked" : "failed");
    return ok ? 0 : 1;
}

// tests (BUG-0804): the mouse position the game reads (GetCursorPos as hooked), client coordinates
static int c_cursor(void*, int, const char* const*, SkOut* o)
{
    int x = 0, y = 0;
    bool virt = false;
    bool ok = vcursor_state(x, y, virt);
    outf(o, "virtual=%d x=%d y=%d", virt ? 1 : 0, x, y);
    return ok ? 0 : 1;
}

static int c_drag(void*, int argc, const char* const* argv, SkOut* o)
{
    NEED(5, "drag <x1> <y1> <x2> <y2> [left|right]");
    int b = argc > 5 && !strcmp(argv[5], "right") ? 1 : 0;
    bool ok = input_drag(atoi(argv[1]), atoi(argv[2]), atoi(argv[3]), atoi(argv[4]), b);
    outf(o, ok ? "dragged" : "failed");
    return ok ? 0 : 1;
}

static int c_button(void*, int argc, const char* const* argv, SkOut* o)
{
    NEED(4, "button <x> <y> <down|up> [left|right|middle]");
    int b = argc > 4 ? (!strcmp(argv[4], "right") ? 1 : (!strcmp(argv[4], "middle") ? 2 : 0)) : 0;
    bool ok = input_button(atoi(argv[1]), atoi(argv[2]), b, !strcmp(argv[3], "down"));
    outf(o, ok ? "button %s" : "failed", argv[3]);
    return ok ? 0 : 1;
}

static int c_move(void*, int argc, const char* const* argv, SkOut* o)
{
    NEED(3, "move <x> <y>");
    bool ok = input_move(atoi(argv[1]), atoi(argv[2]));
    outf(o, ok ? "moved" : "failed");
    return ok ? 0 : 1;
}

static int c_wheel(void*, int argc, const char* const* argv, SkOut* o)
{
    NEED(4, "wheel <x> <y> <notches>");
    bool ok = input_wheel(atoi(argv[1]), atoi(argv[2]), atoi(argv[3]));
    outf(o, ok ? "wheel" : "failed");
    return ok ? 0 : 1;
}

static int c_mods(void*, int, const char* const*, SkOut* o)
{
    for (auto* m : mods_list())
        outf(o, "%-12s %-8s gen=%d %s\n", m->name.c_str(), m->module ? "loaded" : "unloaded",
             m->generation, m->info ? m->info->version : "");
    return 0;
}

static int c_mod_op(void* user, int argc, const char* const* argv, SkOut* o)
{
    if (!unsafe_commands_allowed()) {
        outf(o, "mod load/reload/unload is disabled outside dev/lab mode");
        return 1;
    }
    NEED(2, "mod.<reload|load|unload> <name>");
    std::string err;
    int op = (int)(intptr_t)user;
    bool ok = op == 0 ? mod_reload(argv[1], err) : op == 1 ? mod_load(argv[1], err) : mod_unload(argv[1], err);
    outf(o, ok ? "ok" : "error: %s", err.c_str());
    return ok ? 0 : 1;
}

static int c_hooks(void*, int, const char* const*, SkOut* o)
{
    for (auto& h : hooks_describe())
        outf(o, "%s\n", h.c_str());
    return 0;
}

static int c_mode(void*, int, const char* const*, SkOut* o)
{
    uint32_t m = game_mode_id();
    outf(o, "0x%08X %s", m, game_mode_name(m));
    return 0;
}

static int c_stack(void*, int argc, const char* const* argv, SkOut* o)
{
    int depth = argc > 1 ? atoi(argv[1]) : 24;
    static ThreadSnap snap; // 16 KB, one console thread
    static std::mutex mu;
    std::lock_guard<std::mutex> lk(mu);
    // formatting allocates: it runs after the resume (BUG-0050), unless kit.fix stackdump 0
    auto format = [&] {
        const CONTEXT& c = snap.c;
        outf(o, "eip=0x%08lX %s\nesp=0x%08lX ebp=0x%08lX\n", c.Eip, symbols_reverse(c.Eip).c_str(), c.Esp, c.Ebp);
        // heuristic: scan stack for return addresses into the exe image
        uintptr_t lo = image_base(), hi = image_base() + 0x1000000;
        int found = 0;
        for (int i = 0; i < snap.n && found < depth; i++) {
            uint32_t v = snap.words[i];
            if (v > lo && v < hi) {
                std::string r = symbols_reverse(v);
                outf(o, "  [esp+0x%04X] 0x%08X %s\n", i * 4, v, r.c_str());
                found++;
            }
        }
    };
    std::string err;
    bool now = fixed(g_fix_stackdump);
    if (!thread_snapshot(main_thread_id(), snap, &err, now ? nullptr : call_lambda<decltype(format)>, &format)) {
        outf(o, "%s", err.c_str());
        return 1;
    }
    if (now)
        format();
    return 0;
}

// stack.scan: return addresses into the exe on the main thread's stack, read from its TEB stack
// range WITHOUT suspending the thread (suspending it under Wine can hang the console when the
// thread sits in a wineserver call). Lists from the stack base (outermost frames) down; values
// below the current esp are stale leftovers, so trust the outer part most.
static int c_stack_scan(void*, int argc, const char* const* argv, SkOut* o)
{
    int depth = argc > 1 ? atoi(argv[1]) : 60;
    typedef LONG(WINAPI * NtQIT)(HANDLE, int, void*, ULONG, ULONG*);
    auto q = (NtQIT)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationThread");
    HANDLE t = OpenThread(THREAD_QUERY_INFORMATION, FALSE, main_thread_id());
    if (!q || !t) { outf(o, "cannot query the main thread"); return 1; }
    struct { LONG status; void* teb; uintptr_t pid, tid; uintptr_t mask; LONG prio, base; } bi{};
    LONG st = q(t, 0 /* ThreadBasicInformation */, &bi, sizeof bi, nullptr);
    CloseHandle(t);
    if (st < 0 || !bi.teb) { outf(o, "NtQueryInformationThread failed 0x%08lX", st); return 1; }
    uint32_t* hi = *(uint32_t**)((uint8_t*)bi.teb + 4); // NT_TIB StackBase
    uint32_t* lo = *(uint32_t**)((uint8_t*)bi.teb + 8); // NT_TIB StackLimit
    outf(o, "main thread stack %p..%p (scan from the base down)\n", lo, hi);
    uintptr_t ilo = image_base(), ihi = image_base() + 0x1000000;
    int found = 0;
    for (uint32_t* p = hi - 1; p >= lo && found < depth; p--) {
        if (!skg::readable(p, 4)) break;
        uint32_t v = *p;
        if (v > ilo && v < ihi) {
            outf(o, "  [%p] 0x%08X %s\n", (void*)p, v, symbols_reverse(v).c_str());
            found++;
        }
    }
    return 0;
}

// stack.here: runs ON the main thread (from its message loop or the frame) and lists the return
// addresses into the exe from its own esp up to the stack base: the real call chain of whatever
// the main thread is doing while it still pumps messages (a nested loop, a modal wait).
static int c_stack_here(void*, int argc, const char* const* argv, SkOut* o)
{
    int depth = argc > 1 ? atoi(argv[1]) : 80;
    uint8_t* teb = (uint8_t*)NtCurrentTeb();
    uint32_t* hi = *(uint32_t**)(teb + 4);
    volatile uint32_t marker = 0;
    uint32_t* p = (uint32_t*)&marker;
    uintptr_t ilo = image_base(), ihi = image_base() + 0x1000000;
    bool all = argc > 2 && !strcmp(argv[2], "all"); // also other modules (user32 dispatch, ntdll)
    int found = 0;
    for (; p < hi && found < depth; p++) {
        uint32_t v = *p;
        if (v > ilo && v < ihi) {
            outf(o, "  [%p] 0x%08X %s\n", (void*)p, v, symbols_reverse(v).c_str());
            found++;
        } else if (all && v > 0x10000) {
            MEMORY_BASIC_INFORMATION mbi;
            if (VirtualQuery((void*)(uintptr_t)v, &mbi, sizeof mbi) && mbi.Type == MEM_IMAGE &&
                (mbi.Protect & (PAGE_EXECUTE_READ | PAGE_EXECUTE | PAGE_EXECUTE_READWRITE))) {
                std::wstring mp = module_path((HMODULE)mbi.AllocationBase); // BUG-1033
                const wchar_t* name = mp.empty() ? L"?" : mp.c_str();
                const wchar_t* b = wcsrchr(name, L'\\');
                outf(o, "  [%p] 0x%08X %s+0x%X\n", (void*)p, v, narrow(b ? b + 1 : name).c_str(),
                     (unsigned)(v - (uintptr_t)mbi.AllocationBase));
                found++;
            }
        }
    }
    return 0;
}

static int c_bg(void*, int argc, const char* const* argv, SkOut* o)
{
    if (argc > 1)
        set_background_mode(strcmp(argv[1], "off") != 0);
    outf(o, "background mode %s", background_mode() ? "on" : "off");
    return 0;
}

// frames.source [auto|loop]: loop ignores Present and runs the frames from the game loop, as when
// another overlay takes Present over (tests of that fallback); any thread, it only sets a flag
static int c_frames_source(void*, int argc, const char* const* argv, SkOut* o)
{
    if (argc > 1)
        set_frame_source_mode(strcmp(argv[1], "loop") == 0);
    outf(o, "frames from: %s", frame_source());
    return 0;
}

static int c_exc(void*, int argc, const char* const* argv, SkOut* o)
{
    outf(o, "%s", exceptions_report().c_str());
    if (argc > 1 && !strcmp(argv[1], "clear"))
        exceptions_clear();
    return 0;
}

static int c_hang(void*, int, const char* const*, SkOut* o)
{
    outf(o, "%s", watchdog_dump_now().c_str());
    return 0;
}

static int c_probe(void*, int argc, const char* const* argv, SkOut* o)
{
    if (!unsafe_commands_allowed()) {
        outf(o, "probe is disabled outside dev/lab mode");
        return 1;
    }
    NEED(2, "probe <addr|sym> - record calls (this, args, callers)");
    uintptr_t a;
    if (!parse_addr(argv[1], a)) { outf(o, "bad address"); return 1; }
    outf(o, "%s", probe_add(a).c_str());
    return 0;
}

static int c_probe_list(void*, int argc, const char* const* argv, SkOut* o)
{
    outf(o, "%s", probe_report(argc > 1 && !strcmp(argv[1], "clear")).c_str());
    return 0;
}

static int c_ftrace(void*, int argc, const char* const* argv, SkOut* o)
{
    if (!unsafe_commands_allowed()) {
        outf(o, "ftrace is disabled outside dev/lab mode");
        return 1;
    }
    outf(o, "%s", ftrace_set(argc > 1 ? argv[1] : "").c_str());
    return 0;
}

static int c_probe_clear(void*, int, const char* const*, SkOut* o)
{
    if (!unsafe_commands_allowed()) {
        outf(o, "probe.clear is disabled outside dev/lab mode");
        return 1;
    }
    probe_clear_all();
    outf(o, "probes removed");
    return 0;
}

static int c_quit(void*, int, const char* const*, SkOut* o)
{
    if (!unsafe_commands_allowed()) {
        outf(o, "quit is disabled outside dev/lab mode");
        return 1;
    }
    outf(o, "bye");
    run_on_main([] { TerminateProcess(GetCurrentProcess(), 0); });
    return 0;
}

// kit.cam [reset] (BUG-0948): the copy of the drawn camera and how far the viewer moved by Present
static int c_kit_cam(void*, int argc, const char* const* argv, SkOut* o)
{
    outf(o, "%s\n", drawn_cam_command(argc > 1 ? argv[1] : nullptr).c_str());
    return 0;
}

// kit.fix [name [0|1]]: the fix switches (tests show with 0 that they still catch the bug)
static int c_kit_fix(void*, int argc, const char* const* argv, SkOut* o)
{
    if (argc < 2) {
        for (KitFix* f : kit_fixes())
            outf(o, "%-10s %d  %s\n", f->name, (int)f->on, f->what);
        return 0;
    }
    KitFix* f = kit_fix_find(argv[1]);
    if (!f) { outf(o, "unknown fix '%s' (kit.fix lists them)", argv[1]); return 1; }
    if (argc > 2) {
        if (!unsafe_commands_allowed()) {
            outf(o, "kit.fix is disabled outside dev/lab mode");
            return 1;
        }
        InterlockedExchange(&f->on, atoi(argv[2]) ? 1 : 0);
        SKLOG(SK_WARN, "kit.fix %s %d", f->name, (int)f->on);
    }
    outf(o, "%s %d", f->name, (int)f->on);
    return 0;
}

// kit.test.stackheap [stack|hangdump] [hold_ms]: the main thread holds the heap locks (as when it is
// suspended inside malloc) while the console thread runs `stack` / `hangdump` (BUG-0050)
static int c_test_stackheap(void*, int argc, const char* const* argv, SkOut* o)
{
    if (!unsafe_commands_allowed()) {
        outf(o, "kit.test.stackheap is disabled outside dev/lab mode");
        return 1;
    }
    bool hang = argc > 1 && !strcmp(argv[1], "hangdump");
    int hold = argc > 2 ? atoi(argv[2]) : 3000;
    auto held = std::make_shared<SharedEvent>(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!held->h) { outf(o, "CreateEvent failed"); return 1; }
    HANDLE heaps[2] = {(HANDLE)_get_heap_handle(), GetProcessHeap()};
    run_on_main([held, hold, heaps] {
        for (HANDLE h : heaps)
            HeapLock(h);
        SetEvent(held->h);
        Sleep(hold); // nothing allocates here: the heaps stay locked until the end
        for (HANDLE h : heaps)
            HeapUnlock(h);
    });
    if (WaitForSingleObject(held->h, 30000) != WAIT_OBJECT_0) {
        outf(o, "the main thread did not take the heap locks");
        return 1;
    }
    // from here until the main thread lets go nothing on this thread may allocate before the suspend
    DWORD t0 = GetTickCount();
    std::string answer;
    if (hang)
        answer = watchdog_dump_now();
    else {
        const char* av[] = {"stack", "8"};
        Out sub;
        c_stack(nullptr, 2, av, reinterpret_cast<SkOut*>(&sub));
        answer = sub.text;
    }
    DWORD dt = GetTickCount() - t0;
    outf(o, "%s answered after %lu ms (heaps held %d ms): %d bytes\n", hang ? "hangdump" : "stack", dt, hold,
         (int)answer.size());
    return 0;
}

// kit.test.stackvm [rounds] [ms]: the main thread allocates and frees 64 KB blocks (VirtualAlloc / VirtualFree:
// Wine's virtual memory lock) for <ms> while this thread takes <rounds> stack snapshots of it, as `stack`, `hangdump`
// and the watchdog do (BUG-0880). Prints the slowest snapshot and how many VirtualQuery calls ran while the main
// thread was suspended (0 with kit.fix stackvq; the old loop makes one per stack region).
static int c_test_stackvm(void*, int argc, const char* const* argv, SkOut* o)
{
    if (!unsafe_commands_allowed()) {
        outf(o, "kit.test.stackvm is disabled outside dev/lab mode");
        return 1;
    }
    int rounds = argc > 1 ? atoi(argv[1]) : 300;
    int ms = argc > 2 ? atoi(argv[2]) : 5000;
    static ThreadSnap snap;
    static std::mutex mu;
    std::lock_guard<std::mutex> lk(mu);
    auto started = std::make_shared<SharedEvent>(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!started->h) { outf(o, "CreateEvent failed"); return 1; }
    static volatile LONG allocs;
    allocs = 0;
    run_on_main([started, ms] {
        SetEvent(started->h);
        DWORD t0 = GetTickCount();
        while (GetTickCount() - t0 < (DWORD)ms) {
            void* p = VirtualAlloc(nullptr, 0x10000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
            if (p) {
                DWORD old;
                VirtualProtect(p, 0x1000, PAGE_READONLY, &old);
                VirtualFree(p, 0, MEM_RELEASE);
            }
            InterlockedIncrement(&allocs);
        }
    });
    if (WaitForSingleObject(started->h, 30000) != WAIT_OBJECT_0) {
        outf(o, "the main thread did not start the allocation loop");
        return 1;
    }
    DWORD worst = 0;
    int done = 0, vq = 0, nmin = 1 << 30, nmax = 0;
    for (int i = 0; i < rounds; i++) {
        DWORD t0 = GetTickCount();
        std::string why;
        if (!thread_snapshot(main_thread_id(), snap, &why))
            break;
        DWORD dt = GetTickCount() - t0;
        worst = dt > worst ? dt : worst;
        vq += snap.vq_suspended;
        nmin = snap.n < nmin ? snap.n : nmin;
        nmax = snap.n > nmax ? snap.n : nmax;
        done++;
        Sleep((DWORD)(ms / (rounds > 0 ? rounds : 1)));
    }
    outf(o, "stackvm: %d of %d snapshots, slowest %lu ms, vq_suspended=%d, words %d..%d, main allocs=%ld, stackvq=%d\n",
         done, rounds, worst, vq, done ? nmin : 0, nmax, (long)allocs, (int)fixed(g_fix_stackvq));
    return 0;
}

// kit.test.wheel: the last WM_MOUSEWHEEL the game's window procedure got: its key flags and delta (BUG-0859)
static int c_test_wheel(void*, int, const char* const*, SkOut* o)
{
    if (!unsafe_commands_allowed()) {
        outf(o, "kit.test.wheel is disabled outside dev/lab mode");
        return 1;
    }
    uint32_t wp = 0, n = 0;
    wheel_seen(wp, n);
    outf(o, "wheel n=%u keys=0x%04X delta=%d shift=%d ctrl=%d lbutton=%d rbutton=%d", n, wp & 0xFFFF, (int)(short)(wp >> 16),
         (wp & MK_SHIFT) ? 1 : 0, (wp & MK_CONTROL) ? 1 : 0, (wp & MK_LBUTTON) ? 1 : 0, (wp & MK_RBUTTON) ? 1 : 0);
    return 0;
}

static int c_test_fault(void* user, int, const char* const*, SkOut* o)
{
    if (!unsafe_commands_allowed()) {
        outf(o, "kit.test fault command is disabled outside dev/lab mode");
        return 1;
    }
    int which = (int)(intptr_t)user;
    if (which == 0)
        log_fault_test();
    else
        exceptions_fault_test();
    outf(o, "%s: the thread goes on", which == 0 ? "logfault" : "excfault");
    return 0;
}

static int c_test_hookchurn(void*, int argc, const char* const* argv, SkOut* o)
{
    if (!unsafe_commands_allowed()) {
        outf(o, "kit.test.hookchurn is disabled outside dev/lab mode");
        return 1;
    }
    std::string r;
    hooks_churn_test(argc > 1 ? atoi(argv[1]) : 200, argc > 2 ? atoi(argv[2]) : 3, r,
                     argc > 3 && !strcmp(argv[3], "nogate"));
    outf(o, "%s", r.c_str());
    return 0;
}

static int c_test_hooknew(void*, int argc, const char* const* argv, SkOut* o)
{
    if (!unsafe_commands_allowed()) {
        outf(o, "kit.test.hooknew is disabled outside dev/lab mode");
        return 1;
    }
    std::string r;
    hooks_new_test(argc > 1 ? atoi(argv[1]) : 200, argc > 2 ? atoi(argv[2]) : 3, r,
                   argc > 3 && !strcmp(argv[3], "split"));
    outf(o, "%s", r.c_str());
    return 0;
}

// BUG-0347 tests: the window minimized / restored / hidden / shown (the game loop goes on, no
// frames), or the main thread blocked for a while (a real hang: no frames, no loop)
static int c_test_window(void*, int argc, const char* const* argv, SkOut* o)
{
    if (!unsafe_commands_allowed()) {
        outf(o, "kit.test.window is disabled outside dev/lab mode");
        return 1;
    }
    HWND w = (HWND)game_window();
    if (!w || argc < 2) {
        outf(o, "%s", w ? "kit.test.window minimize|restore|hide|show" : "no window");
        return 1;
    }
    struct { const char* n; int cmd; } m[] = {{"minimize", SW_MINIMIZE}, {"restore", SW_RESTORE},
                                              {"hide", SW_HIDE}, {"show", SW_SHOWNA}};
    for (auto& e : m)
        if (!strcmp(argv[1], e.n)) {
            ShowWindowAsync(w, e.cmd); // any thread: the game's thread carries it out in its message pump
            Sleep(300);
            outf(o, "window %s: minimized %d visible %d", e.n, (int)IsIconic(w), (int)IsWindowVisible(w));
            return 0;
        }
    outf(o, "unknown: %s", argv[1]);
    return 1;
}

static int c_test_hang(void*, int argc, const char* const* argv, SkOut* o)
{
    if (!unsafe_commands_allowed()) {
        outf(o, "kit.test.hang is disabled outside dev/lab mode");
        return 1;
    }
    int ms = argc > 1 ? atoi(argv[1]) : 40000;
    run_on_main([ms] { Sleep(ms); });
    outf(o, "the main thread sleeps %d ms on its next frame", ms);
    return 0;
}

// BUG-0925 tests: the main thread shows a message box on its next frame (no frames while it is up, the thread pumps
// messages, as the C runtime's error box); this thread closes it after ms. "report": the watchdog also writes the
// report it writes for a runtime library box.
static BOOL CALLBACK test_dialog_find(HWND w, LPARAM l)
{
    wchar_t t[64] = L"";
    GetWindowTextW(w, t, 64);
    if (wcscmp(t, L"SporeKit test dialog"))
        return TRUE;
    *(HWND*)l = w;
    return FALSE;
}
static int c_test_dialog(void*, int argc, const char* const* argv, SkOut* o)
{
    if (!unsafe_commands_allowed()) {
        outf(o, "kit.test.dialog is disabled outside dev/lab mode");
        return 1;
    }
    int ms = argc > 1 ? atoi(argv[1]) : 6000;
    if (ms < 500 || ms > 60000)
        ms = 6000;
    watchdog_dialog_test_report(argc > 2 && !strcmp(argv[2], "report"));
    uint64_t f0 = frame_index();
    run_on_main([] {
        MessageBoxW(nullptr, L"Runtime error!\n\nR6025\n- pure virtual function call (a test)", L"SporeKit test dialog", MB_OK);
    });
    DWORD t0 = GetTickCount();
    HWND dlg = nullptr;
    while (!dlg && GetTickCount() - t0 < 10000) {
        Sleep(50);
        EnumThreadWindows(main_thread_id(), test_dialog_find, (LPARAM)&dlg);
    }
    if (!dlg) {
        outf(o, "no dialog seen within 10 s");
        return 1;
    }
    uint64_t f1 = frame_index();
    Sleep(ms);
    uint64_t f2 = frame_index();
    PostMessageW(dlg, WM_COMMAND, IDOK, 0);
    watchdog_dialog_test_report(false);
    outf(o, "dialog shown for %d ms: frames %llu before, %llu when it was up, %llu when it was closed", ms,
         (unsigned long long)f0, (unsigned long long)f1, (unsigned long long)f2);
    return 0;
}

void register_builtin_commands()
{
    SkMod* k = &g_kit_mod;
    const int A = SK_CMD_ANY_THREAD, M = SK_CMD_MAIN_THREAD;
    const int W = SK_CMD_ANY_THREAD | SK_CMD_NOT_ON_MAIN; // waits for the main thread (BUG-0065)
    command_add(k, "help", "list commands [filter]", c_help, nullptr, A);
    command_add(k, "ping", "liveness check (any thread)", c_ping, nullptr, A);
    command_add(k, "info", "versions, exe hash, frame, mode, mods", c_info, nullptr, M);
    command_add(k, "env", "the environment: game build, Windows / Wine, memory, GPU, other hooks, mods, extra game files",
                [](void*, int, const char* const*, SkOut* out) {
                    outf(out, "%s%s", diag_env().c_str(), mask_paths(diag_files_text()).c_str());
                    return 0;
                },
                nullptr, M);
    command_add(k, "crash.test", "crash.test [thread|main|stackoverflow|oom|faultthread] - make the game crash (tests of the crash report; faultthread: a repaired fault on a worker thread, no crash)",
                [](void*, int argc, const char* const* argv, SkOut* out) {
                    if (!unsafe_commands_allowed()) {
                        outf(out, "crash.test is disabled outside dev/lab mode");
                        return 1;
                    }
                    outf(out, "crashing");
                    diag_crash_test(argc > 1 ? argv[1] : "thread");
                    return 0;
                },
                nullptr, M);
    command_add(k, "report", "report [reason] - write mods\\logs\\SporeCoop-report-<time>.zip (report, logs, crashes, settings) for a bug report",
                [](void*, int argc, const char* const* argv, SkOut* out) {
                    try {
                        outf(out, "%s", diag_write_bundle(argc > 1 ? argv[1] : "requested").c_str());
                        return 0;
                    } catch (...) {
                        outf(out, "report failed (out of memory)");
                        return 1;
                    }
                },
                nullptr, M);
    command_add(k, "frame.limit", "frame.limit <ms>|auto - frame time cap (33 = the game's 30 fps, 0 = none)",
                [](void*, int argc, const char* const* argv, SkOut* out) {
                    if (argc < 2)
                        return 1;
                    set_frame_limit(strcmp(argv[1], "auto") == 0 ? -1 : atoi(argv[1]));
                    outf(out, "frame limit set");
                    return 0;
                },
                nullptr, M); // BUG-1016: apply_frame_limit runs on the main thread every frame (was any thread)
    command_add(k, "frame.target",
                "frame.target [<1-360>|auto] - live frame rate cap with high-resolution waitable timer (BUG-0865)",
                [](void*, int argc, const char* const* argv, SkOut* out) {
                    if (argc >= 2) {
                        int fps_val = 0;
                        if (!skdisp::parse_fps_arg(argv[1], fps_val)) {
                            outf(out, "usage: frame.target [<1-360>|auto]");
                            return 1;
                        }
                        set_frame_target(fps_val, true);
                    }
                    int t = frame_target_now();
                    outf(out, "frame.target target=%d (%s) fix=%d limit_ms=%d own_ms=%d fps=%.1f timer=%s", t,
                         skdisp::fps_label(t).c_str(), fixed(g_fix_frametarget) ? 1 : 0, frame_limit_now(),
                         frame_limit_own(), fps(), frame_target_timer_kind());
                    return 0;
                },
                nullptr, M);
    command_add(k, "window.borderless",
                "window.borderless [on|off|disturb] - borderless windowed mode (BUG-0865)",
                [](void*, int argc, const char* const* argv, SkOut* out) {
                    if (argc >= 2) {
                        if (!strcmp(argv[1], "disturb")) {
                            // tests: simulate Spore restoring window borders/size (maintain_borderless re-applies)
                            if (HWND w = (HWND)game_window()) {
                                LONG st = GetWindowLongW(w, GWL_STYLE);
                                SetWindowLongW(w, GWL_STYLE, st | WS_OVERLAPPEDWINDOW);
                                SetWindowPos(w, nullptr, 40, 40, 800, 600,
                                             SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
                            }
                            outf(out, "%s", borderless_status().c_str());
                            return 0;
                        }
                        bool on = false;
                        if (!skdisp::parse_bool_arg(argv[1], on)) {
                            outf(out, "usage: window.borderless [on|off]");
                            return 1;
                        }
                        set_borderless(on, true);
                    }
                    outf(out, "%s", borderless_status().c_str());
                    return 0;
                },
                nullptr, SK_CMD_OUTSIDE_FRAME);
    command_add(k, "frame", "frame counter and fps", c_frame, nullptr, A);
    command_add(k, "frame.interval", "frame.interval [reset] - Present interval statistic since the last reset (BUG-0779)",
                [](void*, int argc, const char* const* argv, SkOut* out) {
                    outf(out, "%s", present_intervals(argc > 1 && !strcmp(argv[1], "reset")).c_str());
                    return 0;
                },
                nullptr, A);
    command_add(k, "wait.frames", "wait.frames <n> [timeout_ms]", c_wait_frames, nullptr, W);
    command_add(k, "log", "log [n] - last log lines", c_log, nullptr, A);
    command_add(k, "sym", "sym <name|addr> - resolve", c_sym, nullptr, A);
    command_add(k, "sym.reload", "reload symbol files from mods/sporekit/symbols", c_sym_reload, nullptr, M);
    command_add(k, "sym.find", "sym.find <substring> [limit]", c_sym_find, nullptr, A);
    command_add(k, "mem.read", "mem.read <addr> [len]", c_mem_read, nullptr, A);
    command_add(k, "mem.write", "mem.write <addr> <hex>", c_mem_write, nullptr, M);
    command_add(k, "mem.ptr", "mem.ptr <addr> [off...] - follow pointers", c_mem_ptr, nullptr, A);
    command_add(k, "mem.commit", "committed private memory of the game (VirtualQuery walk)", c_mem_commit, nullptr, A);
    command_add(k, "call", "call <addr> <conv> [args] - call game function", c_call, nullptr, M);
    command_add(k, "cheat", "cheat <text> - run a Spore cheat", c_cheat, nullptr, M);
    command_add(k, "shot", "shot [linux path] - PNG screenshot", c_shot, nullptr, W);
    command_add(k, "key", "key <vk|name> [tap|down|up]", c_key, nullptr, A);
    command_add(k, "text", "text <string> - WM_CHAR input", c_text, nullptr, A);
    command_add(k, "window", "window [x y | test] - game window position (move it)", c_window, nullptr,
                SK_CMD_OUTSIDE_FRAME);
    command_add(k, "click", "click <x> <y> [left|right|middle] [release]", c_click, nullptr, A);
    command_add(k, "cursor", "cursor - where the game reads the mouse: virtual=0|1 x y (client)", c_cursor, nullptr, A);
    command_add(k, "move", "move <x> <y> - mouse move", c_move, nullptr, A);
    command_add(k, "button", "button <x> <y> <down|up> [left|right|middle] - press and hold / release", c_button,
                nullptr, A);
    command_add(k, "drag", "drag <x1> <y1> <x2> <y2> [left|right] - press, move, release", c_drag, nullptr, A);
    command_add(k, "wheel", "wheel <x> <y> <notches> - mouse wheel (+ zooms in)", c_wheel, nullptr, A);
    command_add(k, "mods", "list mods", c_mods, nullptr, M);
    // BUG-1035: outside the frame (a mod's on_unload removes UI windows, its new image's main makes them), not in the
    // frame's task pump inside our Present detour
    const int O = SK_CMD_OUTSIDE_FRAME;
    command_add(k, "mod.reload", "mod.reload <name> - hot reload", c_mod_op, (void*)0, O);
    command_add(k, "mod.load", "mod.load <name>", c_mod_op, (void*)1, O);
    command_add(k, "mod.unload", "mod.unload <name>", c_mod_op, (void*)2, O);
    command_add(k, "hooks", "list installed hooks", c_hooks, nullptr, A);
    command_add(k, "game.mode", "active game mode", c_mode, nullptr, M);
    command_add(k, "stack", "stack [depth] - main thread stack (works when hung)", c_stack, nullptr, W);
    command_add(k, "quit", "terminate the game", c_quit, nullptr, A);
    command_add(k, "exc", "exc [clear] - faults caught by the exception logger", c_exc, nullptr, A);
    command_add(k, "hangdump", "write the main thread stack (with DLL names) to the log", c_hang, nullptr, W);
    command_add(k, "probe", "probe <addr|sym> - trace calls without knowing the signature", c_probe, nullptr, M);
    command_add(k, "probe.list", "probe.list [clear] - recorded calls", c_probe_list, nullptr, A);
    command_add(k, "ftrace", "ftrace [substring] - log file opens (with callers) whose path contains it", c_ftrace,
                nullptr, M);
    command_add(k, "probe.clear", "remove all probes", c_probe_clear, nullptr, M);
    command_add(k, "stack.scan", "stack.scan [n] - main thread return addresses without suspending it", c_stack_scan,
                nullptr, A);
    command_add(k, "stack.here", "stack.here [n] [all] - main thread call chain, read on the main thread itself",
                c_stack_here, nullptr, M);
    command_add(k, "kit.cam", "kit.cam [reset] - the camera the overlay projects with (BUG-0948)", c_kit_cam, nullptr, A);
    command_add(k, "kit.fix", "kit.fix [name [0|1]] - fix switches (tests: 0 = the old behaviour)", c_kit_fix, nullptr, A);
    command_add(k, "kit.test.stackheap", "kit.test.stackheap [stack|hangdump] [hold_ms] - stack dump while the main thread holds the heap (BUG-0050)",
                c_test_stackheap, nullptr, A);
    command_add(k, "kit.test.stackvm", "kit.test.stackvm [rounds] [ms] - stack snapshots while the main thread allocates and frees virtual memory (BUG-0880)",
                c_test_stackvm, nullptr, A);
    command_add(k, "kit.test.wheel", "kit.test.wheel - the last mouse wheel message the game's window got (BUG-0859)", c_test_wheel, nullptr, A);
    command_add(k, "kit.test.logfault", "kit.test.logfault - a fault inside the log's lock (BUG-0115)", c_test_fault,
                (void*)0, M);
    command_add(k, "kit.test.excfault", "kit.test.excfault - a fault inside the exception logger's lock (BUG-0115)",
                c_test_fault, (void*)1, M);
    command_add(k, "kit.test.presentfault", "kit.test.presentfault [present|overlay] - tests (BUG-1024): one fault inside Present or in the overlay pass, caught by the game's handler; no argument: the Present depth, the cut-off counts and the back buffer's references",
                [](void*, int argc, const char* const* argv, SkOut* out) {
                    if (!unsafe_commands_allowed()) {
                        outf(out, "kit.test.presentfault is disabled outside dev/lab mode");
                        return 1;
                    }
                    outf(out, "%s", present_fault_command(argc > 1 ? argv[1] : nullptr).c_str());
                    return 0;
                }, nullptr, M);
    command_add(k, "kit.test.tri", "kit.test.tri [frames|fail] - tests (BUG-1026): a magenta overlay triangle at the top left for some frames; fail: the next CreateStateBlock fails",
                [](void*, int argc, const char* const* argv, SkOut* out) {
                    if (!unsafe_commands_allowed()) {
                        outf(out, "kit.test.tri is disabled outside dev/lab mode");
                        return 1;
                    }
                    outf(out, "%s", tri_test_command(argc > 1 ? argv[1] : nullptr).c_str());
                    return 0;
                }, nullptr, M);
    command_add(k, "kit.test.cmdfault", "kit.test.cmdfault - tests (BUG-0966): this command's own task faults inside a frame (the game's handler catches it); the answer must still come",
                [](void*, int, const char* const*, SkOut* out) {
                    if (!unsafe_commands_allowed()) {
                        outf(out, "kit.test.cmdfault is disabled outside dev/lab mode");
                        return 1;
                    }
                    test_fault_null();
                    outf(out, "the fault did not happen");
                    return 1;
                }, nullptr, M | SK_CMD_FRAME_ONLY);
    command_add(k, "kit.test.vehedge", "kit.test.vehedge - tests (BUG-1028): a fault with the stack pointer 8 bytes below the end of its stack's committed region; was it recorded?",
                [](void*, int, const char* const*, SkOut* out) {
                    if (!unsafe_commands_allowed()) {
                        outf(out, "kit.test.vehedge is disabled outside dev/lab mode");
                        return 1;
                    }
                    outf(out, "%s", exceptions_edge_test().c_str());
                    return 0;
                }, nullptr, A);
    command_add(k, "kit.test.hookchurn", "kit.test.hookchurn [rounds] [threads] [nogate] - hook / unhook while threads run the hook (BUG-0132; nogate: also while the hook is made, BUG-0202)",
                c_test_hookchurn, nullptr, M);
    command_add(k, "kit.test.hooknew", "kit.test.hooknew [rounds] [threads] [split] - make new hooks while threads call the functions; counts detours that ran before their original was set (BUG-0398); split: over several instructions, counts wrong results (BUG-0403)",
                c_test_hooknew, nullptr, M);
    command_add(k, "kit.test.window", "kit.test.window minimize|restore|hide|show - the game window (BUG-0347: no frames, the loop runs)",
                c_test_window, nullptr, A);
    command_add(k, "kit.test.dialog", "kit.test.dialog [ms] [report] - the main thread shows a message box for ms (no frames; BUG-0925: the watchdog names it)",
                c_test_dialog, nullptr, W);
    command_add(k, "kit.test.hang", "kit.test.hang [ms] - block the main thread on its next frame (a real hang, BUG-0347)",
                c_test_hang, nullptr, A);
    command_add(k, "kit.test.loadlib", "kit.test.loadlib <file> - load a DLL from the game folder (tests: a stand-in for another program's hooks DLL, BUG-0782)",
                [](void*, int argc, const char* const* argv, SkOut* out) {
                    if (!unsafe_commands_allowed()) {
                        outf(out, "kit.test.loadlib is disabled outside dev/lab mode");
                        return 1;
                    }
                    if (argc < 2 || strpbrk(argv[1], "\\/:"))
                        return 1; // a file name in the game folder only
                    std::wstring p = game_dir() + L"\\" + widen(argv[1]);
                    HMODULE m = LoadLibraryW(p.c_str());
                    outf(out, "%s: %p (error %lu); other hooks: %s", argv[1], (void*)m, m ? 0ul : GetLastError(),
                         foreign_hooks().c_str());
                    return m ? 0 : 1;
                },
                nullptr, M);
    command_add(k, "bg", "bg [on|off] - keep running when the window is unfocused", c_bg, nullptr, A);
    command_add(k, "frames.source", "frames.source [auto|loop] - where frames come from (loop: ignore Present, tests)",
                c_frames_source, nullptr, A);
}

} // namespace sk
