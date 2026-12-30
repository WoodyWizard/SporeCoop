// Devkit console: TCP line protocol on 127.0.0.1, command registry, main-thread queue.
//
// Request : one text line, e.g.  mem.read 0x401000 16
// Response: one JSON line {"ok":true,"out":"..."}
#include <winsock2.h>
#include <ws2tcpip.h>

#include "core.h"
#include "task_queue_logic.h"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <map>
#include <memory>
#include <mutex>

namespace sk {

// ---------------- main thread tasks ----------------
static std::mutex g_task_mu;
static std::deque<Task> g_tasks;
static DWORD g_main_tid = 0;

void set_main_thread() { g_main_tid = GetCurrentThreadId(); }
DWORD main_thread_id() { return g_main_tid; }

void run_on_main(std::function<void()> fn) { run_on_main_from(nullptr, std::move(fn)); }

// tests (BUG-0966): a task the window procedure's pump leaves for the next frame's (inside the frame the game's own
// handler catches a fault; a fault in a message the game's loop dispatches ends the game)
void run_on_main_in_frame(std::function<void()> fn)
{
    std::lock_guard<std::mutex> lk(g_task_mu);
    g_tasks.emplace_back(std::move(fn), nullptr, true);
}

void run_on_main_from(const void* code, std::function<void()> fn)
{
    {
        std::lock_guard<std::mutex> lk(g_task_mu);
        g_tasks.emplace_back(std::move(fn), code, false);
    }
    // also wake the window procedure: works during loading screens / broken frames
    if (GetCurrentThreadId() != g_main_tid)
        if (HWND w = (HWND)game_window())
            PostMessageW(w, WM_SK_PUMP, 0, 0);
}

// tasks that must not run inside IDirect3DDevice9::Present (DXVK holds its locks there):
// anything that may create D3D resources, e.g. Spore UI windows (fonts, textures)
static std::deque<Task> g_out_tasks;

void run_outside_frame(std::function<void()> fn) { run_outside_frame_from(nullptr, std::move(fn)); }

void run_outside_frame_from(const void* code, std::function<void()> fn)
{
    {
        std::lock_guard<std::mutex> lk(g_task_mu);
        g_out_tasks.emplace_back(std::move(fn), code, false);
    }
    if (HWND w = (HWND)game_window())
        PostMessageW(w, WM_SK_PUMP_OUT, 0, 0);
}

void run_outside_frame_owned_from(SkTaskFn fn, SkTaskDestroyFn destroy, void* user)
{
    if (!fn && !destroy)
        return;
    {
        std::lock_guard<std::mutex> lk(g_task_mu);
        g_out_tasks.push_back(make_owned_task(fn, destroy, user));
    }
    if (HWND w = (HWND)game_window())
        PostMessageW(w, WM_SK_PUMP_OUT, 0, 0);
}

// BUG-0672: the repost at once looped for ever when the frame flag stayed set after a fault the game's handler caught
// (kit.fix frameunwind clears it after App::Canvas::Tick, but Canvas::Tick's PeekMessage loop got the reposted message
// back every time and never returned: no frame ran again). With kit.fix outpump the tasks wait for the frame's end
// (d3d9hook.cpp: the end of a frame, of Present, or the cut-off), which posts the message again.
static std::atomic<bool> g_out_deferred{false};

void outside_tasks_resume()
{
    if (!g_out_deferred.exchange(false, std::memory_order_acq_rel))
        return;
    if (HWND w = (HWND)game_window())
        PostMessageW(w, WM_SK_PUMP_OUT, 0, 0);
}

void pump_outside_tasks()
{
    command_tasks_cut_off((uintptr_t)__builtin_frame_address(0)); // BUG-0966
    if (in_frame()) { // called from a message dispatched inside Present: try again later
        if (fixed(g_fix_outpump)) {
            g_out_deferred.store(true, std::memory_order_release);
            return;
        }
        if (HWND w = (HWND)game_window())
            PostMessageW(w, WM_SK_PUMP_OUT, 0, 0);
        return;
    }
    // BUG-1878: drain at most the tasks already queued on entry (so re-enqueued tasks wait for next frame)
    // and cap total pump time at 8 ms while always running at least 1 task for forward progress.
    size_t limit = 0;
    {
        std::lock_guard<std::mutex> lk(g_task_mu);
        limit = std::min<size_t>(g_out_tasks.size(), 256);
    }
    if (limit == 0)
        return;
    LARGE_INTEGER freq{}, t0{};
    bool have_qpc = QueryPerformanceFrequency(&freq) && freq.QuadPart > 0 && QueryPerformanceCounter(&t0);
    uint64_t tick0 = GetTickCount64();
    for (size_t ran = 0; ran < limit; ran++) {
        if (ran > 0) {
            bool over = false;
            if (have_qpc) {
                LARGE_INTEGER now{};
                if (QueryPerformanceCounter(&now))
                    over = (double)(now.QuadPart - t0.QuadPart) * 1000.0 / (double)freq.QuadPart >= 8.0;
            } else {
                over = GetTickCount64() - tick0 >= 8;
            }
            if (over)
                break;
        }
        Task task;
        {
            std::lock_guard<std::mutex> lk(g_task_mu);
            if (g_out_tasks.empty())
                return;
            task = std::move(g_out_tasks.front());
            g_out_tasks.pop_front();
        }
        if (task.fn)
            task.fn();
    }
    bool more = false;
    {
        std::lock_guard<std::mutex> lk(g_task_mu);
        more = !g_out_tasks.empty();
    }
    if (more) {
        if (fixed(g_fix_outpump))
            g_out_deferred.store(true, std::memory_order_release);
        else if (HWND w = (HWND)game_window())
            PostMessageW(w, WM_SK_PUMP_OUT, 0, 0);
    }
}

// BUG-0060: a hot reload frees the old image of a mod; a task it queued (and the window procedure
// postponed while a message was dispatched inside Present) would then call into unmapped memory
size_t drop_tasks_in(uintptr_t lo, uintptr_t hi)
{
    // BUG-0860 / BUG-2221: dropped tasks (and owned payloads) are destroyed after g_task_mu is unlocked
    // (task_drop.h); `kit.fix taskdrop 0`: under it
    return drop_tasks(g_task_mu, {&g_tasks, &g_out_tasks},
                      [&](const Task& t) { return task_in_range(t, lo, hi); }, fixed(g_fix_taskdrop));
}

struct DelayedTask {
    uint64_t due;
    std::function<void()> fn;
};
static std::vector<DelayedTask> g_delayed;

void run_after_frames(int frames, std::function<void()> fn)
{
    std::lock_guard<std::mutex> lk(g_task_mu);
    g_delayed.push_back({frame_index() + (uint64_t)(frames > 0 ? frames : 0), std::move(fn)});
}

void pump_main_tasks()
{
    command_tasks_cut_off((uintptr_t)__builtin_frame_address(0)); // BUG-0966
    std::vector<std::function<void()>> due;
    {
        std::lock_guard<std::mutex> lk(g_task_mu);
        uint64_t f = frame_index();
        for (size_t i = 0; i < g_delayed.size();) {
            if (g_delayed[i].due <= f) {
                due.push_back(std::move(g_delayed[i].fn));
                g_delayed.erase(g_delayed.begin() + i);
            } else
                i++;
        }
    }
    for (auto& fn : due)
        fn();
    for (int guard = 0; guard < 256; guard++) {
        Task task;
        {
            std::lock_guard<std::mutex> lk(g_task_mu);
            if (g_tasks.empty() || (g_tasks.front().frame_only && !in_frame()))
                return;
            task = std::move(g_tasks.front());
            g_tasks.pop_front();
        }
        if (task.fn)
            task.fn();
    }
}

// ---------------- command registry ----------------
struct Cmd {
    SkMod* mod;
    std::string help;
    SkCommandFn fn;
    void* user;
    int flags;
};
static std::mutex g_cmd_mu;
static std::map<std::string, Cmd> g_cmds;

// BUG-1018: a mod's commands running now (under g_cmd_mu). An any-thread command (coop.sample on the console's thread)
// ran on while mod.unload / mod.reload freed its DLL on the main thread: the thread came back into unmapped code. The
// count is taken under the same lock as the command's lookup, so once commands_remove_all has run no new call starts;
// unload_from waits for the running ones (commands_wait_idle). `kit.fix cmdkeep 0`: no count, no wait.
struct CmdBusy {
    int main = 0;  // on the main thread (only nested in the unload itself: it cannot wait for them)
    int other = 0; // on other threads
};
static std::map<SkMod*, CmdBusy> g_busy;
static std::condition_variable g_busy_cv;

// a found command, counted as running until release (the lookup's lock held by the caller)
static bool cmd_hold_locked(const Cmd& c)
{
    if (!c.mod || c.mod->builtin || !fixed(g_fix_cmdkeep))
        return false;
    CmdBusy& b = g_busy[c.mod];
    (GetCurrentThreadId() == g_main_tid ? b.main : b.other)++;
    return true;
}

static void cmd_release(SkMod* mod, bool held)
{
    if (!held)
        return;
    {
        std::lock_guard<std::mutex> lk(g_cmd_mu);
        CmdBusy& b = g_busy[mod];
        (GetCurrentThreadId() == g_main_tid ? b.main : b.other)--;
    }
    g_busy_cv.notify_all();
}

struct CmdHeld {
    SkMod* mod;
    bool held;
    ~CmdHeld() { cmd_release(mod, held); }
};

bool commands_wait_idle(SkMod* mod, DWORD ms, std::string& why)
{
    std::unique_lock<std::mutex> lk(g_cmd_mu);
    auto idle = [&] { return g_busy[mod].other == 0; };
    if (g_busy[mod].main) {
        why = std::to_string(g_busy[mod].main) + " of its commands run on the main thread around this unload";
        return false;
    }
    if (idle())
        return true;
    int n = g_busy[mod].other;
    DWORD t0 = GetTickCount();
    bool ok = g_busy_cv.wait_for(lk, std::chrono::milliseconds(ms), idle);
    if (!ok)
        why = std::to_string(g_busy[mod].other) + " of its commands still run on other threads after " + std::to_string(ms) + " ms";
    else
        SKLOG(SK_INFO, "unload of %s waited %lu ms for %d running command(s) (BUG-1018)", mod->name.c_str(),
              GetTickCount() - t0, n);
    return ok;
}

int command_add(SkMod* mod, const char* name, const char* help, SkCommandFn fn, void* user,
                int flags)
{
    std::lock_guard<std::mutex> lk(g_cmd_mu);
    g_cmds[name] = Cmd{mod, help ? help : "", fn, user, flags};
    return 0;
}

void commands_remove_all(SkMod* mod)
{
    std::lock_guard<std::mutex> lk(g_cmd_mu);
    for (auto it = g_cmds.begin(); it != g_cmds.end();)
        if (it->second.mod == mod)
            it = g_cmds.erase(it);
        else
            ++it;
}

std::vector<std::pair<std::string, std::string>> commands_list()
{
    std::lock_guard<std::mutex> lk(g_cmd_mu);
    std::vector<std::pair<std::string, std::string>> v;
    for (auto& [n, c] : g_cmds)
        v.emplace_back(n, c.help);
    return v;
}

std::vector<std::string> split_args(const std::string& line)
{
    std::vector<std::string> out;
    std::string cur;
    bool inq = false, have = false;
    for (size_t i = 0; i < line.size(); i++) {
        char c = line[i];
        if (inq) {
            if (c == '\\' && i + 1 < line.size()) {
                cur += line[++i];
            } else if (c == '"')
                inq = false;
            else
                cur += c;
        } else if (c == '"') {
            inq = true;
            have = true;
        } else if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            if (have || !cur.empty())
                out.push_back(cur);
            cur.clear();
            have = false;
        } else
            cur += c;
    }
    if (have || !cur.empty())
        out.push_back(cur);
    return out;
}

