// SporeCoop CompatHub - Host Unit Tests (Catalog, Matcher, Aggregator, Peer Diff)
//
// Portable C++20 standalone test binary compiled under Linux ASan+UBSan+LSan.
// Verifies all 103 catalog entries, zero stock false positives, zero cross-mod
// collisions, all 11 real SporeEat 0.19.429 files, multi-mod limit/digest
// aggregation, CSV round-trip, peer diffing, and fuzz/edge inputs.
#include "../mods/compathub/compathub_catalog.h"
#include "test_kit.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace compathub;

bool contains_em_dash(const char* s)
{
    if (!s)
        return false;
    return std::string_view(s).find("\xE2\x80\x94") != std::string_view::npos;
}

bool is_valid_catalog_slug(std::string_view s)
{
    if (s.empty() || s.front() == '-' || s.back() == '-')
        return false;
    for (char c : s) {
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-'))
            return false;
    }
    return true;
}

void test_catalog_structure_and_invariants()
{
    size_t na = 0u;
    size_t nb = 0u;
    size_t nc = 0u;
    const ModProfile* a = entries_a(&na);
    const ModProfile* b = entries_b(&nb);
    const ModProfile* c = entries_c(&nc);

    CHECK(a != nullptr);
    CHECK(b != nullptr);
    CHECK(c != nullptr);
    CHECK_EQ(na, kCatalogCountA);
    CHECK_EQ(nb, kCatalogCountB);
    CHECK_EQ(nc, kCatalogCountC);
    CHECK_EQ(na + nb + nc, 103u);

    // Null out_count pointer safety.
    CHECK(entries_a(nullptr) == a);
    CHECK(entries_b(nullptr) == b);
    CHECK(entries_c(nullptr) == c);

    const std::vector<const ModProfile*> all = all_profiles();
    CHECK_EQ(all.size(), kCatalogCountTotal);
    CHECK_EQ(all.size(), 103u);

    std::set<std::string> seen_slugs;
    uint32_t tier_client = 0u;
    uint32_t tier_pack = 0u;
    uint32_t tier_gameplay = 0u;

    for (size_t i = 0u; i < all.size(); ++i) {
        const ModProfile* p = all[i];
        CHECK(p != nullptr);
        if (!p)
            continue;

        CHECK_EQ(p->index, static_cast<uint16_t>(i + 1u));
        CHECK(p->slug != nullptr && p->slug[0] != '\0');
        CHECK(p->display_name != nullptr && p->display_name[0] != '\0');
        CHECK(p->author != nullptr && p->author[0] != '\0');
        CHECK(p->short_note != nullptr && p->short_note[0] != '\0');

        CHECK(!contains_em_dash(p->slug));
        CHECK(!contains_em_dash(p->display_name));
        CHECK(!contains_em_dash(p->author));
        CHECK(!contains_em_dash(p->short_note));

        if (p->slug) {
            CHECK(is_valid_catalog_slug(p->slug), "invalid slug #%u: %s", p->index, p->slug);
            CHECK(seen_slugs.insert(p->slug).second, "duplicate slug #%u: %s", p->index, p->slug);
        }

        CHECK(p->category < CAT_COUNT, "invalid category #%u", p->index);
        CHECK(std::string_view(category_name(p->category)) != "unknown", "unknown category #%u", p->index);

        CHECK(p->tier == kTierClientOnly || p->tier == kTierContentPack || p->tier == kTierGameplay,
              "invalid tier #%u", p->index);
        if (p->tier == kTierClientOnly)
            ++tier_client;
        else if (p->tier == kTierContentPack)
            ++tier_pack;
        else if (p->tier == kTierGameplay)
            ++tier_gameplay;

        CHECK(p->stages_mask != STAGE_NONE, "empty stages_mask #%u", p->index);
        CHECK_EQ(p->stages_mask & ~STAGE_ALL, 0u, "out-of-range stages_mask #%u", p->index);

        CHECK(p->shim_flags != SHIM_NONE, "empty shim_flags #%u", p->index);
        CHECK_EQ(p->shim_flags & ~SHIM_ALL, 0u, "out-of-range shim_flags #%u", p->index);

        CHECK(p->patterns != nullptr, "null patterns #%u", p->index);
        CHECK(p->pattern_count >= 2u, "pattern_count < 2 for #%u (%s)", p->index, p->slug);
        std::set<std::string> profile_pats;
        for (uint8_t pi = 0u; pi < p->pattern_count; ++pi) {
            const char* pat = p->patterns[pi];
            CHECK(pat != nullptr && pat[0] != '\0', "empty pattern #%u[%u]", p->index, pi);
            if (!pat)
                continue;
            for (const char* q = pat; *q; ++q) {
                CHECK(!(*q >= 'A' && *q <= 'Z'), "uppercase char in pattern #%u: %s", p->index, pat);
            }
            CHECK(profile_pats.insert(pat).second, "duplicate pattern in #%u: %s", p->index, pat);
        }

        if (p->limit_count == 0u) {
            CHECK(p->limits == nullptr, "non-null limits with limit_count==0 #%u", p->index);
        } else {
            CHECK(p->limits != nullptr, "null limits with limit_count>0 #%u", p->index);
            uint32_t seen_kinds = 0u;
            for (uint8_t li = 0u; li < p->limit_count; ++li) {
                const LimitSpec& lim = p->limits[li];
                CHECK(lim.kind < SC_LIMIT_COUNT, "invalid limit kind #%u[%u]", p->index, li);
                CHECK(lim.cap > 0u, "zero limit cap #%u[%u]", p->index, li);
                if (lim.kind < SC_LIMIT_COUNT) {
                    const uint32_t bit = 1u << static_cast<uint32_t>(lim.kind);
                    CHECK_EQ(seen_kinds & bit, 0u, "duplicate limit kind #%u", p->index);
                    seen_kinds |= bit;
                }
            }
        }
    }

    CHECK_EQ(tier_client, 29u);
    CHECK_EQ(tier_pack, 25u);
    CHECK_EQ(tier_gameplay, 49u);
    CHECK_EQ(tier_client + tier_pack + tier_gameplay, 103u);

    // Helper coverage for inline enum converters.
    CHECK_EQ(stage_mask_from_sc_stage(SC_STAGE_CELL), static_cast<uint32_t>(STAGE_CELL));
    CHECK_EQ(stage_mask_from_sc_stage(SC_STAGE_CREATURE), static_cast<uint32_t>(STAGE_CREATURE));
    CHECK_EQ(stage_mask_from_sc_stage(SC_STAGE_TRIBE), static_cast<uint32_t>(STAGE_TRIBE));
    CHECK_EQ(stage_mask_from_sc_stage(SC_STAGE_CIV), static_cast<uint32_t>(STAGE_CIV));
    CHECK_EQ(stage_mask_from_sc_stage(SC_STAGE_SPACE), static_cast<uint32_t>(STAGE_SPACE));
    CHECK_EQ(stage_mask_from_sc_stage(SC_STAGE_ADVENTURE), static_cast<uint32_t>(STAGE_GA));
    CHECK_EQ(stage_mask_from_sc_stage(SC_STAGE_EDITOR), static_cast<uint32_t>(STAGE_EDITOR));
    CHECK_EQ(stage_mask_from_sc_stage(SC_STAGE_NONE), static_cast<uint32_t>(STAGE_GLOBAL));
    CHECK_EQ(std::string_view(category_name(CAT_COUNT)), std::string_view("unknown"));
}

