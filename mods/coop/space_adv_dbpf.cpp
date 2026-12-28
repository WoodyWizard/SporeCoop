// Packing and resource-manager lifetime for transferred Space adventure databases.
#include "space_adv_dbpf.h"

#include <shlobj.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include "creations.h"
#include "space_adv_dbpf_logic.h"
#include "sporekit_game.hpp"

namespace spaceadv {
using skg::cdecl_call;
using skg::thiscall;
using skg::vcall;

static const SkHost* H;
static SkMod* M;

// Verified EP1 VA (SporebinEP1/SporeApp.exe dc04aee5, rebased via H->rebase in init):
// gAssetGroup in PickRandomAsset (0x00BB7B01 mov ecx, [0x0156C5F4]) holds 0x408A0000 (kAdventureGroup).
constexpr uintptr_t kEP1_AdventureAssetGroupPtr = 0x0156C5F4u;
constexpr uint32_t kAdventureGroupFallback = 0x408A0000u;
static uintptr_t a_AdvAssetGroupPtr;
static uintptr_t a_RmPtrSpace, a_OpNewSpace, a_DbCtorSpace, a_BakeMgrSpace;

static bool (*in_menu)();

void init(const SkHost* host, SkMod* mod, bool (*menu_check)())
{
    in_menu = menu_check;
    H = host;
    M = mod;
    a_RmPtrSpace = H->sym("Resource::ResourceManager_ptr");
    a_OpNewSpace = H->sym("Memory::operator_new_named");
    a_DbCtorSpace = H->sym("Resource::DatabasePackedFile::ctor");
    a_BakeMgrSpace = H->sym("Editors::IBakeManager::Get");
    a_AdvAssetGroupPtr = H->rebase(kEP1_AdventureAssetGroupPtr);
}

constexpr size_t kMaxAdvMountedDbs = 32u;
static std::unordered_map<uint32_t, void*> g_adv_mounted_dbs;

bool can_mount(uint32_t scenario_id)
{
    return !g_adv_mounted_dbs.count(scenario_id) && g_adv_mounted_dbs.size() < kMaxAdvMountedDbs;
}

struct AdvClosingDb {
    void* db = nullptr;
    double at = 0.0;
};
static std::vector<void*> g_adv_unreg_pending;
static bool g_adv_unreg_queued = false;
static std::vector<AdvClosingDb> g_adv_closing;
static bool g_adv_close_queued = false;
static double g_adv_menu_idle_since = -1.0;

// Pass 3 (PRB-01 / SGA-07): Mirror creations.cpp RmListLock (EP1 EA::Thread::Mutex::Lock/Unlock
// at 0x00922440 / 0x00922500) to serialize cResourceManager::RegisterDatabase (0x008E1000) against
// background resource loader threads.
class SpaceRmListLock {
    void* mutex_ = nullptr;
    uintptr_t unlock_ = 0;

public:
    explicit SpaceRmListLock(void* rm)
    {
        if (!H || !rm || !skg::readable(rm, 0x30))
            return;
        uint8_t* list = *(uint8_t**)((uint8_t*)rm + 0x2C);
        if (!list || !skg::readable(list, 0x30))
            return;
        uintptr_t lock_fn = H->rebase(0x00922440u);
        uintptr_t unlock_fn = H->rebase(0x00922500u);
        if (!lock_fn || !unlock_fn || !skg::readable((const void*)lock_fn, 8) ||
            !skg::readable((const void*)unlock_fn, 7))
            return;
        const auto* lb = (const uint8_t*)lock_fn;
        const auto* ub = (const uint8_t*)unlock_fn;
        if (lb[0] != 0x53 || lb[1] != 0x56 || lb[2] != 0x8B || lb[3] != 0xF1 ||
            ub[0] != 0xFF || ub[1] != 0x49 || ub[2] != 0x20)
            return;
        void* m = list + 0x10;
        const uint32_t kInfinite = 0xFFFFFFFFu;
        skg::thiscall<int>(lock_fn, m, &kInfinite);
        mutex_ = m;
        unlock_ = unlock_fn;
    }
    ~SpaceRmListLock()
    {
        if (mutex_ && unlock_)
            skg::thiscall<int>(unlock_, mutex_);
    }
    SpaceRmListLock(const SpaceRmListLock&) = delete;
    SpaceRmListLock& operator=(const SpaceRmListLock&) = delete;
};

static void release_unexposed_adv_db(void* db)
{
    if (!db)
        return;
    if (vcall<int>(db, 0x10 / 4) != 1)
        return;
    vcall<bool>(db, 0x1C / 4);       // Close
    vcall<int>((uint8_t*)db + 4, 1); // Release -> 0: deleting dtor
}

static bool adv_baker_busy()
{
    if (!a_BakeMgrSpace)
        return true; // fail safe when IBakeManager::Get is unavailable
    void* bm = cdecl_call<void*>(a_BakeMgrSpace);
    if (!bm || !skg::readable(bm, 0x2D0))
        return false;
    if (void* vt = *(void**)bm; vt && skg::readable((uint8_t*)vt + 0x28, 4))
        return vcall<int>(bm, 0x28 / 4) > 0;
    return *(const uint8_t*)((const uint8_t*)bm + 0x259) != 0 ||
           *(const uint8_t*)((const uint8_t*)bm + 0x2C4) != 0;
}

static void unregister_adv_db(void* db)
{
    void* rm = a_RmPtrSpace ? *(void**)a_RmPtrSpace : nullptr;
    if (rm && db) {
        SpaceRmListLock lock(rm);
        vcall<bool>(rm, 0x50 / 4, false, db, 0);
    }
}

static bool adv_db_held(void* db)
{
    for (const auto& [sid, ptr] : g_adv_mounted_dbs)
        if (ptr == db)
            return true;
    return false;
}

static void adv_unreg_dbs_task(void*)
{
    g_adv_unreg_queued = false;
    std::vector<void*> todo;
    todo.swap(g_adv_unreg_pending);
    const double close_at = H ? H->time_seconds() + 2.0 : 0.0;
    for (void* db : todo) {
        if (!db)
            continue;
        unregister_adv_db(db);
        if (H) {
            bool already = std::any_of(g_adv_closing.begin(), g_adv_closing.end(),
                                       [db](const AdvClosingDb& c) { return c.db == db; });
            if (!already)
                g_adv_closing.push_back({db, close_at});
        }
    }
}

void unmount_all_adventure_dbs()
{
    if (g_adv_mounted_dbs.empty())
        return;
    std::vector<void*> dbs;
    dbs.reserve(g_adv_mounted_dbs.size());
    for (const auto& [sid, db] : g_adv_mounted_dbs)
        if (db)
            dbs.push_back(db);
    g_adv_mounted_dbs.clear();
    for (void* db : dbs) {
        if (std::find(g_adv_unreg_pending.begin(), g_adv_unreg_pending.end(), db) != g_adv_unreg_pending.end())
            continue;
        if (!H) {
            unregister_adv_db(db);
        } else {
            g_adv_unreg_pending.push_back(db);
        }
    }
    if (H && !g_adv_unreg_pending.empty() && !g_adv_unreg_queued) {
        g_adv_unreg_queued = true;
        H->run_outside_frame(adv_unreg_dbs_task, nullptr);
    }
}

static void adv_close_run(void*)
{
    g_adv_close_queued = false;
    if (!H)
        return;
    double now = H->time_seconds();
    if (!in_menu() || adv_baker_busy()) {
        g_adv_menu_idle_since = -1.0;
        return;
    }
    if (g_adv_menu_idle_since < 0.0)
        g_adv_menu_idle_since = now;
    const double menu_idle_s = now - g_adv_menu_idle_since;
    for (auto it = g_adv_closing.begin(); it != g_adv_closing.end();) {
        if (now < it->at) {
            ++it;
            continue;
        }
        const bool held = adv_db_held(it->db);
        const int refs = it->db ? vcall<int>(it->db, 0x10 / 4) : 0;
        if (creations::dbpf_retire_fence_ready(true, false, held, refs, menu_idle_s)) {
            vcall<bool>(it->db, 0x1C / 4);       // Close
            vcall<int>((uint8_t*)it->db + 4, 1); // Release -> 0: deleting dtor
            it = g_adv_closing.erase(it);
        } else {
            it->at = now + 2.0;
            ++it;
        }
    }
}

void adv_dbpf_close_tick(double now)
{
    if (!in_menu() || adv_baker_busy()) {
        g_adv_menu_idle_since = -1.0;
        return;
    }
    if (g_adv_menu_idle_since < 0.0)
        g_adv_menu_idle_since = now;
    if (g_adv_close_queued || g_adv_closing.empty() || now - g_adv_menu_idle_since < 5.0)
        return;
    for (const auto& c : g_adv_closing) {
        if (now >= c.at && H) {
            g_adv_close_queued = true;
            H->run_outside_frame(adv_close_run, nullptr);
            return;
        }
    }
}

static bool validate_adventure_dbpf_pkg(uint32_t scenario_id, uint32_t expected_group,
                                        const std::vector<uint8_t>& pkg_bytes)
{
    if (!scenario_id || !expected_group || pkg_bytes.size() < 96u ||
        pkg_bytes.size() > kMaxBytes)
        return false;
    dbpf::Package pkg;
    if (!pkg.load(pkg_bytes))
        return false;
    if (!spaceadv::validate_entries(scenario_id, expected_group, pkg.entries(),
                                    kMaxBytes, kMaxBytes))
        return false;
    for (const auto& e : pkg.entries()) {
        if (e.key.instance == scenario_id && e.key.type == kAdventureResourceType && e.key.group == expected_group) {
            std::vector<uint8_t> dec;
            if (pkg.read(e, dec) && !dec.empty())
                return true;
        }
    }
    return false;
}

uint32_t adventure_asset_group()
{
    if (a_AdvAssetGroupPtr && skg::readable((const void*)a_AdvAssetGroupPtr, 4)) {
        uint32_t grp = *(const uint32_t*)a_AdvAssetGroupPtr;
        if (grp != 0u)
            return grp;
    }
    return kAdventureGroupFallback;
}

// Pass 2 (#278 #20): Pack {scenario_id, 0x366A930D, group} plus companion metadata/assets (and
// embedded cast creation records residing in the same DBPF package) into a transferable DBPF blob.
bool pack_adventure_dbpf(uint32_t scenario_id, uint32_t group_id, std::vector<uint8_t>& out_pkg)
{
    out_pkg.clear();
    if (!scenario_id || !a_RmPtrSpace)
        return false;
    void* rm = *(void**)a_RmPtrSpace;
    if (!rm)
        return false;
    uint32_t key[3] = {scenario_id, kAdventureResourceType, group_id};
    uint32_t real[3] = {};
    void* db = vcall<void*>(rm, 0x30 / 4, (const uint32_t*)key, real, (void*)nullptr); // FindRecord
    if (!db)
        return false;
    const wchar_t* loc = vcall<const wchar_t*>(db, 0x28 / 4); // GetLocation
    if (!loc || IsBadReadPtr(loc, 8) || !(loc[1] == L':' || loc[0] == L'\\'))
        return false;
    HANDLE f = CreateFileW(loc, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return false;
    auto read_at = [&](uint64_t off, uint32_t sz, std::vector<uint8_t>& dst) -> bool {
        LARGE_INTEGER li{};
        li.QuadPart = (LONGLONG)off;
        if (!SetFilePointerEx(f, li, nullptr, FILE_BEGIN))
            return false;
        dst.resize(sz);
        DWORD got = 0;
        return sz == 0 || (ReadFile(f, dst.data(), sz, &got, nullptr) && got == sz);
    };
    std::vector<uint8_t> hdr, idx_raw;
    dbpf::IndexInfo info{};
    std::vector<dbpf::Entry> entries;
    bool ok = read_at(0, 96, hdr) && dbpf::index_info(hdr.data(), hdr.size(), info) &&
              info.size <= 64u * 1024u * 1024u && read_at(info.offset, info.size, idx_raw) &&
              dbpf::parse_index(idx_raw.data(), idx_raw.size(), info, entries);
    std::vector<dbpf::Record> recs;
    uint64_t total_payload = 0;
    constexpr uint64_t kMaxAdvPackPayload = (uint64_t)kMaxBytes - 4096u;
    std::vector<uint8_t> adv_bytes;
    if (ok) {
        for (const auto& e : entries) {
            if (e.key.instance != scenario_id || e.key.group != group_id)
                continue;
            if (!spaceadv::is_allowed_entry(scenario_id, group_id, e.key.instance, e.key.type, e.key.group))
                continue;
            if (e.size > kMaxBytes ||
                !spaceadv::can_add_payload(total_payload, e.usize, kMaxAdvPackPayload))
                continue;
            std::vector<uint8_t> raw, dec;
            if (read_at(e.offset, e.size, raw) && dbpf::decode(e, raw.data(), dec)) {
                if (!spaceadv::can_add_payload(total_payload, (uint32_t)dec.size(), kMaxAdvPackPayload))
                    continue;
                if (e.key.type == kAdventureResourceType)
                    adv_bytes = dec;
                total_payload += dec.size();
                recs.push_back({e.key, std::move(dec)});
            }
        }
        // Also collect any referenced custom creation dependencies living in the same DBPF package.
        if (!adv_bytes.empty()) {
            constexpr uint32_t kDepGroups[] = {0x40626200u, 0x40636200u, 0x40646200u, 0x40656200u,
                                               0x40666200u, 0x40666201u, 0x40666202u, 0x40666203u,
                                               0x40666204u, 0x40666205u};
            std::unordered_set<uint64_t> want_deps;
            for (uint32_t dg : kDepGroups) {
                for (const auto& e : entries) {
                    if (e.key.group != dg || e.key.instance == 0u)
                        continue;
                    uint8_t needle_le[4];
                    memcpy(needle_le, &e.key.instance, 4);
                    if (std::search(adv_bytes.begin(), adv_bytes.end(), needle_le, needle_le + 4) != adv_bytes.end())
                        want_deps.insert(((uint64_t)dg << 32) | e.key.instance);
                }
            }
            for (const auto& e : entries) {
                if (!want_deps.count(((uint64_t)e.key.group << 32) | e.key.instance))
                    continue;
                if (!spaceadv::is_allowed_entry(scenario_id, group_id, e.key.instance, e.key.type, e.key.group))
                    continue;
                if (e.size > 256u * 1024u || !spaceadv::can_add_payload(total_payload, e.usize, kMaxAdvPackPayload))
                    continue;
                std::vector<uint8_t> raw, dec;
                if (read_at(e.offset, e.size, raw) && dbpf::decode(e, raw.data(), dec)) {
                    if (!spaceadv::can_add_payload(total_payload, (uint32_t)dec.size(), kMaxAdvPackPayload))
                        continue;
                    total_payload += dec.size();
                    recs.push_back({e.key, std::move(dec)});
                }
            }
        }
    }
    CloseHandle(f);
    if (recs.empty() || adv_bytes.empty())
        return false;
    out_pkg = dbpf::write(recs);
    return !out_pkg.empty() && out_pkg.size() <= kMaxBytes;
}

bool mount_adventure_dbpf(uint32_t scenario_id, const std::vector<uint8_t>& pkg_bytes)
{
    if (!scenario_id || pkg_bytes.empty() || !a_RmPtrSpace || !a_OpNewSpace || !a_DbCtorSpace)
        return false;
    if (g_adv_mounted_dbs.count(scenario_id))
        return true;
    if (g_adv_mounted_dbs.size() >= kMaxAdvMountedDbs) {
        H->log(M, SK_WARN, "space: refused mounting adventure %08X: mounted DBPF cap (%u) reached",
               scenario_id, (unsigned)kMaxAdvMountedDbs);
        return false;
    }
    // Pass 3 (PRB-01) + SGA-13: Validate DBPF structure, entry allowlist, and scenario record BEFORE disk write.
    if (!validate_adventure_dbpf_pkg(scenario_id, adventure_asset_group(), pkg_bytes)) {
        H->log(M, SK_WARN, "space: rejected invalid adventure DBPF %08X (%u bytes)",
               scenario_id, (unsigned)pkg_bytes.size());
        return false;
    }
    void* rm = *(void**)a_RmPtrSpace;
    if (!rm)
        return false;
    wchar_t appdata[MAX_PATH] = {};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, appdata))) // profile-aware (hooked, SGA-13)
        return false;
    std::wstring dir = std::wstring(appdata) + L"\\Spore";
    CreateDirectoryW(dir.c_str(), nullptr);
    dir += L"\\SporeCoop";
    CreateDirectoryW(dir.c_str(), nullptr);
    std::wstring path;
    HANDLE f = INVALID_HANDLE_VALUE;
    for (int attempt = 1; attempt <= 16; ++attempt) {
        wchar_t fname[64];
        if (attempt == 1)
            swprintf(fname, 64, L"\\adv_%08X.package", scenario_id);
        else
            swprintf(fname, 64, L"\\adv_%08X_%d.package", scenario_id, attempt);
        path = dir + fname;
        f = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                        nullptr);
        if (f != INVALID_HANDLE_VALUE)
            break;
    }
    if (f == INVALID_HANDLE_VALUE)
        return false;
    DWORD wrote = 0;
    BOOL ok_w = WriteFile(f, pkg_bytes.data(), (DWORD)pkg_bytes.size(), &wrote, nullptr);
    CloseHandle(f);
    if (!ok_w || wrote != pkg_bytes.size())
        return false;
    void* db = cdecl_call<void*>(a_OpNewSpace, 0x388u, "SporeCoop adventure", 0, 0, 0, 0);
    if (!db)
        return false;
    thiscall<void*>(a_DbCtorSpace, db, (const wchar_t*)path.c_str(), (void*)nullptr);
    vcall<int>((uint8_t*)db + 4, 0); // AddRef
    vcall<bool>(db, 0x04 / 4);       // Initialize
    if (!vcall<bool>(db, 0x18 / 4, 1, 6, false)) {
        release_unexposed_adv_db(db); // Pass 3 (PRB-01 / SGA-07): free unexposed DBPF on Open failure
        return false;
    }
    bool reg_ok = false;
    {
        SpaceRmListLock lock(rm); // Pass 3 (PRB-01 / SGA-07): serialize RegisterDatabase against RM+0x2C threads
        reg_ok = vcall<bool>(rm, 0x50 / 4, true, db, spaceadv::kMountPrio);
    }
    if (!reg_ok) {
        release_unexposed_adv_db(db); // Pass 3 (PRB-01 / SGA-07): free unexposed DBPF on RegisterDatabase failure
        return false;
    }
    g_adv_mounted_dbs[scenario_id] = db;
    H->log(M, SK_INFO, "space: mounted transferred adventure %08X (%u bytes, prio %d)", scenario_id,
           (unsigned)pkg_bytes.size(), spaceadv::kMountPrio);
    return true;
}

} // namespace spaceadv
