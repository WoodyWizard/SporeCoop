// Symbol database: name -> VA (for preferred image base), selected by the exe's SHA-256, or by
// its code_sha256 (sha256.cpp) when no file names this exact exe: a build that differs only in
// the PE header, resources or a signature uses the symbols of the build with the same code.
#include "core.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <map>
#include <memory>
#include <mutex>
#include <unordered_map>

namespace sk {

static SRWLOCK g_sym_lock = SRWLOCK_INIT;
static std::mutex g_load_mu; // serializes symbols_load / symbols_try_unpacked without holding g_sym_lock across I/O
static std::unordered_map<std::string, uintptr_t> g_syms; // VA at preferred base
static std::map<uintptr_t, std::string> g_by_addr;
static std::string g_hash, g_code_hash, g_build;
static std::string g_files;
static std::atomic<uintptr_t> g_pref_base{0x400000}, g_base{0x400000}, g_image_size{0};
// a packed exe (Steam DRM): the build its data belongs to, and that build's unpacked .text hash
static std::string g_pending_build, g_pending_text, g_data_hash;
// Immutable published C strings for SkHost::symbols_build() so returned pointers never dangle across reloads.
static std::vector<std::unique_ptr<std::string>> g_published_builds;
static std::atomic<const char*> g_build_cstr{""};

struct SymReadLock {
    bool held = false;
    explicit SymReadLock(bool nonblocking = false)
    {
        if (nonblocking)
            held = TryAcquireSRWLockShared(&g_sym_lock) != 0;
        else {
            AcquireSRWLockShared(&g_sym_lock);
            held = true;
        }
    }
    ~SymReadLock()
    {
        if (held)
            ReleaseSRWLockShared(&g_sym_lock);
    }
    SymReadLock(const SymReadLock&) = delete;
    SymReadLock& operator=(const SymReadLock&) = delete;
};

static void publish_build_cstr_locked(const std::string& val)
{
    if (val.empty()) {
        g_build_cstr.store("", std::memory_order_release);
        return;
    }
    for (auto& s : g_published_builds) {
        if (*s == val) {
            g_build_cstr.store(s->c_str(), std::memory_order_release);
            return;
        }
    }
    g_published_builds.push_back(std::make_unique<std::string>(val));
    g_build_cstr.store(g_published_builds.back()->c_str(), std::memory_order_release);
}

// BUG-1125 (A5 of plan 0.7.15): the GOG 2016 build (SporeApp.exe 24 888 320 bytes) is not supported since 0.7.8 and
// its symbol files are gone since 0.7.15. Its exe hash is still known: such a game loads no symbols (also when the
// files of an older SporeCoop are still in the folder) and no mod, and the player is told why (the log, the overlay).
static constexpr const char* kGog2016Sha = "922af7c7908af2614b9caca2ffb1ec2353442022fd124866105724acaa24c26e";
static std::atomic<bool> g_unsupported{false};

const char* unsupported_build_text()
{
    return g_unsupported.load(std::memory_order_acquire)
               ? "SporeCoop: this game version (GOG 2016) is not supported. Please update to the current "
                 "GOG or Steam version of Spore."
               : "";
}

uintptr_t image_base() { return g_base.load(std::memory_order_acquire); }
uintptr_t rebase(uintptr_t va)
{
    return va - g_pref_base.load(std::memory_order_acquire) + g_base.load(std::memory_order_acquire);
}
std::string exe_sha256()
{
    SymReadLock lk((thread_flags() & SK_TF_IN_EXC) != 0);
    return lk.held ? g_hash : std::string();
}
std::string symbols_build()
{
    SymReadLock lk((thread_flags() & SK_TF_IN_EXC) != 0);
    if (!lk.held)
        return {};
    return g_build.empty() ? g_hash : g_build;
}
const char* symbols_build_cstr() { return g_build_cstr.load(std::memory_order_acquire); }
std::string symbols_file_name()
{
    SymReadLock lk((thread_flags() & SK_TF_IN_EXC) != 0);
    return lk.held ? g_files : std::string();
}
size_t symbols_count()
{
    SymReadLock lk((thread_flags() & SK_TF_IN_EXC) != 0);
    return lk.held ? g_syms.size() : 0;
}

uintptr_t sym(const char* name)
{
    if (!name)
        return 0;
    SymReadLock lk((thread_flags() & SK_TF_IN_EXC) != 0);
    if (!lk.held)
        return 0;
    auto it = g_syms.find(name);
    return it == g_syms.end() ? 0 : rebase(it->second);
}

static void load_file_into(const std::wstring& path, std::unordered_map<std::string, uintptr_t>& syms)
{
    FILE* f = _wfopen(path.c_str(), L"r");
    if (!f)
        return;
    char line[1024];
    int n = 0;
    while (fgets(line, sizeof line, f)) {
        if (line[0] == '#' || line[0] == '\n' || line[0] == '\r')
            continue;
        char* eq = strchr(line, '=');
        if (!eq)
            continue;
        *eq = 0;
        uintptr_t va = (uintptr_t)strtoul(eq + 1, nullptr, 16);
        if (!va)
            continue;
        syms[line] = va;
        n++;
    }
    fclose(f);
    SKLOG(SK_INFO, "symbols: %d entries from %s", n, narrow(path).c_str());
}

// the "exe_sha256=" and "code_sha256=" values in the first lines of a symbol file
struct SymHeader {
    std::string exe, code, data, text;
};
static SymHeader file_hash_header(const std::wstring& path)
{
    SymHeader r;
    FILE* f = _wfopen(path.c_str(), L"r");
    if (!f)
        return r;
    char line[512];
    auto value = [&](const char* key, std::string& out) {
        const char* p = strstr(line, key);
        if (!p || !out.empty())
            return;
        p += strlen(key);
        while (*p && *p != '\n' && *p != '\r' && *p != ' ')
            out += *p++;
    };
    for (int i = 0; i < 10 && fgets(line, sizeof line, f); i++) {
        value("exe_sha256=", r.exe);
        value("code_sha256=", r.code);
        value("data_sha256=", r.data);
        value("text_sha256=", r.text);
    }
    fclose(f);
    return r;
}

// ImageBase as written in the exe file. The header in memory cannot be used: when Windows
// relocates the exe (ASLR, e.g. to 0x410000) it rewrites OptionalHeader.ImageBase to the actual
// base, so every symbol would be off by the relocation. Wine does not relocate the exe.
// BUG-1878: seek to e_lfanew and read IMAGE_NT_HEADERS32 directly instead of assuming it fits in 0x400 bytes.
static uintptr_t module_image_size(HMODULE mod)
{
    if (!mod)
        return 0;
    const auto* base = (const uint8_t*)mod;
    if (IsBadReadPtr(base, sizeof(IMAGE_DOS_HEADER)))
        return 0;
    const auto* dos = (const IMAGE_DOS_HEADER*)base;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0 || dos->e_lfanew > 0x100000)
        return 0;
    const auto* nt = (const IMAGE_NT_HEADERS32*)(base + dos->e_lfanew);
    if (IsBadReadPtr(nt, sizeof(IMAGE_NT_HEADERS32)))
        return 0;
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC)
        return 0;
    return nt->OptionalHeader.SizeOfImage;
}