// BUG-0966: a console command run as a main-thread (or outside-frame) task that faults, with the game's own handler
// catching the fault, never came back: its request was never answered, the client waited for ever (the lab's 90 s
// timeout) and every later line of that connection queued behind it. Seen with coop.puppet respawn whose destroy
// faulted in a first version of BUG-0930's fix; the frames went on (BUG-0667). A running task is noted with its stack
// address (main thread only); the next pump or game loop pass at or above it (not nested inside it) finds the note
// still there: the task was cut off and its request is answered with an error. `kit.fix taskcut 0`: no answer.
struct RunningCmd {
    uint64_t id;
    uintptr_t sp;
    std::string name;
    SkMod* mod = nullptr;
    bool held = false;
    std::function<void(const std::string&)> answer;
};
static std::vector<RunningCmd> g_running; // innermost last; the main thread only
static uint64_t g_running_ids;
static uint32_t g_cmds_cut;

static void running_cut(RunningCmd& r)
{
    g_cmds_cut++;
    if (r.held) {
        cmd_release(r.mod, true);
        r.held = false;
    }
    SKLOG(SK_WARN, "console: the command '%s' was cut off by a fault the game's handler caught (%u so far); "
                   "it is answered with an error (BUG-0966)", r.name.c_str(), g_cmds_cut);
    if (r.answer)
        r.answer("error: '" + r.name + "' was cut off by a fault the game's handler caught (the exception is in the "
                 "SporeKit log); the game goes on");
}