void test_vanilla_stock_zero_false_positives()
{
    static constexpr const char* const kStockFiles[] = {
        "Spore_Game.package",
        "spore_game.package",
        "C:\\Program Files (x86)\\SPORE\\Data\\Spore_Graphics.package",
        "Spore_Audio1.package",
        "Spore_Audio2.package",
        "Spore_Content.package",
        "Spore_Pack_03.package",
        "DataEP1/Spore_EP1_Data.package",
        "DataEP1/Spore_EP1_Content_01.package",
        "DataEP1/Spore_EP1_Content_02.package",
        "DataEP1/Spore_EP1_Locale_01.package",
        "DataEP1/Spore_EP1_Locale_02.package",
        "DataEP1/Spore_EP1_Locale_RU.package",
        "Data/Spore_Locale_01.package",
        "Data/Spore_Locale_02.package",
        "Data/Spore_Locale_DE.package",
        "Data/PatchData.package",
        "Data/SporeCoop.package",
        "EditorSaves.package",
        "GraphicsCache.package",
        "GraphicsCache1.package",
        "Planets.package",
        "Pollination.package",
        "RigblockInfo.package",
        "coop.dll",
        "sporekit.dll",
        "steam_api.dll",
        "steam_api_orig.dll",
        "mods/coop_mods/sporecoop.compathub/compathub.dll",
        "sporecoop.compathub",
        "msvcr90.dll",
        "msvcp90.dll",
        "SporeApp.exe",
    };

    std::vector<DetectedItem> stock_inventory;
    const std::vector<const ModProfile*> all = all_profiles();

    for (const char* f : kStockFiles) {
        CHECK(is_vanilla_stock_file(f), "expected vanilla stock: %s", f);
        stock_inventory.push_back(DetectedItem{f, false, SC_PKG_SRC_STOCK});

        // Defense in depth: even WITHOUT is_vanilla_stock_file(), zero patterns may match stock files.
        for (const ModProfile* p : all) {
            for (uint8_t pi = 0u; pi < p->pattern_count; ++pi) {
                CHECK(!pattern_matches_filename(p->patterns[pi], f),
                      "stock file %s matched pattern %s of #%u (%s)", f, p->patterns[pi], p->index, p->slug);
            }
        }
    }

    const MatchSummary sum = evaluate_inventory(stock_inventory);
    CHECK(sum.matched.empty());
    CHECK_EQ(sum.active_shims, 0u);
    CHECK_EQ(sum.client_only_count, 0u);
    CHECK_EQ(sum.content_pack_count, 0u);
    CHECK_EQ(sum.gameplay_count, 0u);
    CHECK_EQ(sum.gameplay_digest64, 0ull);
    for (int k = 0; k < SC_LIMIT_COUNT; ++k)
        CHECK_EQ(sum.effective_limits[k], 0u);
    CHECK_EQ(format_active_summary(sum), std::string("0 mods intercepted (standby)"));
    CHECK_EQ(serialize_active_slugs(sum), std::string(""));

    // Official BP1 (Creepy & Cute) and BP2 (Bot Parts) MUST NOT be treated as ignored stock!
    static constexpr const char* const kBp1Files[] = {
        "BoosterPack_01.package",
        "BP1_Data.package",
        "BP1_Content.package",
        "Spore_BP1_Content.package",
    };
    for (const char* f : kBp1Files) {
        CHECK(!is_vanilla_stock_file(f), "BP1 must NOT be vanilla stock: %s", f);
        const MatchSummary m = evaluate_inventory({DetectedItem{f, false, SC_PKG_SRC_STOCK}});
        CHECK_EQ(m.matched.size(), 1u, "BP1 %s match count", f);
        if (m.matched.size() == 1u) {
            CHECK_EQ(m.matched[0].profile->index, 55u);
            CHECK_EQ(std::string_view(m.matched[0].profile->slug), std::string_view("creepy-and-cute"));
            CHECK_EQ(m.content_pack_count, 1u);
            CHECK_EQ(m.gameplay_count, 0u);
            CHECK_EQ(m.gameplay_digest64, 0ull);
        }
    }

    static constexpr const char* const kBp2Files[] = {
        "BP2_Data.package",
        "DavosBP2_Data.package",
        "BoosterPack_02.package",
        "Spore_BP2_Data.package",
    };
    for (const char* f : kBp2Files) {
        CHECK(!is_vanilla_stock_file(f), "BP2 must NOT be vanilla stock: %s", f);
        const MatchSummary m = evaluate_inventory({DetectedItem{f, false, SC_PKG_SRC_DATA_EP1}});
        CHECK_EQ(m.matched.size(), 1u, "BP2 %s match count", f);
        if (m.matched.size() == 1u) {
            CHECK_EQ(m.matched[0].profile->index, 10u);
            CHECK_EQ(std::string_view(m.matched[0].profile->slug), std::string_view("bot-parts-patch"));
            CHECK_EQ(m.content_pack_count, 1u);
            CHECK_EQ(m.gameplay_count, 0u);
        }
    }
}

