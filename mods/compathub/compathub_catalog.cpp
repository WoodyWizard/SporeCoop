// SporeCoop CompatHub - Portable Mod Catalog, Matcher, Aggregator & Peer Diff
//
// Pure C++20 portable implementation (NO Win32 headers, NO coop_state.h).
// Compiles identically under 32-bit MinGW-Clang and Linux host ASan/UBSan tests.
#include "compathub_catalog.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace compathub {
namespace {

inline constexpr uint64_t kFnvOffsetBasis64     = 14695981039346656037ull;
inline constexpr uint64_t kFnvPrime64           = 1099511628211ull;
inline constexpr size_t   kMaxSlugLen           = 64u;
inline constexpr size_t   kMaxSerializedCsvBytes = 4096u;
inline constexpr size_t   kMaxParsedSlugs       = 256u;

static constexpr SubsystemClaimSpec kSubsystemClaimSpecs[] = {
    {"sporeeat.runtime",     SHIM_SPOREEAT},
    {"editor.validation",    SHIM_EDITOR_VALIDATION},
    {"editor.serialize",     SHIM_EDITOR_SERIALIZE},
    {"editor.part_fallback", SHIM_PART_FALLBACK},
    {"space.colonies",       SHIM_SPACE_STAGE},
    {"space.overhaul",       SHIM_SPACE_STAGE},
    {"space.economy",        SHIM_SPACE_ECONOMY},
    {"space.badges",         SHIM_SPACE_BADGE},
    {"space.no_joker",       SHIM_NO_JOKER},
    {"ga.checkpoints",       SHIM_GA_STAGE},
    {"ga.overhaul",          SHIM_GA_STAGE},
    {"creature.overhaul",    SHIM_CREATURE_STAGE},
    {"tribe.overhaul",       SHIM_TRIBE_STAGE},
    {"civ.overhaul",         SHIM_CIV_STAGE},
    {"d3d9.depth",           SHIM_D3D9_GUARD},
    {"d3d9.overlay",         SHIM_D3D9_GUARD},
    {"autosave.coordinator", SHIM_AUTOSAVE_GUARD},
    {"cheat.guard",          SHIM_CHEAT_GUARD},
    {"save.strip",           SHIM_SAVE_STRIP},
    {"ribosome.bridge",      SHIM_RIBOSOME},
    {"molecular.stage",      SHIM_MOLECULAR},
};

bool is_ascii_alnum(char c) noexcept
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

char ascii_tolower(char c) noexcept
{
    const unsigned char u = static_cast<unsigned char>(c);
    if (u >= 'A' && u <= 'Z')
        return static_cast<char>(u + ('a' - 'A'));
    return c;
}

bool is_ascii_space(char c) noexcept
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

std::string_view trim_ascii(std::string_view sv) noexcept
{
    while (!sv.empty() && is_ascii_space(sv.front()))
        sv.remove_prefix(1u);
    while (!sv.empty() && is_ascii_space(sv.back()))
        sv.remove_suffix(1u);
    return sv;
}

bool starts_with(std::string_view sv, std::string_view prefix) noexcept
{
    return sv.size() >= prefix.size() && sv.substr(0u, prefix.size()) == prefix;
}

bool ends_with(std::string_view sv, std::string_view suffix) noexcept
{
    return sv.size() >= suffix.size() && sv.substr(sv.size() - suffix.size()) == suffix;
}

std::string to_lower_ascii(std::string_view sv)
{
    std::string out;
    out.reserve(sv.size());
    for (char c : sv)
        out.push_back(ascii_tolower(c));
    return out;
}

// Converts text into space-separated lowercase ASCII alphanumeric tokens.
std::string normalize_tokens_ascii(std::string_view sv)
{
    std::string out;
    out.reserve(sv.size());
    bool in_word = false;
    for (char c : sv) {
        if (is_ascii_alnum(c)) {
            if (!out.empty() && !in_word)
                out.push_back(' ');
            out.push_back(ascii_tolower(c));
            in_word = true;
        } else {
            in_word = false;
        }
    }
    return out;
}

// Strips all non-alphanumeric characters and lowercases ASCII.
std::string normalize_compact_ascii(std::string_view sv)
{
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) {
        if (is_ascii_alnum(c))
            out.push_back(ascii_tolower(c));
    }
    return out;
}

