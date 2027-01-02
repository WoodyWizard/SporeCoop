// SporeCoop CompatHub - Static Mod Catalog Table (#1..#35)
//
// Pure C++20 POD static tables (zero dynamic static-init order hazards).
// Verified against the 103-mod Spore ecosystem catalog.
#include "compathub_catalog.h"

#include <cstddef>

namespace compathub {
namespace {

static constexpr const char* const kPat_1[] = {"darkinjection", "dark_injection", "di_core", "di_9_", "darkspore_parts"};
static constexpr LimitSpec kLim_1[] = {{SC_LIMIT_PACK_SIZE, 8u}};
static constexpr const char* const kPat_2[] = {"srns_", "sporersurrection", "spore_resurrection", "nextsteps_parts", "srns.dll", "sporeresurrection"};
static constexpr const char* const kPat_3[] = {"solarspore", "solar_spore", "spore-solarspore", "solarspore.dll"};
static constexpr LimitSpec kLim_3[] = {{SC_LIMIT_NESTS, 32u}, {SC_LIMIT_PACK_SIZE, 12u}, {SC_LIMIT_COLONIES, 16u}};
static constexpr const char* const kPat_4[] = {"betterspore1", "better_spore", "betterspore-gameplay", "betterspore-parts", "betterspore_gameplay", "betterspore_parts", "betterspore_graphics", "betterspore_tools", "betterspore_guide", "betterspore_complexity", "betterspore.package"};
static constexpr LimitSpec kLim_4[] = {{SC_LIMIT_NESTS, 24u}, {SC_LIMIT_PACK_SIZE, 8u}, {SC_LIMIT_TRIBE_POP, 24u}};
static constexpr const char* const kPat_5[] = {"platinumspore", "platinum_spore", "platinumspore1"};
static constexpr LimitSpec kLim_5[] = {{SC_LIMIT_CITIES, 16u}, {SC_LIMIT_COLONIES, 16u}, {SC_LIMIT_NESTS, 24u}, {SC_LIMIT_PACK_SIZE, 8u}, {SC_LIMIT_TRIBE_POP, 24u}};
static constexpr const char* const kPat_6[] = {"camben_color", "cambencolor", "cbcp", "camben's color", "cambens_color", "knurlies"};
static constexpr const char* const kPat_7[] = {"pandorastoolbox", "pandoras_toolbox", "pandora_toolbox", "psi_pandora"};
static constexpr const char* const kPat_8[] = {"strangeandbeautiful", "strange_and_beautiful", "s&b_parts", "peridot_sb"};
static constexpr const char* const kPat_9[] = {"integrated_integument", "integratedintegument", "the_fur_mod"};
static constexpr const char* const kPat_10[] = {"bp2_data", "davosbp2", "bot_parts_patch", "drpepper_botparts", "boosterpack_02"};
static constexpr const char* const kPat_11[] = {"advancedce", "advanced_ce", "spore-advancedce", "advancedce.dll"};
static constexpr const char* const kPat_12[] = {"advancedcreaturepaint", "advanced_creature_paint", "acp_paint", "acp.dll"};
static constexpr const char* const kPat_13[] = {"enhancedcolorpicker", "enhanced_color_picker", "ecp_mod", "colorpicker.dll"};
static constexpr const char* const kPat_14[] = {"sporestacker", "spore_stacker", "mx3_stacker"};
static constexpr const char* const kPat_15[] = {"infinitepartscaling", "infinite_part_scaling", "infinite-part-scaling", "ips.dll"};
static constexpr const char* const kPat_16[] = {"forcesave", "force_save", "forcesave.dll", "davo_forcesave"};
static constexpr const char* const kPat_17[] = {"infinitecomplexity", "infinite_complexity", "unlimitedcomplexity", "unlimited_complexity", "nocomplexity"};
static constexpr const char* const kPat_18[] = {"creatureoutfitter", "creature_outfitter", "spore-creatureoutfitter"};
static constexpr const char* const kPat_19[] = {"universalpropertyenhancer", "universal_property_enhancer", "upe.dll", "upe_core"};
static constexpr const char* const kPat_20[] = {"sporecrashfix", "spore_crash_fix", "crashfix.dll"};
static constexpr const char* const kPat_21[] = {"sporeautosave", "spore_autosave", "autosave.dll"};
static constexpr const char* const kPat_22[] = {"spuiff", "sporeuifixer", "valla_sporeuifixer", "uifixerframework"};
static constexpr const char* const kPat_23[] = {"snekygraphics", "sneky_graphics", "sneakygraphics", "sneaky_graphics"};
static constexpr const char* const kPat_24[] = {"hd_creature_textures", "addon_texturelevelhigh", "4096_creature", "2048_creature", "60fps_unlock"};
static constexpr const char* const kPat_25[] = {"flexiblecamera", "flexible_camera", "davo_camera", "flexcam", "flexible_editor_camera", "psi_di_flexible"};
static constexpr const char* const kPat_26[] = {"zerbie", "zerbies_interface", "zerbie_interface", "clean_ui_theme"};
static constexpr const char* const kPat_27[] = {"richpresence", "rich_presence", "spore-rich-presence", "discord_rpc_spore"};
static constexpr const char* const kPat_28[] = {"sporesteaminput", "spore_steam_input", "steaminput.dll"};
static constexpr const char* const kPat_29[] = {"multiplesavefiles", "multiple_save_files", "multisave.dll", "multiple save files"};
static constexpr const char* const kPat_30[] = {"spore-luaapi", "spore_luaapi", "luaapi.dll", "sporelua"};
static constexpr const char* const kPat_31[] = {"sporeentereditor", "spore_enter_editor", "entereditor.dll"};
static constexpr const char* const kPat_32[] = {"cellstageplus", "cell_stage_plus", "cellstagepartsapi", "cell_parts_api"};
static constexpr const char* const kPat_33[] = {"3dcelleditor", "3d_cell_editor", "sids_3d_cell", "cell_editor_3d", "3d cell editor", "davosliquidcell"};
static constexpr const char* const kPat_34[] = {"davo_creature_overhaul", "davos_creature_overhaul", "davoscreatureoverhaul", "creatureoverhaul", "creature_overhaul"};
static constexpr LimitSpec kLim_34[] = {{SC_LIMIT_NESTS, 32u}, {SC_LIMIT_PACK_SIZE, 20u}};
static constexpr const char* const kPat_35[] = {"creaturestageextender", "creature_stage_extender", "creature_extender", "fefluffle_cse", "1.5xcreature", "2xcreature", "4xcreature"};

static constexpr ModProfile kEntries[kCatalogCountA] = {
    // #1 dark-injection
    {
        1u,
        "dark-injection",
        "Dark Injection (DI)",
        "Davo, rob55rod, Splitwirez",
        CAT_OVERHAUL,
        kTierGameplay,
        STAGE_GLOBAL | STAGE_EDITOR | STAGE_CREATURE | STAGE_TRIBE | STAGE_CIV | STAGE_SPACE | STAGE_GA,
        SHIM_EDITOR_VALIDATION | SHIM_EDITOR_SERIALIZE | SHIM_PART_FALLBACK | SHIM_CREATURE_STAGE | SHIM_MEM_LAA_WARN,
        kPat_1,
        static_cast<uint8_t>(sizeof(kPat_1) / sizeof(kPat_1[0])),
        kLim_1,
        static_cast<uint8_t>(sizeof(kLim_1) / sizeof(kLim_1[0])),
        "Intercepts Force Save and over-complexity creation rules, manages Darkspore part fallback vs shared-pack fidelity, and warns on 32-bit LAA memory pressure."
    },
    // #2 spore-resurrection-next-steps
    {
        2u,
        "spore-resurrection-next-steps",
        "Spore Resurrection: Next Steps (SRNS)",
        "rob55rod, emd4600, Mx3Brainpower, Kokodrilo",
        CAT_OVERHAUL,
        kTierGameplay,
        STAGE_EDITOR | STAGE_CREATURE | STAGE_GA,
        SHIM_EDITOR_SERIALIZE | SHIM_PART_FALLBACK | SHIM_CREATURE_STAGE | SHIM_GA_STAGE,
        kPat_2,
        static_cast<uint8_t>(sizeof(kPat_2) / sizeof(kPat_2[0])),
        nullptr,
        0u,
        "Preserves restored Maxis parts and custom shader metadata across creation sync while guarding peer part fallback and DLL editor hook chaining."
    },
    // #3 solar-spore
    {
        3u,
        "solar-spore",
        "Solar Spore",
        "VanillaCold",
        CAT_OVERHAUL,
        kTierGameplay,
        STAGE_CELL | STAGE_CREATURE | STAGE_CIV | STAGE_SPACE,
        SHIM_CREATURE_STAGE | SHIM_CIV_STAGE | SHIM_SPACE_STAGE | SHIM_SPACE_ECONOMY | SHIM_SAVE_STRIP,
        kPat_3,
        static_cast<uint8_t>(sizeof(kPat_3) / sizeof(kPat_3[0])),
        kLim_3,
        static_cast<uint8_t>(sizeof(kLim_3) / sizeof(kLim_3[0])),
        "Elevates Creature and Space caps for nestless wandering packs and 3-75 planet systems while gating custom Lv4 ammo space tools and cStrategy saves on host authority."
    },
    // #4 betterspore
    {
        4u,
        "betterspore",
        "BetterSpore",
        "BallLightning",
        CAT_OVERHAUL,
        kTierGameplay,
        STAGE_EDITOR | STAGE_CELL | STAGE_CREATURE | STAGE_TRIBE | STAGE_CIV | STAGE_SPACE,
        SHIM_EDITOR_VALIDATION | SHIM_PART_FALLBACK | SHIM_CREATURE_STAGE | SHIM_TRIBE_STAGE | SHIM_CIV_STAGE | SHIM_SPACE_STAGE,
        kPat_4,
        static_cast<uint8_t>(sizeof(kPat_4) / sizeof(kPat_4[0])),
        kLim_4,
        static_cast<uint8_t>(sizeof(kLim_4) / sizeof(kLim_4[0])),
        "Locks multi-stage DBPF tuning hashes across peers, lifts legacy complexity and pack caps, and provides zero-code fallback for unlocked hidden parts."
    },
    // #5 platinumspore
    {
        5u,
        "platinumspore",
        "PlatinumSpore",
        "vexx32",
        CAT_OVERHAUL,
        kTierGameplay,
        STAGE_GLOBAL | STAGE_EDITOR | STAGE_CELL | STAGE_CREATURE | STAGE_TRIBE | STAGE_CIV | STAGE_SPACE,
        SHIM_EDITOR_VALIDATION | SHIM_PART_FALLBACK | SHIM_CREATURE_STAGE | SHIM_TRIBE_STAGE | SHIM_CIV_STAGE | SHIM_SPACE_STAGE | SHIM_SPACE_ECONOMY,
        kPat_5,
        static_cast<uint8_t>(sizeof(kPat_5) / sizeof(kPat_5[0])),
        kLim_5,
        static_cast<uint8_t>(sizeof(kLim_5) / sizeof(kLim_5[0])),
        "Verifies monolithic DBPF load-order digests and raises city, colony, tribe, and complexity sanity limits for zero-code multiplayer parity."
    },
    // #6 camben-color-pack
    {
        6u,
        "camben-color-pack",
        "CamBen's Color Pack (CBCP)",
        "CamBen, MADPSI",
        CAT_PARTS,
        kTierContentPack,
        STAGE_EDITOR | STAGE_CREATURE | STAGE_TRIBE | STAGE_CIV | STAGE_SPACE | STAGE_GA,
        SHIM_EDITOR_SERIALIZE | SHIM_PART_FALLBACK,
        kPat_6,
        static_cast<uint8_t>(sizeof(kPat_6) / sizeof(kPat_6[0])),
        nullptr,
        0u,
        "Disables vanilla part substitution when all peers share CBCP and falls back cleanly to detail rigblocks on asymmetric peers."
    },
    // #7 pandoras-toolbox
    {
        7u,
        "pandoras-toolbox",
        "Pandora's Toolbox",
        "IHaveNoIdea (MADPSI)",
        CAT_PARTS,
        kTierContentPack,
        STAGE_EDITOR | STAGE_CREATURE | STAGE_TRIBE | STAGE_CIV | STAGE_SPACE | STAGE_GA,
        SHIM_EDITOR_VALIDATION | SHIM_EDITOR_SERIALIZE | SHIM_PART_FALLBACK,
        kPat_7,
        static_cast<uint8_t>(sizeof(kPat_7) / sizeof(kPat_7[0])),
        nullptr,
        0u,
        "Preserves floating, invisible, and particle-effect rigblocks in creation transfer and prevents clunky horn substitutions on vanilla peers."
    },
    // #8 strange-and-beautiful
    {
        8u,
        "strange-and-beautiful",
        "Strange & Beautiful",
        "Peridot",
        CAT_PARTS,
        kTierContentPack,
        STAGE_EDITOR | STAGE_CREATURE | STAGE_TRIBE | STAGE_CIV | STAGE_SPACE | STAGE_GA,
        SHIM_EDITOR_SERIALIZE | SHIM_PART_FALLBACK | SHIM_MEM_LAA_WARN,
        kPat_8,
        static_cast<uint8_t>(sizeof(kPat_8) / sizeof(kPat_8[0])),
        nullptr,
        0u,
        "Keeps custom anatomical meshes and ability-bearing part stats intact across matching peers while tracking high-poly puppet RAM usage."
    },
    // #9 integrated-integument
    {
        9u,
        "integrated-integument",
        "Integrated Integument (The Fur Mod)",
        "Disgustedorite",
        CAT_PARTS,
        kTierContentPack,
        STAGE_EDITOR | STAGE_CREATURE | STAGE_TRIBE | STAGE_CIV | STAGE_SPACE | STAGE_GA,
        SHIM_EDITOR_SERIALIZE | SHIM_PART_FALLBACK | SHIM_MEM_LAA_WARN,
        kPat_9,
        static_cast<uint8_t>(sizeof(kPat_9) / sizeof(kPat_9[0])),
        nullptr,
        0u,
        "Protects remote puppet skin-baking from missing custom fur alpha-shell shaders by applying shader-safe detail substitution on vanilla peers."
    },
    // #10 bot-parts-patch
    {
        10u,
        "bot-parts-patch",
        "Bot Parts Patch (Dr. Pepper Bot Parts + Vocal/Share Fix)",
        "Maxis, Davo, Spore Community",
        CAT_PARTS,
        kTierContentPack,
        STAGE_EDITOR | STAGE_CREATURE | STAGE_TRIBE | STAGE_CIV | STAGE_SPACE | STAGE_GA,
        SHIM_EDITOR_SERIALIZE | SHIM_PART_FALLBACK,
        kPat_10,
        static_cast<uint8_t>(sizeof(kPat_10) / sizeof(kPat_10[0])),
        nullptr,
        0u,
        "Recognizes official Patch 1.06 BP2_Data cybernetic parts as a first-class content pack, bypassing fallback when both peers own it and substituting safely otherwise."
    },
    // #11 advanced-ce
    {
        11u,
        "advanced-ce",
        "Advanced CE (Advanced Creature Editor)",
        "VanillaCold",
        CAT_EDITOR,
        kTierClientOnly,
        STAGE_EDITOR,
        SHIM_EDITOR_SERIALIZE,
        kPat_11,
        static_cast<uint8_t>(sizeof(kPat_11) / sizeof(kPat_11[0])),
        nullptr,
        0u,
        "Keeps editor free-axis transform tools strictly client-only while preserving un-snapped rigblock transforms verbatim during peer creation transfer."
    },
    // #12 advanced-creature-paint
    {
        12u,
        "advanced-creature-paint",
        "Advanced Creature Paint (ACP)",
        "emd4600",
        CAT_EDITOR,
        kTierContentPack,
        STAGE_EDITOR | STAGE_CREATURE | STAGE_TRIBE | STAGE_CIV | STAGE_SPACE | STAGE_GA,
        SHIM_EDITOR_SERIALIZE | SHIM_PART_FALLBACK,
        kPat_12,
        static_cast<uint8_t>(sizeof(kPat_12) / sizeof(kPat_12[0])),
        nullptr,
        0u,
        "Preserves per-part custom paint metadata in creation sync blobs and warns when a receiving peer lacks ACP to render per-part styles."
    },
    // #13 enhanced-color-picker
    {
        13u,
        "enhanced-color-picker",
        "Enhanced Color Picker (ECP)",
        "emd4600",
        CAT_EDITOR,
        kTierClientOnly,
        STAGE_EDITOR,
        SHIM_EDITOR_SERIALIZE,
        kPat_13,
        static_cast<uint8_t>(sizeof(kPat_13) / sizeof(kPat_13[0])),
        nullptr,
        0u,
        "Exempts the local HSV/RGB color wheel UI from lobby mismatch checks while preserving exact 32-bit RGB values in synced creations."
    },
    // #14 sporestacker
    {
        14u,
        "sporestacker",
        "SporeStacker",
        "Mx3Brainpower",
        CAT_EDITOR,
        kTierClientOnly,
        STAGE_EDITOR,
        SHIM_EDITOR_SERIALIZE | SHIM_EDITOR_VALIDATION,
        kPat_14,
        static_cast<uint8_t>(sizeof(kPat_14) / sizeof(kPat_14[0])),
        nullptr,
        0u,
        "Permits co-located stacked rigblocks to pass creation validation and sync cleanly without requiring peers to install the stacking editor mod."
    },
    // #15 infinite-part-scaling
    {
        15u,
        "infinite-part-scaling",
        "Infinite Part Scaling (IPS)",
        "Zarklord",
        CAT_EDITOR,
        kTierContentPack,
        STAGE_EDITOR | STAGE_CREATURE | STAGE_GA,
        SHIM_EDITOR_SERIALIZE | SHIM_EDITOR_VALIDATION,
        kPat_15,
        static_cast<uint8_t>(sizeof(kPat_15) / sizeof(kPat_15[0])),
        nullptr,
        0u,
        "Relaxes rigblock scale float bounds during creation serialization and puppet validation so ultra-small or giant scaled parts transfer without rejection."
    },
    // #16 force-save
    {
        16u,
        "force-save",
        "Force Save",
        "Davo, rob55rod",
        CAT_EDITOR,
        kTierGameplay,
        STAGE_EDITOR | STAGE_CELL | STAGE_CREATURE | STAGE_TRIBE | STAGE_CIV | STAGE_SPACE | STAGE_GA,
        SHIM_EDITOR_VALIDATION | SHIM_EDITOR_SERIALIZE | SHIM_PART_FALLBACK,
        kPat_16,
        static_cast<uint8_t>(sizeof(kPat_16) / sizeof(kPat_16[0])),
        nullptr,
        0u,
        "Applies host-controlled validation policy and defensive bone/anatomy guards so mouthless or limbless Force-Saved puppets never crash receiving peers."
    },
    // #17 infinite-complexity
    {
        17u,
        "infinite-complexity",
        "Infinite / Unlimited Complexity (All Editors)",
        "Davo, Spore Community",
        CAT_EDITOR,
        kTierContentPack,
        STAGE_EDITOR | STAGE_CELL | STAGE_CREATURE | STAGE_TRIBE | STAGE_CIV | STAGE_SPACE | STAGE_GA,
        SHIM_EDITOR_VALIDATION | SHIM_EDITOR_SERIALIZE | SHIM_MEM_LAA_WARN,
        kPat_17,
        static_cast<uint8_t>(sizeof(kPat_17) / sizeof(kPat_17[0])),
        nullptr,
        0u,
        "Lifts creation complexity transfer ceilings for high-part-count puppets and surfaces 32-bit VA memory warnings when baking complex multiplayer creations."
    },
    // #18 spore-creature-outfitter
    {
        18u,
        "spore-creature-outfitter",
        "Spore-CreatureOutfitter",
        "Liskomato",
        CAT_EDITOR,
        kTierContentPack,
        STAGE_EDITOR | STAGE_CREATURE | STAGE_TRIBE | STAGE_CIV | STAGE_SPACE | STAGE_GA,
        SHIM_EDITOR_SERIALIZE | SHIM_PART_FALLBACK | SHIM_CREATURE_STAGE,
        kPat_18,
        static_cast<uint8_t>(sizeof(kPat_18) / sizeof(kPat_18[0])),
        nullptr,
        0u,
        "Retains Tribal, Civ, Space, and Captain outfit parts attached in the Creature Editor during creation serialization and syncs non-creature ability tags."
    },
    // #19 universal-property-enhancer
    {
        19u,
        "universal-property-enhancer",
        "Universal Property Enhancer (UPE)",
        "Zarklord",
        CAT_FRAMEWORK,
        kTierGameplay,
        STAGE_GLOBAL | STAGE_EDITOR | STAGE_CELL | STAGE_CREATURE | STAGE_TRIBE | STAGE_CIV | STAGE_SPACE | STAGE_GA,
        SHIM_EDITOR_VALIDATION | SHIM_CREATURE_STAGE | SHIM_SPACE_STAGE,
        kPat_19,
        static_cast<uint8_t>(sizeof(kPat_19) / sizeof(kPat_19[0])),
        nullptr,
        0u,
        "Audits effective post-init App::PropertyList state rather than disk-only DBPF hashes so runtime UPE property mutations stay synchronized across peers."
    },
    // #20 spore-crash-fix
    {
        20u,
        "spore-crash-fix",
        "SporeCrashFix",
        "Rosalie241",
        CAT_QOL,
        kTierClientOnly,
        STAGE_GLOBAL | STAGE_EDITOR | STAGE_CELL | STAGE_CREATURE | STAGE_TRIBE | STAGE_CIV | STAGE_SPACE | STAGE_GA,
        SHIM_D3D9_GUARD,
        kPat_20,
        static_cast<uint8_t>(sizeof(kPat_20) / sizeof(kPat_20[0])),
        nullptr,
        0u,
        "Classifies stability detours as strictly client-only and coordinates MinHook and Microsoft Detours prologue chaining to prevent hook collisions."
    },
    // #21 spore-autosave
    {
        21u,
        "spore-autosave",
        "SporeAutoSave",
        "Rosalie241",
        CAT_QOL,
        kTierClientOnly,
        STAGE_CELL | STAGE_CREATURE | STAGE_TRIBE | STAGE_CIV | STAGE_SPACE | STAGE_GA,
        SHIM_AUTOSAVE_GUARD,
        kPat_21,
        static_cast<uint8_t>(sizeof(kPat_21) / sizeof(kPat_21[0])),
        nullptr,
        0u,
        "Suppresses external wall-clock autosave triggers on guests and pauses host autosave timers during co-op world sync and stage transition windows."
    },
    // #22 spore-ui-fixer-framework
    {
        22u,
        "spore-ui-fixer-framework",
        "Spore UI Fixer Framework (SPUIFF)",
        "Valla-Chan",
        CAT_GRAPHICS_UI,
        kTierClientOnly,
        STAGE_GLOBAL | STAGE_EDITOR | STAGE_CELL | STAGE_CREATURE | STAGE_TRIBE | STAGE_CIV | STAGE_SPACE | STAGE_GA,
        SHIM_D3D9_GUARD,
        kPat_22,
        static_cast<uint8_t>(sizeof(kPat_22) / sizeof(kPat_22[0])),
        nullptr,
        0u,
        "Exempts UTFWin layout and 60 FPS UI animation fixes from lobby mismatch checks while preserving D3D9 Cosmic Glass overlay ordering."
    },
    // #23 sneky-graphics
    {
        23u,
        "sneky-graphics",
        "Sneky Graphics",
        "Snek",
        CAT_GRAPHICS_UI,
        kTierClientOnly,
        STAGE_GLOBAL | STAGE_EDITOR | STAGE_CREATURE | STAGE_TRIBE | STAGE_CIV | STAGE_SPACE | STAGE_GA,
        SHIM_MEM_LAA_WARN,
        kPat_23,
        static_cast<uint8_t>(sizeof(kPat_23) / sizeof(kPat_23[0])),
        nullptr,
        0u,
        "Whitelists LOD and mipmap graphics packages as client-only while monitoring 32-bit virtual memory headroom for LAA crash warnings."
    },
    // #24 hd-creature-textures-60fps
    {
        24u,
        "hd-creature-textures-60fps",
        "HD Creature Textures (2048/4096px) & 60 FPS Unlock",
        "Spore Community",
        CAT_GRAPHICS_UI,
        kTierClientOnly,
        STAGE_GLOBAL | STAGE_EDITOR | STAGE_CELL | STAGE_CREATURE | STAGE_TRIBE | STAGE_CIV | STAGE_SPACE | STAGE_GA,
        SHIM_D3D9_GUARD | SHIM_MEM_LAA_WARN,
        kPat_24,
        static_cast<uint8_t>(sizeof(kPat_24) / sizeof(kPat_24[0])),
        nullptr,
        0u,
        "Allows mixed 30/60 FPS and high-res skinbake peers via client-only exemption, preserves custom kFrameLimitMS, and flags 4GB LAA requirements."
    },
    // #25 flexible-camera
    {
        25u,
        "flexible-camera",
        "Flexible Camera",
        "Davo",
        CAT_QOL,
        kTierClientOnly,
        STAGE_EDITOR | STAGE_CREATURE | STAGE_TRIBE | STAGE_CIV | STAGE_SPACE | STAGE_GA,
        SHIM_D3D9_GUARD,
        kPat_25,
        static_cast<uint8_t>(sizeof(kPat_25) / sizeof(kPat_25[0])),
        nullptr,
        0u,
        "Marks camera zoom, pitch, and floor-clipping overrides as client-only and keeps 3D player nametag projection safe at extreme zoom/FOV."
    },
    // #26 zerbies-interface-mod
    {
        26u,
        "zerbies-interface-mod",
        "Zerbie's Interface Mod",
        "ZerbieSlug",
        CAT_GRAPHICS_UI,
        kTierClientOnly,
        STAGE_GLOBAL | STAGE_EDITOR | STAGE_CELL | STAGE_CREATURE | STAGE_TRIBE | STAGE_CIV | STAGE_SPACE | STAGE_GA,
        SHIM_D3D9_GUARD,
        kPat_26,
        static_cast<uint8_t>(sizeof(kPat_26) / sizeof(kPat_26[0])),
        nullptr,
        0u,
        "Exempts UTFWin .spui color themes and icon atlas replacements from gameplay hash checks while preventing D3D9 overlay clashes."
    },
    // #27 spore-rich-presence
    {
        27u,
        "spore-rich-presence",
        "Spore-Rich-Presence (Discord RPC)",
        "plencka, Spore-Community",
        CAT_QOL,
        kTierClientOnly,
        STAGE_GLOBAL | STAGE_EDITOR | STAGE_CELL | STAGE_CREATURE | STAGE_TRIBE | STAGE_CIV | STAGE_SPACE | STAGE_GA,
        SHIM_D3D9_GUARD,
        kPat_27,
        static_cast<uint8_t>(sizeof(kPat_27) / sizeof(kPat_27[0])),
        nullptr,
        0u,
        "Marks local Discord IPC presence polling as client-only and avoids conflicting hooks on cGameModeManager mode observers."
    },
    // #28 spore-steam-input
    {
        28u,
        "spore-steam-input",
        "SporeSteamInput",
        "Zarklord",
        CAT_QOL,
        kTierClientOnly,
        STAGE_GLOBAL | STAGE_EDITOR | STAGE_CELL | STAGE_CREATURE | STAGE_TRIBE | STAGE_CIV | STAGE_SPACE | STAGE_GA,
        SHIM_D3D9_GUARD,
        kPat_28,
        static_cast<uint8_t>(sizeof(kPat_28) / sizeof(kPat_28[0])),
        nullptr,
        0u,
        "Classifies controller input remapping as client-only and ensures steam_api.dll proxy exports forward ISteamInput cleanly alongside F9 UI input."
    },
    // #29 spore-multiple-save-files
    {
        29u,
        "spore-multiple-save-files",
        "Spore-MultipleSaveFiles",
        "VanillaCold",
        CAT_QOL,
        kTierClientOnly,
        STAGE_GLOBAL | STAGE_CELL | STAGE_CREATURE | STAGE_TRIBE | STAGE_CIV | STAGE_SPACE | STAGE_GA,
        SHIM_AUTOSAVE_GUARD | SHIM_SAVE_STRIP,
        kPat_29,
        static_cast<uint8_t>(sizeof(kPat_29) / sizeof(kPat_29[0])),
        nullptr,
        0u,
        "Guards Game0 directory redirection against SporeKit profile path hooks and keeps co-op world saves cleanly isolated from switched save slots."
    },
    // #30 spore-lua-api
    {
        30u,
        "spore-lua-api",
        "Spore-LuaAPI",
        "Zarklord",
        CAT_FRAMEWORK,
        kTierGameplay,
        STAGE_GLOBAL | STAGE_EDITOR | STAGE_CELL | STAGE_CREATURE | STAGE_TRIBE | STAGE_CIV | STAGE_SPACE | STAGE_GA,
        SHIM_CREATURE_STAGE | SHIM_SPACE_STAGE | SHIM_GA_STAGE | SHIM_CHEAT_GUARD,
        kPat_30,
        static_cast<uint8_t>(sizeof(kPat_30) / sizeof(kPat_30[0])),
        nullptr,
        0u,
        "Requires script manifest hash agreement across peers and exposes C-ABI session authority checks to prevent divergent client-side Lua ticks."
    },
    // #31 spore-enter-editor
    {
        31u,
        "spore-enter-editor",
        "SporeEnterEditor",
        "VanillaCold",
        CAT_QOL,
        kTierGameplay,
        STAGE_GLOBAL | STAGE_EDITOR | STAGE_CELL | STAGE_CREATURE | STAGE_TRIBE | STAGE_CIV | STAGE_SPACE | STAGE_GA,
        SHIM_CHEAT_GUARD | SHIM_EDITOR_SERIALIZE,
        kPat_31,
        static_cast<uint8_t>(sizeof(kPat_31) / sizeof(kPat_31[0])),
        nullptr,
        0u,
        "Gates the enterEditor console cheat on host authority so guests cannot desync the stage state machine by jumping into arbitrary editors mid-session."
    },
    // #32 cell-stage-plus
    {
        32u,
        "cell-stage-plus",
        "Cell Stage+ [UPE] (CellStagePartsAPI)",
        "Zarklord",
        CAT_CELL,
        kTierGameplay,
        STAGE_EDITOR | STAGE_CELL,
        SHIM_EDITOR_SERIALIZE | SHIM_PART_FALLBACK,
        kPat_32,
        static_cast<uint8_t>(sizeof(kPat_32) / sizeof(kPat_32[0])),
        nullptr,
        0u,
        "Audits UPE-patched cell part ability properties across peers and preserves all 40 unlocked Cell Stage parts during cell sync and creation transfer."
    },
    // #33 3d-cell-editor
    {
        33u,
        "3d-cell-editor",
        "3D Cell Editor",
        "Davo, Sid",
        CAT_CELL,
        kTierContentPack,
        STAGE_EDITOR | STAGE_CELL,
        SHIM_EDITOR_VALIDATION | SHIM_EDITOR_SERIALIZE | SHIM_PART_FALLBACK,
        kPat_33,
        static_cast<uint8_t>(sizeof(kPat_33) / sizeof(kPat_33[0])),
        nullptr,
        0u,
        "Preserves Z-axis cell rigblock offsets and lifted cell complexity across creation serialization without breaking 2D-plane cell physics sync."
    },
    // #34 davos-creature-overhaul
    {
        34u,
        "davos-creature-overhaul",
        "Davo's Creature Overhaul",
        "Davo",
        CAT_CREATURE,
        kTierGameplay,
        STAGE_CREATURE | STAGE_TRIBE,
        SHIM_CREATURE_STAGE,
        kPat_34,
        static_cast<uint8_t>(sizeof(kPat_34) / sizeof(kPat_34[0])),
        kLim_34,
        static_cast<uint8_t>(sizeof(kLim_34) / sizeof(kLim_34[0])),
        "Raises active nest and pack limits for 20-creature packs and 5-Epic herds while keeping creature pickup, flight speed, and damage host-authoritative."
    },
    // #35 creature-stage-extender
    {
        35u,
        "creature-stage-extender",
        "Creature Stage Extender: Extended Edition",
        "Fefluffle",
        CAT_CREATURE,
        kTierGameplay,
        STAGE_CREATURE,
        SHIM_CREATURE_STAGE,
        kPat_35,
        static_cast<uint8_t>(sizeof(kPat_35) / sizeof(kPat_35[0])),
        nullptr,
        0u,
        "Enforces identical 1.5x/2x/4x DNA progression hashes across peers and keeps brain-bar thresholds and meteor/UFO event timers host-authoritative."
    }
};

static_assert(sizeof(kEntries) / sizeof(kEntries[0]) == kCatalogCountA,
              "entries_a table size mismatch");

} // namespace

const ModProfile* entries_a(size_t* out_count)
{
    if (out_count)
        *out_count = kCatalogCountA;
    return kEntries;
}

} // namespace compathub