void test_all_103_canonical_filenames_and_zero_cross_collisions()
{
    const std::vector<const ModProfile*> all = all_profiles();

    // 1. Exhaustive pattern-derived uniqueness check across all 103 profiles.
    for (const ModProfile* p : all) {
        for (uint8_t pi = 0u; pi < p->pattern_count; ++pi) {
            std::string pat = p->patterns[pi];
            std::string sample = (pat.size() > 4u && pat.substr(pat.size() - 4u) == ".dll")
                                     ? pat
                                     : (pat + ".package");
            const MatchSummary s = evaluate_inventory({DetectedItem{sample, false, SC_PKG_SRC_DATA_EP1}});
            CHECK_EQ(s.matched.size(), 1u, "pattern sample '%s' from #%u (%s) matched %zu profiles",
                     sample.c_str(), p->index, p->slug, s.matched.size());
            if (!s.matched.empty()) {
                CHECK_EQ(s.matched[0].profile->index, p->index,
                         "pattern sample '%s' matched #%u instead of #%u",
                         sample.c_str(), s.matched[0].profile->index, p->index);
            }
        }
    }

    // 2. Canonical real-world sample filename for EVERY SINGLE ONE of the 103 mods.
    struct CanonicalCase {
        uint16_t    index;
        const char* slug;
        const char* sample_filename;
    };
    static constexpr CanonicalCase kCases[kCatalogCountTotal] = {
        {1u,   "dark-injection",                   "DataEP1/DarkInjection_9r.package"},
        {2u,   "spore-resurrection-next-steps",    "mLibs/SRNS.dll"},
        {3u,   "solar-spore",                      "mLibs/Spore-SolarSpore.dll"},
        {4u,   "betterspore",                      "Data/betterspore-gameplay.package"},
        {5u,   "platinumspore",                    "DataEP1/Platinumspore1.8.1.package"},
        {6u,   "camben-color-pack",                "DataEP1/CamBen_ColorPack_v2.package"},
        {7u,   "pandoras-toolbox",                 "DataEP1/Pandoras_Toolbox_v1.package"},
        {8u,   "strange-and-beautiful",            "DataEP1/Strange_and_Beautiful_v1.package"},
        {9u,   "integrated-integument",            "DataEP1/Integrated_Integument_v2.package"},
        {10u,  "bot-parts-patch",                  "DataEP1/BP2_Data.package"},
        {11u,  "advanced-ce",                      "mLibs/AdvancedCE.dll"},
        {12u,  "advanced-creature-paint",          "mLibs/ACP.dll"},
        {13u,  "enhanced-color-picker",            "mLibs/ColorPicker.dll"},
        {14u,  "sporestacker",                     "DataEP1/SporeStacker.package"},
        {15u,  "infinite-part-scaling",            "mLibs/IPS.dll"},
        {16u,  "force-save",                       "mLibs/ForceSave.dll"},
        {17u,  "infinite-complexity",              "DataEP1/UnlimitedComplexity.package"},
        {18u,  "spore-creature-outfitter",         "mLibs/Spore-CreatureOutfitter.dll"},
        {19u,  "universal-property-enhancer",      "mLibs/UPE.dll"},
        {20u,  "spore-crash-fix",                  "mLibs/SporeCrashFix.dll"},
        {21u,  "spore-autosave",                   "mLibs/SporeAutoSave.dll"},
        {22u,  "spore-ui-fixer-framework",         "mLibs/Valla_SporeUIFixerFramework.dll"},
        {23u,  "sneky-graphics",                   "DataEP1/Sneky_Graphics_v1.package"},
        {24u,  "hd-creature-textures-60fps",       "DataEP1/Addon_TextureLevelhigh.package"},
        {25u,  "flexible-camera",                  "DataEP1/FlexibleCamera.package"},
        {26u,  "zerbies-interface-mod",            "DataEP1/Zerbie_Interface_v2.package"},
        {27u,  "spore-rich-presence",              "mLibs/Spore-Rich-Presence.dll"},
        {28u,  "spore-steam-input",                "mLibs/SporeSteamInput.dll"},
        {29u,  "spore-multiple-save-files",        "mLibs/MultiSave.dll"},
        {30u,  "spore-lua-api",                    "mLibs/Spore-LuaAPI.dll"},
        {31u,  "spore-enter-editor",               "mLibs/SporeEnterEditor.dll"},
        {32u,  "cell-stage-plus",                  "mLibs/CellStagePartsAPI.dll"},
        {33u,  "3d-cell-editor",                   "DataEP1/3D_Cell_Editor.package"},
        {34u,  "davos-creature-overhaul",          "DataEP1/DavosCreatureOverhaul.package"},
        {35u,  "creature-stage-extender",          "DataEP1/Creature_Stage_Extender_2x.package"},
        {36u,  "creature-part-unlock-api",         "mLibs/Valla_Spore_CreaturePartUnlockAPI.dll"},
        {37u,  "play-as-epic",                     "DataEP1/Play_as_Epic.package"},
        {38u,  "tribal-village-freedom",           "DataEP1/Tribal_Village_Freedom.package"},
        {39u,  "challenging-tribal-stage",         "DataEP1/Challenging_Tribal_Stage.package"},
        {40u,  "civ-insanity",                     "DataEP1/Civ-Insanity.package"},
        {41u,  "rattlerspore",                     "mLibs/Rattler.dll"},
        {42u,  "space-enhancement-mod",            "DataEP1/Space_Enhancement_Mod.package"},
        {43u,  "interstellar-industries",          "DataEP1/Interstellar_Industries_v1.package"},
        {44u,  "unlimited-colonies-on-planet",     "mLibs/UnlimitedColoniesOnPlanet.dll"},
        {45u,  "infinite-staff-of-life-kisutweaks","DataEP1/KisuTweaks.package"},
        {46u,  "grox-archetype-mod",               "DataEP1/Grox_Archetype.package"},
        {47u,  "project-worldcrafter",             "DataEP1/Project_Worldcrafter.package"},
        {48u,  "spore-adventure-checkpoints",      "mLibs/Spore-AdventureCheckpoints.dll"},
        {49u,  "spore-always-100-adventure-points","mLibs/Spore-Always100AdventurePoints.dll"},
        {50u,  "spore-adventure-text-limit-break", "mLibs/Spore-AdventureTextLimitBreak.dll"},
        {51u,  "expanded-vanilla-party",           "DataEP1/!!!!!!!!!!!expanded_vanila_party_v10_1.package"},
        {52u,  "forgottenspore",                   "DataEP1/2015Forgotten_Spore.package"},
        {53u,  "titanspore",                       "DataEP1/2016TitanSpore.package"},
        {54u,  "spore-beatuy-space-stage",         "mLibs/Spore-BeatuySpaceStage.dll"},
        {55u,  "creepy-and-cute",                  "bp1content/BoosterPack_01.package"},
        {56u,  "himeric-engine",                   "DataEP1/Himeric3_Beta1.package"},
        {57u,  "project-replicant",                "DataEP1/!PSI-119_RigidParts_v1.package"},
        {58u,  "dinosaur-parts",                   "DataEP1/Dinosaur_Parts_v1.4.package"},
        {59u,  "drone-parts",                      "DataEP1/NewDroneParts_Specular.package"},
        {60u,  "dark-genetics",                    "DataEP1/Dark_Genetics.package"},
        {61u,  "deltas-paints",                    "DataEP1/Delta_Paints.package"},
        {62u,  "the-smoother-smooth-parts",        "DataEP1/2016_Smoother_v2.package"},
        {63u,  "hidden-cell-parts",                "DataEP1/Revamped_Cell_Editor.package"},
        {64u,  "branching-evolution",              "DataEP1/!FE_FloraEditor.package"},
        {65u,  "davo-flora-editor",                "DataEP1/38326-davofloraeditor.package"},
        {66u,  "togglestacker",                    "mLibs/ToggleStacker.dll"},
        {67u,  "more-background-buttons",          "mLibs/MoreBackgroundButtons.dll"},
        {68u,  "better-editor-camera-alignment",   "DataEP1/BetterEditorCameraAlignment.package"},
        {69u,  "building-base-rotation",           "DataEP1/UPE_Rotate_Anything.package"},
        {70u,  "building-symmetry-asymmetry",      "DataEP1/Building_Symmetry.package"},
        {71u,  "building-and-vehicle-fusion",      "DataEP1/BV_Fusion.package"},
        {72u,  "spore-description-limit-break",    "mLibs/Spore-DescriptionLimitBreak.dll"},
        {73u,  "spore-effect-overrider",           "mLibs/Spore-EffectOverrider.dll"},
        {74u,  "spore-modapi-launcher-kit",        "SporeModAPI-march2017.dll"},
        {75u,  "spore-mod-loader",                 "SporebinEP1/dinput8.dll"},
        {76u,  "spore-custom-asset-types",         "mLibs/Spore-CustomAssetTypes.dll"},
        {77u,  "spore-fix-online",                 "mLibs/SporeFixOnline.dll"},
        {78u,  "spore-truely-no-lod",              "mLibs/Spore-TruelyNoLOD.dll"},
        {79u,  "spore-seamless-water",             "mLibs/Spore-SeamlessWater.dll"},
        {80u,  "spore-next-hd-planets",            "DataEP1/Spore_NEXT_Planets.package"},
        {81u,  "reshade-d3d9-wrapper",             "SporebinEP1/d3d9.dll"},
        {82u,  "spore-auto-skip-intro",            "DataEP1/AutoSkipIntro.package"},
        {83u,  "spore-civ-drive",                  "mLibs/Spore-CivDrive.dll"},
        {84u,  "spore-civ-challenge",              "mLibs/Spore-CivChallenge.dll"},
        {85u,  "orbitspore",                       "DataEP1/OrbitSpore 1.2.package"},
        {86u,  "simply-spice",                     "DataEP1/2013DavoSimplySpice.package"},
        {87u,  "no-eco-disasters",                 "DataEP1/NoDisasters.package"},
        {88u,  "less-pirate-raids",                "DataEP1/LessPirateFix.package"},
        {89u,  "no-joker-badge",                   "DataEP1/No_Joker_Badge.package"},
        {90u,  "planet-buster-no-grudge",          "DataEP1/NoAngerFromGalacticCodeBreakOrGrokAlliance.package"},
        {91u,  "faster-space-travel",              "DataEP1/Galactic Fredom.package"},
        {92u,  "infinite-colony-incredi-pak",      "DataEP1/81217-unlimitedcolonypacks.package"},
        {93u,  "spore-change-spice",               "mLibs/Spore-ChangeSpice.dll"},
        {94u,  "sensible-ai-colonization",         "DataEP1/Sensible_AI_Colonization.package"},
        {95u,  "999-spice-storage",                "DataEP1/999_Spice_V2.package"},
        {96u,  "infinite-adventure-complexity",    "DataEP1/Adventure_Extra_Size.package"},
        {97u,  "adventure-slot-page-expander",     "mLibs/Spore-AdventureSlotPageExpander.dll"},
        {98u,  "captain-voice-diversity",          "mLibs/Spore-CaptainVoiceDiversity.dll"},
        {99u,  "animation-overrider",              "mLibs/Spore-AnimationOverrider.dll"},
        {100u, "spore-new-captain-idle-animations","mLibs/Spore-NewCaptainIdleAnimations.dll"},
        {101u, "sporeeat-spainter",                "mLibs/SporeEat.dll"},
        {102u, "ribosome",                         "SporebinEP1/ribosome/ribosome.dll"},
        {103u, "spore-molecular-stage",            "DataEP1/supercid_molecular.package"},
    };

    for (size_t i = 0u; i < kCatalogCountTotal; ++i) {
        const auto& tc = kCases[i];
        CHECK_EQ(tc.index, static_cast<uint16_t>(i + 1u));
        const MatchSummary s = evaluate_inventory({DetectedItem{tc.sample_filename, false, SC_PKG_SRC_DATA_EP1}});
        CHECK_EQ(s.matched.size(), 1u, "canonical sample #%u (%s) matched %zu profiles",
                 tc.index, tc.sample_filename, s.matched.size());
        if (s.matched.size() == 1u) {
            CHECK_EQ(s.matched[0].profile->index, tc.index, "canonical #%u wrong index", tc.index);
            CHECK_EQ(std::string_view(s.matched[0].profile->slug), std::string_view(tc.slug),
                     "canonical #%u wrong slug", tc.index);
        }
    }
}