// Whole-token containment check on normalized space-delimited token strings.
bool contains_whole_tokens(std::string_view haystack, std::string_view needle) noexcept
{
    if (haystack.empty() || needle.empty() || needle.size() > haystack.size())
        return false;
    size_t pos = haystack.find(needle);
    while (pos != std::string_view::npos) {
        const bool left_ok = (pos == 0u || haystack[pos - 1u] == ' ');
        const size_t end = pos + needle.size();
        const bool right_ok = (end == haystack.size() || haystack[end] == ' ');
        if (left_ok && right_ok)
            return true;
        pos = haystack.find(needle, pos + 1u);
    }
    return false;
}

// Generic stems stripped from loader/filename patterns that must NEVER trigger automatic yield.
bool is_overly_generic_auto_stem(std::string_view stem) noexcept
{
    static constexpr std::string_view kGenericStems[] = {
        "version",
        "graphics",
        "dinput8",
        "d3d9",
        "d3d9 wrapper",
        "flora editor",
        "free rotate",
        "all parts editors",
        "expanded cargo",
        "clean ui theme",
        "autosave",
        "zerbie",
        "creature overhaul",
        "creatureoverhaul",
        "crashfix",
        "colorpicker",
        "multisave",
        "no intro",
        "nointro",
        "skip intro",
        "skipintro",
        "rattler",
    };
    for (std::string_view g : kGenericStems) {
        if (stem == g)
            return true;
    }
    return false;
}

std::string strip_pattern_stem_tokens(std::string_view pattern)
{
    std::string_view sv = trim_ascii(pattern);
    const size_t slash = sv.find_last_of("/\\");
    if (slash != std::string_view::npos)
        sv.remove_prefix(slash + 1u);
    std::string lo = to_lower_ascii(sv);
    static constexpr std::string_view kExts[] = {".dll", ".package", ".lua", ".sporemod"};
    for (std::string_view ext : kExts) {
        if (lo.size() > ext.size() && ends_with(lo, ext)) {
            lo.resize(lo.size() - ext.size());
            break;
        }
    }
    return normalize_tokens_ascii(lo);
}

bool match_native_claim_for_profile(const NativeSdkMod& m, const ModProfile& p, std::string* out_reason)
{
    if (!p.slug || p.slug[0] == '\0')
        return false;
    const std::string slug = to_lower_ascii(p.slug);
    const std::string yield_slug = "compathub.yield." + slug;
    const std::string native_slug = "compathub.native." + slug;

    for (const std::string& raw_claim : m.claims) {
        const std::string cl = to_lower_ascii(trim_ascii(raw_claim));
        if (cl == "compathub.yield.all" || cl == "compathub.yield.*") {
            if (out_reason)
                *out_reason = "claim:compathub.yield.all";
            return true;
        }
    }
    for (const std::string& raw_claim : m.claims) {
        const std::string cl = to_lower_ascii(trim_ascii(raw_claim));
        if (cl == yield_slug || cl == native_slug) {
            if (out_reason)
                *out_reason = "claim:" + cl;
            return true;
        }
    }
    return false;
}

