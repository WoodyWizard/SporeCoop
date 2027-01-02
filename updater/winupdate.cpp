#include "winupdate.h"

#include <windows.h>
#include <winhttp.h>

#ifndef WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY
#define WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY 4
#endif

#include <algorithm>

#include "../mods/coop/fix_switch.h"
#include "../sdk/include/sc_winutf.hpp"
#include "pending.h"
#include "sha256.h"

namespace upd {

FIX_SWITCH(g_old_suffix_fix); // update.old_suffix, BUG-0114: our own .sporecoop-old suffix, only ours cleaned
FIX_SWITCH(g_keep_failed_fix); // update.keep_failed, BUG-0150: a failed pending swap keeps its files
int g_swap_delay_ms = 0;
std::string g_swap_delay_file; // not a lab switch: test hook (BUG-0243)
int g_fail_swap_at = 0;         // not a lab switch: test hook (BUG-0242)
FIX_SWITCH(g_lock_fix); // update.lock, BUG-0243: the update lock of a game folder
FIX_SWITCH(g_web_fallback_fix); // update.web_fallback, BUG-0392: the release page when the API refuses
// update.pending_whole, BUG-1019: apply_pack kept only the first 4096 bytes of an existing sporecoop.pending (one
// ReadFile into a stack buffer); a longer list was cut mid-line and the cut line glued to the first new entry. Now
// the whole list (up to 1 MB, as pending.h reads it), ended by a newline, without lines that are there already.
FIX_SWITCH(g_pending_whole_fix);

// BUG-0243 / BUG-1763: tri-state update lock per game folder, made so that a game run by the
// player and a setup run as administrator can open each other's (a NULL DACL); waits at most wait_ms.
enum class LockResult { Acquired, Disabled, Contended, Denied };

static LockResult acquire_update_lock(const std::wstring& root, DWORD wait_ms, HANDLE& out)
{
    out = nullptr;
    sc_update_lock_fix = g_lock_fix ? 1 : 0;
    if (!g_lock_fix)
        return LockResult::Disabled;
    wchar_t name[160];
    if (root.empty() || !sc_lock_name(L"SporeCoopUpdate-", root.c_str(), name, 160))
        return LockResult::Disabled;
    SECURITY_DESCRIPTOR sd;
    SECURITY_ATTRIBUTES sa{sizeof sa, &sd, FALSE};
    bool sd_ok = InitializeSecurityDescriptor(&sd, SECURITY_DESCRIPTOR_REVISION) &&
                 SetSecurityDescriptorDacl(&sd, TRUE, nullptr, FALSE);
    for (int attempt = 0; attempt < 2; attempt++) {
        HANDLE h = CreateMutexW(sd_ok ? &sa : nullptr, FALSE, name);
        DWORD ce = h ? 0 : GetLastError();
        if (!h) {
            h = OpenMutexW(SYNCHRONIZE | MUTEX_MODIFY_STATE, FALSE, name);
            if (!h) {
                DWORD oe = GetLastError();
                if (oe == ERROR_FILE_NOT_FOUND && attempt == 0)
                    continue; // BUG-1763: holder closed mutex between CreateMutexW and OpenMutexW; retry
                if (ce == ERROR_ACCESS_DENIED || oe == ERROR_ACCESS_DENIED)
                    return LockResult::Denied;
                return LockResult::Disabled;
            }
        }
        DWORD r = WaitForSingleObject(h, wait_ms);
        if (r == WAIT_OBJECT_0 || r == WAIT_ABANDONED) {
            out = h;
            return LockResult::Acquired;
        }
        CloseHandle(h);
        return LockResult::Contended;
    }
    return LockResult::Denied;
}

std::wstring widen(const std::string& s) { return sc::widen(s); }

std::string narrow(const std::wstring& w) { return sc::narrow(w); }

FIX_SWITCH(g_retry_fix); // update.retry, BUG-0755: transient failures (5xx, 429, broken connections) are retried
int g_retry_unit_ms = 1000; // not a lab switch: test hook (BUG-0755), the backoff unit (waits 1 and 3 units)
void (*g_log)(const std::string&) = nullptr;

namespace {
// what one attempt tells the retry loop (BUG-0755)
struct Attempt {
    bool transient = false; // worth another try: 5xx, 429, no connection, a timeout, a broken-off body
    int retry_after_s = -1; // a 429's / 503's Retry-After in seconds, -1 = none
};

// WinHTTP errors of a connection that may work a moment later; a bad address, a certificate problem
// or a refused redirect will not
bool transient_error(DWORD e)
{
    switch (e) {
    case ERROR_WINHTTP_TIMEOUT:
    case ERROR_WINHTTP_CANNOT_CONNECT:
    case ERROR_WINHTTP_CONNECTION_ERROR:
    case ERROR_WINHTTP_NAME_NOT_RESOLVED:
    case ERROR_WINHTTP_INVALID_SERVER_RESPONSE:
    case ERROR_WINHTTP_RESEND_REQUEST:
        return true;
    default:
        return false;
    }
}
} // namespace

// one GET. follow = false: a redirect is not followed, its target goes to *location (the release
// page's redirect, BUG-0392); a 200 then also tells the address it ended at
static bool request_once(const std::string& url, bool follow, std::vector<uint8_t>* out, std::string* location,
                         std::string& err, const Progress& progress, uint32_t max_bytes, Attempt& at_,
                         const std::atomic<bool>* cancel)
{
    at_ = Attempt{};
    if (out)
        out->clear();
    if (cancel && cancel->load()) {
        err = "cancelled";
        return false;
    }
    std::wstring wurl = widen(url);
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof uc;
    wchar_t host[256] = {}, path[2048] = {};
    uc.lpszHostName = host;
    uc.dwHostNameLength = 255;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 2047;
    if (!WinHttpCrackUrl(wurl.c_str(), 0, 0, &uc)) {
        err = "bad address: " + url;
        return false;
    }
    bool https = uc.nScheme == INTERNET_SCHEME_HTTPS;
    // INF-05: honor Windows 10/11 system/user proxy and PAC settings; fall back to DEFAULT_PROXY on Win7/older Wine.
    HINTERNET s = WinHttpOpen(L"SporeCoop-updater", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                              WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s)
        s = WinHttpOpen(L"SporeCoop-updater", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                        WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) {
        err = "no network (WinHTTP)";
        return false;
    }
    WinHttpSetTimeouts(s, 10000, 10000, 15000, 30000);
    HINTERNET c = WinHttpConnect(s, host, uc.nPort, 0);
    HINTERNET r = c ? WinHttpOpenRequest(c, L"GET", path, nullptr, WINHTTP_NO_REFERER,
                                         WINHTTP_DEFAULT_ACCEPT_TYPES, https ? WINHTTP_FLAG_SECURE : 0)
                    : nullptr;
    bool ok = false;
    if (r) {
        if (!follow) {
            DWORD v = WINHTTP_DISABLE_REDIRECTS;
            WinHttpSetOption(r, WINHTTP_OPTION_DISABLE_FEATURE, &v, sizeof v);
            v = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
            WinHttpSetOption(r, WINHTTP_OPTION_REDIRECT_POLICY, &v, sizeof v);
        }
        // GitHub answers the API in JSON and redirects downloads to its file host; the release page
        // is asked for as a browser does (with an Accept of JSON github.com answers it differently)
        const wchar_t* hdr = follow ? L"Accept: application/vnd.github+json, application/octet-stream\r\n"
                                    : L"Accept: text/html\r\n";
        if (cancel && cancel->load()) {
            err = "cancelled";
        } else if (WinHttpSendRequest(r, hdr, (DWORD)-1, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
                   WinHttpReceiveResponse(r, nullptr)) {
            DWORD status = 0, len = sizeof status;
            WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                                &status, &len, WINHTTP_NO_HEADER_INDEX);
            if (status >= 500 || status == 429) {
                at_.transient = true;
                wchar_t ra_buf[64] = {};
                len = sizeof ra_buf - sizeof(wchar_t);
                // Native Windows WinHTTP rejects WINHTTP_QUERY_FLAG_NUMBER on Retry-After (unlike Wine);
                // query the header string via WINHTTP_QUERY_CUSTOM and parse delta-seconds portably.
                bool got_ra = WinHttpQueryHeaders(r, WINHTTP_QUERY_CUSTOM, L"Retry-After", ra_buf, &len,
                                                  WINHTTP_NO_HEADER_INDEX);
                if (!got_ra) {
                    len = sizeof ra_buf - sizeof(wchar_t);
                    got_ra = WinHttpQueryHeaders(r, WINHTTP_QUERY_RETRY_AFTER, WINHTTP_HEADER_NAME_BY_INDEX, ra_buf,
                                                 &len, WINHTTP_NO_HEADER_INDEX);
                }
                if (got_ra) {
                    const wchar_t* p = ra_buf;
                    while (*p == L' ' || *p == L'\t')
                        p++;
                    if (*p >= L'0' && *p <= L'9') {
                        wchar_t* end = nullptr;
                        unsigned long ra = wcstoul(p, &end, 10);
                        while (end && (*end == L' ' || *end == L'\t'))
                            end++;
                        if (end && *end == L'\0')
                            at_.retry_after_s = (int)std::min<unsigned long>(ra, 1ul << 20);
                    }
                }
            }
            DWORD total = 0;
            len = sizeof total;
            WinHttpQueryHeaders(r, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER,
                                WINHTTP_HEADER_NAME_BY_INDEX, &total, &len, WINHTTP_NO_HEADER_INDEX);
            if (location) {
                wchar_t loc[2048] = {};
                len = sizeof loc - sizeof(wchar_t);
                if (status >= 300 && status < 400 &&
                    WinHttpQueryHeaders(r, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX, loc, &len,
                                        WINHTTP_NO_HEADER_INDEX)) {
                    *location = narrow(loc);
                    ok = true;
                } else if (status == 200) { // the redirect was followed after all: where it ended
                    len = sizeof loc - sizeof(wchar_t);
                    if (WinHttpQueryOption(r, WINHTTP_OPTION_URL, loc, &len)) {
                        *location = narrow(loc);
                        ok = true;
                    } else
                        err = "no release address from " + url;
                } else
                    err = "the server answered " + std::to_string(status) + " for " + url;
            } else if (status != 200) {
                err = "the server answered " + std::to_string(status) + " for " + url;
            } else {
                ok = true;
                for (;;) {
                    if (cancel && cancel->load()) {
                        ok = false;
                        err = "cancelled";
                        break;
                    }
                    DWORD avail = 0;
                    if (!WinHttpQueryDataAvailable(r, &avail)) {
                        ok = false;
                        err = "the download broke off (error " + std::to_string(GetLastError()) + ")";
                        at_.transient = true;
                        break;
                    }
                    if (avail == 0) {
                        // the server closed the connection before Content-Length bytes (BUG-0755)
                        if (g_retry_fix && total && out->size() < total) {
                            ok = false;
                            err = "the download broke off (" + std::to_string(out->size()) + " of " +
                                  std::to_string(total) + " bytes)";
                            at_.transient = true;
                        }
                        break;
                    }
                    size_t at = out->size();
                    if (at > max_bytes || avail > max_bytes - at) {
                        ok = false;
                        err = "the download is too big";
                        break;
                    }
                    out->resize(at + avail);
                    DWORD got = 0;
                    if (!WinHttpReadData(r, out->data() + at, avail, &got)) {
                        ok = false;
                        err = "the download broke off (error " + std::to_string(GetLastError()) + ")";
                        at_.transient = true;
                        break;
                    }
                    out->resize(at + got);
                    if (progress)
                        progress(out->size(), total);
                }
            }
        } else {
            DWORD e = GetLastError();
            err = "cannot reach " + narrow(host) + " (error " + std::to_string(e) + ")";
            at_.transient = transient_error(e);
        }
        WinHttpCloseHandle(r);
    } else
        err = "cannot reach " + narrow(host);
    if (c)
        WinHttpCloseHandle(c);
    WinHttpCloseHandle(s);
    return ok;
}

// BUG-0755: GitHub's file host answers a 504 now and then (or drops the connection); one attempt
// made the whole update fail. Transient failures are tried again after 1 and 3 units (1 s): at
// most kAttempts attempts, a 429 / 503 Retry-After is waited for when it is at most kMaxRetryAfterS,
// and no new attempt starts later than kMaxTotalMs after the first. A 4xx other than 429 is final.
// Off (update.retry off): one attempt, as before.
static bool request(const std::string& url, bool follow, std::vector<uint8_t>* out, std::string* location,
                    std::string& err, const Progress& progress, uint32_t max_bytes, const std::atomic<bool>* cancel)
{
    constexpr int kAttempts = 3;
    constexpr int kMaxRetryAfterS = 10;
    constexpr DWORD kMaxTotalMs = 60000;
    static const int kBackoff[kAttempts - 1] = {1, 3};
    DWORD start = GetTickCount();
    for (int n = 1;; n++) {
        if (cancel && cancel->load()) {
            err = "cancelled";
            return false;
        }
        Attempt a;
        if (request_once(url, follow, out, location, err, progress, max_bytes, a, cancel)) {
            err.clear(); // an earlier attempt's error is not the answer
            return true;
        }
        if ((cancel && cancel->load()) || !g_retry_fix || !a.transient)
            return false;
        int wait_ms = n < kAttempts ? kBackoff[n - 1] * g_retry_unit_ms : 0;
        bool too_late = a.retry_after_s > kMaxRetryAfterS;
        if (a.retry_after_s >= 0 && !too_late)
            wait_ms = std::max(wait_ms, a.retry_after_s * (g_retry_unit_ms < 1000 ? g_retry_unit_ms : 1000));
        if (n >= kAttempts || too_late || GetTickCount() - start + (DWORD)wait_ms > kMaxTotalMs) {
            if (n > 1)
                err += " (after " + std::to_string(n) + " attempts)";
            else if (too_late)
                err += " (it asks to wait " + std::to_string(a.retry_after_s) + " s: not retried)";
            return false;
        }
        if (g_log)
            g_log("update: " + err + "; attempt " + std::to_string(n + 1) + " of " + std::to_string(kAttempts) +
                  " in " + std::to_string(wait_ms) + " ms");
        if (cancel) {
            for (int slept = 0; slept < wait_ms; slept += 50) {
                if (cancel->load()) {
                    err = "cancelled";
                    return false;
                }
                Sleep((DWORD)std::min(50, wait_ms - slept));
            }
        } else {
            Sleep((DWORD)wait_ms);
        }
    }
}

bool http_get(const std::string& url, std::vector<uint8_t>& out, std::string& err, const Progress& progress,
              uint32_t max_bytes, const std::atomic<bool>* cancel)
{
    return request(url, true, &out, nullptr, err, progress, max_bytes, cancel);
}

bool http_location(const std::string& url, std::string& location, std::string& err, const std::atomic<bool>* cancel)
{
    location.clear();
    return request(url, false, nullptr, &location, err, {}, 0, cancel);
}

bool latest_release(const std::string& api_url, Release& out, std::string& err, const std::atomic<bool>* cancel)
{
    std::vector<uint8_t> body;
    std::string api_err;
    if (http_get(api_url, body, api_err, {}, 4u << 20, cancel)) {
        if (parse_release(std::string(body.begin(), body.end()), out, api_url)) {
            if (!out.prerelease)
                return true;
            out = Release{};
            api_err = "no stable release found";
        } else {
            api_err = "no release found";
        }
    }
    err = api_err;
    if (cancel && cancel->load())
        return false;
    // BUG-0392: the API refused (403 / 429: 60 calls an hour per IP without a login, shared IPs and
    // VPNs hit it) or failed: the release page's redirect names the newest tag without the API
    std::string web = g_web_fallback_fix ? web_latest_url(api_url) : std::string();
    if (web.empty())
        return false;
    std::string loc, web_err;
    if (!http_location(web, loc, web_err, cancel)) {
        err = api_err + "; the release page: " + web_err;
        return false;
    }
    if (!release_from_redirect(web, loc, out)) {
        err = api_err + "; the release page names no release (" + loc + ")";
        return false;
    }
    return true;
}

bool list_releases(const std::string& api_url, std::vector<Release>& out, std::string& err,
                   const std::atomic<bool>* cancel)
{
    out.clear();
    std::string api_err;
    if (std::string list_url = releases_api_url(api_url); !list_url.empty()) {
        std::vector<uint8_t> body;
        if (http_get(list_url, body, api_err, {}, 8u << 20, cancel)) {
            if (parse_releases(std::string(body.begin(), body.end()), out, api_url)) {
                err.clear();
                return true;
            }
            api_err = "no installable releases found";
        }
    }
    if (cancel && cancel->load()) {
        err = "cancelled";
        return false;
    }
    if (g_web_fallback_fix) {
        std::string atom_url = web_releases_atom_url(api_url);
        std::string web = web_latest_url(api_url);
        if (!atom_url.empty() && !web.empty()) {
            std::vector<uint8_t> body;
            std::string atom_err;
            if (http_get(atom_url, body, atom_err, {}, 4u << 20, cancel) &&
                parse_releases_atom(web, std::string(body.begin(), body.end()), out)) {
                // BUG-1764 / BUG-2184: releases.atom does not carry prerelease flags. Query /releases/latest
                // to verify the stable default; when the redirect fails, keep entries selectable for explicit
                // choice while leaving stable default unverified so previews are never promoted automatically.
                std::string loc, loc_err;
                Release latest_rel;
                if (http_location(web, loc, loc_err, cancel) && release_from_redirect(web, loc, latest_rel)) {
                    reconcile_atom_releases(out, &latest_rel);
                    err.clear();
                } else {
                    reconcile_atom_releases(out, nullptr);
                    err = !loc_err.empty() ? "cannot verify latest stable release: " + loc_err
                                           : "cannot verify latest stable release from the release page";
                }
                return true;
            }
        }
    }
    if (cancel && cancel->load()) {
        err = "cancelled";
        return false;
    }
    Release rel;
    std::string latest_err;
    if (latest_release(api_url, rel, latest_err, cancel)) {
        out.push_back(std::move(rel));
        err.clear();
        return true;
    }
    err = !latest_err.empty() ? latest_err : api_err;
    return false;
}

bool download_pack(const Release& r, Pack& out, std::string& err, const Progress& progress,
                   const std::atomic<bool>* cancel)
{
    if (r.pack_url.empty() || r.sums_url.empty()) {
        err = "the release " + r.tag + " has no update pack";
        return false;
    }
    std::vector<uint8_t> sums, pack;
    if (!http_get(r.sums_url, sums, err, {}, 1u << 20, cancel) ||
        !http_get(r.pack_url, pack, err, progress, 96u << 20, cancel))
        return false;
    if (cancel && cancel->load()) {
        err = "cancelled";
        return false;
    }
    std::string name = r.pack_url.substr(r.pack_url.find_last_of('/') + 1);
    std::string want = sums_lookup(std::string(sums.begin(), sums.end()), name);
    if (want.empty() || sha256_hex(pack) != want) {
        err = "the downloaded update does not match the release checksum";
        return false;
    }
    if (!parse_pack(pack, out, err))
        return false;
    // BUG-0392: a release found through the page has no asset list from the API; its pack must also
    // be the version of its tag
    if (r.from_web && compare_versions(out.version, r.version) != 0) {
        err = "the release " + r.tag + " holds the pack of version " + out.version;
        return false;
    }
    return true;
}

bool read_pack_file(const std::wstring& path, Pack& out, std::string& err)
{
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) {
        err = "cannot open " + narrow(path);
        return false;
    }
    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(f, &sz) || sz.QuadPart < 0 || sz.QuadPart > (96ll << 20)) {
        CloseHandle(f);
        err = "cannot read " + narrow(path);
        return false;
    }
    std::vector<uint8_t> b((size_t)sz.QuadPart);
    DWORD got = 0;
    bool ok = b.empty() || (ReadFile(f, b.data(), (DWORD)b.size(), &got, nullptr) && got == b.size());
    CloseHandle(f);
    if (!ok) {
        err = "cannot read " + narrow(path);
        return false;
    }
    return parse_pack(b, out, err);
}