void test_sporeeat_019429_all_11_files()
{
    static constexpr const char* const kSporeEatFiles[11] = {
        "mLibs/SporeEat.dll",
        "mLibs/SporeEat_Water.package",
        "DataEP1/!!!!!!!!!!!!!!!!SporeEat_English.package",
        "DataEP1/!!!!!!!!!!!!!!!SporeEat_FruitChunks.package",
        "DataEP1/!!!!!!!!!!!!!!!SporeEat_Tuning.package",
        "DataEP1/SporeEat_Eyes.package",
        "DataEP1/SporeEat_Food.package",
        "DataEP1/SporeEat_Night.package",
        "DataEP1/SporeEat_Orchard.package",
        "DataEP1/SporeEat_Parts.package",
        "DataEP1/SporeEat_SeaFlat.package",
    };

    std::vector<DetectedItem> all_items;
    all_items.reserve(11u);

    for (const char* f : kSporeEatFiles) {
        const bool is_dll = std::string_view(f).ends_with(".dll");
        const uint32_t src = is_dll ? 0u : static_cast<uint32_t>(SC_PKG_SRC_DATA_EP1);
        DetectedItem item{f, is_dll, src};
        all_items.push_back(item);

        const MatchSummary single = evaluate_inventory({item});
        CHECK_EQ(single.matched.size(), 1u, "SporeEat file %s must match exactly 1 profile", f);
        if (single.matched.size() == 1u) {
            CHECK_EQ(single.matched[0].profile->index, 101u);
            CHECK_EQ(std::string_view(single.matched[0].profile->slug), std::string_view("sporeeat-spainter"));
        }
    }

    const MatchSummary combined = evaluate_inventory(all_items);
    CHECK_EQ(combined.matched.size(), 1u);
    if (combined.matched.size() == 1u) {
        CHECK_EQ(combined.matched[0].profile->index, 101u);
        CHECK_EQ(combined.matched[0].matched_files.size(), 11u);
    }

    CHECK(has_matched_slug(combined, "sporeeat-spainter"));
    CHECK(!has_matched_slug(combined, "dark-injection"));
    CHECK(has_shim(combined, SHIM_SPOREEAT));
    CHECK(has_shim(combined, SHIM_D3D9_GUARD));
    CHECK(has_shim(combined, SHIM_EDITOR_SERIALIZE));
    CHECK(has_shim(combined, SHIM_PART_FALLBACK));
    CHECK(has_shim(combined, SHIM_CREATURE_STAGE));
    CHECK(has_shim(combined, SHIM_SPACE_STAGE));
    CHECK(has_shim(combined, SHIM_GA_STAGE));
    CHECK(has_shim(combined, SHIM_CHEAT_GUARD));
    CHECK(has_shim(combined, SHIM_MEM_LAA_WARN));
    CHECK(has_shim(combined, SHIM_SAVE_STRIP));
    CHECK(!has_shim(combined, SHIM_RIBOSOME));
    CHECK(!has_shim(combined, SHIM_MOLECULAR));

    CHECK_EQ(combined.effective_limits[SC_LIMIT_NESTS], 32u);
    CHECK_EQ(combined.effective_limits[SC_LIMIT_PLANET_RADIUS_SCALE], 800u);
    CHECK_EQ(combined.effective_limits[SC_LIMIT_GA_PROPS], 4096u);
    CHECK_EQ(combined.effective_limits[SC_LIMIT_CITIES], 0u);
    CHECK_EQ(combined.effective_limits[SC_LIMIT_COLONIES], 0u);
    CHECK_EQ(combined.effective_limits[SC_LIMIT_CUSTOM_SPICES], 0u);

    CHECK_EQ(combined.gameplay_count, 1u);
    CHECK_EQ(combined.content_pack_count, 0u);
    CHECK_EQ(combined.client_only_count, 0u);
    CHECK(combined.gameplay_digest64 != 0ull);
    CHECK_EQ(serialize_active_slugs(combined), std::string("sporeeat-spainter"));
}

void test_discord_flagships_ribosome_and_molecular()
{
    const MatchSummary ribo = evaluate_inventory({
        DetectedItem{"SporebinEP1/version.dll", true, 0u},
        DetectedItem{"SporebinEP1/ribosome/ribosome.dll", true, 0u},
        DetectedItem{"SporebinEP1/ribosome/plugins/graphics.dll", true, 0u},
        DetectedItem{"ribosome/mods/flora_editor.lua", false, SC_PKG_SRC_MODAPI},
        DetectedItem{"ribosome/mods/gltf_exporter.lua", false, SC_PKG_SRC_MODAPI},
    });
    CHECK_EQ(ribo.matched.size(), 1u);
    if (ribo.matched.size() == 1u) {
        CHECK_EQ(ribo.matched[0].profile->index, 102u);
        CHECK_EQ(ribo.matched[0].matched_files.size(), 5u);
    }
    CHECK(has_shim(ribo, SHIM_RIBOSOME));
    CHECK(has_shim(ribo, SHIM_D3D9_GUARD));
    CHECK_EQ(ribo.client_only_count, 1u);
    CHECK_EQ(ribo.gameplay_count, 0u);
    CHECK_EQ(ribo.gameplay_digest64, 0ull);
    CHECK_EQ(serialize_active_slugs(ribo), std::string(""));

    const MatchSummary mol = evaluate_inventory({
        DetectedItem{"DataEP1/molecular_stage.package", false, SC_PKG_SRC_DATA_EP1},
        DetectedItem{"DataEP1/early_cell_stage.package", false, SC_PKG_SRC_DATA_EP1},
    });
    CHECK_EQ(mol.matched.size(), 1u);
    if (mol.matched.size() == 1u) {
        CHECK_EQ(mol.matched[0].profile->index, 103u);
        CHECK_EQ(mol.matched[0].matched_files.size(), 2u);
    }
    CHECK(has_shim(mol, SHIM_MOLECULAR));
    CHECK(has_shim(mol, SHIM_SAVE_STRIP));
    CHECK_EQ(mol.gameplay_count, 1u);
    CHECK(mol.gameplay_digest64 != 0ull);
    CHECK_EQ(serialize_active_slugs(mol), std::string("spore-molecular-stage"));
}