bool match_native_auto_for_profile(const NativeSdkMod& m, const ModProfile& p, std::string* out_reason)
{
    if (!p.slug || p.slug[0] == '\0')
        return false;

    const std::string id_tok = normalize_tokens_ascii(m.id);
    const std::string name_tok = normalize_tokens_ascii(m.name);

    std::string_view id_tail_sv = trim_ascii(m.id);
    const size_t dot = id_tail_sv.find('.');
    if (dot != std::string_view::npos && dot + 1u < id_tail_sv.size())
        id_tail_sv.remove_prefix(dot + 1u);
    const std::string id_tail_compact = normalize_compact_ascii(id_tail_sv);

    const std::string slug_tok = normalize_tokens_ascii(p.slug);
    const std::string slug_compact = normalize_compact_ascii(p.slug);

    std::string dname_full_tok;
    std::string dname_base_tok;
    if (p.display_name && p.display_name[0] != '\0') {
        const std::string_view dn(p.display_name);
        dname_full_tok = normalize_tokens_ascii(dn);
        const size_t lparen = dn.find('(');
        if (lparen != std::string_view::npos)
            dname_base_tok = normalize_tokens_ascii(dn.substr(0u, lparen));
    }

    auto matches_haystack = [&](const std::string& hay_tok, bool check_id_compact) -> bool {
        if (slug_tok.size() >= 5u && contains_whole_tokens(hay_tok, slug_tok))
            return true;
        if (check_id_compact && slug_compact.size() >= 5u && id_tail_compact == slug_compact)
            return true;
        if (dname_full_tok.size() >= 6u && contains_whole_tokens(hay_tok, dname_full_tok))
            return true;
        if (dname_base_tok.size() >= 6u && contains_whole_tokens(hay_tok, dname_base_tok))
            return true;
        if (p.patterns && p.pattern_count > 0u) {
            for (uint8_t pi = 0u; pi < p.pattern_count; ++pi) {
                if (!p.patterns[pi] || p.patterns[pi][0] == '\0')
                    continue;
                const std::string stem = strip_pattern_stem_tokens(p.patterns[pi]);
                if (stem.size() < 5u || is_overly_generic_auto_stem(stem))
                    continue;
                if (contains_whole_tokens(hay_tok, stem))
                    return true;
                if (check_id_compact) {
                    const std::string stem_compact = normalize_compact_ascii(stem);
                    if (stem_compact.size() >= 6u && id_tail_compact == stem_compact)
                        return true;
                }
            }
        }
        return false;
    };

    if (!id_tok.empty() && matches_haystack(id_tok, true)) {
        if (out_reason)
            *out_reason = "auto:id";
        return true;
    }
    if (!name_tok.empty() && matches_haystack(name_tok, false)) {
        if (out_reason)
            *out_reason = "auto:name";
        return true;
    }
    return false;
}

std::string normalize_path_lower(std::string_view input)
{
    const std::string_view sv = trim_ascii(input);
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) {
        if (c == '\\')
            out.push_back('/');
        else
            out.push_back(ascii_tolower(c));
    }
    return out;
}

std::string extract_basename_lower(std::string_view input)
{
    std::string_view sv = trim_ascii(input);
    const size_t sep = sv.find_last_of("/\\");
    if (sep != std::string_view::npos)
        sv.remove_prefix(sep + 1u);
    return to_lower_ascii(sv);
}

std::string_view strip_load_prefixes(std::string_view base) noexcept
{
    while (!base.empty()) {
        if (base.front() == '!' || base.front() == '_') {
            base.remove_prefix(1u);
        } else if (base.size() >= 2u && base[0] == 'z' && base[1] == '_') {
            base.remove_prefix(2u);
        } else {
            break;
        }
    }
    return base;
}

bool wildcard_match(std::string_view pat, std::string_view str) noexcept
{
    size_t pi = 0u;
    size_t si = 0u;
    size_t star_pi = std::string_view::npos;
    size_t star_si = 0u;

    while (si < str.size()) {
        if (pi < pat.size() && pat[pi] == '*') {
            star_pi = pi++;
            star_si = si;
        } else if (pi < pat.size() && pat[pi] == str[si]) {
            ++pi;
            ++si;
        } else if (star_pi != std::string_view::npos) {
            pi = star_pi + 1u;
            si = ++star_si;
        } else {
            return false;
        }
    }
    while (pi < pat.size() && pat[pi] == '*')
        ++pi;
    return pi == pat.size();
}

bool is_valid_slug(std::string_view slug) noexcept
{
    if (slug.empty() || slug.size() > kMaxSlugLen)
        return false;
    if (slug.front() == '-' || slug.back() == '-')
        return false;
    for (char c : slug) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
        if (!ok)
            return false;
    }
    return true;
}

uint64_t fnv1a64_byte(uint64_t h, uint8_t b) noexcept
{
    h ^= static_cast<uint64_t>(b);
    h *= kFnvPrime64;
    return h;
}

uint64_t fnv1a64_bytes(uint64_t h, std::string_view sv) noexcept
{
    for (char c : sv)
        h = fnv1a64_byte(h, static_cast<uint8_t>(c));
    return h;
}

