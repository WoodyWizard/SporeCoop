// SporeCoop CompatHub - Static Mod Catalog Table (#71..#103)
//
// Pure C++20 POD static tables (zero dynamic static-init order hazards).
// Verified against the 103-mod Spore ecosystem catalog.
#include "compathub_catalog.h"

#include <cstddef>

namespace compathub {
namespace {

static constexpr const char* const kPat_71[] = {"building_vehicle_fusion", "bv_fusion", "buildingandvehiclefusion", "all_parts_editors"};
static constexpr const char* const kPat_72[] = {"descriptionlimitbreak", "description_limit_break", "spore-descriptionlimit"};
static constexpr LimitSpec kLim_72[] = {{SC_LIMIT_GA_TEXT_BYTES, 4096u}};
static constexpr const char* const kPat_73[] = {"effectoverrider", "effect_overrider", "spore-effectoverrider"};
static constexpr const char* const kPat_74[] = {"sporemodapi.dll", "sporemodapi-march2017", "sporemodapi-disk", "modapi_launcher", "sporemodapi.combined", "sporemodapi.march2017", "sporemodapi.disk"};
static constexpr const char* const kPat_75[] = {"sporemodloader", "dinput8.dll", "spore_mod_loader"};
static constexpr const char* const kPat_76[] = {"customassettypes", "custom_asset_types", "spore-customassettypes"};
static constexpr const char* const kPat_77[] = {"sporefixonline", "spore_fix_online", "fixonline.dll"};
static constexpr const char* const kPat_78[] = {"truelynolod", "truely_no_lod", "spore-truelynolod", "trulynolod"};
static constexpr const char* const kPat_79[] = {"seamlesswater", "seamless_water", "spore-seamlesswater"};
static constexpr const char* const kPat_80[] = {"spore_next", "sporenext", "highres_planets", "hd_planets", "high_res_planets", "enhanced_planet_lighting"};
static constexpr const char* const kPat_81[] = {"d3d9.dll", "reshade", "dxvk_d3d9", "dgvoodoo", "d3d9_wrapper"};
static constexpr const char* const kPat_82[] = {"autoskipintro", "auto_skip_intro", "skipintro", "skip_intro", "nointro", "no_intro", "noopeningmovie", "betterspore_noopeningmovie"};
static constexpr const char* const kPat_83[] = {"civdrive", "civ_drive", "spore-civdrive"};
static constexpr const char* const kPat_84[] = {"civchallenge", "civ_challenge", "spore-civchallenge"};
static constexpr const char* const kPat_85[] = {"orbitspore", "orbit_spore"};
static constexpr LimitSpec kLim_85[] = {{SC_LIMIT_PLANET_RADIUS_SCALE, 200u}};
static constexpr const char* const kPat_86[] = {"2013davosimplyspice", "simplyspice", "simply_spice"};
static constexpr LimitSpec kLim_86[] = {{SC_LIMIT_CUSTOM_SPICES, 64u}};
static constexpr const char* const kPat_87[] = {"noecodisasters", "no_eco_disasters", "nodisasters", "no_disasters"};
static constexpr const char* const kPat_88[] = {"lesspirateraids", "less_pirate_raids", "nopirates", "piratefix", "lesspiratefix"};
static constexpr const char* const kPat_89[] = {"nojokerbadge", "no_joker_badge", "no_joker", "nojoker", "totallynotacheater"};
static constexpr const char* const kPat_90[] = {"noangerfromgalacticcode", "no_galactic_code", "nogalacticcode", "planetbuster_nogrudge", "planet_buster_no_grudge", "noangerfromotherempires", "groxally_noanger"};
static constexpr const char* const kPat_91[] = {"road_runner_v2", "galactic_fredom", "galactic fredom", "faster_space_travel", "fasterspacetravel", "interstellar_drive", "moreinterstellardrive", "interstellardriveupgrades"};
static constexpr const char* const kPat_92[] = {"unlimitedcolonypacks", "infinite_colony", "infinitecolony", "colony_incredi_pak", "infinite colony", "better colonies", "bigger_colonies"};
static constexpr LimitSpec kLim_92[] = {{SC_LIMIT_COLONIES, 32u}};
static constexpr const char* const kPat_93[] = {"changespice", "change_spice", "spore-changespice"};
static constexpr const char* const kPat_94[] = {"sensible_ai_colonization", "sensibleaicolonization", "sensible-ai-colonization", "sads_colonization"};
static constexpr const char* const kPat_95[] = {"999_spice", "999spice", "more_spice_storage", "infinite_spice_storage", "expanded_cargo"};
static constexpr const char* const kPat_96[] = {"infiniteadventurecomplexity", "infinite_adventure_complexity", "adventure_extra_size", "ga_complexity_unlock", "adventure_infinitecomplexity", "adventure_extrasize"};
static constexpr LimitSpec kLim_96[] = {{SC_LIMIT_GA_PROPS, 4096u}};
static constexpr const char* const kPat_97[] = {"adventureslotpageexpander", "adventure_slot_page", "spore-adventureslot", "adventureslotexpander"};
static constexpr const char* const kPat_98[] = {"captainvoicediversity", "captain_voice_diversity", "spore-captainvoice"};
static constexpr const char* const kPat_99[] = {"animationoverrider", "animation_overrider", "spore-animationoverrider"};
static constexpr const char* const kPat_100[] = {"newcaptainidleanimations", "captain_idle_anim", "spore-newcaptainidle"};
static constexpr const char* const kPat_101[] = {"sporeeat.dll", "eatdepth.dll", "sporeeat_", "spainter", "nomansspore"};
static constexpr LimitSpec kLim_101[] = {{SC_LIMIT_NESTS, 32u}, {SC_LIMIT_PLANET_RADIUS_SCALE, 800u}, {SC_LIMIT_GA_PROPS, 4096u}};
static constexpr const char* const kPat_102[] = {"version.dll", "ribosome.dll", "ribosome_graphics.dll", "ribosome/plugins/graphics.dll", "flora_editor.lua", "ribosome_flora", "gltf_exporter", "ribosome_core.dll"};
static constexpr const char* const kPat_103[] = {"molecular_stage", "molecularstage", "early_cell_stage", "earlycellstage", "supercid_molecular"};

static constexpr ModProfile kEntries[kCatalogCountC] = {
    // #71 building-and-vehicle-fusion
    {
        71u,
        "building-and-vehicle-fusion",
        "Building and Vehicle Fusion",
        "DavoOnline Community",
        CAT_EDITOR,
        kTierContentPack,
        STAGE_EDITOR | STAGE_CIV | STAGE_SPACE | STAGE_GA,
        SHIM_EDITOR_VALIDATION | SHIM_EDITOR_SERIALIZE | SHIM_PART_FALLBACK,
        kPat_71,
        static_cast<uint8_t>(sizeof(kPat_71) / sizeof(kPat_71[0])),
        nullptr,
        0u,
        "Permits cross-group building, vehicle, and UFO part references to survive creation validation and sync cleanly across Civ, Space, and GA."
    },
    // #72 spore-description-limit-break
    {
        72u,
        "spore-description-limit-break",
        "Spore-DescriptionLimitBreak",
        "Liskomato",
        CAT_EDITOR,
        kTierClientOnly,
        STAGE_EDITOR | STAGE_GA,
        SHIM_EDITOR_SERIALIZE,
        kPat_72,
        static_cast<uint8_t>(sizeof(kPat_72) / sizeof(kPat_72[0])),
        kLim_72,
        static_cast<uint8_t>(sizeof(kLim_72) / sizeof(kLim_72[0])),
        "Widens creation description metadata buffers up to 4096 bytes so long Sporepedia and adventure descriptions transfer without truncation."
    },
    // #73 spore-effect-overrider
    {
        73u,
        "spore-effect-overrider",
        "Spore-EffectOverrider",
        "VanillaCold",
        CAT_EDITOR,
        kTierContentPack,
        STAGE_EDITOR | STAGE_CREATURE | STAGE_SPACE | STAGE_GA,
        SHIM_EDITOR_SERIALIZE | SHIM_GA_STAGE,
        kPat_73,
        static_cast<uint8_t>(sizeof(kPat_73) / sizeof(kPat_73[0])),
        nullptr,
        0u,
        "Preserves custom .effdir visual effect override mappings across GA adventure sharing and flags visual divergence when peers lack the effect pack."
    },
    // #74 spore-modapi-launcher-kit
    {
        74u,
        "spore-modapi-launcher-kit",
        "Spore ModAPI Launcher Kit (Core Runtime)",
        "emd4600, rob55rod, Spore-Community",
        CAT_FRAMEWORK,
        kTierClientOnly,
        STAGE_GLOBAL | STAGE_EDITOR | STAGE_CELL | STAGE_CREATURE | STAGE_TRIBE | STAGE_CIV | STAGE_SPACE | STAGE_GA,
        SHIM_D3D9_GUARD | SHIM_MEM_LAA_WARN,
        kPat_74,
        static_cast<uint8_t>(sizeof(kPat_74) / sizeof(kPat_74[0])),
        nullptr,
        0u,
        "Recognizes the core MSVC Detours ModAPI runtime as neutral host infrastructure, coordinates boot-order hook chaining, and scans mLibs for real mod payloads."
    },
    // #75 spore-mod-loader
    {
        75u,
        "spore-mod-loader",
        "SporeModLoader",
        "Rosalie241",
        CAT_FRAMEWORK,
        kTierClientOnly,
        STAGE_GLOBAL | STAGE_EDITOR | STAGE_CELL | STAGE_CREATURE | STAGE_TRIBE | STAGE_CIV | STAGE_SPACE | STAGE_GA,
        SHIM_D3D9_GUARD | SHIM_MEM_LAA_WARN,
        kPat_75,
        static_cast<uint8_t>(sizeof(kPat_75) / sizeof(kPat_75[0])),
        nullptr,
        0u,
        "Detects Rosalie241's dinput8.dll allocator-safe proxy loader as client-only infrastructure and inventories DLLs loaded from CoreLibs and ModLibs."
    },
    // #76 spore-custom-asset-types
    {
        76u,
        "spore-custom-asset-types",
        "Spore-CustomAssetTypes",
        "VanillaCold",
        CAT_FRAMEWORK,
        kTierGameplay,
        STAGE_GLOBAL | STAGE_EDITOR | STAGE_GA,
        SHIM_EDITOR_SERIALIZE | SHIM_EDITOR_VALIDATION | SHIM_SAVE_STRIP,
        kPat_76,
        static_cast<uint8_t>(sizeof(kPat_76) / sizeof(kPat_76[0])),
        nullptr,
        0u,
        "Requires symmetric framework presence across peers so custom non-vanilla asset type IDs serialize safely instead of failing SporeCoop's creation whitelist."
    },
    // #77 spore-fix-online
    {
        77u,
        "spore-fix-online",
        "SporeFixOnline",
        "Rosalie241",
        CAT_QOL,
        kTierClientOnly,
        STAGE_GLOBAL,
        SHIM_D3D9_GUARD,
        kPat_77,
        static_cast<uint8_t>(sizeof(kPat_77) / sizeof(kPat_77[0])),
        nullptr,
        0u,
        "Exempts modern TLS/SSL Sporepedia login certificate patches as strictly client-only with zero impact on co-op LAN or P2P sessions."
    },
    // #78 spore-truely-no-lod
    {
        78u,
        "spore-truely-no-lod",
        "Spore-TruelyNoLOD",
        "codestlover",
        CAT_GRAPHICS_UI,
        kTierClientOnly,
        STAGE_GLOBAL | STAGE_CREATURE | STAGE_TRIBE | STAGE_CIV | STAGE_SPACE | STAGE_GA,
        SHIM_D3D9_GUARD | SHIM_MEM_LAA_WARN,
        kPat_78,
        static_cast<uint8_t>(sizeof(kPat_78) / sizeof(kPat_78[0])),
        nullptr,
        0u,
        "Classifies full-distance mesh, foliage, shadow, and terrain rendering patches as client-only while warning on increased 32-bit VRAM/RAM load."
    },
    // #79 spore-seamless-water
    {
        79u,
        "spore-seamless-water",
        "Spore-SeamlessWater",
        "codestlover",
        CAT_GRAPHICS_UI,
        kTierClientOnly,
        STAGE_GLOBAL | STAGE_CREATURE | STAGE_TRIBE | STAGE_CIV | STAGE_SPACE | STAGE_GA,
        SHIM_D3D9_GUARD,
        kPat_79,
        static_cast<uint8_t>(sizeof(kPat_79) / sizeof(kPat_79[0])),
        nullptr,
        0u,
        "Exempts client-side seamless ocean shader and water reflection hooks from gameplay mismatch checks while chaining D3D9 render hooks safely."
    },
    // #80 spore-next-hd-planets
    {
        80u,
        "spore-next-hd-planets",
        "Spore NEXT / High-Res Planets",
        "franz, Spore Community",
        CAT_GRAPHICS_UI,
        kTierClientOnly,
        STAGE_GLOBAL | STAGE_CREATURE | STAGE_TRIBE | STAGE_CIV | STAGE_SPACE | STAGE_GA,
        SHIM_MEM_LAA_WARN,
        kPat_80,
        static_cast<uint8_t>(sizeof(kPat_80) / sizeof(kPat_80[0])),
        nullptr,
        0u,
        "Exempts high-resolution planet terrain, cloud, and atmosphere texture packs from lobby mismatch checks while monitoring 32-bit address space pressure."
    },
    // #81 reshade-d3d9-wrapper
    {
        81u,
        "reshade-d3d9-wrapper",
        "ReShade / DXVK / dgVoodoo2 (d3d9 Graphics Wrapper)",
        "crosire, doitsujin, Dege",
        CAT_GRAPHICS_UI,
        kTierClientOnly,
        STAGE_GLOBAL | STAGE_EDITOR | STAGE_CELL | STAGE_CREATURE | STAGE_TRIBE | STAGE_CIV | STAGE_SPACE | STAGE_GA,
        SHIM_D3D9_GUARD,
        kPat_81,
        static_cast<uint8_t>(sizeof(kPat_81) / sizeof(kPat_81[0])),
        nullptr,
        0u,
        "Guards SporeCoop's D3D9 Present/Reset vtable hooks and overlay bracket callbacks when third-party d3d9.dll post-processing or Vulkan wrappers are loaded."
    },
    // #82 spore-auto-skip-intro
    {
        82u,
        "spore-auto-skip-intro",
        "Spore-AutoSkipIntro / No Intro Movies",
        "Spore Community",
        CAT_QOL,
        kTierClientOnly,
        STAGE_GLOBAL,
        SHIM_D3D9_GUARD,
        kPat_82,
        static_cast<uint8_t>(sizeof(kPat_82) / sizeof(kPat_82[0])),
        nullptr,
        0u,
        "Marks opening movie skip packages and startup bypass DLLs as client-only so fast-booting players join standard lobbies with zero friction."
    },
    // #83 spore-civ-drive
    {
        83u,
        "spore-civ-drive",
        "Spore-CivDrive",
        "codestlover",
        CAT_CIV,
        kTierGameplay,
        STAGE_CIV,
        SHIM_CIV_STAGE | SHIM_D3D9_GUARD,
        kPat_83,
        static_cast<uint8_t>(sizeof(kPat_83) / sizeof(kPat_83[0])),
        nullptr,
        0u,
        "Bridges direct WASD third-person land, sea, and air vehicle piloting inputs into host-authoritative Civilization vehicle position and shot sync."
    },
    // #84 spore-civ-challenge
    {
        84u,
        "spore-civ-challenge",
        "Spore-CivChallenge",
        "codestlover",
        CAT_CIV,
        kTierGameplay,
        STAGE_CIV,
        SHIM_CIV_STAGE,
        kPat_84,
        static_cast<uint8_t>(sizeof(kPat_84) / sizeof(kPat_84[0])),
        nullptr,
        0u,
        "Enforces symmetric hardcore Civ rules (3 turrets per city, 4 spice sources, no superweapons, gift caps) across all players via host authority."
    },
    // #85 orbitspore
    {
        85u,
        "orbitspore",
        "OrbitSpore",
        "DavoOnline Community",
        CAT_SPACE,
        kTierGameplay,
        STAGE_SPACE,
        SHIM_SPACE_STAGE,
        kPat_85,
        static_cast<uint8_t>(sizeof(kPat_85) / sizeof(kPat_85[0])),
        kLim_85,
        static_cast<uint8_t>(sizeof(kLim_85) / sizeof(kLim_85[0])),
        "Hash-locks orbital spacing, planet counts, and Space navigation tuning across peers while relaxing Space planetary scale bounds."
    },
    // #86 simply-spice
    {
        86u,
        "simply-spice",
        "Simply Spice",
        "Davo, AlastorGrey",
        CAT_SPACE,
        kTierGameplay,
        STAGE_SPACE,
        SHIM_SPACE_STAGE | SHIM_SPACE_ECONOMY,
        kPat_86,
        static_cast<uint8_t>(sizeof(kPat_86) / sizeof(kPat_86[0])),
        kLim_86,
        static_cast<uint8_t>(sizeof(kLim_86) / sizeof(kLim_86[0])),
        "Expands Space Stage spice registries to 64 distinct resource IDs so 50+ custom planet spice types replicate cleanly in trade and colony production."
    },
    // #87 no-eco-disasters
    {
        87u,
        "no-eco-disasters",
        "No Eco-Disasters",
        "ThomasMHxDeaf, DavoOnline Community",
        CAT_SPACE,
        kTierGameplay,
        STAGE_SPACE,
        SHIM_SPACE_STAGE,
        kPat_87,
        static_cast<uint8_t>(sizeof(kPat_87) / sizeof(kPat_87[0])),
        nullptr,
        0u,
        "Locks ecological collapse suppression to host Space Stage event authority so guests never spawn local ghost eco-disasters."
    },
    // #88 less-pirate-raids
    {
        88u,
        "less-pirate-raids",
        "Less Pirate Raids",
        "ThomasMHxDeaf, DavoOnline Community",
        CAT_SPACE,
        kTierGameplay,
        STAGE_SPACE,
        SHIM_SPACE_STAGE,
        kPat_88,
        static_cast<uint8_t>(sizeof(kPat_88) / sizeof(kPat_88[0])),
        nullptr,
        0u,
        "Keeps reduced Space Stage pirate raid timers host-authoritative so raid spawns remain identical across all players in the galaxy."
    },
    // #89 no-joker-badge
    {
        89u,
        "no-joker-badge",
        "No Joker Badge",
        "Davo, Spore Community",
        CAT_SPACE,
        kTierGameplay,
        STAGE_GLOBAL | STAGE_SPACE | STAGE_GA,
        SHIM_SPACE_BADGE | SHIM_NO_JOKER | SHIM_CHEAT_GUARD,
        kPat_89,
        static_cast<uint8_t>(sizeof(kPat_89) / sizeof(kPat_89[0])),
        nullptr,
        0u,
        "Synchronizes host cheat-badge policy so console commands do not asymmetrically stamp the achievement-locking Joker badge on co-op saves."
    },
    // #90 planet-buster-no-grudge
    {
        90u,
        "planet-buster-no-grudge",
        "Planet Buster No Grudge (No Galactic Code)",
        "AmyGold, Halogram",
        CAT_SPACE,
        kTierGameplay,
        STAGE_SPACE,
        SHIM_SPACE_STAGE | SHIM_SPACE_ECONOMY,
        kPat_90,
        static_cast<uint8_t>(sizeof(kPat_90) / sizeof(kPat_90[0])),
        nullptr,
        0u,
        "Applies host-authoritative Galactic Code diplomacy overrides so Planet Buster strikes and Grox alliances produce identical empire standings across peers."
    },
    // #91 faster-space-travel
    {
        91u,
        "faster-space-travel",
        "Faster Space Travel (Road Runner / Galactic Freedom)",
        "Piri, BallLightning",
        CAT_SPACE,
        kTierGameplay,
        STAGE_SPACE,
        SHIM_SPACE_STAGE,
        kPat_91,
        static_cast<uint8_t>(sizeof(kPat_91) / sizeof(kPat_91[0])),
        nullptr,
        0u,
        "Relaxes Space UFO velocity and Interstellar Drive parsec jump sanity bounds so high-speed ships and long-range warps sync without snap-back."
    },
    // #92 infinite-colony-incredi-pak
    {
        92u,
        "infinite-colony-incredi-pak",
        "Infinite Colony Incredi-Pak",
        "ThomasMHxDeaf, Nexus Community",
        CAT_SPACE,
        kTierGameplay,
        STAGE_SPACE,
        SHIM_SPACE_STAGE | SHIM_SPACE_ECONOMY,
        kPat_92,
        static_cast<uint8_t>(sizeof(kPat_92) / sizeof(kPat_92[0])),
        kLim_92,
        static_cast<uint8_t>(sizeof(kLim_92) / sizeof(kLim_92[0])),
        "Replicates energy-powered Colony Incredi-Pak deployments reliably across peers and raises per-planet colony sanity caps."
    },
    // #93 spore-change-spice
    {
        93u,
        "spore-change-spice",
        "Spore-ChangeSpice",
        "VanillaCold",
        CAT_SPACE,
        kTierGameplay,
        STAGE_SPACE,
        SHIM_CHEAT_GUARD | SHIM_SPACE_STAGE | SHIM_SPACE_ECONOMY,
        kPat_93,
        static_cast<uint8_t>(sizeof(kPat_93) / sizeof(kPat_93[0])),
        nullptr,
        0u,
        "Host-gates the changeSpice console command and replicates mutated planet spice colors across all connected Space peers."
    },
    // #94 sensible-ai-colonization
    {
        94u,
        "sensible-ai-colonization",
        "Sad's Sensible AI Colonization",
        "Sadicto",
        CAT_SPACE,
        kTierGameplay,
        STAGE_SPACE,
        SHIM_SPACE_STAGE | SHIM_SPACE_ECONOMY,
        kPat_94,
        static_cast<uint8_t>(sizeof(kPat_94) / sizeof(kPat_94[0])),
        nullptr,
        0u,
        "Keeps AI empire colonization expansion cadence and star-claiming rules host-authoritative with matching DBPF hashes across Space co-op sessions."
    },
    // #95 999-spice-storage
    {
        95u,
        "999-spice-storage",
        "999 Spice Storage (Expanded Cargo Capacity)",
        "cce, Ixosis",
        CAT_SPACE,
        kTierGameplay,
        STAGE_SPACE,
        SHIM_SPACE_ECONOMY | SHIM_SPACE_STAGE,
        kPat_95,
        static_cast<uint8_t>(sizeof(kPat_95) / sizeof(kPat_95[0])),
        nullptr,
        0u,
        "Widens Space Stage ship cargo and colony spice storage stack validation beyond vanilla 99 units so large trade hauls replicate accurately."
    },
    // #96 infinite-adventure-complexity
    {
        96u,
        "infinite-adventure-complexity",
        "Infinite Adventure Complexity",
        "emd4600, DavoOnline Community",
        CAT_GA,
        kTierGameplay,
        STAGE_EDITOR | STAGE_GA,
        SHIM_GA_STAGE | SHIM_EDITOR_VALIDATION | SHIM_EDITOR_SERIALIZE,
        kPat_96,
        static_cast<uint8_t>(sizeof(kPat_96) / sizeof(kPat_96[0])),
        kLim_96,
        static_cast<uint8_t>(sizeof(kLim_96) / sizeof(kLim_96[0])),
        "Elevates GA Adventure Editor prop complexity limits to 4096 and enables chunked large-adventure transfer between co-op hosts and guests."
    },
    // #97 adventure-slot-page-expander
    {
        97u,
        "adventure-slot-page-expander",
        "Spore-AdventureSlotPageExpander",
        "Liskomato",
        CAT_GA,
        kTierClientOnly,
        STAGE_EDITOR | STAGE_GA,
        SHIM_GA_STAGE | SHIM_D3D9_GUARD,
        kPat_97,
        static_cast<uint8_t>(sizeof(kPat_97) / sizeof(kPat_97[0])),
        nullptr,
        0u,
        "Marks the expanded Adventure Editor palette grid as client-only while keeping shared Adventure Editor prop selection indices compatible with vanilla peers."
    },
    // #98 captain-voice-diversity
    {
        98u,
        "captain-voice-diversity",
        "Spore-CaptainVoiceDiversity",
        "Liskomato",
        CAT_GA,
        kTierClientOnly,
        STAGE_EDITOR | STAGE_CIV | STAGE_SPACE | STAGE_GA,
        SHIM_GA_STAGE | SHIM_EDITOR_SERIALIZE,
        kPat_98,
        static_cast<uint8_t>(sizeof(kPat_98) / sizeof(kPat_98[0])),
        nullptr,
        0u,
        "Exempts restored sentient Captain voice selection as client-safe while preserving voice metadata keys in synced Captain and GA creations."
    },
    // #99 animation-overrider
    {
        99u,
        "animation-overrider",
        "Spore-AnimationOverrider",
        "Liskomato",
        CAT_GA,
        kTierGameplay,
        STAGE_EDITOR | STAGE_GA,
        SHIM_GA_STAGE | SHIM_CREATURE_STAGE,
        kPat_99,
        static_cast<uint8_t>(sizeof(kPat_99) / sizeof(kPat_99[0])),
        nullptr,
        0u,
        "Hooks GA custom .tlsa creature animation overrides so remote player captains and NPC actors play matching custom animation IDs in co-op."
    },
    // #100 spore-new-captain-idle-animations
    {
        100u,
        "spore-new-captain-idle-animations",
        "Spore-NewCaptainIdleAnimations",
        "Liskomato",
        CAT_GA,
        kTierClientOnly,
        STAGE_EDITOR | STAGE_GA,
        SHIM_GA_STAGE,
        kPat_100,
        static_cast<uint8_t>(sizeof(kPat_100) / sizeof(kPat_100[0])),
        nullptr,
        0u,
        "Classifies additional Captain idle animation loops as client-safe visual polish while keeping remote GA captain pose replication smooth."
    },
    // #101 sporeeat-spainter
    {
        101u,
        "sporeeat-spainter",
        "SporeEat / Spainter / No Man's Spore (0.19.429)",
        "luci the mad (xtrememoddingluciota27)",
        CAT_DISCORD_COMMUNITY,
        kTierGameplay,
        STAGE_GLOBAL | STAGE_EDITOR | STAGE_CREATURE | STAGE_SPACE | STAGE_GA,
        SHIM_SPOREEAT | SHIM_D3D9_GUARD | SHIM_EDITOR_SERIALIZE | SHIM_PART_FALLBACK | SHIM_CREATURE_STAGE | SHIM_SPACE_STAGE | SHIM_GA_STAGE | SHIM_CHEAT_GUARD | SHIM_MEM_LAA_WARN | SHIM_SAVE_STRIP,
        kPat_101,
        static_cast<uint8_t>(sizeof(kPat_101) / sizeof(kPat_101[0])),
        kLim_101,
        static_cast<uint8_t>(sizeof(kLim_101) / sizeof(kLim_101[0])),
        "Bridges SporeEat's 8x planets, terrain paint sheets, underwater/diving poses, food/build objects, and %LOCALAPPDATA%\\SporeEat saves via SDK v1.1 blobs, world files, and puppet-ext hooks."
    },
    // #102 ribosome
    {
        102u,
        "ribosome",
        "Ribosome (Luau & C Script Extender + Graphics / Flora / glTF)",
        "zillithegreat (NoahBPeterson)",
        CAT_DISCORD_COMMUNITY,
        kTierClientOnly,
        STAGE_GLOBAL | STAGE_EDITOR | STAGE_CELL | STAGE_CREATURE | STAGE_TRIBE | STAGE_CIV | STAGE_SPACE | STAGE_GA,
        SHIM_RIBOSOME | SHIM_D3D9_GUARD | SHIM_EDITOR_SERIALIZE | SHIM_PART_FALLBACK,
        kPat_102,
        static_cast<uint8_t>(sizeof(kPat_102) / sizeof(kPat_102[0])),
        nullptr,
        0u,
        "Chains D3D9 Present/Reset, FPS, borderless, and VEH handlers cleanly alongside version.dll/ribosome.dll/graphics.dll while bridging Flora Editor creations and Luau mods."
    },
    // #103 spore-molecular-stage
    {
        103u,
        "spore-molecular-stage",
        "Spore Molecular Stage + Early Cell Stage Expansion",
        "supercid87",
        CAT_DISCORD_COMMUNITY,
        kTierGameplay,
        STAGE_GLOBAL | STAGE_EDITOR | STAGE_CELL,
        SHIM_MOLECULAR | SHIM_EDITOR_SERIALIZE | SHIM_PART_FALLBACK | SHIM_SAVE_STRIP,
        kPat_103,
        static_cast<uint8_t>(sizeof(kPat_103) / sizeof(kPat_103[0])),
        nullptr,
        0u,
        "Intercepts pre-Cell Molecular and Early Cell stage transitions, custom microscopic entity spawns, and early-stage creation serialization across co-op peers."
    }
};

static_assert(sizeof(kEntries) / sizeof(kEntries[0]) == kCatalogCountC,
              "entries_c table size mismatch");

} // namespace

const ModProfile* entries_c(size_t* out_count)
{
    if (out_count)
        *out_count = kCatalogCountC;
    return kEntries;
}

} // namespace compathub