void test_real_multimod_stack_aggregation_and_determinism()
{
    const std::vector<DetectedItem> stack = {
        {"DarkInjection_9r.package", false, SC_PKG_SRC_DATA_EP1},
        {"Civ-Insanity.package", false, SC_PKG_SRC_DATA_EP1},
        {"UnlimitedColoniesOnPlanet.dll", true, 0u},
        {"BP2_Data.package", false, SC_PKG_SRC_DATA_EP1},
        {"ExpandedVanillaParty_v10.1.package", false, SC_PKG_SRC_DATA_EP1},
        {"Addon_TextureLevelhigh.package", false, SC_PKG_SRC_DATA_EP1},
        {"SporeEat.dll", true, 0u},
        {"mLibs/SporeEat_Water.package", false, SC_PKG_SRC_MODAPI},
        // Stock noise that must be ignored cleanly:
        {"Spore_Game.package", false, SC_PKG_SRC_STOCK},
        {"Spore_EP1_Data.package", false, SC_PKG_SRC_STOCK},
        {"compathub.dll", true, 0u},
    };

    const MatchSummary sum = evaluate_inventory(stack);
    CHECK_EQ(sum.matched.size(), 7u);
    if (sum.matched.size() == 7u) {
        CHECK_EQ(sum.matched[0].profile->index, 1u);   // dark-injection (gameplay)
        CHECK_EQ(sum.matched[1].profile->index, 10u);  // bot-parts-patch (content_pack)
        CHECK_EQ(sum.matched[2].profile->index, 24u);  // hd-creature-textures-60fps (client_only)
        CHECK_EQ(sum.matched[3].profile->index, 40u);  // civ-insanity (gameplay)
        CHECK_EQ(sum.matched[4].profile->index, 44u);  // unlimited-colonies-on-planet (gameplay)
        CHECK_EQ(sum.matched[5].profile->index, 51u);  // expanded-vanilla-party (gameplay)
        CHECK_EQ(sum.matched[6].profile->index, 101u); // sporeeat-spainter (gameplay)
        CHECK_EQ(sum.matched[6].matched_files.size(), 2u);
    }

    CHECK_EQ(sum.client_only_count, 1u);
    CHECK_EQ(sum.content_pack_count, 1u);
    CHECK_EQ(sum.gameplay_count, 5u);
    CHECK(sum.gameplay_digest64 != 0ull);

    // Elementwise max across all matched profiles.
    CHECK_EQ(sum.effective_limits[SC_LIMIT_CITIES], 16u);
    CHECK_EQ(sum.effective_limits[SC_LIMIT_COLONIES], 64u);
    CHECK_EQ(sum.effective_limits[SC_LIMIT_NESTS], 32u);
    CHECK_EQ(sum.effective_limits[SC_LIMIT_PACK_SIZE], 8u);
    CHECK_EQ(sum.effective_limits[SC_LIMIT_TRIBE_POP], 24u);
    CHECK_EQ(sum.effective_limits[SC_LIMIT_GA_PROPS], 4096u);
    CHECK_EQ(sum.effective_limits[SC_LIMIT_GA_TEXT_BYTES], 0u);
    CHECK_EQ(sum.effective_limits[SC_LIMIT_PLANET_RADIUS_SCALE], 800u);
    CHECK_EQ(sum.effective_limits[SC_LIMIT_CUSTOM_SPICES], 0u);

    CHECK(has_shim(sum, SHIM_EDITOR_VALIDATION));
    CHECK(has_shim(sum, SHIM_PART_FALLBACK));
    CHECK(has_shim(sum, SHIM_CIV_STAGE));
    CHECK(has_shim(sum, SHIM_SPACE_STAGE));
    CHECK(has_shim(sum, SHIM_SPOREEAT));
    CHECK(has_shim(sum, SHIM_D3D9_GUARD));
    CHECK(has_shim(sum, SHIM_MEM_LAA_WARN));
    CHECK(!has_shim(sum, SHIM_RIBOSOME));
    CHECK(!has_shim(sum, SHIM_MOLECULAR));
    CHECK(!has_shim(sum, SHIM_AUTOSAVE_GUARD));

    // Reversed order + duplicate case-variant items must yield identical digest, limits, and CSV.
    std::vector<DetectedItem> rev(stack.rbegin(), stack.rend());
    rev.push_back(DetectedItem{"DARKINJECTION_9R.PACKAGE", false, SC_PKG_SRC_DATA_EP1});
    rev.push_back(DetectedItem{"MLIBS\\SPOREEAT_WATER.PACKAGE", false, SC_PKG_SRC_MODAPI});
    const MatchSummary sum_rev = evaluate_inventory(rev);

    CHECK_EQ(sum_rev.matched.size(), sum.matched.size());
    CHECK_EQ(sum_rev.active_shims, sum.active_shims);
    CHECK_EQ(sum_rev.gameplay_digest64, sum.gameplay_digest64);
    CHECK_EQ(sum_rev.client_only_count, sum.client_only_count);
    CHECK_EQ(sum_rev.content_pack_count, sum.content_pack_count);
    CHECK_EQ(sum_rev.gameplay_count, sum.gameplay_count);
    for (int k = 0; k < SC_LIMIT_COUNT; ++k)
        CHECK_EQ(sum_rev.effective_limits[k], sum.effective_limits[k]);
    CHECK_EQ(sum_rev.matched[6].matched_files.size(), 2u);

    // Adding client-only + content-pack mods must NOT perturb gameplay_digest64 or CSV.
    std::vector<DetectedItem> with_cosmetics = stack;
    with_cosmetics.push_back(DetectedItem{"SporeCrashFix.dll", true, 0u});
    with_cosmetics.push_back(DetectedItem{"BoosterPack_01.package", false, SC_PKG_SRC_STOCK});
    const MatchSummary sum_cos = evaluate_inventory(with_cosmetics);
    CHECK_EQ(sum_cos.gameplay_digest64, sum.gameplay_digest64);
    CHECK_EQ(serialize_active_slugs(sum_cos), serialize_active_slugs(sum));
    CHECK_EQ(sum_cos.client_only_count, 2u);
    CHECK_EQ(sum_cos.content_pack_count, 2u);

    // Adding a gameplay mod MUST change gameplay_digest64.
    std::vector<DetectedItem> with_rattler = stack;
    with_rattler.push_back(DetectedItem{"mLibs/Rattler.dll", true, 0u});
    const MatchSummary sum_rat = evaluate_inventory(with_rattler);
    CHECK(sum_rat.gameplay_digest64 != sum.gameplay_digest64);
    CHECK_EQ(sum_rat.effective_limits[SC_LIMIT_CUSTOM_SPICES], 64u);

    // CSV serialization & parse round-trip.
    const std::string csv = serialize_active_slugs(sum);
    CHECK_EQ(csv, std::string("civ-insanity,dark-injection,expanded-vanilla-party,sporeeat-spainter,unlimited-colonies-on-planet"));
    const std::vector<std::string> parsed = parse_active_slugs(csv);
    CHECK_EQ(parsed.size(), 5u);
    if (parsed.size() == 5u) {
        CHECK_EQ(parsed[0], std::string("civ-insanity"));
        CHECK_EQ(parsed[1], std::string("dark-injection"));
        CHECK_EQ(parsed[2], std::string("expanded-vanilla-party"));
        CHECK_EQ(parsed[3], std::string("sporeeat-spainter"));
        CHECK_EQ(parsed[4], std::string("unlimited-colonies-on-planet"));
    }

    // Peer diff: exact match -> empty diff.
    const PeerDiff same_diff = diff_gameplay_slugs(sum, parsed);
    CHECK(same_diff.missing_local.empty());
    CHECK(same_diff.missing_remote.empty());

    // Peer diff: asymmetric remote set (unsorted + duplicates + extra whitespace).
    const PeerDiff asym = diff_gameplay_slugs(sum, {
        "sporeeat-spainter",
        " solar-spore ",
        "rattlerspore",
        "dark-injection",
        "rattlerspore",
        "INVALID_SLUG!",
    });
    CHECK_EQ(asym.missing_local.size(), 2u);
    if (asym.missing_local.size() == 2u) {
        CHECK_EQ(asym.missing_local[0], std::string("rattlerspore"));
        CHECK_EQ(asym.missing_local[1], std::string("solar-spore"));
    }
    CHECK_EQ(asym.missing_remote.size(), 3u);
    if (asym.missing_remote.size() == 3u) {
        CHECK_EQ(asym.missing_remote[0], std::string("civ-insanity"));
        CHECK_EQ(asym.missing_remote[1], std::string("expanded-vanilla-party"));
        CHECK_EQ(asym.missing_remote[2], std::string("unlimited-colonies-on-planet"));
    }

    // Human-readable summary formatting.
    const std::string s0 = format_active_summary(sum, 0u);
    CHECK_EQ(s0, std::string("7 mods intercepted"));
    const std::string s3 = format_active_summary(sum, 3u);
    CHECK(s3.starts_with("7 mods intercepted: Dark Injection (DI), "));
    CHECK(s3.ends_with(" (+4 more)"));
    const std::string s10 = format_active_summary(sum, 10u);
    CHECK(s10.find("(+") == std::string::npos);

    const MatchSummary single_mod = evaluate_inventory({DetectedItem{"Civ-Insanity.package", false, SC_PKG_SRC_DATA_EP1}});
    CHECK_EQ(format_active_summary(single_mod, 6u), std::string("1 mod intercepted: Civ-Insanity"));
}