std::vector<std::string> collect_sorted_gameplay_slugs(const MatchSummary& summary)
{
    std::vector<std::string> slugs;
    slugs.reserve(summary.matched.size());
    for (const auto& m : summary.matched) {
        if (!m.profile || m.profile->tier != kTierGameplay || !m.profile->slug)
            continue;
        const std::string_view sv(m.profile->slug);
        if (is_valid_slug(sv))
            slugs.emplace_back(sv);
    }
    std::sort(slugs.begin(), slugs.end());
    slugs.erase(std::unique(slugs.begin(), slugs.end()), slugs.end());
    return slugs;
}

} // namespace

std::vector<const ModProfile*> all_profiles()
{
    size_t na = 0u;
    size_t nb = 0u;
    size_t nc = 0u;
    const ModProfile* a = entries_a(&na);
    const ModProfile* b = entries_b(&nb);
    const ModProfile* c = entries_c(&nc);

    std::vector<const ModProfile*> out;
    out.reserve(na + nb + nc);

    if (a) {
        for (size_t i = 0u; i < na; ++i)
            out.push_back(&a[i]);
    }
    if (b) {
        for (size_t i = 0u; i < nb; ++i)
            out.push_back(&b[i]);
    }
    if (c) {
        for (size_t i = 0u; i < nc; ++i)
            out.push_back(&c[i]);
    }

    std::sort(out.begin(), out.end(), [](const ModProfile* lhs, const ModProfile* rhs) {
        return lhs->index < rhs->index;
    });
    return out;
}

bool is_vanilla_stock_file(const std::string& filename_lower)
{
    const std::string base = extract_basename_lower(filename_lower);
    if (base.empty())
        return false;

    // Official BP1 (Creepy & Cute) and BP2 (Dr. Pepper Bot Parts) are NOT excluded here:
    // CompatHub explicitly detects and tracks them as content packs (#55 and #10).
    static constexpr const char* const kExactStockFiles[] = {
        "spore_game.package",
        "spore_graphics.package",
        "spore_audio1.package",
        "spore_audio2.package",
        "spore_content.package",
        "spore_pack_03.package",
        "spore_ep1_data.package",
        "spore_ep1_content_01.package",
        "spore_ep1_content_02.package",
        "patchdata.package",
        "sporecoop.package",
        "editorsaves.package",
        "graphicscache.package",
        "planets.package",
        "pollination.package",
        "rigblockinfo.package",
        "coop.dll",
        "sporekit.dll",
        "steam_api.dll",
        "steam_api_orig.dll",
        "compathub.dll",
        "sporecoop.compathub",
        "msvcr90.dll",
        "msvcp90.dll",
        "sporeapp.exe",
    };

    for (const char* stock : kExactStockFiles) {
        if (base == stock)
            return true;
    }

    if (ends_with(base, ".package")) {
        if (starts_with(base, "spore_ep1_locale_") && base.size() > 17u + 8u)
            return true;
        if (starts_with(base, "spore_locale_") && base.size() > 13u + 8u)
            return true;
        if (starts_with(base, "graphicscache"))
            return true;
    }

    return false;
}

bool pattern_matches_filename(const char* pattern, const std::string& filename_lower)
{
    if (!pattern || pattern[0] == '\0' || filename_lower.empty())
        return false;

    const std::string pat = to_lower_ascii(pattern);
    if (pat.empty())
        return false;

    const std::string norm = normalize_path_lower(filename_lower);
    if (norm.empty())
        return false;

    // Path-scoped pattern (e.g. "ribosome/plugins/graphics.dll"): match normalized suffix on '/' boundary.
    if (pat.find('/') != std::string::npos) {
        if (norm == pat)
            return true;
        return norm.size() > pat.size() &&
               ends_with(norm, pat) &&
               norm[norm.size() - pat.size() - 1u] == '/';
    }

    const std::string base = extract_basename_lower(norm);
    if (base.empty())
        return false;

    const std::string_view stripped = strip_load_prefixes(base);

    if (pat.find('*') != std::string::npos) {
        return wildcard_match(pat, base) || (!stripped.empty() && wildcard_match(pat, stripped));
    }

    if ((pat.size() > 4u && ends_with(pat, ".dll")) || (pat.size() > 8u && ends_with(pat, ".package"))) {
        return base == pat || (!stripped.empty() && stripped == pat);
    }

    if (base.find(pat) != std::string::npos)
        return true;
    if (!stripped.empty() && stripped.find(pat) != std::string::npos)
        return true;
    return false;
}

