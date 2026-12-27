// A small ZIP writer for the problem report archive (diag.cpp): stored entries (no compression:
// the archive is a few MB of logs and small minidumps), CRC-32, DOS times, UTF-8 names.
#include "core.h"

#include "../sdk/include/sc_zip.hpp"

namespace sk {

bool zip_write(const std::wstring& path, const std::vector<ZipEntry>& entries)
{
    SYSTEMTIME t;
    GetLocalTime(&t);
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return false;
    sc::ZipOut z;
    z.dtime = (uint16_t)((t.wHour << 11) | (t.wMinute << 5) | (t.wSecond / 2));
    z.ddate = (uint16_t)(((t.wYear - 1980) << 9) | (t.wMonth << 5) | t.wDay);
    z.out = [&](const uint8_t* p, size_t n) -> bool {
        if (n == 0)
            return true;
        DWORD w = 0;
        return WriteFile(f, p, (DWORD)n, &w, nullptr) && w == n;
    };
    for (const auto& e : entries) {
        if (!z.add(e.name, e.data.data(), e.data.size()))
            break;
    }
    bool ok = z.ok && z.finish();
    CloseHandle(f);
    if (!ok)
        DeleteFileW(path.c_str());
    return ok;
}

// a file's bytes (at most the last `cap` bytes; a log is written while we read it: share all)
bool read_file_tail(const std::wstring& path, size_t cap, std::vector<uint8_t>& out)
{
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return false;
    LARGE_INTEGER sz{};
    GetFileSizeEx(f, &sz);
    uint64_t n = (uint64_t)sz.QuadPart, from = n > cap ? n - cap : 0;
    LARGE_INTEGER pos;
    pos.QuadPart = (LONGLONG)from;
    SetFilePointerEx(f, pos, nullptr, FILE_BEGIN);
    out.resize((size_t)(n - from));
    DWORD got = 0;
    BOOL ok = out.empty() || ReadFile(f, out.data(), (DWORD)out.size(), &got, nullptr);
    out.resize(got);
    CloseHandle(f);
    return ok;
}

} // namespace sk