void command_tasks_cut_off(uintptr_t sp)
{
    if (g_running.empty() || GetCurrentThreadId() != g_main_tid)
        return;
    while (!g_running.empty() && sp >= g_running.back().sp) {
        RunningCmd r = std::move(g_running.back());
        g_running.pop_back();
        running_cut(r);
    }
}

static uint64_t running_begin(uintptr_t sp, const std::string& name, SkMod* mod, bool& held_flag,
                              std::function<void(const std::string&)> answer)
{
    if (!fixed(g_fix_taskcut) || GetCurrentThreadId() != g_main_tid)
        return 0;
    uint64_t id = ++g_running_ids;
    // Transfer the CmdHeld release responsibility into RunningCmd so both normal return (running_end)
    // and Win32 SEH unwind (running_cut, where DWARF2 skips ~CmdHeld) release g_busy[mod].main once.
    bool take = held_flag;
    held_flag = false;
    // sp: the task's own frame (a pump or game loop pass later at or above it is not nested inside it)
    g_running.push_back({id, sp, name, mod, take, std::move(answer)});
    return id;
}

static void running_end(uint64_t id)
{
    while (id && !g_running.empty()) {
        RunningCmd r = std::move(g_running.back());
        g_running.pop_back();
        if (r.id == id) {
            if (r.held) {
                cmd_release(r.mod, true);
                r.held = false;
            }
            return;
        }
        running_cut(r); // a task nested inside this one that a fault cut off
    }
}