std::string read_pack_version(const std::wstring& path)
{
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return {};
    uint8_t hdr[256] = {};
    DWORD got = 0;
    BOOL ok = ReadFile(f, hdr, sizeof hdr, &got, nullptr);
    CloseHandle(f);
    if (!ok || got < 10 || memcmp(hdr, "SCUP", 4) != 0)
        return {};
    uint32_t fmt = hdr[4] | ((uint32_t)hdr[5] << 8) | ((uint32_t)hdr[6] << 16) | ((uint32_t)hdr[7] << 24);
    if (fmt != 1)
        return {};
    uint16_t n = (uint16_t)(hdr[8] | ((uint16_t)hdr[9] << 8));
    if (n == 0 || (DWORD)(10 + n) > got)
        return {};
    return std::string((const char*)hdr + 10, n);
}

static std::wstring join_root(const std::wstring& root, const wchar_t* rel)
{
    if (!root.empty() && (root.back() == L'\\' || root.back() == L'/'))
        return root + (rel[0] == L'\\' ? rel + 1 : rel);
    return root + (rel[0] == L'\\' ? std::wstring(rel) : L"\\" + std::wstring(rel));
}

static std::wstring native(const std::wstring& root, const std::string& rel)
{
    std::wstring w = widen(rel);
    std::replace(w.begin(), w.end(), L'/', L'\\');
    return join_root(root, w.c_str());
}