static std::pair<uint8_t, size_t> pattern_specificity_score(const char* pattern) noexcept
{
    if (!pattern || pattern[0] == '\0')
        return {0u, 0u};
    const std::string_view sv(pattern);
    if (sv.find('/') != std::string_view::npos)
        return {3u, sv.size()};
    if ((sv.size() > 4u && ends_with(sv, ".dll")) || (sv.size() > 8u && ends_with(sv, ".package")))
        return {2u, sv.size()};
    if (sv.find('*') != std::string_view::npos) {
        size_t lit = 0u;
        for (char c : sv)
            if (c != '*')
                lit++;
        return {0u, lit};
    }
    return {1u, sv.size()};
}

const SubsystemClaimSpec* subsystem_claim_specs(size_t* out_count) noexcept
{
    if (out_count)
        *out_count = sizeof(kSubsystemClaimSpecs) / sizeof(kSubsystemClaimSpecs[0]);
    return kSubsystemClaimSpecs;
}

uint32_t subsystem_shim_for_claim(std::string_view claim) noexcept
{
    const std::string cl = to_lower_ascii(trim_ascii(claim));
    if (cl.empty())
        return SHIM_NONE;
    for (const auto& spec : kSubsystemClaimSpecs) {
        if (cl == spec.claim)
            return spec.shim_flag;
    }
    return SHIM_NONE;
}

bool is_native_sdk_mod(const NativeSdkMod& m) noexcept
{
    if (!m.enabled || !m.loaded)
        return false;
    const std::string_view id_trim = trim_ascii(m.id);
    if (id_trim.empty())
        return false;
    if (to_lower_ascii(id_trim) == "sporecoop.compathub")
        return false;
    return m.kind == SC_MOD_KIND_SDK_DLL ||
           m.kind == SC_MOD_KIND_MODAPI_BRIDGE ||
           m.kind == SC_MOD_KIND_HYBRID;
}

bool native_mod_matches_profile(const NativeSdkMod& m, const ModProfile& p, std::string* out_reason)
{
    if (!is_native_sdk_mod(m))
        return false;
    if (match_native_claim_for_profile(m, p, out_reason))
        return true;
    return match_native_auto_for_profile(m, p, out_reason);
}