void test_pattern_matcher_and_fuzz_edge_inputs()
{
    // Null / empty / whitespace / directory-only inputs.
    CHECK(!pattern_matches_filename(nullptr, "darkinjection.package"));
    CHECK(!pattern_matches_filename("", "darkinjection.package"));
    CHECK(!pattern_matches_filename("darkinjection", ""));
    CHECK(!pattern_matches_filename("darkinjection", "   "));
    CHECK(!pattern_matches_filename("darkinjection", "C:\\Spore\\DataEP1\\"));
    CHECK(!pattern_matches_filename("darkinjection", "/data/mods/"));
    CHECK(!is_vanilla_stock_file(""));
    CHECK(!is_vanilla_stock_file("   "));
    CHECK(!is_vanilla_stock_file("C:\\Spore\\Data\\"));

    // Uppercase Windows paths and repeated load-order prefixes.
    CHECK(pattern_matches_filename("darkinjection", "C:\\Program Files (x86)\\SPORE\\DataEP1\\DARKINJECTION_9R.PACKAGE"));
    CHECK(pattern_matches_filename("sporeeat_", "C:\\Spore\\DataEP1\\!!!!!!!!!!!!!!!SPOREEAT_TUNING.PACKAGE"));
    CHECK(pattern_matches_filename("ips.dll", "C:\\Spore\\mLibs\\z_z_!!!_IPS.DLL"));
    CHECK(pattern_matches_filename("!fe_flora", "DataEP1/!!!FE_FloraCore.package"));
    CHECK(!pattern_matches_filename("sporeeat_", "!!!!!!!!!!!!!!!"));

    // Negative calibration for short .dll and path-scoped patterns (must NOT false-positive!).
    CHECK(!pattern_matches_filename("ips.dll", "mLibs/ships.dll"));
    CHECK(!pattern_matches_filename("ips.dll", "mLibs/my_tips.dll"));
    CHECK(!pattern_matches_filename("version.dll", "conversion.dll"));
    CHECK(!pattern_matches_filename("ribosome_graphics.dll", "sneky_graphics.dll"));
    CHECK(!pattern_matches_filename("ribosome/plugins/graphics.dll", "graphics.dll"));
    CHECK(!pattern_matches_filename("ribosome/plugins/graphics.dll", "mLibs/graphics.dll"));
    CHECK(!pattern_matches_filename("ribosome/plugins/graphics.dll", "other_ribosome/plugins/graphics.dll"));
    CHECK(!pattern_matches_filename("upe.dll", "dupe.dll"));
    CHECK(!pattern_matches_filename("acp.dll", "superacp.dll"));
    CHECK(!pattern_matches_filename("sporeeat.dll", "SporeEat.dll.bak"));
    CHECK(pattern_matches_filename("ips.dll", "mLibs/IPS.dll"));
    CHECK(pattern_matches_filename("version.dll", "SporebinEP1/VERSION.DLL"));
    CHECK(pattern_matches_filename("ribosome/plugins/graphics.dll", "ribosome/plugins/graphics.dll"));
    CHECK(pattern_matches_filename("ribosome/plugins/graphics.dll", "C:\\Spore\\SporebinEP1\\ribosome\\plugins\\graphics.dll"));
    CHECK(pattern_matches_filename("ribosome_graphics.dll", "ribosome_graphics.dll"));

    // Explicit P1-9 negative cross-mod collision tests (must NEVER match unrelated profiles).
    {
        const MatchSummary davo_flora = evaluate_inventory({DetectedItem{"DataEP1/Davo_Flora_Editor.package", false, SC_PKG_SRC_DATA_EP1}});
        CHECK_EQ(davo_flora.matched.size(), 1u);
        if (davo_flora.matched.size() == 1u)
            CHECK_EQ(davo_flora.matched[0].profile->index, 65u);
        CHECK(!has_matched_slug(davo_flora, "ribosome"));

        const MatchSummary generic_flora = evaluate_inventory({DetectedItem{"DataEP1/Spore_Flora_Editor.package", false, SC_PKG_SRC_DATA_EP1}});
        CHECK(generic_flora.matched.empty());

        const MatchSummary camben_dg = evaluate_inventory({DetectedItem{"DataEP1/CamBen_Dark_Genetics.package", false, SC_PKG_SRC_DATA_EP1}});
        CHECK_EQ(camben_dg.matched.size(), 1u);
        if (camben_dg.matched.size() == 1u)
            CHECK_EQ(camben_dg.matched[0].profile->index, 60u);
        CHECK(!has_matched_slug(camben_dg, "camben-color-pack"));

        const MatchSummary other_cp = evaluate_inventory({DetectedItem{"DataEP1/Custom_ColorPack.package", false, SC_PKG_SRC_DATA_EP1}});
        CHECK(other_cp.matched.empty());

        const MatchSummary fe_unrelated = evaluate_inventory({
            DetectedItem{"DataEP1/!FE_Fefluffle.package", false, SC_PKG_SRC_DATA_EP1},
            DetectedItem{"DataEP1/!fe_fix.package", false, SC_PKG_SRC_DATA_EP1},
        });
        CHECK(fe_unrelated.matched.empty());

        const MatchSummary bare_gfx = evaluate_inventory({
            DetectedItem{"graphics.dll", true, 0u},
            DetectedItem{"mLibs/graphics.dll", true, 0u},
        });
        CHECK(bare_gfx.matched.empty());

        const MatchSummary davo_other = evaluate_inventory({DetectedItem{"DataEP1/Davo_Creature_Parts.package", false, SC_PKG_SRC_DATA_EP1}});
        CHECK(davo_other.matched.empty());

        const MatchSummary valla_other = evaluate_inventory({DetectedItem{"DataEP1/Valla_Parts_Misc.package", false, SC_PKG_SRC_DATA_EP1}});
        CHECK(valla_other.matched.empty());

        const MatchSummary eatdepth = evaluate_inventory({DetectedItem{"mLibs/EatDepth.dll", true, 0u}});
        CHECK_EQ(eatdepth.matched.size(), 1u);
        if (eatdepth.matched.size() == 1u)
            CHECK_EQ(eatdepth.matched[0].profile->index, 101u);
    }

    // Wildcard pattern support.
    CHECK(pattern_matches_filename("spore_locale_*.package", "Data/Spore_Locale_01.package"));
    CHECK(pattern_matches_filename("sporeeat_*.package", "DataEP1/!!!SporeEat_Tuning.package"));
    CHECK(pattern_matches_filename("*world*crafter*", "DataEP1/Project_Worldcrafter_v2.package"));
    CHECK(!pattern_matches_filename("spore_locale_*.package", "Data/Spore_Game.package"));

    // Fuzz inventory with degenerate items.
    const MatchSummary fuzz_inv = evaluate_inventory({
        {"", false, 0u},
        {"   \t\r\n  ", false, 0u},
        {"C:\\Spore\\DataEP1\\", false, 0u},
        {"!!!!!!!!!!!", false, 0u},
        {"z_z_z____", true, 0u},
        {"unknown_random_mod_12345.package", false, SC_PKG_SRC_DATA_EP1},
    });
    CHECK(fuzz_inv.matched.empty());
    CHECK_EQ(fuzz_inv.gameplay_digest64, 0ull);

    // Malformed CSV parsing.
    CHECK(parse_active_slugs("").empty());
    CHECK(parse_active_slugs(",,,  , \t\n ,").empty());
    const std::vector<std::string> cleaned = parse_active_slugs(
        "  dark-injection , , DARK-INJECTION, ../etc/passwd, bad slug, -leading, trailing-, "
        "civ-insanity, civ-insanity, a;b, 3d-cell-editor, 999-spice-storage, "
        "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa ");
    CHECK_EQ(cleaned.size(), 4u);
    if (cleaned.size() == 4u) {
        CHECK_EQ(cleaned[0], std::string("3d-cell-editor"));
        CHECK_EQ(cleaned[1], std::string("999-spice-storage"));
        CHECK_EQ(cleaned[2], std::string("civ-insanity"));
        CHECK_EQ(cleaned[3], std::string("dark-injection"));
    }

    // Large CSV cap check (500 distinct valid tokens -> capped cleanly at 256, zero leak/UB).
    std::string huge_csv;
    for (int i = 0; i < 500; ++i) {
        if (i > 0)
            huge_csv.push_back(',');
        huge_csv += "mod-slug-";
        huge_csv += std::to_string(i);
    }
    const std::vector<std::string> capped = parse_active_slugs(huge_csv);
    CHECK_EQ(capped.size(), 256u);

    // Serialization of ALL 49 gameplay mods fits cleanly within cap and round-trips 100%.
    std::vector<DetectedItem> all_gameplay_items;
    for (const ModProfile* p : all_profiles()) {
        if (p->tier == kTierGameplay) {
            std::string pat = p->patterns[0];
            std::string sample = (pat.size() > 4u && pat.substr(pat.size() - 4u) == ".dll")
                                     ? pat
                                     : (pat + ".package");
            all_gameplay_items.push_back(DetectedItem{sample, false, SC_PKG_SRC_DATA_EP1});
        }
    }
    const MatchSummary all_gp = evaluate_inventory(all_gameplay_items);
    CHECK_EQ(all_gp.gameplay_count, 49u);
    const std::string all_gp_csv = serialize_active_slugs(all_gp);
    const std::vector<std::string> all_gp_parsed = parse_active_slugs(all_gp_csv);
    CHECK_EQ(all_gp_parsed.size(), 49u);
    const PeerDiff all_gp_diff = diff_gameplay_slugs(all_gp, all_gp_parsed);
    CHECK(all_gp_diff.missing_local.empty());
    CHECK(all_gp_diff.missing_remote.empty());
}