static uintptr_t file_image_base(const wchar_t* path, uintptr_t fallback, uintptr_t* out_size = nullptr)
{
    if (!path || !*path)
        return fallback;
    FILE* f = _wfopen(path, L"rb");
    if (!f)
        return fallback;
    IMAGE_DOS_HEADER dos{};
    if (fread(&dos, 1, sizeof dos, f) != sizeof dos || dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew < 0) {
        fclose(f);
        return fallback;
    }
    IMAGE_NT_HEADERS32 nt{};
    if (_fseeki64(f, (long long)dos.e_lfanew, SEEK_SET) != 0 || fread(&nt, 1, sizeof nt, f) != sizeof nt) {
        fclose(f);
        return fallback;
    }
    fclose(f);
    if (nt.Signature != IMAGE_NT_SIGNATURE || nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC)
        return fallback;
    if (out_size)
        *out_size = nt.OptionalHeader.SizeOfImage;
    return nt.OptionalHeader.ImageBase;
}

// BUG-1878: grow buffer if GetModuleFileNameW truncates at MAX_PATH instead of using a clipped path.
static std::wstring module_file_path(HMODULE mod)
{
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        SetLastError(ERROR_SUCCESS);
        DWORD n = GetModuleFileNameW(mod, buf.data(), (DWORD)buf.size());
        if (n == 0)
            return {};
        if (n < buf.size() && GetLastError() != ERROR_INSUFFICIENT_BUFFER) {
            buf.resize(n);
            return buf;
        }
        if (buf.size() >= 32768) {
            SKLOG(SK_WARN, "symbols: GetModuleFileNameW truncated at %zu chars", buf.size());
            return {};
        }
        buf.resize(buf.size() * 2);
    }
}

struct Cand {
    std::wstring name;
    SymHeader h;
};
static std::vector<Cand> g_cands;
static std::wstring g_dir;