struct RunningGuard {
    uint64_t id = 0;
    explicit RunningGuard(uint64_t id_) : id(id_) {}
    void finish()
    {
        if (id) {
            uint64_t cur = id;
            id = 0;
            running_end(cur);
        }
    }
    ~RunningGuard() { finish(); }
    RunningGuard(const RunningGuard&) = delete;
    RunningGuard& operator=(const RunningGuard&) = delete;
};

static int run_cmd(const Cmd& c, const std::vector<std::string>& args, std::string& out)
{
    std::vector<const char*> argv;
    for (auto& a : args)
        argv.push_back(a.c_str());
    Out o;
    int r = c.fn(c.user, (int)argv.size(), argv.data(), reinterpret_cast<SkOut*>(&o));
    out += o.text;
    return r;
}

// Executes a full line. If from_main is false and the command needs the main
// thread, the call is marshalled and waited for.
int command_exec_line(const std::string& line, std::string& out, bool from_main)
{
    auto args = split_args(line);
    if (args.empty())
        return 0;
    Cmd c;
    CmdHeld held{nullptr, false}; // BUG-1018: a command run on this thread below is counted from its lookup on
    {
        std::lock_guard<std::mutex> lk(g_cmd_mu);
        auto it = g_cmds.find(args[0]);
        if (it == g_cmds.end()) {
            out += "unknown command: " + args[0] + " (try 'help')";
            return 1;
        }
        c = it->second;
        if (from_main || (c.flags & SK_CMD_ANY_THREAD)) {
            held.mod = c.mod;
            held.held = cmd_hold_locked(c);
        }
    }
    // A nested cheat or command_exec cannot wait for the end of its own Present.
    // Re-resolve the name outside the frame and let unload cancel the request by code address.
    if (from_main && (c.flags & SK_CMD_OUTSIDE_FRAME) && in_frame()) {
        run_outside_frame_from((const void*)c.fn, [line, name = args[0]] {
            std::string result;
            if (command_exec_line(line, result, true))
                SKLOG(SK_WARN, "deferred command failed: %s", name.c_str());
        });
        out += "queued outside Present";
        return 0;
    }
    // on the main thread a command that waits for the next frames (or suspends the main thread)
    // waits for itself: the game stops (BUG-0065, the cheat console `sk shot`)
    if ((c.flags & SK_CMD_NOT_ON_MAIN) && GetCurrentThreadId() == main_thread_id() && fixed(g_fix_cheatwait)) {
        out += "'" + args[0] + "' waits for the game's frames and cannot run on the game's own thread "
               "(the cheat console): use the devkit console (tools/sporectl.py)";
        return 1;
    }
    if (from_main || (c.flags & SK_CMD_ANY_THREAD)) {
        RunningGuard rg(running_begin((uintptr_t)__builtin_frame_address(0), args[0], held.mod, held.held, nullptr));
        int rc = run_cmd(c, args, out);
        rg.finish();
        return rc;
    }

    struct Req {
        HANDLE ev = nullptr;
        std::string out;
        int rc = -1;
        std::vector<std::string> args;
        std::string name;
        ~Req()
        {
            if (ev)
                CloseHandle(ev);
        }
    };
    auto req = std::make_shared<Req>();
    req->ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!req->ev) {
        out += "error: CreateEvent failed";
        return 1;
    }
    req->args = args;
    req->name = args[0];
    auto post = (c.flags & SK_CMD_OUTSIDE_FRAME) ? run_outside_frame
                : (c.flags & SK_CMD_FRAME_ONLY)    ? run_on_main_in_frame
                                                   : run_on_main;
    post([req] {
        Cmd cc;
        bool h;
        {
            std::lock_guard<std::mutex> lk(g_cmd_mu);
            auto it = g_cmds.find(req->name);
            if (it == g_cmds.end()) {
                req->out = "command vanished";
                SetEvent(req->ev);
                return;
            }
            cc = it->second;
            h = cmd_hold_locked(cc);
        }
        CmdHeld held{cc.mod, h};
        // BUG-0966 / BUG-1758: answered with an error and CmdHeld released if a caught fault cuts the command off
        RunningGuard rg(running_begin((uintptr_t)__builtin_frame_address(0), req->name, held.mod, held.held,
                                      [req](const std::string& t) {
                                          req->out = t;
                                          req->rc = 1;
                                          SetEvent(req->ev);
                                      }));
        req->rc = run_cmd(cc, req->args, req->out);
        rg.finish();
        SetEvent(req->ev);
    });
    DWORD w = WaitForSingleObject(req->ev, 60000);
    if (w != WAIT_OBJECT_0) {
        out += "timeout: main thread did not run the command within 60s (game loading or "
               "no frames yet)";
        return 2; // req (and its ev handle) stays alive until the queued lambda drops it
    }
    out += req->out;
    return req->rc;
}