static bool exists(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }

static void make_dirs(const std::wstring& file)
{
    for (size_t i = 3; i < file.size(); i++)
        if (file[i] == L'\\' || file[i] == L'/')
            CreateDirectoryW(file.substr(0, i).c_str(), nullptr);
}

static bool write_all(const std::wstring& p, const std::vector<uint8_t>& d)
{
    sc_clear_readonly(p.c_str());
    HANDLE f = CreateFileW(p.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return false;
    DWORD w = 0;
    bool ok = d.empty() || (WriteFile(f, d.data(), (DWORD)d.size(), &w, nullptr) && w == d.size());
    ok = FlushFileBuffers(f) && ok;
    DWORD e = ok ? 0 : GetLastError();
    CloseHandle(f);
    if (!ok) {
        sc_clear_readonly(p.c_str());
        DeleteFileW(p.c_str()); // BUG-1763: never leave partial files on write failure
        SetLastError(e);
    }
    return ok;
}

std::wstring unique_old_path(const std::wstring& target)
{
    if (!g_old_suffix_fix)
        return target + L".old";
    std::wstring base = target + SC_OLD_SUFFIX;
    if (!exists(base))
        return base;
    sc_clear_readonly(base.c_str());
    if (DeleteFileW(base.c_str()))
        return base;
    // BUG-1763: existing .sporecoop-old is mapped in running Spore (ERROR_ACCESS_DENIED); use a unique name
    static std::atomic<uint32_t> counter{0};
    DWORD pid = GetCurrentProcessId();
    for (int tries = 0; tries < 1000; tries++) {
        uint32_t c = ++counter;
        std::wstring cand = target + L"." + std::to_wstring(pid) + L"-" + std::to_wstring(c) + SC_OLD_SUFFIX;
        if (!exists(cand))
            return cand;
    }
    return base;
}

static std::string why(const char* what, const std::wstring& p)
{
    DWORD e = GetLastError();
    std::string s = std::string(what) + " " + narrow(p);
    if (e == ERROR_ACCESS_DENIED)
        s += " (access denied: run as administrator?)";
    else if (e == ERROR_SHARING_VIOLATION)
        s += " (in use: close Spore?)";
    else
        s += " (error " + std::to_string(e) + ")";
    return s;
}

bool apply_pack(const std::wstring& root, const Pack& p, std::string& err, int* pending)
{
    if (root.empty()) {
        err = "cannot find the game folder";
        return false;
    }
    if (std::string d = g_dup_fix ? duplicate_path(p.files) : std::string(); !d.empty()) {
        err = "the pack lists a file twice: " + d; // BUG-0089 (packs built in memory too)
        return false;
    }
    for (auto& f : p.files) {
        if (!allowed_path(f.path)) {
            err = "refusing to write " + f.path;
            return false;
        }
    }
    // BUG-0243 / BUG-1763: acquire the update lock BEFORE any existence check, backup, or staging
    HANDLE lock = nullptr;
    LockResult lr = acquire_update_lock(root, 10000, lock);
    if (lr == LockResult::Contended) {
        err = "another SporeCoop update is running in this game folder: try again after it finishes";
        return false;
    }
    if (lr == LockResult::Denied) {
        err = "cannot take the update lock (access denied: run as administrator?)";
        return false;
    }
    // the game's own steam_api.dll is kept as steam_api_orig.dll (the loader forwards to it)
    // before the loader takes its place; BUG-1763: also check that an existing steam_api_orig.dll is not our loader
    std::wstring sa = join_root(root, L"\\SporebinEP1\\steam_api.dll");
    std::wstring orig = join_root(root, L"\\SporebinEP1\\steam_api_orig.dll");
    bool orig_ok = false;
    if (exists(orig)) {
        bool orig_loader = true;
        if (!inspect_loader(orig, orig_loader)) {
            err = why("cannot read", orig);
            sc_update_unlock(lock);
            return false;
        }
        orig_ok = !orig_loader;
    }
    if (!orig_ok) {
        bool sa_loader = true;
        if (!exists(sa) || !inspect_loader(sa, sa_loader) || sa_loader) {
            err = "the game's steam_api.dll is missing: reinstall the game files first";
            sc_update_unlock(lock);
            return false;
        }
        bool orig_exists = exists(orig);
        if (orig_exists)
            sc_clear_readonly(orig.c_str());
        if (!CopyFileW(sa.c_str(), orig.c_str(), orig_exists ? FALSE : TRUE)) {
            err = why("cannot keep the original", sa);
            sc_update_unlock(lock);
            return false;
        }
        sc_clear_readonly(orig.c_str());
    }
    struct Step {
        std::wstring target, staged, fresh, fresh_old, old;
        std::string rel;
        bool only_if_missing = false, had = false, moved_old = false, placed = false, deferred = false;
        bool promoted_fresh = false, had_old_fresh = false;
    };
    std::vector<Step> steps;
    std::string later; // relative paths that wait for the next start
    // 1. stage every new file to <target>.sporecoop-tmp (never clobbering a prior deferred .new: BUG-1763)
    for (auto& f : p.files) {
        Step s;
        s.rel = f.path;
        s.target = native(root, f.path);
        s.only_if_missing = (f.flags & kOnlyIfMissing) != 0;
        s.had = exists(s.target);
        if (s.only_if_missing && s.had)
            continue;
        s.staged = s.target + L".sporecoop-tmp";
        s.fresh = s.target + L".new";
        make_dirs(s.target);
        if (!write_all(s.staged, f.data)) {
            err = why("cannot write", s.staged);
            for (auto& d : steps) {
                sc_clear_readonly(d.staged.c_str());
                DeleteFileW(d.staged.c_str());
            }
            sc_update_unlock(lock);
            return false;
        }
        steps.push_back(std::move(s));
    }
    // 2. swap them in: the current file becomes *.sporecoop-old (a loaded DLL can be renamed, not overwritten).
    int swap_no = 0;
    for (auto& s : steps) {
        if (g_fail_swap_at > 0 && ++swap_no == g_fail_swap_at) { // test hook: fails like "cannot replace"
            err = why("cannot replace", s.target);
            goto rollback;
        }
        if (s.had) {
            s.old = unique_old_path(s.target);
            sc_clear_readonly(s.old.c_str());
            sc_clear_readonly(s.target.c_str());
            if (!MoveFileExW(s.target.c_str(), s.old.c_str(), MOVEFILE_REPLACE_EXISTING)) {
                if (GetLastError() == ERROR_SHARING_VIOLATION) { // open in the game: next start
                    s.deferred = true;
                    later += s.rel + "\n";
                    continue;
                }
                err = why("cannot replace", s.target);
                goto rollback;
            }
            s.moved_old = true;
            if (g_swap_delay_ms > 0 && (g_swap_delay_file.empty() || g_swap_delay_file == s.rel))
                Sleep((DWORD)g_swap_delay_ms); // tests (BUG-0139): the target is gone until the next move
        }
        // BUG-1763: omit MOVEFILE_REPLACE_EXISTING for kOnlyIfMissing so a concurrently created user config stays
        DWORD move_flags = s.only_if_missing ? 0 : MOVEFILE_REPLACE_EXISTING;
        if (!s.only_if_missing)
            sc_clear_readonly(s.target.c_str());
        if (!MoveFileExW(s.staged.c_str(), s.target.c_str(), move_flags)) {
            if (s.only_if_missing && GetLastError() == ERROR_ALREADY_EXISTS) {
                sc_clear_readonly(s.staged.c_str());
                DeleteFileW(s.staged.c_str());
                continue;
            }
            err = why("cannot install", s.target);
            goto rollback;
        }
        s.placed = true;
    }
    {
        std::wstring list = join_root(root, L"\\SporebinEP1\\mods\\sporecoop.pending");
        auto norm_rel = [](std::string s) {
            for (char& c : s) {
                if (c == '\\')
                    c = '/';
                else if (c >= 'A' && c <= 'Z')
                    c = (char)(c + ('a' - 'A'));
            }
            return s;
        };
        auto split_lines = [](const std::string& t) {
            std::vector<std::string> v;
            for (size_t i = 0; i < t.size();) {
                size_t e = t.find('\n', i);
                if (e == std::string::npos)
                    e = t.size();
                std::string ln = t.substr(i, e - i);
                if (!ln.empty() && ln.back() == '\r')
                    ln.pop_back();
                if (!ln.empty())
                    v.push_back(ln);
                i = e + 1;
            }
            return v;
        };
        std::vector<std::string> placed_norm;
        for (auto& s : steps)
            if (s.placed && !s.deferred)
                placed_norm.push_back(norm_rel(s.rel));
        auto is_placed = [&](const std::string& ln) {
            std::string n = norm_rel(ln);
            return std::find(placed_norm.begin(), placed_norm.end(), n) != placed_norm.end();
        };
        bool list_exists = exists(list);
        if (!later.empty() || (list_exists && !placed_norm.empty())) {
            std::wstring list_tmp = list + L".sporecoop-tmp";
            std::vector<uint8_t> old;
            HANDLE f = CreateFileW(list.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
            if (f != INVALID_HANDLE_VALUE && !g_pending_whole_fix && !later.empty()) { // keep entries of an earlier update (0.7.13: 4 KB)
                char b[4096];
                DWORD got = 0;
                ReadFile(f, b, sizeof b, &got, nullptr);
                CloseHandle(f);
                old.assign(b, b + got);
            } else if (f != INVALID_HANDLE_VALUE) {
                LARGE_INTEGER size{};
                if (GetFileSizeEx(f, &size) && size.QuadPart > 0 && size.QuadPart <= (1 << 20)) {
                    old.resize((size_t)size.QuadPart);
                    DWORD got = 0;
                    if (!ReadFile(f, old.data(), (DWORD)old.size(), &got, nullptr) || got != old.size()) {
                        DWORD re = GetLastError();
                        CloseHandle(f);
                        SetLastError(re);
                        err = why("cannot read", list);
                        goto rollback;
                    }
                }
                CloseHandle(f);
            }
            bool need_write_list = !later.empty();
            bool delete_list = false;
            if (g_pending_whole_fix || later.empty()) {
                // INF-04: prune any files directly placed by this pack from sporecoop.pending so loader.c
                // cannot later overwrite them with an older deferred .new file.
                std::vector<std::string> orig_lines = split_lines(std::string(old.begin(), old.end()));
                std::vector<std::string> kept;
                kept.reserve(orig_lines.size());
                bool pruned = false;
                for (auto& ln : orig_lines) {
                    if (is_placed(ln)) {
                        pruned = true;
                        continue;
                    }
                    kept.push_back(ln);
                }
                for (auto& ln : split_lines(later))
                    if (std::find(kept.begin(), kept.end(), ln) == kept.end()) // a file deferred again: listed once
                        kept.push_back(ln);
                if (!later.empty() || pruned) {
                    old.clear();
                    for (auto& ln : kept) {
                        old.insert(old.end(), ln.begin(), ln.end());
                        old.push_back('\n');
                    }
                    if (kept.empty()) {
                        need_write_list = false;
                        delete_list = list_exists;
                    } else {
                        need_write_list = true;
                    }
                }
            } else {
                old.insert(old.end(), later.begin(), later.end());
            }
            // BUG-1763: stage pending list atomically first, then promote deferred .sporecoop-tmp -> .new, then swap list
            if (need_write_list && !write_all(list_tmp, old)) {
                err = why("cannot write", list);
                goto rollback;
            }
            for (auto& s : steps) {
                if (!s.deferred)
                    continue;
                // BUG-1792 (CORE-09): back up any pre-existing .new so rollback restores it instead of leaving mixed versions
                if (exists(s.fresh)) {
                    s.fresh_old = s.fresh + L".sporecoop-old";
                    sc_clear_readonly(s.fresh_old.c_str());
                    sc_clear_readonly(s.fresh.c_str());
                    if (!MoveFileExW(s.fresh.c_str(), s.fresh_old.c_str(), MOVEFILE_REPLACE_EXISTING)) {
                        err = why("cannot back up", s.fresh);
                        sc_clear_readonly(list_tmp.c_str());
                        DeleteFileW(list_tmp.c_str());
                        goto rollback;
                    }
                    s.had_old_fresh = true;
                }
                sc_clear_readonly(s.fresh.c_str());
                if (!MoveFileExW(s.staged.c_str(), s.fresh.c_str(), MOVEFILE_REPLACE_EXISTING)) {
                    err = why("cannot stage", s.fresh);
                    sc_clear_readonly(list_tmp.c_str());
                    DeleteFileW(list_tmp.c_str());
                    goto rollback;
                }
                s.promoted_fresh = true;
            }
            if (need_write_list) {
                sc_clear_readonly(list.c_str());
                if (!MoveFileExW(list_tmp.c_str(), list.c_str(), MOVEFILE_REPLACE_EXISTING)) {
                    err = why("cannot write", list);
                    sc_clear_readonly(list_tmp.c_str());
                    DeleteFileW(list_tmp.c_str());
                    goto rollback;
                }
            } else if (delete_list) {
                sc_clear_readonly(list.c_str());
                DeleteFileW(list.c_str());
            }
            for (auto& s : steps) {
                if (s.had_old_fresh) {
                    sc_clear_readonly(s.fresh_old.c_str());
                    DeleteFileW(s.fresh_old.c_str());
                }
            }
        }
    }
    // INF-04: remove any stale <target>.new left behind by an earlier deferred update for files we placed directly.
    for (auto& s : steps) {
        if (s.placed && !s.deferred && exists(s.fresh)) {
            sc_clear_readonly(s.fresh.c_str());
            DeleteFileW(s.fresh.c_str());
        }
    }
    sc_update_unlock(lock);
    if (pending) {
        *pending = 0;
        for (auto& s : steps)
            *pending += s.deferred;
    }
    return true;
rollback:
    for (auto& s : steps) {
        // BUG-1763: never DeleteFileW(s.target) before restoring s.old; only delete newly created targets
        if (s.moved_old) {
            sc_clear_readonly(s.target.c_str());
            MoveFileExW(s.old.c_str(), s.target.c_str(), MOVEFILE_REPLACE_EXISTING);
        } else if (s.placed) {
            sc_clear_readonly(s.target.c_str());
            DeleteFileW(s.target.c_str());
        }
        // BUG-1792 (CORE-09): roll back any promoted .new files and restore pre-existing .new backups
        if (s.had_old_fresh) {
            sc_clear_readonly(s.fresh.c_str());
            MoveFileExW(s.fresh_old.c_str(), s.fresh.c_str(), MOVEFILE_REPLACE_EXISTING);
        } else if (s.promoted_fresh) {
            sc_clear_readonly(s.fresh.c_str());
            DeleteFileW(s.fresh.c_str());
        }
        sc_clear_readonly(s.staged.c_str());
        DeleteFileW(s.staged.c_str());
        s.deferred = false;
    }
    sc_update_unlock(lock);
    return false;
}

void apply_pending(const std::wstring& root)
{
    if (root.empty())
        return;
    sc_pending_keep_failed = g_keep_failed_fix ? 1 : 0;
    sc_update_lock_fix = g_lock_fix ? 1 : 0;
    sc_apply_pending(root.c_str(), 0); // the replaced files: cleanup_old
}

// The backups an update made: "<file>.sporecoop-old" (BUG-0114). Before, every "*.old" in these
// folders was deleted, also a player's own SporeApp.exe.old or another mod's backup. Backups from
// versions before the fix were named "<file>.old": only those of SporeCoop's own files go.
bool own_legacy_backup(const std::wstring& dir_rel, const std::wstring& name, bool loader_old)
{
    std::wstring n;
    for (wchar_t c : name)
        n += (wchar_t)towlower(c);
    auto ends = [&](const wchar_t* t) {
        size_t k = wcslen(t);
        return n.size() >= k && n.compare(n.size() - k, k, t) == 0;
    };
    if (!ends(L".old"))
        return false;
    if (dir_rel == L"\\SporebinEP1")
        return n == L"sporekit.dll.old" || (n == L"steam_api.dll.old" && loader_old);
    if (dir_rel == L"\\SporebinEP1\\mods")
        return n == L"coop.dll.old" || n == L"sporecoop.version.old";
    if (dir_rel == L"\\SporebinEP1\\mods\\sporekit\\symbols")
        return ends(L".sym.old");
    if (dir_rel == L"\\Data")
        return n == L"sporecoop.package.old";
    return false;
}

static void cleanup_old_unlocked(const std::wstring& root);

void cleanup_old(const std::wstring& root)
{
    if (root.empty())
        return;
    // BUG-0243: an update running in this folder (an old image's thread after a hot reload, another
    // instance) still needs its backups for a rollback: they go at the next start
    sc_update_lock_fix = g_lock_fix ? 1 : 0;
    HANDLE h;
    if (!sc_update_trylock(root.c_str(), &h))
        return;
    cleanup_old_unlocked(root);
    sc_update_unlock(h);
}

static void cleanup_old_unlocked(const std::wstring& root)
{
    for (const wchar_t* dir : {L"\\SporebinEP1", L"\\SporebinEP1\\mods", L"\\SporebinEP1\\mods\\sporekit\\symbols",
                               L"\\SporebinEP1\\mods\\coop_mods\\sporecoop.compathub", L"\\Data"}) {
        std::wstring d = join_root(root, dir);
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((d + L"\\*").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE)
            continue;
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                continue;
            std::wstring n = fd.cFileName, p = d + L"\\" + n;
            size_t k = wcslen(SC_OLD_SUFFIX);
            bool ours = n.size() > k && _wcsicmp(n.c_str() + n.size() - k, SC_OLD_SUFFIX) == 0;
            if (!g_old_suffix_fix) // the old behaviour: every *.old
                ours = n.size() > 4 && _wcsicmp(n.c_str() + n.size() - 4, L".old") == 0;
            else if (!ours)
                ours = own_legacy_backup(dir, n, _wcsicmp(n.c_str(), L"steam_api.dll.old") == 0 && is_loader(p));
            if (ours) {
                sc_clear_readonly(p.c_str());
                DeleteFileW(p.c_str()); // still loaded: removed next time
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
}

std::string installed_version(const std::wstring& root)
{
    if (root.empty())
        return {};
    HANDLE f = CreateFileW(join_root(root, L"\\SporebinEP1\\mods\\sporecoop.version").c_str(), GENERIC_READ,
                           FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return {};
    char b[64] = {};
    DWORD got = 0;
    ReadFile(f, b, sizeof b - 1, &got, nullptr);
    CloseHandle(f);
    std::string v(b, got);
    while (!v.empty() && (v.back() == '\n' || v.back() == '\r' || v.back() == ' '))
        v.pop_back();
    return v;
}

bool inspect_loader(const std::wstring& dll, bool& loader)
{
    loader = false;
    HANDLE f = CreateFileW(dll.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0,
                           nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return false;
    std::vector<char> b(256 << 10);
    DWORD got = 0;
    BOOL ok = ReadFile(f, b.data(), (DWORD)b.size(), &got, nullptr);
    CloseHandle(f);
    if (!ok || got == 0)
        return false;
    static const char tag[] = "sporekit-loader";
    loader = std::search(b.begin(), b.begin() + got, tag, tag + sizeof tag - 1) != b.begin() + got;
    return true;
}

bool is_loader(const std::wstring& dll)
{
    bool loader = false;
    return inspect_loader(dll, loader) && loader;
}

bool try_update_lock(const std::wstring& root, void** held)
{
    *held = nullptr;
    HANDLE h = nullptr;
    LockResult lr = acquire_update_lock(root, 0, h);
    if (lr == LockResult::Acquired) {
        *held = h;
        return true;
    }
    return lr == LockResult::Disabled;
}

void release_update_lock(void* held)
{
    if (held) {
        ReleaseMutex((HANDLE)held);
        CloseHandle((HANDLE)held);
    }
}

} // namespace upd