// the files of `build`: the ported/ModAPI ones first, then the hand-written overrides
// Builds local containers off-lock, then swaps into globals under exclusive SRWLOCK.
static bool load_build_from(const std::vector<Cand>& cands, const std::wstring& dir, const std::string& build,
                            const std::string& hash, const std::string& code_hash)
{
    std::vector<std::wstring> normal, overrides;
    for (auto& c : cands) {
        if (build.empty() || c.h.exe != build)
            continue;
        std::wstring p = dir + c.name;
        if (wcsncmp(c.name.c_str(), L"overrides", 9) == 0)
            overrides.push_back(p);
        else
            normal.push_back(p);
    }
    std::sort(normal.begin(), normal.end());
    std::sort(overrides.begin(), overrides.end());

    std::unordered_map<std::string, uintptr_t> new_syms;
    std::map<uintptr_t, std::string> new_by_addr;
    std::string new_files;
    for (auto& p : normal) {
        load_file_into(p, new_syms);
        new_files += narrow(p.substr(dir.size())) + " ";
    }
    for (auto& p : overrides) {
        load_file_into(p, new_syms);
        new_files += narrow(p.substr(dir.size())) + " ";
    }
    for (auto& [n, a] : new_syms)
        new_by_addr[a] = n;

    bool empty = new_syms.empty();
    std::string pub = empty ? std::string() : (build.empty() ? hash : build);
    {
        // Keep old containers alive until after releasing the exclusive lock so deallocation happens off-lock.
        std::unordered_map<std::string, uintptr_t> old_syms;
        std::map<uintptr_t, std::string> old_by_addr;
        std::string old_files, old_build;
        AcquireSRWLockExclusive(&g_sym_lock);
        old_syms.swap(g_syms);
        old_by_addr.swap(g_by_addr);
        old_files.swap(g_files);
        old_build.swap(g_build);
        g_syms.swap(new_syms);
        g_by_addr.swap(new_by_addr);
        g_files.swap(new_files);
        g_build = build;
        publish_build_cstr_locked(pub);
        ReleaseSRWLockExclusive(&g_sym_lock);
    }
    if (empty) {
        SKLOG(SK_ERROR, "no symbol database for this SporeApp.exe build (%s, code %s); "
                        "game-specific features are disabled",
              hash.c_str(), code_hash.c_str());
        return false;
    }
    return true;
}

bool symbols_load()
{
    std::lock_guard<std::mutex> load_lk(g_load_mu);
    HMODULE exe = GetModuleHandleW(nullptr);
    uintptr_t base = (uintptr_t)exe;

    std::wstring exe_path = module_file_path(exe);
    uintptr_t file_img_size = 0;
    uintptr_t pref_base = file_image_base(exe_path.c_str(), 0x400000, &file_img_size);
    uintptr_t img_size = module_image_size(exe);
    if (!img_size)
        img_size = file_img_size;
    g_base.store(base, std::memory_order_release);
    g_pref_base.store(pref_base, std::memory_order_release);
    g_image_size.store(img_size, std::memory_order_release);

    double t0 = now_seconds();
    std::string hash = sha256_file_hex(exe_path);
    SKLOG(SK_INFO, "exe %s sha256=%s base=0x%08X (preferred 0x%08X) hashed in %.2fs",
          narrow(exe_path).c_str(), hash.c_str(), (unsigned)base, (unsigned)pref_base,
          now_seconds() - t0);
    bool unsupported = (hash == kGog2016Sha);
    g_unsupported.store(unsupported, std::memory_order_release);
    if (unsupported) {
        std::unordered_map<std::string, uintptr_t> old_syms;
        std::map<uintptr_t, std::string> old_by_addr;
        AcquireSRWLockExclusive(&g_sym_lock);
        old_syms.swap(g_syms);
        old_by_addr.swap(g_by_addr);
        g_files.clear();
        g_build.clear();
        g_pending_build.clear();
        g_pending_text.clear();
        g_hash = hash;
        publish_build_cstr_locked({});
        ReleaseSRWLockExclusive(&g_sym_lock);
        SKLOG(SK_ERROR, "%s The co-op mod is not loaded (exe %s).", unsupported_build_text(), hash.substr(0, 8).c_str());
        return false;
    }

    std::wstring dir = mods_dirw() + L"\\sporekit\\symbols\\";
    std::vector<Cand> cands;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"*.sym").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do
            cands.push_back({fd.cFileName, file_hash_header(dir + fd.cFileName)});
        while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    // 1. files for this exact exe; 2. else files of a build with the same code (one build only)
    std::string build;
    std::string code_hash;
    std::string data_hash;
    std::string pending_build;
    std::string pending_text;
    for (auto& c : cands)
        if (c.h.exe == hash)
            build = hash;
    if (build.empty()) {
        t0 = now_seconds();
        code_hash = pe_code_sha256_hex(exe_path);
        SKLOG(SK_INFO, "exe code_sha256=%s (%.2fs)", code_hash.c_str(), now_seconds() - t0);
        for (auto& c : cands)
            if (!code_hash.empty() && c.h.code == code_hash && !c.h.exe.empty()) {
                build = c.h.exe;
                break;
            }
        if (!build.empty())
            SKLOG(SK_INFO, "symbols: no files for this exe; its code is the same as build %s, using those",
                  build.c_str());
    }
    if (build.empty()) {
        // 3. a packed exe: its data sections are those of a known build, its code is encrypted in
        // the file (Steam's SteamStub DRM since the October 2024 update): wait for the unpacked code
        data_hash = pe_data_sha256_hex(exe_path);
        for (auto& c : cands)
            if (!data_hash.empty() && c.h.data == data_hash && !c.h.exe.empty() && !c.h.text.empty()) {
                pending_build = c.h.exe;
                pending_text = c.h.text;
                SKLOG(SK_INFO, "symbols: a packed exe with the data of build %s (data_sha256=%s): "
                               "waiting for the game's unpacked code",
                      pending_build.c_str(), data_hash.c_str());
                break;
            }
    }

    {
        std::vector<Cand> old_cands;
        AcquireSRWLockExclusive(&g_sym_lock);
        g_hash = hash;
        g_code_hash = code_hash;
        g_data_hash = data_hash;
        g_dir = dir;
        old_cands.swap(g_cands);
        g_cands = cands;
        g_pending_build = pending_build;
        g_pending_text = pending_text;
        if (!pending_build.empty()) {
            g_syms.clear();
            g_by_addr.clear();
            g_files.clear();
            g_build.clear();
            publish_build_cstr_locked({});
        }
        ReleaseSRWLockExclusive(&g_sym_lock);
    }
    if (!pending_build.empty())
        return false;
    return load_build_from(cands, dir, build, hash, code_hash);
}