MatchSummary evaluate_inventory_with_native(const std::vector<DetectedItem>& items,
                                            const std::vector<NativeSdkMod>& native_mods)
{
    MatchSummary summary{};
    const std::vector<const ModProfile*> profiles = all_profiles();

    // Collect active native SDK / ModAPI bridge mods and their subsystem-level claims.
    std::vector<const NativeSdkMod*> active_native;
    active_native.reserve(native_mods.size());
    for (const NativeSdkMod& nm : native_mods) {
        if (!is_native_sdk_mod(nm))
            continue;
        active_native.push_back(&nm);
        for (const std::string& raw_claim : nm.claims) {
            const uint32_t shim = subsystem_shim_for_claim(raw_claim);
            if (shim != SHIM_NONE)
                summary.yielded_shims |= shim;
        }
    }

    if (profiles.empty() || items.empty())
        return summary;

    // Per-profile deduplicated (normalized_basename, original_trimmed_filename) pairs.
    std::vector<std::vector<std::pair<std::string, std::string>>> per_profile(profiles.size());

    for (const DetectedItem& item : items) {
        const std::string_view trimmed = trim_ascii(item.filename);
        const std::string norm = normalize_path_lower(trimmed);
        const std::string base = extract_basename_lower(norm);
        if (base.empty() || is_vanilla_stock_file(base))
            continue;

        // Collect all matching profiles for this file with explicit specificity score
        // (tier: 3=path-scoped, 2=exact .dll/.package basename, 1=literal substring, 0=wildcard;
        // tie-broken by effective pattern length). If multiple profiles match one file (e.g.
        // Adventure_InfiniteComplexity.package matching #96 and #17, or BetterSpore_NoOpeningMovie
        // matching #82 and #4), keep only the strictly most specific match(es).
        using Score = std::pair<uint8_t, size_t>;
        std::vector<std::pair<size_t, Score>> item_hits;
        Score best_item_score{0u, 0u};

        for (size_t i = 0u; i < profiles.size(); ++i) {
            const ModProfile* p = profiles[i];
            if (!p || !p->patterns || p->pattern_count == 0u)
                continue;

            bool matched = false;
            Score best_score{0u, 0u};
            for (uint8_t pi = 0u; pi < p->pattern_count; ++pi) {
                if (pattern_matches_filename(p->patterns[pi], norm)) {
                    const Score sc = pattern_specificity_score(p->patterns[pi]);
                    if (!matched || sc > best_score) {
                        best_score = sc;
                        matched = true;
                    }
                }
            }
            if (!matched)
                continue;

            item_hits.emplace_back(i, best_score);
            if (item_hits.size() == 1u || best_score > best_item_score)
                best_item_score = best_score;
        }

        for (const auto& [i, best_score] : item_hits) {
            if (item_hits.size() > 1u && best_score < best_item_score)
                continue;

            auto& bucket = per_profile[i];
            bool dup = false;
            for (auto& existing : bucket) {
                if (existing.first == base) {
                    if (trimmed < existing.second)
                        existing.second.assign(trimmed);
                    dup = true;
                    break;
                }
            }
            if (!dup)
                bucket.emplace_back(base, std::string(trimmed));
        }
    }

    std::vector<std::string> gameplay_slugs;

    for (size_t i = 0u; i < profiles.size(); ++i) {
        auto& bucket = per_profile[i];
        if (bucket.empty())
            continue;

        const ModProfile* p = profiles[i];

        // Native-first priority: if any active native SDK / ModAPI bridge mod covers this
        // profile (preferring explicit claim match over automatic ID/name match), yield it.
        const NativeSdkMod* yielding_mod = nullptr;
        std::string yield_reason;
        for (const NativeSdkMod* nm : active_native) {
            if (match_native_claim_for_profile(*nm, *p, &yield_reason)) {
                yielding_mod = nm;
                break;
            }
        }
        if (!yielding_mod) {
            for (const NativeSdkMod* nm : active_native) {
                if (match_native_auto_for_profile(*nm, *p, &yield_reason)) {
                    yielding_mod = nm;
                    break;
                }
            }
        }
        if (yielding_mod) {
            summary.yielded.push_back(YieldedMod{p, yielding_mod->id, std::move(yield_reason)});
            continue;
        }

        std::sort(bucket.begin(), bucket.end(), [](const auto& a, const auto& b) {
            if (a.first != b.first)
                return a.first < b.first;
            return a.second < b.second;
        });

        MatchedMod mm{};
        mm.profile = p;
        mm.matched_files.reserve(bucket.size());
        for (auto& entry : bucket)
            mm.matched_files.push_back(std::move(entry.second));

        summary.matched.push_back(std::move(mm));
        summary.active_shims |= p->shim_flags;

        if (p->limits && p->limit_count > 0u) {
            for (uint8_t li = 0u; li < p->limit_count; ++li) {
                const LimitSpec& lim = p->limits[li];
                if (lim.kind < SC_LIMIT_COUNT && lim.cap > summary.effective_limits[lim.kind])
                    summary.effective_limits[lim.kind] = lim.cap;
            }
        }

        switch (p->tier) {
        case SC_MOD_TIER_CLIENT_ONLY:
            ++summary.client_only_count;
            break;
        case SC_MOD_TIER_ASSET_COMPAT:
            ++summary.content_pack_count;
            break;
        case SC_MOD_TIER_GAMEPLAY_SYNC:
            ++summary.gameplay_count;
            if (p->slug && p->slug[0] != '\0')
                gameplay_slugs.emplace_back(p->slug);
            break;
        default:
            break;
        }
    }

    // Clear any subsystem shims explicitly claimed by active native SDK mods.
    summary.active_shims &= ~summary.yielded_shims;

    if (!gameplay_slugs.empty()) {
        std::sort(gameplay_slugs.begin(), gameplay_slugs.end());
        gameplay_slugs.erase(std::unique(gameplay_slugs.begin(), gameplay_slugs.end()), gameplay_slugs.end());

        uint64_t h = kFnvOffsetBasis64;
        for (const std::string& slug : gameplay_slugs) {
            h = fnv1a64_bytes(h, slug);
            h = fnv1a64_byte(h, static_cast<uint8_t>('\n'));
        }
        summary.gameplay_digest64 = (h == 0ull) ? 1ull : h;
    }

    return summary;
}