// ---------------- TCP server ----------------
// One thread, select() over all clients: no thread is created per connection (thread
// start-up can stall in a second Wine instance while the first one runs).
static SOCKET g_listen = INVALID_SOCKET;

struct Client {
    SOCKET s;
    std::string in;
    bool eof = false;
    bool send_err = false;
    // in-flight request (requests of one client are answered in order)
    std::shared_ptr<std::string> pending_out;
    std::shared_ptr<int> pending_rc;
    std::shared_ptr<bool> pending_done;
    std::deque<std::string> queue;
    std::string outbuf;
};

static void send_all(SOCKET s, const std::string& d)
{
    size_t off = 0;
    while (off < d.size()) {
        int r = send(s, d.data() + off, (int)(d.size() - off), 0);
        if (r <= 0)
            return;
        off += r;
    }
}

static std::string json_reply(int rc, const std::string& out)
{
    return std::string("{\"ok\":") + (rc == 0 ? "true" : "false") + ",\"rc\":" + std::to_string(rc) +
           ",\"out\":\"" + json_escape(out) + "\"}\n";
}

static bool starts_with_icase(const std::string& s, size_t off, const char* prefix)
{
    for (size_t i = 0; prefix[i]; i++) {
        if (off + i >= s.size())
            return false;
        unsigned char a = (unsigned char)s[off + i];
        unsigned char b = (unsigned char)prefix[i];
        if (a >= 'A' && a <= 'Z')
            a = (unsigned char)(a + ('a' - 'A'));
        if (b >= 'A' && b <= 'Z')
            b = (unsigned char)(b + ('a' - 'A'));
        if (a != b)
            return false;
    }
    return true;
}