bool symbols_pending()
{
    SymReadLock lk((thread_flags() & SK_TF_IN_EXC) != 0);
    return lk.held && !g_pending_build.empty() && g_build.empty();
}

bool symbols_try_unpacked()
{
    std::lock_guard<std::mutex> load_lk(g_load_mu);
    std::string pending_build, pending_text, hash, code_hash;
    std::wstring dir;
    std::vector<Cand> cands;
    {
        SymReadLock lk;
        if (g_pending_build.empty() || !g_build.empty())
            return false;
        pending_build = g_pending_build;
        pending_text = g_pending_text;
        hash = g_hash;
        code_hash = g_code_hash;
        dir = g_dir;
        cands = g_cands;
    }
    double t0 = now_seconds();
    std::string mem = mem_text_sha256_hex(GetModuleHandleW(nullptr), g_pref_base.load(std::memory_order_acquire));
    bool ok = !mem.empty() && mem == pending_text;
    SKLOG(ok ? SK_INFO : SK_ERROR, "symbols: the unpacked code %s build %s (text_sha256=%s, %.2fs)",
          ok ? "is the code of" : "is NOT the code of", pending_build.c_str(), mem.c_str(), now_seconds() - t0);
    {
        AcquireSRWLockExclusive(&g_sym_lock);
        g_pending_build.clear();
        ReleaseSRWLockExclusive(&g_sym_lock);
    }
    if (!ok) {
        SKLOG(SK_ERROR, "no symbol database for this SporeApp.exe build (%s); game-specific features are disabled",
              hash.c_str());
        return false;
    }
    return load_build_from(cands, dir, pending_build, hash, code_hash);
}

std::vector<std::pair<std::string, uintptr_t>> symbols_find(const std::string& needle, size_t limit)
{
    std::vector<std::pair<std::string, uintptr_t>> out;
    std::string ln = needle;
    std::transform(ln.begin(), ln.end(), ln.begin(), ::tolower);
    SymReadLock lk;
    for (auto& [a, n] : g_by_addr) {
        std::string l = n;
        std::transform(l.begin(), l.end(), l.begin(), ::tolower);
        if (l.find(ln) != std::string::npos) {
            out.emplace_back(n, rebase(a));
            if (out.size() >= limit)
                break;
        }
    }
    return out;
}

std::string symbols_reverse(uintptr_t addr)
{
    const uintptr_t base = g_base.load(std::memory_order_acquire);
    const uintptr_t size = g_image_size.load(std::memory_order_acquire);
    const uintptr_t pref = g_pref_base.load(std::memory_order_acquire);
    if (addr < base || (size != 0 && (addr - base) >= size))
        return {};
    SymReadLock lk((thread_flags() & SK_TF_IN_EXC) != 0);
    if (!lk.held)
        return {};
    uintptr_t va = addr - base + pref;
    auto it = g_by_addr.upper_bound(va);
    if (it == g_by_addr.begin())
        return {};
    --it;
    uintptr_t off = va - it->first;
    if (off > 0x4000)
        return {};
    char b[32];
    snprintf(b, sizeof b, "+0x%X", (unsigned)off);
    return it->second + (off ? b : "");
}

} // namespace sk
