// SporeCoop CompatHub - Portable Mod Catalog & Inventory Matcher Contract
//
// Pure C++20 portable header: NO Win32 headers, NO coop_state.h, ONLY standard C++
// headers and sdk/include/sporecoop_mod_sdk.h. Compiles identically on 32-bit
// MinGW-Clang (compathub.dll) and Linux host unit tests (ASan/UBSan).
//
// Split table architecture (103 verified Spore mods, zero monoliths):
//   - compathub_entries_a.cpp : entries_a()  (#1..#35,  35 profiles)
//   - compathub_entries_b.cpp : entries_b()  (#36..#70, 35 profiles)
//   - compathub_entries_c.cpp : entries_c()  (#71..#103, 33 profiles)
//   - compathub_catalog.cpp   : all_profiles(), stock exclusion, pattern matcher,
//                               inventory aggregator, CSV serialization & peer diff
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "sporecoop_mod_sdk.h"

namespace compathub {

// =========================================================================
// 1. Catalog Enumerations & Constants
// =========================================================================

// Matches all 13 verified categories from the 103-mod CompatHub catalog.
enum Category : uint8_t {
    CAT_OVERHAUL          = 0,
    CAT_PARTS             = 1,
    CAT_EDITOR            = 2,
    CAT_FRAMEWORK         = 3,
    CAT_GRAPHICS_UI       = 4,
    CAT_QOL               = 5,
    CAT_CELL              = 6,
    CAT_CREATURE          = 7,
    CAT_TRIBE             = 8,
    CAT_CIV               = 9,
    CAT_SPACE             = 10,
    CAT_GA                = 11,
    CAT_DISCORD_COMMUNITY = 12,
    CAT_COUNT
};

inline const char* category_name(Category cat) noexcept
{
    switch (cat) {
    case CAT_OVERHAUL:          return "overhaul";
    case CAT_PARTS:             return "parts";
    case CAT_EDITOR:            return "editor";
    case CAT_FRAMEWORK:         return "framework";
    case CAT_GRAPHICS_UI:       return "graphics_ui";
    case CAT_QOL:               return "qol";
    case CAT_CELL:              return "cell";
    case CAT_CREATURE:          return "creature";
    case CAT_TRIBE:             return "tribe";
    case CAT_CIV:               return "civ";
    case CAT_SPACE:             return "space";
    case CAT_GA:                return "ga";
    case CAT_DISCORD_COMMUNITY: return "discord_community";
    default:                    return "unknown";
    }
}

// Stage bitmask indicating which stages a mod profile affects.
enum StageMask : uint32_t {
    STAGE_NONE     = 0u,
    STAGE_GLOBAL   = 1u << 0,
    STAGE_EDITOR   = 1u << 1,
    STAGE_CELL     = 1u << 2,
    STAGE_CREATURE = 1u << 3,
    STAGE_TRIBE    = 1u << 4,
    STAGE_CIV      = 1u << 5,
    STAGE_SPACE    = 1u << 6,
    STAGE_GA       = 1u << 7,
    STAGE_ALL      = STAGE_GLOBAL | STAGE_EDITOR | STAGE_CELL | STAGE_CREATURE |
                     STAGE_TRIBE | STAGE_CIV | STAGE_SPACE | STAGE_GA
};

inline uint32_t stage_mask_from_sc_stage(uint32_t sc_stage) noexcept
{
    switch (sc_stage) {
    case SC_STAGE_CELL:      return STAGE_CELL;
    case SC_STAGE_CREATURE:  return STAGE_CREATURE;
    case SC_STAGE_TRIBE:     return STAGE_TRIBE;
    case SC_STAGE_CIV:       return STAGE_CIV;
    case SC_STAGE_SPACE:     return STAGE_SPACE;
    case SC_STAGE_ADVENTURE: return STAGE_GA;
    case SC_STAGE_EDITOR:    return STAGE_EDITOR;
    default:                 return STAGE_GLOBAL;
    }
}

// All 19 runtime shim bitflags activated on demand when matching mods are detected.
enum ShimFlags : uint32_t {
    SHIM_NONE              = 0u,
    SHIM_EDITOR_VALIDATION = 1u << 0,
    SHIM_EDITOR_SERIALIZE  = 1u << 1,
    SHIM_PART_FALLBACK     = 1u << 2,
    SHIM_CREATURE_STAGE    = 1u << 3,
    SHIM_TRIBE_STAGE       = 1u << 4,
    SHIM_CIV_STAGE         = 1u << 5,
    SHIM_SPACE_STAGE       = 1u << 6,
    SHIM_SPACE_ECONOMY     = 1u << 7,
    SHIM_SPACE_BADGE       = 1u << 8,
    SHIM_GA_STAGE          = 1u << 9,
    SHIM_D3D9_GUARD        = 1u << 10,
    SHIM_AUTOSAVE_GUARD    = 1u << 11,
    SHIM_CHEAT_GUARD       = 1u << 12,
    SHIM_MEM_LAA_WARN      = 1u << 13,
    SHIM_SPOREEAT          = 1u << 14,
    SHIM_RIBOSOME          = 1u << 15,
    SHIM_MOLECULAR         = 1u << 16,
    SHIM_SAVE_STRIP        = 1u << 17,
    SHIM_NO_JOKER          = 1u << 18,
    SHIM_ALL               = (1u << 19) - 1u
};

// Canonical catalog tier aliases mapped 1:1 onto SDK ScModTier values.
inline constexpr ScModTier kTierClientOnly  = SC_MOD_TIER_CLIENT_ONLY;
inline constexpr ScModTier kTierContentPack = SC_MOD_TIER_ASSET_COMPAT;
inline constexpr ScModTier kTierGameplay    = SC_MOD_TIER_GAMEPLAY_SYNC;

// Expected profile counts per split table (total = 103).
inline constexpr size_t kCatalogCountA     = 35u;
inline constexpr size_t kCatalogCountB     = 35u;
inline constexpr size_t kCatalogCountC     = 33u;
inline constexpr size_t kCatalogCountTotal = kCatalogCountA + kCatalogCountB + kCatalogCountC;

// =========================================================================
// 2. Profile & Limit Specifications (POD-Friendly Static Tables)
// =========================================================================

struct LimitSpec {
    ScLimitKind kind;
    uint32_t    cap;
};

struct ModProfile {
    uint16_t           index;         // 1-based canonical catalog index (1..103)
    const char*        slug;          // Unique ^[a-z0-9-]+$ slug
    const char*        display_name;  // Human-readable name (UTF-8)
    const char*        author;        // Author(s) string (UTF-8)
    Category           category;      // Catalog category
    ScModTier          tier;          // SC_MOD_TIER_CLIENT_ONLY / ASSET_COMPAT / GAMEPLAY_SYNC
    uint32_t           stages_mask;   // Bitmask of StageMask
    uint32_t           shim_flags;    // Bitmask of ShimFlags
    const char* const* patterns;      // Lowercase filename stem/substring patterns
    uint8_t            pattern_count; // Number of entries in patterns
    const LimitSpec*   limits;        // Optional ScLimitKind elevations (nullptr when limit_count == 0)
    uint8_t            limit_count;   // Number of entries in limits
    const char*        short_note;    // Concise runtime compatibility summary (UTF-8)
};

// Split table accessors (implemented in compathub_entries_{a,b,c}.cpp).
const ModProfile* entries_a(size_t* out_count); // #1..#35
const ModProfile* entries_b(size_t* out_count); // #36..#70
const ModProfile* entries_c(size_t* out_count); // #71..#103

// Returns all 103 catalog profiles in canonical ascending index order (#1..#103).
std::vector<const ModProfile*> all_profiles();

// =========================================================================
// 3. Portable Inventory Matcher, Aggregator & Peer Diff API
// =========================================================================

struct DetectedItem {
    std::string filename;
    bool        is_dll     = false;
    uint32_t    pkg_source = SC_PKG_SRC_STOCK; // ScPackageSource for packages, 0 for DLLs
};

struct NativeSdkMod {
    std::string              id;
    std::string              name;
    std::string              author;
    uint32_t                 kind    = SC_MOD_KIND_UNKNOWN;
    bool                     enabled = false;
    bool                     loaded  = false;
    std::vector<std::string> claims; // optional explicit claims discovered via @claim:
};

struct YieldedMod {
    const ModProfile* profile = nullptr;
    std::string       native_mod_id;
    std::string       reason; // e.g. "claim:compathub.yield.sporeeat-spainter", "claim:compathub.yield.all", "auto:id", "auto:name"
};

struct SubsystemClaimSpec {
    const char* claim;
    uint32_t    shim_flag;
};

struct MatchedMod {
    const ModProfile*        profile = nullptr;
    std::vector<std::string> matched_files;
};

struct MatchSummary {
    std::vector<MatchedMod> matched;
    std::vector<YieldedMod> yielded;
    uint32_t                active_shims = 0u;
    uint32_t                yielded_shims = 0u;
    uint32_t                effective_limits[SC_LIMIT_COUNT] = {};
    uint32_t                client_only_count  = 0u;
    uint32_t                content_pack_count = 0u;
    uint32_t                gameplay_count     = 0u;
    uint64_t                gameplay_digest64  = 0ull;
};

struct PeerDiff {
    std::vector<std::string> missing_local;
    std::vector<std::string> missing_remote;
};

inline bool has_shim(const MatchSummary& summary, uint32_t shim_flag) noexcept
{
    return (summary.active_shims & shim_flag) != 0u;
}

inline bool has_matched_slug(const MatchSummary& summary, std::string_view slug) noexcept
{
    for (const auto& m : summary.matched) {
        if (m.profile && m.profile->slug && slug == m.profile->slug)
            return true;
    }
    return false;
}

inline bool has_yielded_slug(const MatchSummary& summary, std::string_view slug) noexcept
{
    for (const auto& y : summary.yielded) {
        if (y.profile && y.profile->slug && slug == y.profile->slug)
            return true;
    }
    return false;
}

// Returns the static table of well-known subsystem claims that yield individual ShimFlags bits.
const SubsystemClaimSpec* subsystem_claim_specs(size_t* out_count) noexcept;

// Maps a single subsystem claim string (case-insensitive ASCII) to its ShimFlags bit (0 if unknown).
uint32_t subsystem_shim_for_claim(std::string_view claim) noexcept;

// Returns true iff m is an active, loaded, enabled third-party native SDK or ModAPI bridge mod.
bool is_native_sdk_mod(const NativeSdkMod& m) noexcept;

// Returns true iff an active native SDK mod covers catalog profile p (explicit claim or auto ID/name match).
bool native_mod_matches_profile(const NativeSdkMod& m, const ModProfile& p, std::string* out_reason = nullptr);

// Returns true for vanilla stock Spore/EP1 archives and SporeCoop core binaries that
// must never match any third-party mod profile (note: BP1 BoosterPack_01 / BP1_Data
// and BP2_Data are NOT stock exclusions and match their respective DLC profiles).
bool is_vanilla_stock_file(const std::string& filename_lower);

// Case-normalized filename matcher (expects lowercase filename_lower and pattern).
bool pattern_matches_filename(const char* pattern, const std::string& filename_lower);

// Evaluates a detected package + DLL inventory against all 103 profiles, automatically
// yielding profiles and subsystem shims owned by active native SDK / ModAPI bridge mods.
MatchSummary evaluate_inventory_with_native(const std::vector<DetectedItem>& items,
                                            const std::vector<NativeSdkMod>& native_mods);

// Evaluates a detected package + DLL inventory against all 103 profiles (no native yields).
MatchSummary evaluate_inventory(const std::vector<DetectedItem>& items);

// Formats a concise human-readable summary for HUD/log/diagnostics (showing up to max_names).
std::string format_active_summary(const MatchSummary& summary, size_t max_names = 6);

// Serializes active gameplay-tier slugs (sorted, deduplicated) as a compact CSV string
// for OP_ACTIVE_SLUGS peer exchange.
std::string serialize_active_slugs(const MatchSummary& summary);

// Parses a CSV slug list received from a peer (trims whitespace, ignores empties, deduplicates).
std::vector<std::string> parse_active_slugs(const std::string& csv);

// Computes asymmetric gameplay-tier slugs between local MatchSummary and a peer's slug list.
PeerDiff diff_gameplay_slugs(const MatchSummary& local, const std::vector<std::string>& remote_slugs);

} // namespace compathub