void test_native_first_auto_yield_priority()
{
    const std::vector<DetectedItem> mixed_stack = {
        {"DarkInjection_9r.package", false, SC_PKG_SRC_DATA_EP1},
        {"Civ-Insanity.package", false, SC_PKG_SRC_DATA_EP1},
        {"Spore-AdventureCheckpoints.dll", true, 0u},
        {"SporeEat.dll", true, 0u},
        {"mLibs/SporeEat_Water.package", false, SC_PKG_SRC_MODAPI},
        {"DataEP1/SporeEat_Parts.package", false, SC_PKG_SRC_DATA_EP1},
    };
    const MatchSummary baseline = evaluate_inventory(mixed_stack);
    CHECK_EQ(baseline.matched.size(), 4u);
    CHECK(baseline.yielded.empty());
    CHECK_EQ(baseline.yielded_shims, 0u);
    CHECK(has_shim(baseline, SHIM_SPOREEAT));
    CHECK(has_shim(baseline, SHIM_CIV_STAGE));
    CHECK(has_shim(baseline, SHIM_GA_STAGE));
    CHECK_EQ(baseline.effective_limits[SC_LIMIT_PLANET_RADIUS_SCALE], 800u);
    CHECK_EQ(baseline.effective_limits[SC_LIMIT_CITIES], 16u);
    CHECK_EQ(baseline.effective_limits[SC_LIMIT_PACK_SIZE], 8u);

    // 1. Auto-yield by mod_id: luci.sporeeat -> yields #101 sporeeat-spainter cleanly.
    {
        NativeSdkMod se{};
        se.id = "luci.sporeeat";
        se.name = "SporeEat 0.20";
        se.kind = SC_MOD_KIND_MODAPI_BRIDGE;
        se.enabled = true;
        se.loaded = true;
        CHECK(is_native_sdk_mod(se));

        const MatchSummary s = evaluate_inventory_with_native(mixed_stack, {se});
        CHECK_EQ(s.matched.size(), 3u);
        CHECK_EQ(s.yielded.size(), 1u);
        CHECK(has_yielded_slug(s, "sporeeat-spainter"));
        CHECK(!has_matched_slug(s, "sporeeat-spainter"));
        CHECK(has_matched_slug(s, "dark-injection"));
        CHECK(has_matched_slug(s, "civ-insanity"));
        CHECK(has_matched_slug(s, "spore-adventure-checkpoints"));
        if (s.yielded.size() == 1u) {
            CHECK_EQ(s.yielded[0].profile->index, 101u);
            CHECK_EQ(s.yielded[0].native_mod_id, std::string("luci.sporeeat"));
            CHECK_EQ(s.yielded[0].reason, std::string("auto:id"));
        }
        CHECK(!has_shim(s, SHIM_SPOREEAT));
        CHECK(has_shim(s, SHIM_CIV_STAGE));
        CHECK(has_shim(s, SHIM_GA_STAGE));
        CHECK_EQ(s.effective_limits[SC_LIMIT_PLANET_RADIUS_SCALE], 0u);
        CHECK_EQ(s.effective_limits[SC_LIMIT_NESTS], 0u);
        CHECK_EQ(s.effective_limits[SC_LIMIT_GA_PROPS], 0u);
        CHECK_EQ(s.effective_limits[SC_LIMIT_CITIES], 16u);
        CHECK_EQ(s.effective_limits[SC_LIMIT_PACK_SIZE], 8u);
        CHECK_EQ(s.gameplay_count, 3u);
        CHECK(s.gameplay_digest64 != 0ull);
        CHECK(s.gameplay_digest64 != baseline.gameplay_digest64);
        CHECK(serialize_active_slugs(s).find("sporeeat-spainter") == std::string::npos);

        const std::string fmt = format_active_summary(s, 4u);
        CHECK(fmt.find("(1 yielded to native)") != std::string::npos, "expected yielded suffix: %s", fmt.c_str());
    }

    // 2. Auto-yield by display name: unrelated ID with name "Dark Injection Native" -> yields #1 dark-injection.
    {
        NativeSdkMod di{};
        di.id = "acme.di_bridge";
        di.name = "Dark Injection Native";
        di.kind = SC_MOD_KIND_SDK_DLL;
        di.enabled = true;
        di.loaded = true;

        const MatchSummary s = evaluate_inventory_with_native(mixed_stack, {di});
        CHECK_EQ(s.matched.size(), 3u);
        CHECK_EQ(s.yielded.size(), 1u);
        CHECK(has_yielded_slug(s, "dark-injection"));
        CHECK(!has_matched_slug(s, "dark-injection"));
        if (s.yielded.size() == 1u) {
            CHECK_EQ(s.yielded[0].profile->index, 1u);
            CHECK_EQ(s.yielded[0].native_mod_id, std::string("acme.di_bridge"));
            CHECK_EQ(s.yielded[0].reason, std::string("auto:name"));
        }
        CHECK_EQ(s.effective_limits[SC_LIMIT_PACK_SIZE], 0u);
        CHECK_EQ(s.effective_limits[SC_LIMIT_PLANET_RADIUS_SCALE], 800u);
        CHECK(has_shim(s, SHIM_SPOREEAT));
    }

    // 3. Additional canonical auto-ID matches (davo.dark-injection, nedether.rattlerspore, luci.spore-eat).
    {
        const std::vector<DetectedItem> rat_stack = {
            {"mLibs/Rattler.dll", true, 0u},
            {"DataEP1/DarkInjection_9r.package", false, SC_PKG_SRC_DATA_EP1},
        };
        NativeSdkMod m_di{"davo.dark-injection", "DI Official", "Davo", SC_MOD_KIND_HYBRID, true, true, {}};
        NativeSdkMod m_rat{"nedether.rattlerspore", "Rattler Native", "NeDether", SC_MOD_KIND_MODAPI_BRIDGE, true, true, {}};
        const MatchSummary s = evaluate_inventory_with_native(rat_stack, {m_di, m_rat});
        CHECK(s.matched.empty());
        CHECK_EQ(s.yielded.size(), 2u);
        CHECK(has_yielded_slug(s, "dark-injection"));
        CHECK(has_yielded_slug(s, "rattlerspore"));
        CHECK_EQ(format_active_summary(s), std::string("0 mods intercepted (2 yielded to native)"));
    }

    // 4. Explicit slug claim yield ("compathub.yield.<slug>" and "compathub.native.<slug>") with unrelated ID & name.
    {
        NativeSdkMod custom{};
        custom.id = "acme.custom";
        custom.name = "Acme Overhaul Engine";
        custom.kind = SC_MOD_KIND_MODAPI_BRIDGE;
        custom.enabled = true;
        custom.loaded = true;
        custom.claims = {"compathub.yield.sporeeat-spainter", "compathub.native.civ-insanity"};

        const MatchSummary s = evaluate_inventory_with_native(mixed_stack, {custom});
        CHECK_EQ(s.matched.size(), 2u);
        CHECK_EQ(s.yielded.size(), 2u);
        CHECK(has_yielded_slug(s, "sporeeat-spainter"));
        CHECK(has_yielded_slug(s, "civ-insanity"));
        CHECK(!has_shim(s, SHIM_SPOREEAT));
        CHECK(!has_shim(s, SHIM_CIV_STAGE));
        CHECK_EQ(s.effective_limits[SC_LIMIT_PLANET_RADIUS_SCALE], 0u);
        CHECK_EQ(s.effective_limits[SC_LIMIT_CITIES], 0u);
        for (const auto& y : s.yielded) {
            if (y.profile->index == 101u)
                CHECK_EQ(y.reason, std::string("claim:compathub.yield.sporeeat-spainter"));
            if (y.profile->index == 40u)
                CHECK_EQ(y.reason, std::string("claim:compathub.native.civ-insanity"));
        }
    }

    // 5. Wildcard yield ("compathub.yield.all" and "compathub.yield.*") yields ALL profiles cleanly.
    for (const char* wild : {"compathub.yield.all", "compathub.yield.*"}) {
        NativeSdkMod total_conv{};
        total_conv.id = "acme.total_conversion";
        total_conv.name = "Acme Total Conversion";
        total_conv.kind = SC_MOD_KIND_SDK_DLL;
        total_conv.enabled = true;
        total_conv.loaded = true;
        total_conv.claims = {wild};

        const MatchSummary s = evaluate_inventory_with_native(mixed_stack, {total_conv});
        CHECK(s.matched.empty());
        CHECK_EQ(s.yielded.size(), 4u);
        CHECK_EQ(s.active_shims, 0u);
        CHECK_EQ(s.client_only_count, 0u);
        CHECK_EQ(s.content_pack_count, 0u);
        CHECK_EQ(s.gameplay_count, 0u);
        CHECK_EQ(s.gameplay_digest64, 0ull);
        for (int k = 0; k < SC_LIMIT_COUNT; ++k)
            CHECK_EQ(s.effective_limits[k], 0u);
        for (const auto& y : s.yielded)
            CHECK_EQ(y.reason, std::string("claim:compathub.yield.all"));
    }

    // 6. Subsystem claim yield ("ga.checkpoints" clears SHIM_GA_STAGE only, leaving other shims intact).
    {
        NativeSdkMod ga_mod{};
        ga_mod.id = "alice.ga_sync";
        ga_mod.name = "Alice Custom Adventure Sync";
        ga_mod.kind = SC_MOD_KIND_SDK_DLL;
        ga_mod.enabled = true;
        ga_mod.loaded = true;
        ga_mod.claims = {"ga.checkpoints"};

        const MatchSummary s = evaluate_inventory_with_native(mixed_stack, {ga_mod});
        CHECK_EQ(s.matched.size(), 4u);
        CHECK(s.yielded.empty());
        CHECK_EQ(s.yielded_shims, static_cast<uint32_t>(SHIM_GA_STAGE));
        CHECK(!has_shim(s, SHIM_GA_STAGE));
        CHECK(has_shim(s, SHIM_SPOREEAT));
        CHECK(has_shim(s, SHIM_CIV_STAGE));
        CHECK(has_shim(s, SHIM_EDITOR_VALIDATION));

        // Verify all registered subsystem claim specs resolve to non-zero ShimFlags bits.
        size_t spec_n = 0u;
        const SubsystemClaimSpec* specs = subsystem_claim_specs(&spec_n);
        CHECK(specs != nullptr && spec_n >= 20u);
        for (size_t i = 0u; i < spec_n; ++i) {
            CHECK(specs[i].claim != nullptr && specs[i].claim[0] != '\0');
            CHECK_EQ(subsystem_shim_for_claim(specs[i].claim), specs[i].shim_flag);
        }
        CHECK_EQ(subsystem_shim_for_claim("SPOREEAT.RUNTIME"), static_cast<uint32_t>(SHIM_SPOREEAT));
        CHECK_EQ(subsystem_shim_for_claim("unknown.claim"), 0u);
    }

    // 7. Negative yield tests: disabled, unloaded, pure .package, external loader, self, and unrelated mods NEVER yield!
    {
        const std::vector<NativeSdkMod> non_yielding = {
            {"luci.sporeeat", "SporeEat Disabled", "luci", SC_MOD_KIND_MODAPI_BRIDGE, false, true, {"compathub.yield.all"}},
            {"luci.sporeeat", "SporeEat Unloaded", "luci", SC_MOD_KIND_MODAPI_BRIDGE, true, false, {"compathub.yield.all"}},
            {"pkg.sporeeat", "SporeEat Package", "luci", SC_MOD_KIND_PACKAGE, true, true, {"compathub.yield.all"}},
            {"loader.sporeeat", "External Loader", "ext", SC_MOD_KIND_EXTERNAL_LOADER, true, true, {"compathub.yield.all"}},
            {"sporecoop.compathub", "SporeCoop CompatHub", "SporeCoop", SC_MOD_KIND_SDK_DLL, true, true, {"compathub.yield.all"}},
            {"example.hello_coop", "Hello Co-op Mod", "SporeCoop", SC_MOD_KIND_SDK_DLL, true, true, {}},
            {"alice.coolmod", "Alice Cool Mod", "Alice", SC_MOD_KIND_SDK_DLL, true, true, {}},
            {"alice.custom_hud", "Custom HUD", "Alice", SC_MOD_KIND_MODAPI_BRIDGE, true, true, {}},
            {"bob.version_check", "Version Checker", "Bob", SC_MOD_KIND_SDK_DLL, true, true, {}},
            {"bob.graphics_mod", "Graphics Mod", "Bob", SC_MOD_KIND_SDK_DLL, true, true, {}},
            {"bob.d3d9_hud", "D3D9 HUD", "Bob", SC_MOD_KIND_SDK_DLL, true, true, {}},
            {"bob.autosave_ui", "Autosave Indicator", "Bob", SC_MOD_KIND_SDK_DLL, true, true, {}},
            {"bob.flora_pack", "My Flora Editor", "Bob", SC_MOD_KIND_SDK_DLL, true, true, {}},
            {"alice.creature_overhaul", "Alice Creature Overhaul", "Alice", SC_MOD_KIND_SDK_DLL, true, true, {}},
            {"rattler.hud", "Rattler Custom HUD", "Rattler", SC_MOD_KIND_SDK_DLL, true, true, {}},
            {"bob.crashfix", "Bob Crashfix Helper", "Bob", SC_MOD_KIND_SDK_DLL, true, true, {}},
            {"dave.colorpicker", "Dave Colorpicker UI", "Dave", SC_MOD_KIND_SDK_DLL, true, true, {}},
            {"eve.multisave", "Eve Multisave Helper", "Eve", SC_MOD_KIND_SDK_DLL, true, true, {}},
            {"frank.no_intro", "Skip Intro Helper", "Frank", SC_MOD_KIND_SDK_DLL, true, true, {}},
        };
        const MatchSummary s = evaluate_inventory_with_native(mixed_stack, non_yielding);
        CHECK(s.yielded.empty());
        CHECK_EQ(s.yielded_shims, 0u);
        CHECK_EQ(s.matched.size(), baseline.matched.size());
        CHECK_EQ(s.active_shims, baseline.active_shims);
        CHECK_EQ(s.gameplay_digest64, baseline.gameplay_digest64);

        // Exhaustively verify NONE of the unrelated native mods falsely match ANY of the 103 profiles!
        const std::vector<const ModProfile*> all = all_profiles();
        for (size_t ni = 5u; ni < non_yielding.size(); ++ni) {
            CHECK(is_native_sdk_mod(non_yielding[ni]));
            for (const ModProfile* p : all) {
                std::string why;
                CHECK(!native_mod_matches_profile(non_yielding[ni], *p, &why),
                      "false auto-yield: mod '%s' ('%s') matched #%u (%s) via %s",
                      non_yielding[ni].id.c_str(), non_yielding[ni].name.c_str(),
                      p->index, p->slug, why.c_str());
            }
        }

        // Exhaustively verify every catalog profile's canonical native mod matches ONLY itself (0 cross-yields).
        for (const ModProfile* p : all) {
            NativeSdkMod self_native{};
            self_native.id = std::string("dev.") + p->slug;
            self_native.name = p->display_name;
            self_native.kind = SC_MOD_KIND_SDK_DLL;
            self_native.enabled = true;
            self_native.loaded = true;
            uint32_t match_count = 0u;
            for (const ModProfile* other : all) {
                std::string why;
                if (native_mod_matches_profile(self_native, *other, &why)) {
                    CHECK_EQ(other->index, p->index,
                             "native mod for #%u (%s) cross-matched #%u (%s) via %s",
                             p->index, p->slug, other->index, other->slug, why.c_str());
                    ++match_count;
                }
            }
            CHECK_EQ(match_count, 1u, "native mod for #%u (%s) failed to self-match", p->index, p->slug);
        }
    }
}

} // namespace

int main()
{
    static const tkit::TestEntry kTests[] = {
        {"catalog_structure_and_invariants", test_catalog_structure_and_invariants},
        {"vanilla_stock_zero_false_positives", test_vanilla_stock_zero_false_positives},
        {"all_103_canonical_filenames_and_zero_cross_collisions", test_all_103_canonical_filenames_and_zero_cross_collisions},
        {"sporeeat_019429_all_11_files", test_sporeeat_019429_all_11_files},
        {"discord_flagships_ribosome_and_molecular", test_discord_flagships_ribosome_and_molecular},
        {"real_multimod_stack_aggregation_and_determinism", test_real_multimod_stack_aggregation_and_determinism},
        {"pattern_matcher_and_fuzz_edge_inputs", test_pattern_matcher_and_fuzz_edge_inputs},
        {"native_first_auto_yield_priority", test_native_first_auto_yield_priority},
    };
    tkit::run_all(kTests);
    return tkit::summary("compathub_tests");
}
