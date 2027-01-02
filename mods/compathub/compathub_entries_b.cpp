// SporeCoop CompatHub - Static Mod Catalog Table (#36..#70)
//
// Pure C++20 POD static tables (zero dynamic static-init order hazards).
// Verified against the 103-mod Spore ecosystem catalog.
#include "compathub_catalog.h"

#include <cstddef>

namespace compathub {
namespace {

static constexpr const char* const kPat_36[] = {"creaturepartunlockapi", "valla_spore_creaturepartunlock", "partunlockapi", "valla_partunlock", "valla_creaturepartunlock"};
static constexpr const char* const kPat_37[] = {"playasepic", "play_as_epic", "epic_play", "epicplay", "epiccreaturestage"};
static constexpr LimitSpec kLim_37[] = {{SC_LIMIT_PACK_SIZE, 16u}};
static constexpr const char* const kPat_38[] = {"tribalvillagefreedom", "tribal_village_freedom", "tribe_freedom", "tribalfreedom", "tribal village freedom"};
static constexpr LimitSpec kLim_38[] = {{SC_LIMIT_TRIBE_POP, 24u}};
static constexpr const char* const kPat_39[] = {"challengingtribal", "challenging_tribal", "expanded_tribe_pop", "harder_tribe"};
static constexpr LimitSpec kLim_39[] = {{SC_LIMIT_TRIBE_POP, 32u}};
static constexpr const char* const kPat_40[] = {"civinsanity", "civ_insanity", "civ-insanity"};
static constexpr LimitSpec kLim_40[] = {{SC_LIMIT_CITIES, 16u}};
static constexpr const char* const kPat_41[] = {"rattlerspore", "rattler_spore", "rattler-spore", "rattler.dll"};
static constexpr LimitSpec kLim_41[] = {{SC_LIMIT_CUSTOM_SPICES, 64u}};
static constexpr const char* const kPat_42[] = {"spaceenhancement", "space_enhancement", "cherrytree_space", "sem_space", "cherrytree-2023-03-30.package"};
static constexpr const char* const kPat_43[] = {"interstellarindustries", "interstellar_industries", "interstellar_ind"};
static constexpr LimitSpec kLim_43[] = {{SC_LIMIT_CUSTOM_SPICES, 48u}};
static constexpr const char* const kPat_44[] = {"unlimitedcoloniesonplanet", "unlimited_colonies", "unlimitedcolonies", "spore-unlimitedcolonies"};
static constexpr LimitSpec kLim_44[] = {{SC_LIMIT_COLONIES, 64u}};
static constexpr const char* const kPat_45[] = {"kisutweaks", "kisu_tweaks", "infinitestaffoflife", "infinite_staff_of_life", "buystaffoflife"};
static constexpr const char* const kPat_46[] = {"groxarchetype", "grox_archetype", "groxparts", "grox_parts", "playasgrox"};
static constexpr const char* const kPat_47[] = {"worldcrafter", "project_worldcrafter", "projectworldcrafter", "psi_worldcrafter"};
static constexpr LimitSpec kLim_47[] = {{SC_LIMIT_GA_PROPS, 4096u}};
static constexpr const char* const kPat_48[] = {"adventurecheckpoints", "adventure_checkpoints", "spore-adventurecheckpoints"};
static constexpr const char* const kPat_49[] = {"always100adventurepoints", "always100points", "spore-always100"};
static constexpr const char* const kPat_50[] = {"adventuretextlimitbreak", "adventure_text_limit_break", "spore-adventuretextlimit"};
static constexpr LimitSpec kLim_50[] = {{SC_LIMIT_GA_TEXT_BYTES, 4096u}};
static constexpr const char* const kPat_51[] = {"expanded_vanila_party", "expanded_vanilla_party", "addon_evp_", "evp_v10", "evp_v9", "expandedvanillaparty", "expandedvanilaparty"};
static constexpr LimitSpec kLim_51[] = {{SC_LIMIT_CITIES, 16u}, {SC_LIMIT_COLONIES, 16u}, {SC_LIMIT_NESTS, 24u}, {SC_LIMIT_PACK_SIZE, 8u}, {SC_LIMIT_TRIBE_POP, 24u}};
static constexpr const char* const kPat_52[] = {"forgottenspore", "forgotten_spore", "2015forgotten_spore"};
static constexpr LimitSpec kLim_52[] = {{SC_LIMIT_NESTS, 24u}, {SC_LIMIT_PACK_SIZE, 12u}, {SC_LIMIT_COLONIES, 16u}};
static constexpr const char* const kPat_53[] = {"titanspore", "titan_spore", "2016titanspore"};
static constexpr LimitSpec kLim_53[] = {{SC_LIMIT_NESTS, 32u}, {SC_LIMIT_PACK_SIZE, 16u}, {SC_LIMIT_PLANET_RADIUS_SCALE, 200u}};
static constexpr const char* const kPat_54[] = {"beatuyspacestage", "beatuy_space_stage", "spore-beatuyspacestage", "beautyspacestage"};
static constexpr const char* const kPat_55[] = {"boosterpack_01", "bp1_data", "bp1_content", "creepy_and_cute", "creepyandcute"};
static constexpr const char* const kPat_56[] = {"himeric3", "himeric2", "himeric_engine", "himericengine"};
static constexpr const char* const kPat_57[] = {"project_replicant", "projectreplicant", "rigidparts", "psi-119_rigidparts"};
static constexpr const char* const kPat_58[] = {"dinosaur_parts", "dinosaurparts", "dinoparts", "tklarenb_dino"};
static constexpr const char* const kPat_59[] = {"drone_parts", "droneparts", "newdroneparts", "deoxys_drone"};
static constexpr const char* const kPat_60[] = {"dark_genetics", "darkgenetics", "zzzarenas"};
static constexpr const char* const kPat_61[] = {"delta_paints", "deltaspaints", "deltapaints"};
static constexpr const char* const kPat_62[] = {"2016_smoother", "the_smoother", "smoother_v2", "smooth_parts", "smoothparts"};
static constexpr const char* const kPat_63[] = {"revamped_cell_editor", "revampedcelleditor", "hidden_cell_parts", "hiddencellparts", "beta_cell_parts", "cell_editor_revamped", "full_cell_parts"};
static constexpr const char* const kPat_64[] = {"branching_evolution", "branchingevolution", "fe_reconstruction", "!fe_flora", "fe_floraeditor", "floraeditorrecon", "floraeditorecon"};
static constexpr const char* const kPat_65[] = {"davofloraeditor", "davo_flora", "davosflora", "38326-davoflora"};
static constexpr const char* const kPat_66[] = {"togglestacker", "toggle_stacker", "togglestacker.dll"};
static constexpr const char* const kPat_67[] = {"morebackgroundbuttons", "more_background_buttons", "morebgbuttons"};
static constexpr const char* const kPat_68[] = {"bettereditorcameraalignment", "better_editor_camera", "editorcameraalignment", "valla_editorcamerafix", "valla_editorcamfix"};
static constexpr const char* const kPat_69[] = {"building_base_rotation", "buildingbaserotation", "building_rotation", "upe_rotate_anything", "rotate_anything", "buildingrotation"};
static constexpr const char* const kPat_70[] = {"building_symmetry", "buildingsymmetry", "asymmetry_mod", "free_asymmetry", "free_rotate"};

static constexpr ModProfile kEntries[kCatalogCountB] = {
    // #36 creature-part-unlock-api
    {
        36u,
        "creature-part-unlock-api",
        "Valla's CreaturePartUnlockAPI",
        "Valla-Chan",
        CAT_CREATURE,
        kTierGameplay,
        STAGE_EDITOR | STAGE_CREATURE,
        SHIM_CREATURE_STAGE | SHIM_PART_FALLBACK | SHIM_EDITOR_SERIALIZE,
        kPat_36,
        static_cast<uint8_t>(sizeof(kPat_36) / sizeof(kPat_36[0])),
        nullptr,
        0u,
        "Synchronizes bone-pile and Alpha custom part unlocks across co-op packmates and disables fallback when all peers share Valla's custom parts."
    },
    // #37 play-as-epic
    {
        37u,
        "play-as-epic",
        "Play as Epic (Epic Creature Stage)",
        "Davo, BowTiesAreCool2",
        CAT_CREATURE,
        kTierGameplay,
        STAGE_CREATURE,
        SHIM_CREATURE_STAGE,
        kPat_37,
        static_cast<uint8_t>(sizeof(kPat_37) / sizeof(kPat_37[0])),
        kLim_37,
        static_cast<uint8_t>(sizeof(kLim_37) / sizeof(kLim_37[0])),
        "Propagates Epic player scale, 1000+ HP pools, stomp/fireball AOE combat, and raised companion limits cleanly across co-op Creature puppets."
    },
    // #38 tribal-village-freedom
    {
        38u,
        "tribal-village-freedom",
        "Tribal Village Freedom",
        "Darhagonable",
        CAT_TRIBE,
        kTierGameplay,
        STAGE_TRIBE,
        SHIM_TRIBE_STAGE,
        kPat_38,
        static_cast<uint8_t>(sizeof(kPat_38) / sizeof(kPat_38[0])),
        kLim_38,
        static_cast<uint8_t>(sizeof(kLim_38) / sizeof(kLim_38[0])),
        "Relaxes Tribal tool-shack placement spacing, village radius bounds, and hut limits in co-op Tribal validation so extra shacks replicate without rejection."
    },
    // #39 challenging-tribal-stage
    {
        39u,
        "challenging-tribal-stage",
        "Challenging Tribal Stage",
        "ReaverOfTheNight",
        CAT_TRIBE,
        kTierGameplay,
        STAGE_TRIBE,
        SHIM_TRIBE_STAGE,
        kPat_39,
        static_cast<uint8_t>(sizeof(kPat_39) / sizeof(kPat_39[0])),
        kLim_39,
        static_cast<uint8_t>(sizeof(kLim_39) / sizeof(kLim_39[0])),
        "Raises Tribal unit array caps past vanilla 12 villagers and locks food-yield, weapon power, and rival raid aggression tuning to host authority."
    },
    // #40 civ-insanity
    {
        40u,
        "civ-insanity",
        "Civ-Insanity",
        "NeDether",
        CAT_CIV,
        kTierGameplay,
        STAGE_CIV,
        SHIM_CIV_STAGE,
        kPat_40,
        static_cast<uint8_t>(sizeof(kPat_40) / sizeof(kPat_40[0])),
        kLim_40,
        static_cast<uint8_t>(sizeof(kLim_40) / sizeof(kLim_40[0])),
        "Raises Civ city caps to 16 and relaxes out-of-bounds vehicle and harvester spawn validation so large modded planet wars sync cleanly."
    },
    // #41 rattlerspore
    {
        41u,
        "rattlerspore",
        "RattlerSPORE (Mining and Industry)",
        "Supes, NeDether",
        CAT_SPACE,
        kTierGameplay,
        STAGE_SPACE,
        SHIM_SPACE_STAGE | SHIM_SPACE_ECONOMY | SHIM_SPACE_BADGE | SHIM_SAVE_STRIP,
        kPat_41,
        static_cast<uint8_t>(sizeof(kPat_41) / sizeof(kPat_41[0])),
        kLim_41,
        static_cast<uint8_t>(sizeof(kLim_41) / sizeof(kLim_41[0])),
        "Expands Space resource registries for custom drillable minerals and Fabricator crafting while guarding cStrategy save persistence and mining drill RPCs."
    },
    // #42 space-enhancement-mod
    {
        42u,
        "space-enhancement-mod",
        "Space Enhancement Mod",
        "cherrytree370",
        CAT_SPACE,
        kTierGameplay,
        STAGE_EDITOR | STAGE_SPACE,
        SHIM_SPACE_STAGE | SHIM_SPACE_ECONOMY | SHIM_EDITOR_VALIDATION,
        kPat_42,
        static_cast<uint8_t>(sizeof(kPat_42) / sizeof(kPat_42[0])),
        nullptr,
        0u,
        "Relaxed warp-distance guards accommodate 1000 pc drives while hash-locking Lv12 empire combat tiers, Staff of Death tools, and diplomacy curves."
    },
    // #43 interstellar-industries
    {
        43u,
        "interstellar-industries",
        "Interstellar Industries",
        "Rav, Jaycemonde",
        CAT_SPACE,
        kTierGameplay,
        STAGE_SPACE,
        SHIM_SPACE_STAGE | SHIM_SPACE_ECONOMY,
        kPat_43,
        static_cast<uint8_t>(sizeof(kPat_43) / sizeof(kPat_43[0])),
        kLim_43,
        static_cast<uint8_t>(sizeof(kLim_43) / sizeof(kLim_43[0])),
        "Replaces hardcoded 6-spice tables with 32-bit resource IDs so all 40 custom science and trade commodities replicate accurately in co-op trade and colonies."
    },
    // #44 unlimited-colonies-on-planet
    {
        44u,
        "unlimited-colonies-on-planet",
        "Spore-UnlimitedColoniesOnPlanet",
        "materusPL",
        CAT_SPACE,
        kTierGameplay,
        STAGE_SPACE,
        SHIM_SPACE_STAGE,
        kPat_44,
        static_cast<uint8_t>(sizeof(kPat_44) / sizeof(kPat_44[0])),
        kLim_44,
        static_cast<uint8_t>(sizeof(kLim_44) / sizeof(kLim_44[0])),
        "Elevates per-planet colony replication buffers from vanilla 3 to 64 so dense multi-colony T3 worlds replicate without packet truncation."
    },
    // #45 infinite-staff-of-life-kisutweaks
    {
        45u,
        "infinite-staff-of-life-kisutweaks",
        "Infinite Staff of Life & KisuTweaks",
        "Kisutora",
        CAT_SPACE,
        kTierGameplay,
        STAGE_SPACE,
        SHIM_SPACE_STAGE | SHIM_SPACE_ECONOMY,
        kPat_45,
        static_cast<uint8_t>(sizeof(kPat_45) / sizeof(kPat_45[0])),
        nullptr,
        0u,
        "Replicates energy-based infinite Staff of Life terraforming and rebalanced Space tool activations reliably while locking event tweaks to host authority."
    },
    // #46 grox-archetype-mod
    {
        46u,
        "grox-archetype-mod",
        "Grox Archetype Mod (with Grox Parts)",
        "Zarklord, Spore Community",
        CAT_SPACE,
        kTierGameplay,
        STAGE_EDITOR | STAGE_SPACE,
        SHIM_PART_FALLBACK | SHIM_SPACE_STAGE | SHIM_SPACE_BADGE | SHIM_EDITOR_SERIALIZE,
        kPat_46,
        static_cast<uint8_t>(sizeof(kPat_46) / sizeof(kPat_46[0])),
        nullptr,
        0u,
        "Permits T0 planet habitation validation, syncs Grox diplomatic hostility matrices and star-destroying tools, and protects Grox cybernetic parts from fallback."
    },
    // #47 project-worldcrafter
    {
        47u,
        "project-worldcrafter",
        "Project Worldcrafter",
        "MADPSI",
        CAT_GA,
        kTierGameplay,
        STAGE_EDITOR | STAGE_GA,
        SHIM_GA_STAGE | SHIM_EDITOR_VALIDATION | SHIM_EDITOR_SERIALIZE,
        kPat_47,
        static_cast<uint8_t>(sizeof(kPat_47) / sizeof(kPat_47[0])),
        kLim_47,
        static_cast<uint8_t>(sizeof(kLim_47) / sizeof(kLim_47[0])),
        "Raises Galactic Adventures placed-prop limits to 4096 and relaxes 0.001%-to-giant prop scale validation across co-op Adventure Editor and play sessions."
    },
    // #48 spore-adventure-checkpoints
    {
        48u,
        "spore-adventure-checkpoints",
        "Spore-AdventureCheckpoints",
        "Liskomato",
        CAT_GA,
        kTierGameplay,
        STAGE_GA,
        SHIM_GA_STAGE | SHIM_SAVE_STRIP,
        kPat_48,
        static_cast<uint8_t>(sizeof(kPat_48) / sizeof(kPat_48[0])),
        nullptr,
        0u,
        "Coordinates host-authoritative Act checkpoint restarts and synchronized adventure timers so guests never diverge onto a different Act after failure."
    },
    // #49 spore-always-100-adventure-points
    {
        49u,
        "spore-always-100-adventure-points",
        "Spore-Always100AdventurePoints",
        "Liskomato",
        CAT_GA,
        kTierGameplay,
        STAGE_SPACE | STAGE_GA,
        SHIM_GA_STAGE | SHIM_SPACE_BADGE,
        kPat_49,
        static_cast<uint8_t>(sizeof(kPat_49) / sizeof(kPat_49[0])),
        nullptr,
        0u,
        "Aligns Captain XP adventure completion payouts under host progression policy so all party members earn consistent 100-point rewards."
    },
    // #50 spore-adventure-text-limit-break
    {
        50u,
        "spore-adventure-text-limit-break",
        "Spore-AdventureTextLimitBreak",
        "Liskomato",
        CAT_GA,
        kTierGameplay,
        STAGE_EDITOR | STAGE_GA,
        SHIM_GA_STAGE | SHIM_EDITOR_SERIALIZE,
        kPat_50,
        static_cast<uint8_t>(sizeof(kPat_50) / sizeof(kPat_50[0])),
        kLim_50,
        static_cast<uint8_t>(sizeof(kLim_50) / sizeof(kLim_50[0])),
        "Raises GA dialogue, act description, and win/loss UTF-8 wire string ceilings from 192 bytes to 4096 bytes to prevent truncation during co-op sync."
    },
    // #51 expanded-vanilla-party
    {
        51u,
        "expanded-vanilla-party",
        "Expanded Vanilla Party (EVP v10.1)",
        "artguk",
        CAT_OVERHAUL,
        kTierGameplay,
        STAGE_GLOBAL | STAGE_EDITOR | STAGE_CELL | STAGE_CREATURE | STAGE_TRIBE | STAGE_CIV | STAGE_SPACE | STAGE_GA,
        SHIM_EDITOR_VALIDATION | SHIM_PART_FALLBACK | SHIM_CREATURE_STAGE | SHIM_TRIBE_STAGE | SHIM_CIV_STAGE | SHIM_SPACE_STAGE | SHIM_MEM_LAA_WARN,
        kPat_51,
        static_cast<uint8_t>(sizeof(kPat_51) / sizeof(kPat_51[0])),
        kLim_51,
        static_cast<uint8_t>(sizeof(kLim_51) / sizeof(kLim_51[0])),
        "Enforces identical EVP package hashes across peers, relaxes multi-stage vanilla-plus caps, and handles paired fog-fix and high-res texture addons safely."
    },
    // #52 forgottenspore
    {
        52u,
        "forgottenspore",
        "ForgottenSpore",
        "ForgottenSpore Team (DavoOnline)",
        CAT_OVERHAUL,
        kTierGameplay,
        STAGE_GLOBAL | STAGE_EDITOR | STAGE_CELL | STAGE_CREATURE | STAGE_TRIBE | STAGE_CIV | STAGE_SPACE,
        SHIM_EDITOR_VALIDATION | SHIM_PART_FALLBACK | SHIM_CREATURE_STAGE | SHIM_SPACE_STAGE | SHIM_MEM_LAA_WARN,
        kPat_52,
        static_cast<uint8_t>(sizeof(kPat_52) / sizeof(kPat_52[0])),
        kLim_52,
        static_cast<uint8_t>(sizeof(kLim_52) / sizeof(kLim_52[0])),
        "Hash-locks ForgottenSpore DBPF stage and economy overrides across peers while elevating nest/colony bounds and protecting custom unlocked parts."
    },
    // #53 titanspore
    {
        53u,
        "titanspore",
        "TitanSpore",
        "TitanSpore Team (DavoOnline Archive)",
        CAT_OVERHAUL,
        kTierGameplay,
        STAGE_GLOBAL | STAGE_EDITOR | STAGE_CREATURE | STAGE_TRIBE | STAGE_CIV | STAGE_SPACE,
        SHIM_CREATURE_STAGE | SHIM_SPACE_STAGE | SHIM_MEM_LAA_WARN | SHIM_SAVE_STRIP,
        kPat_53,
        static_cast<uint8_t>(sizeof(kPat_53) / sizeof(kPat_53[0])),
        kLim_53,
        static_cast<uint8_t>(sizeof(kLim_53) / sizeof(kLim_53[0])),
        "Elevates Creature herd, nest, and world-scale guards for TitanSpore's enlarged survival environments while enforcing strict peer DBPF parity."
    },
    // #54 spore-beatuy-space-stage
    {
        54u,
        "spore-beatuy-space-stage",
        "Spore-BeatuySpaceStage",
        "codestlover",
        CAT_SPACE,
        kTierGameplay,
        STAGE_SPACE,
        SHIM_SPACE_STAGE | SHIM_D3D9_GUARD,
        kPat_54,
        static_cast<uint8_t>(sizeof(kPat_54) / sizeof(kPat_54[0])),
        nullptr,
        0u,
        "Synchronizes Space Stage escort orders, defensive fighting Civ planets, red war skies, and Glow Generator hooks while chaining 2024 build detours safely."
    },
    // #55 creepy-and-cute
    {
        55u,
        "creepy-and-cute",
        "Creepy & Cute Parts Pack (BP1)",
        "Maxis",
        CAT_PARTS,
        kTierContentPack,
        STAGE_EDITOR | STAGE_CREATURE | STAGE_TRIBE | STAGE_CIV | STAGE_SPACE | STAGE_GA,
        SHIM_PART_FALLBACK | SHIM_EDITOR_SERIALIZE,
        kPat_55,
        static_cast<uint8_t>(sizeof(kPat_55) / sizeof(kPat_55[0])),
        nullptr,
        0u,
        "Detects official BoosterPack_01 / BP1_Data presence per peer, disabling SporeCoop's 119-part and 48-paint lookalike tables only when every peer owns the DLC."
    },
    // #56 himeric-engine
    {
        56u,
        "himeric-engine",
        "Himeric Engine",
        "Clicker95, Pluton Helleformer",
        CAT_PARTS,
        kTierContentPack,
        STAGE_EDITOR | STAGE_CREATURE | STAGE_TRIBE | STAGE_CIV | STAGE_SPACE | STAGE_GA,
        SHIM_PART_FALLBACK | SHIM_EDITOR_SERIALIZE | SHIM_MEM_LAA_WARN,
        kPat_56,
        static_cast<uint8_t>(sizeof(kPat_56) / sizeof(kPat_56[0])),
        nullptr,
        0u,
        "Preserves Himeric Engine's custom part tabs and gameplay-stat rigblocks on matching peers while applying ability-aware fallback on vanilla peers."
    },
    // #57 project-replicant
    {
        57u,
        "project-replicant",
        "Project Replicant (RigidParts)",
        "IHaveNoIdea (MADPSI)",
        CAT_PARTS,
        kTierContentPack,
        STAGE_EDITOR | STAGE_CREATURE | STAGE_TRIBE | STAGE_CIV | STAGE_SPACE | STAGE_GA,
        SHIM_PART_FALLBACK | SHIM_EDITOR_SERIALIZE | SHIM_EDITOR_VALIDATION,
        kPat_57,
        static_cast<uint8_t>(sizeof(kPat_57) / sizeof(kPat_57[0])),
        nullptr,
        0u,
        "Preserves replicated stackable creature, cell, and Grox morph variants across creation transfer and maps missing replicas cleanly to base vanilla parts."
    },
    // #58 dinosaur-parts
    {
        58u,
        "dinosaur-parts",
        "Dinosaur Parts Mod",
        "tklarenb",
        CAT_PARTS,
        kTierContentPack,
        STAGE_EDITOR | STAGE_CREATURE | STAGE_TRIBE | STAGE_CIV | STAGE_SPACE | STAGE_GA,
        SHIM_PART_FALLBACK | SHIM_EDITOR_SERIALIZE,
        kPat_58,
        static_cast<uint8_t>(sizeof(kPat_58) / sizeof(kPat_58[0])),
        nullptr,
        0u,
        "Bypasses part substitution for prehistoric dinosaur and mammal meshes when all peers share the pack and falls back safely to nearest vanilla roles otherwise."
    },
    // #59 drone-parts
    {
        59u,
        "drone-parts",
        "Drone Parts (New Drone Parts)",
        "Deoxys_0",
        CAT_PARTS,
        kTierContentPack,
        STAGE_EDITOR | STAGE_CREATURE | STAGE_TRIBE | STAGE_CIV | STAGE_SPACE | STAGE_GA,
        SHIM_PART_FALLBACK | SHIM_EDITOR_SERIALIZE | SHIM_MEM_LAA_WARN,
        kPat_59,
        static_cast<uint8_t>(sizeof(kPat_59) / sizeof(kPat_59[0])),
        nullptr,
        0u,
        "Preserves robotic specular-mapped rigblock parts on matching peers and prevents shader-missing bake faults on vanilla peers via safe fallback."
    },
    // #60 dark-genetics
    {
        60u,
        "dark-genetics",
        "Dark Genetics",
        "CamBen",
        CAT_PARTS,
        kTierContentPack,
        STAGE_EDITOR | STAGE_CREATURE | STAGE_TRIBE | STAGE_CIV | STAGE_SPACE | STAGE_GA,
        SHIM_PART_FALLBACK | SHIM_EDITOR_SERIALIZE | SHIM_CREATURE_STAGE,
        kPat_60,
        static_cast<uint8_t>(sizeof(kPat_60) / sizeof(kPat_60[0])),
        nullptr,
        0u,
        "Keeps Dark Genetics extra spines, abilities, and test-drive animations intact across matching peers while guarding creature stat parity."
    },
    // #61 deltas-paints
    {
        61u,
        "deltas-paints",
        "Delta's Paints",
        "DeltaShip",
        CAT_PARTS,
        kTierContentPack,
        STAGE_EDITOR | STAGE_CREATURE | STAGE_TRIBE | STAGE_CIV | STAGE_SPACE | STAGE_GA,
        SHIM_PART_FALLBACK | SHIM_EDITOR_SERIALIZE,
        kPat_61,
        static_cast<uint8_t>(sizeof(kPat_61) / sizeof(kPat_61[0])),
        nullptr,
        0u,
        "Preserves custom skinpaint effect IDs on matching peers and routes missing paint layers to SporeCoop's 0xFE-matched base skinpaint fallback table."
    },
    // #62 the-smoother-smooth-parts
    {
        62u,
        "the-smoother-smooth-parts",
        "The Smoother (Smooth Parts v2)",
        "rob55rod",
        CAT_PARTS,
        kTierContentPack,
        STAGE_EDITOR | STAGE_CREATURE | STAGE_TRIBE | STAGE_CIV | STAGE_SPACE | STAGE_GA,
        SHIM_PART_FALLBACK | SHIM_EDITOR_SERIALIZE,
        kPat_62,
        static_cast<uint8_t>(sizeof(kPat_62) / sizeof(kPat_62[0])),
        nullptr,
        0u,
        "Transfers smooth muscle-blending rigblocks and spine scaling attachments verbatim between matching peers while falling back cleanly on vanilla clients."
    },
    // #63 hidden-cell-parts
    {
        63u,
        "hidden-cell-parts",
        "Hidden Cell Parts (Revamped Cell Editor)",
        "fungus3, Davo",
        CAT_CELL,
        kTierContentPack,
        STAGE_EDITOR | STAGE_CELL,
        SHIM_PART_FALLBACK | SHIM_EDITOR_SERIALIZE,
        kPat_63,
        static_cast<uint8_t>(sizeof(kPat_63) / sizeof(kPat_63[0])),
        nullptr,
        0u,
        "Unlocks hidden and beta Maxis cell parts for symmetric peers while protecting asymmetric Cell Stage peers from unknown cell part bake faults."
    },
    // #64 branching-evolution
    {
        64u,
        "branching-evolution",
        "Branching Evolution (Flora Editor Reconstruction)",
        "Splitwirez, Spore Community",
        CAT_EDITOR,
        kTierContentPack,
        STAGE_EDITOR | STAGE_CREATURE | STAGE_SPACE | STAGE_GA,
        SHIM_EDITOR_VALIDATION | SHIM_EDITOR_SERIALIZE | SHIM_PART_FALLBACK,
        kPat_64,
        static_cast<uint8_t>(sizeof(kPat_64) / sizeof(kPat_64[0])),
        nullptr,
        0u,
        "Guards reconstructed Flora Editor creation validation and plant-asset serialization so custom flora creations transfer cleanly in Space and GA."
    },
    // #65 davo-flora-editor
    {
        65u,
        "davo-flora-editor",
        "Davo's Flora Editor",
        "Davo",
        CAT_EDITOR,
        kTierContentPack,
        STAGE_EDITOR | STAGE_SPACE | STAGE_GA,
        SHIM_EDITOR_VALIDATION | SHIM_EDITOR_SERIALIZE | SHIM_PART_FALLBACK,
        kPat_65,
        static_cast<uint8_t>(sizeof(kPat_65) / sizeof(kPat_65[0])),
        nullptr,
        0u,
        "Permits legacy Flora Editor plant blueprints to pass creation serialization and prevents crashes when custom flora appear in co-op adventures or planets."
    },
    // #66 togglestacker
    {
        66u,
        "togglestacker",
        "ToggleStacker",
        "DogeisCut",
        CAT_EDITOR,
        kTierClientOnly,
        STAGE_EDITOR,
        SHIM_EDITOR_SERIALIZE | SHIM_EDITOR_VALIDATION | SHIM_CHEAT_GUARD,
        kPat_66,
        static_cast<uint8_t>(sizeof(kPat_66) / sizeof(kPat_66[0])),
        nullptr,
        0u,
        "Marks the toggleable console-driven part stacker as client-only while keeping stacked creation output valid and share-safe across co-op peers."
    },
    // #67 more-background-buttons
    {
        67u,
        "more-background-buttons",
        "More Background Buttons",
        "emd4600",
        CAT_EDITOR,
        kTierClientOnly,
        STAGE_EDITOR,
        SHIM_D3D9_GUARD,
        kPat_67,
        static_cast<uint8_t>(sizeof(kPat_67) / sizeof(kPat_67[0])),
        nullptr,
        0u,
        "Exempts the expanded editor test-drive background grid layout from multiplayer mismatch checks and keeps UTFWin UI hooks conflict-free."
    },
    // #68 better-editor-camera-alignment
    {
        68u,
        "better-editor-camera-alignment",
        "Better Editor Camera Alignment",
        "Nonhuman, Valla-Chan",
        CAT_EDITOR,
        kTierClientOnly,
        STAGE_EDITOR,
        SHIM_D3D9_GUARD,
        kPat_68,
        static_cast<uint8_t>(sizeof(kPat_68) / sizeof(kPat_68[0])),
        nullptr,
        0u,
        "Treats editor pedestal camera centering overrides as strictly client-only so builders can use centered framing in any co-op lobby."
    },
    // #69 building-base-rotation
    {
        69u,
        "building-base-rotation",
        "Building Base Rotation (UPE Rotate Anything)",
        "DVD, Spore Community",
        CAT_EDITOR,
        kTierContentPack,
        STAGE_EDITOR | STAGE_CIV | STAGE_SPACE | STAGE_GA,
        SHIM_EDITOR_SERIALIZE | SHIM_EDITOR_VALIDATION,
        kPat_69,
        static_cast<uint8_t>(sizeof(kPat_69) / sizeof(kPat_69[0])),
        nullptr,
        0u,
        "Preserves arbitrary 3-axis building base and roof rotation quaternions during Civ/Space city and GA building serialization without re-clamping."
    },
    // #70 building-symmetry-asymmetry
    {
        70u,
        "building-symmetry-asymmetry",
        "Building Symmetry & Free Asymmetry Mod",
        "pacca, Spore Community",
        CAT_EDITOR,
        kTierContentPack,
        STAGE_EDITOR | STAGE_CIV | STAGE_SPACE | STAGE_GA,
        SHIM_EDITOR_SERIALIZE | SHIM_EDITOR_VALIDATION,
        kPat_70,
        static_cast<uint8_t>(sizeof(kPat_70) / sizeof(kPat_70[0])),
        nullptr,
        0u,
        "Preserves asymmetric and free-rotated building/vehicle part placements in creation transfer without triggering vanilla mirror-symmetry rejection."
    }
};

static_assert(sizeof(kEntries) / sizeof(kEntries[0]) == kCatalogCountB,
              "entries_b table size mismatch");

} // namespace

const ModProfile* entries_b(size_t* out_count)
{
    if (out_count)
        *out_count = kCatalogCountB;
    return kEntries;
}

} // namespace compathub