MatchSummary evaluate_inventory(const std::vector<DetectedItem>& items)
{
    return evaluate_inventory_with_native(items, {});
}

std::string format_active_summary(const MatchSummary& summary, size_t max_names)
{
    const size_t total = summary.matched.size();
    const size_t yielded_count = summary.yielded.size();
    if (total == 0u) {
        if (yielded_count == 0u)
            return "0 mods intercepted (standby)";
        return "0 mods intercepted (" + std::to_string(yielded_count) + " yielded to native)";
    }

    std::string out = std::to_string(total);
    out += (total == 1u) ? " mod intercepted" : " mods intercepted";

    if (max_names > 0u) {
        const size_t shown = std::min(total, max_names);
        out += ": ";
        for (size_t i = 0u; i < shown; ++i) {
            if (i > 0u)
                out += ", ";
            const ModProfile* p = summary.matched[i].profile;
            if (p && p->display_name && p->display_name[0] != '\0')
                out += p->display_name;
            else if (p && p->slug && p->slug[0] != '\0')
                out += p->slug;
            else
                out += "unknown";
        }

        if (total > shown) {
            out += " (+";
            out += std::to_string(total - shown);
            out += " more)";
        }
    }

    if (yielded_count > 0u) {
        out += " (";
        out += std::to_string(yielded_count);
        out += " yielded to native)";
    }
    return out;
}

std::string serialize_active_slugs(const MatchSummary& summary)
{
    const std::vector<std::string> slugs = collect_sorted_gameplay_slugs(summary);
    std::string csv;
    for (const std::string& slug : slugs) {
        const size_t needed = (csv.empty() ? 0u : 1u) + slug.size();
        if (csv.size() + needed > kMaxSerializedCsvBytes)
            break;
        if (!csv.empty())
            csv.push_back(',');
        csv += slug;
    }
    return csv;
}

std::vector<std::string> parse_active_slugs(const std::string& csv)
{
    std::vector<std::string> out;
    if (csv.empty())
        return out;

    size_t pos = 0u;
    while (pos <= csv.size() && out.size() < kMaxParsedSlugs) {
        size_t comma = csv.find(',', pos);
        if (comma == std::string::npos)
            comma = csv.size();

        const std::string_view token = trim_ascii(std::string_view(csv).substr(pos, comma - pos));
        if (is_valid_slug(token))
            out.emplace_back(token);

        if (comma == csv.size())
            break;
        pos = comma + 1u;
    }

    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

PeerDiff diff_gameplay_slugs(const MatchSummary& local, const std::vector<std::string>& remote_slugs)
{
    PeerDiff diff{};
    const std::vector<std::string> local_sorted = collect_sorted_gameplay_slugs(local);

    std::vector<std::string> remote_sorted;
    remote_sorted.reserve(std::min(remote_slugs.size(), kMaxParsedSlugs));
    for (const std::string& raw : remote_slugs) {
        if (remote_sorted.size() >= kMaxParsedSlugs)
            break;
        const std::string_view token = trim_ascii(raw);
        if (is_valid_slug(token))
            remote_sorted.emplace_back(token);
    }
    std::sort(remote_sorted.begin(), remote_sorted.end());
    remote_sorted.erase(std::unique(remote_sorted.begin(), remote_sorted.end()), remote_sorted.end());

    std::set_difference(remote_sorted.begin(), remote_sorted.end(),
                        local_sorted.begin(), local_sorted.end(),
                        std::back_inserter(diff.missing_local));

    std::set_difference(local_sorted.begin(), local_sorted.end(),
                        remote_sorted.begin(), remote_sorted.end(),
                        std::back_inserter(diff.missing_remote));

    return diff;
}

} // namespace compathub
