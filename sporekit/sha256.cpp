// SHA-256 helpers used to identify the exe build (delegates core SHA-256 and PE hashing to sc_crypto.hpp).
#include "core.h"

#include <cstdio>
#include <cstring>

#include "../sdk/include/sc_crypto.hpp"

namespace sk {

static std::vector<uint8_t> read_pe_file(const std::wstring& path)
{
    FILE* f = _wfopen(path.c_str(), L"rb");
    if (!f)
        return {};
    std::vector<uint8_t> d;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n > 0) {
        d.resize((size_t)n);
        d.resize(fread(d.data(), 1, d.size(), f));
    }
    fclose(f);
    return d;
}

// code_sha256 of a PE file: SHA-256 over ImageBase (u32 LE), AddressOfEntryPoint (u32 LE), then for
// every section in table order except ".rsrc": Name (8 bytes), VirtualAddress (u32 LE),
// VirtualSize (u32 LE) and the raw bytes [PointerToRawData, + min(VirtualSize, SizeOfRawData)).
// The same definition is in sdk/include/sc_crypto.hpp, tools/exe_info.py, and installer/setup.cpp.
std::string pe_code_sha256_hex(const std::wstring& path)
{
    std::vector<uint8_t> d = read_pe_file(path);
    return sc::pe_code_sha256(d.data(), d.size(), false);
}

// Packed exes (SteamStub DRM: .text encrypted in file, .bind unpacker section): hash ImageBase and
// every section except .text, .bind, and .rsrc.
std::string pe_data_sha256_hex(const std::wstring& path)
{
    std::vector<uint8_t> d = read_pe_file(path);
    return sc::pe_code_sha256(d.data(), d.size(), true);
}

// SHA-256 of the main module's .text in memory as the file of the unpacked build has it:
// min(VirtualSize, SizeOfRawData) bytes, every HIGHLOW relocation inside it moved back to the
// preferred base. "" when the module has no .text
std::string mem_text_sha256_hex(HMODULE mod, uintptr_t preferred_base)
{
    auto* base = (uint8_t*)mod;
    auto* dos = (IMAGE_DOS_HEADER*)base;
    auto* nt = (IMAGE_NT_HEADERS32*)(base + dos->e_lfanew);
    auto* sec = IMAGE_FIRST_SECTION(nt);
    uint32_t va = 0, n = 0;
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; i++)
        if (!memcmp(sec[i].Name, ".text\0\0\0", 8)) {
            va = sec[i].VirtualAddress;
            n = sec[i].Misc.VirtualSize < sec[i].SizeOfRawData ? sec[i].Misc.VirtualSize : sec[i].SizeOfRawData;
        }
    if (!va || !n || IsBadReadPtr(base + va, n))
        return {};
    std::vector<uint8_t> t(base + va, base + va + n);
    uint32_t delta = (uint32_t)((uintptr_t)base - preferred_base);
    auto& rd = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
    if (delta && rd.VirtualAddress && rd.Size) {
        uint8_t* p = base + rd.VirtualAddress;
        uint8_t* end = p + rd.Size;
        while (p + 8 <= end) {
            auto* b = (IMAGE_BASE_RELOCATION*)p;
            if (b->SizeOfBlock < 8)
                break;
            auto* e = (uint16_t*)(p + 8);
            for (uint32_t k = 0; k < (b->SizeOfBlock - 8) / 2; k++) {
                uint32_t rva = b->VirtualAddress + (e[k] & 0xFFF);
                if ((e[k] >> 12) == IMAGE_REL_BASED_HIGHLOW && rva >= va && rva + 4 <= va + n) {
                    uint32_t v;
                    memcpy(&v, &t[rva - va], 4);
                    v -= delta;
                    memcpy(&t[rva - va], &v, 4);
                }
            }
            p += b->SizeOfBlock;
        }
    }
    return sc::sha256_hex(t);
}

std::string sha256_file_hex(const std::wstring& path)
{
    FILE* f = _wfopen(path.c_str(), L"rb");
    if (!f)
        return {};
    sc::Sha256 s;
    std::vector<uint8_t> buf(1 << 20);
    size_t r;
    while ((r = fread(buf.data(), 1, buf.size(), f)) > 0)
        s.update(buf.data(), r);
    fclose(f);
    return s.final_hex();
}

} // namespace sk