// Reject HTTP request smuggling (cross-origin browser POST/GET/etc. or HTTP header lines).
static bool is_http_smuggling_line(const std::string& line)
{
    size_t i = 0;
    while (i < line.size() && (line[i] == ' ' || line[i] == '\t'))
        i++;
    static const char* const kMethods[] = {"GET",    "POST",  "PUT",     "HEAD",  "OPTIONS",
                                           "DELETE", "PATCH", "CONNECT", "TRACE"};
    for (const char* m : kMethods) {
        size_t len = strlen(m);
        if (starts_with_icase(line, i, m) && i + len < line.size() &&
            (line[i + len] == ' ' || line[i + len] == '\t'))
            return true;
    }
    static const char* const kHeaders[] = {"Host:",        "Content-",   "Origin:",     "Referer:",
                                           "User-Agent:",  "Accept:",    "Accept-",     "Cookie:",
                                           "Connection:",  "Sec-Fetch-", "Transfer-Encoding:"};
    for (const char* h : kHeaders) {
        if (starts_with_icase(line, i, h))
            return true;
    }
    return false;
}

static std::mutex g_done_mu; // protects pending_* written by the main thread

static void start_next(Client& c)
{
    while (!c.pending_done && !c.queue.empty()) {
        std::string line = c.queue.front();
        c.queue.pop_front();
        if (is_http_smuggling_line(line)) {
            SKLOG(SK_WARN, "console: rejected HTTP-like input and closed connection");
            c.send_err = true;
            c.queue.clear();
            c.outbuf.clear();
            return;
        }
        auto args = split_args(line);
        if (args.empty())
            continue;
        Cmd cmd;
        bool found, h = false;
        {
            std::lock_guard<std::mutex> lk(g_cmd_mu);
            auto it = g_cmds.find(args[0]);
            found = it != g_cmds.end();
            if (found) {
                cmd = it->second;
                if (cmd.flags & SK_CMD_ANY_THREAD)
                    h = cmd_hold_locked(cmd); // BUG-1018
            }
        }
        if (!found) {
            c.outbuf += json_reply(1, "unknown command: " + args[0] + " (try 'help')");
            continue;
        }
        if (cmd.flags & SK_CMD_ANY_THREAD) {
            CmdHeld held{cmd.mod, h};
            std::string out;
            int rc = run_cmd(cmd, args, out);
            c.outbuf += json_reply(rc, out);
            continue;
        }
        auto out = std::make_shared<std::string>();
        auto rc = std::make_shared<int>(-1);
        auto done = std::make_shared<bool>(false);
        c.pending_out = out;
        c.pending_rc = rc;
        c.pending_done = done;
        std::string name = args[0];
        auto post = (cmd.flags & SK_CMD_OUTSIDE_FRAME) ? run_outside_frame
                    : (cmd.flags & SK_CMD_FRAME_ONLY)    ? run_on_main_in_frame
                                                         : run_on_main;
        post([out, rc, done, args, name] {
            Cmd cc;
            bool ok, h = false;
            {
                std::lock_guard<std::mutex> lk(g_cmd_mu);
                auto it = g_cmds.find(name);
                ok = it != g_cmds.end();
                if (ok) {
                    cc = it->second;
                    h = cmd_hold_locked(cc); // BUG-1018
                }
            }
            CmdHeld held{cc.mod, h};
            std::string o;
            // BUG-0966 / BUG-1758: answered with an error and CmdHeld released if a caught fault cuts the command off
            RunningGuard rg(ok ? running_begin((uintptr_t)__builtin_frame_address(0), name, held.mod, held.held,
                                               [out, rc, done](const std::string& t) {
                                                   std::lock_guard<std::mutex> lk(g_done_mu);
                                                   *out = t;
                                                   *rc = 1;
                                                   *done = true;
                                               })
                               : 0);
            int r = ok ? run_cmd(cc, args, o) : 1;
            rg.finish();
            std::lock_guard<std::mutex> lk(g_done_mu);
            *out = ok ? o : "command vanished";
            *rc = r;
            *done = true;
        });
    }
}

static DWORD WINAPI server_thread(void*)
{
    // Non-blocking sockets polled every few ms: Wine's select()/blocking close can
    // stall for tens of seconds in a second game process sharing the wineserver.
    std::vector<Client> clients;
    SKLOG(SK_DEBUG, "console thread %lu running", GetCurrentThreadId());
    u_long nb = 1;
    ioctlsocket(g_listen, FIONBIO, &nb);
    for (;;) {
        bool idle = true;
        SOCKET s = accept(g_listen, nullptr, nullptr);
        if (s != INVALID_SOCKET) {
            idle = false;
            ioctlsocket(s, FIONBIO, &nb);
            if (clients.size() < 32)
                clients.push_back(Client{s});
            else
                closesocket(s);
        }
        for (size_t i = 0; i < clients.size();) {
            Client& c = clients[i];
            bool recv_err = false;
            if (!c.eof && !c.send_err) {
                char tmp[4096];
                int r = recv(c.s, tmp, sizeof tmp, 0);
                if (r == 0) {
                    c.eof = true;
                } else if (r < 0) {
                    int e = WSAGetLastError();
                    if (e != WSAEWOULDBLOCK)
                        recv_err = true;
                } else {
                    idle = false;
                    c.in.append(tmp, r);
                    size_t nl;
                    while ((nl = c.in.find('\n')) != std::string::npos) {
                        std::string line = c.in.substr(0, nl);
                        c.in.erase(0, nl + 1);
                        if (!line.empty() && line.back() == '\r')
                            line.pop_back();
                        if (is_http_smuggling_line(line)) {
                            SKLOG(SK_WARN, "console: rejected HTTP-like input and closed connection");
                            recv_err = true;
                            c.send_err = true;
                            c.in.clear();
                            c.queue.clear();
                            c.outbuf.clear();
                            break;
                        }
                        if (!line.empty())
                            c.queue.push_back(line);
                    }
                    if (c.in.size() > (1u << 20))
                        recv_err = true;
                }
            }
            if (c.pending_done) {
                std::lock_guard<std::mutex> lk(g_done_mu);
                if (*c.pending_done) {
                    c.outbuf += json_reply(*c.pending_rc, *c.pending_out);
                    c.pending_done.reset();
                    c.pending_out.reset();
                    c.pending_rc.reset();
                    idle = false;
                }
            }
            if (!c.send_err && !recv_err)
                start_next(c);
            while (!c.send_err && !c.outbuf.empty()) {
                int w = send(c.s, c.outbuf.data(), (int)c.outbuf.size(), 0);
                if (w > 0) {
                    c.outbuf.erase(0, w);
                    idle = false;
                } else if (w < 0 && WSAGetLastError() == WSAEWOULDBLOCK) {
                    break;
                } else {
                    c.send_err = true;
                    c.outbuf.clear();
                    c.queue.clear();
                    break;
                }
            }
            // Keep half-closed (EOF) connections until queued commands and buffered replies finish sending;
            // drop broken sockets once no in-flight main-thread reply is pending.
            bool close_now = (c.send_err || recv_err)
                                 ? !c.pending_done
                                 : (c.eof && !c.pending_done && c.outbuf.empty() && c.queue.empty());
            if (close_now) {
                closesocket(c.s);
                clients.erase(clients.begin() + i);
            } else
                i++;
        }
        if (idle)
            Sleep(5);
    }
    return 0;
}

#ifndef SO_EXCLUSIVEADDRUSE
#define SO_EXCLUSIVEADDRUSE ((int)(~SO_REUSEADDR))
#endif

bool console_start(int port)
{
    if (port <= 0 || port > 65535) {
        SKLOG(SK_INFO, "console: disabled (port %d)", port);
        return false;
    }
    WSADATA wd;
    if (WSAStartup(MAKEWORD(2, 2), &wd) != 0) {
        SKLOG(SK_ERROR, "WSAStartup failed");
        return false;
    }
    g_listen = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (g_listen == INVALID_SOCKET)
        return false;
    BOOL yes = TRUE;
    setsockopt(g_listen, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char*)&yes, sizeof yes);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons((u_short)port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(g_listen, (sockaddr*)&a, sizeof a) != 0 || listen(g_listen, 8) != 0) {
        SKLOG(SK_ERROR, "console: cannot listen on 127.0.0.1:%d (err %d)", port, WSAGetLastError());
        closesocket(g_listen);
        g_listen = INVALID_SOCKET;
        return false;
    }
    HANDLE t = CreateThread(nullptr, 0, server_thread, nullptr, 0, nullptr);
    if (t)
        CloseHandle(t);
    SKLOG(SK_INFO, "console listening on 127.0.0.1:%d", port);
    return true;
}

} // namespace sk
