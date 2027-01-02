// SporeCoop CompatHub - Shared F9 Option & i18n Table (Single Source of Truth)
//
// Pure C++20 portable header: shared by compathub_main.cpp (register_all_options +
// register_translations + ScModInfo::description) and host unit tests
// (tests/compathub_tests.cpp) so English strings in mod.json, runtime options, and
// Russian translations never drift.
#pragma once

#include <cstddef>
#include <cstdint>

#include "compathub_shims.h"

namespace compathub {

inline constexpr const char* kCompatHubModDescEn =
    "Bundled compatibility hub detecting 103+ verified Spore mods (including SporeEat, Ribosome, "
    "Molecular Stage, Dark Injection, SRNS, and EVP), raising cooperative limit guards, and "
    "activating zero-edit SDK v1.1 runtime shims.";

inline constexpr const char* kCompatHubModDescRu =
    "Встроенный хаб совместимости: определяет 103+ проверенных мода Spore (включая SporeEat, "
    "Ribosome, Molecular Stage, Dark Injection, SRNS и EVP), автоматически повышает кооперативные "
    "лимиты и активирует SDK v1.1 шимы без изменения файлов модов.";

struct CompatHubOptionSpec {
    const char*        key;
    uint32_t           kind;
    int32_t            default_val;
    int32_t            min_val;
    int32_t            max_val;
    bool               host_synced;
    const char*        label_en;
    const char*        label_ru;
    const char*        tooltip_en;
    const char*        tooltip_ru;
    uint32_t           choice_count;
    const char* const* choices_en;
    const char* const* choices_ru;
};

inline constexpr const char* kCheatPolicyChoicesEn[3] = {
    "Host Only",
    "Allow All",
    "Block All",
};

inline constexpr const char* kCheatPolicyChoicesRu[3] = {
    "Только хост",
    "Разрешить всем",
    "Запретить всем",
};

inline constexpr CompatHubOptionSpec kCompatHubOptionSpecs[] = {
    {
        kOptEnabled,
        SC_OPT_TOGGLE,
        1, 0, 1,
        false,
        "Enable CompatHub",
        "Включить CompatHub",
        "Master toggle for CompatHub mod detection, cooperative limit guards, and runtime shims.",
        "Главный переключатель определения модов, кооперативных лимитов и рантайм-шимов CompatHub.",
        0u, nullptr, nullptr,
    },
    {
        kOptAutoLimits,
        SC_OPT_TOGGLE,
        1, 0, 1,
        true,
        "Auto Limit Guards",
        "Авто-расширение лимитов",
        "Automatically request raised SporeCoop limits (cities, colonies, nests, pack, tribe, GA props/text, planet scale, spices) for detected mods.",
        "Автоматически запрашивать повышенные лимиты SporeCoop (города, колонии, гнезда, стая, племя, объекты и текст GA, масштаб планет, пряности) для обнаруженных модов.",
        0u, nullptr, nullptr,
    },
    {
        kOptAllowForceSave,
        SC_OPT_TOGGLE,
        1, 0, 1,
        true,
        "Allow Force-Saved Creations",
        "Разрешить Force-Save существ",
        "Allow Force-Saved, over-complexity, and unbounded-scale creations across peers with defensive bone and part fallback guards.",
        "Разрешить творения с Force Save, превышенной сложностью и снятыми лимитами масштаба между игроками с защитой скелета и подменой отсутствующих деталей.",
        0u, nullptr, nullptr,
    },
    {
        kOptAllowNoJoker,
        SC_OPT_TOGGLE,
        1, 0, 1,
        true,
        "Suppress Joker Lock",
        "Отключить блокировку Джокера",
        "Synchronize host No Joker Badge policy so approved console commands do not lock co-op achievements.",
        "Синхронизировать политику хоста No Joker Badge, чтобы разрешенные консольные команды не блокировали достижения в кооперативе.",
        0u, nullptr, nullptr,
    },
    {
        kOptCheatPolicy,
        SC_OPT_CHOICE,
        CHEAT_POLICY_HOST_ONLY, 0, 2,
        true,
        "Mod Cheat Policy",
        "Политика читов модов",
        "Control who may execute stage-mutating console cheats (such as enterEditor or changeSpice) during a co-op session.",
        "Определяет, кто может выполнять изменяющие этап консольные команды (например, enterEditor или changeSpice) во время кооперативной сессии.",
        3u, kCheatPolicyChoicesEn, kCheatPolicyChoicesRu,
    },
    {
        kOptSporeEatSpainterDds,
        SC_OPT_TOGGLE,
        1, 0, 1,
        true,
        "SporeEat Spainter DDS Sync",
        "SporeEat: синхр. Spainter DDS",
        "Synchronize SporeEat terrain paint sheets (dibujos/sheet_*.dds) via SDK v1.1 content-addressed blobs.",
        "Синхронизировать текстуры раскраски рельефа SporeEat (dibujos/sheet_*.dds) через контентно-адресуемые блобы SDK v1.1.",
        0u, nullptr, nullptr,
    },
    {
        kOptSporeEatPuppetPose,
        SC_OPT_TOGGLE,
        1, 0, 1,
        true,
        "SporeEat Pose Sync",
        "SporeEat: синхр. поз",
        "Synchronize SporeEat diving, swimming, and flight puppet poses via 20 Hz puppet-ext and pose hooks.",
        "Синхронизировать позы ныряния, плавания и полета SporeEat через 20 Гц puppet-ext и хуки поз.",
        0u, nullptr, nullptr,
    },
    {
        kOptSporeEatWorldObjs,
        SC_OPT_TOGGLE,
        1, 0, 1,
        true,
        "SporeEat World Objects Sync",
        "SporeEat: синхр. объектов мира",
        "Replicate SporeEat Build-mode props, dropped food, and custom fauna via SDK v1.1 world objects.",
        "Реплицировать объекты режима строительства, сброшенную еду и пользовательскую фауну SporeEat через мировые объекты SDK v1.1.",
        0u, nullptr, nullptr,
    },
    {
        kOptSporeEatWorldFiles,
        SC_OPT_TOGGLE,
        1, 0, 1,
        true,
        "SporeEat World Files Sync",
        "SporeEat: синхр. файлов мира",
        "Synchronize SporeEat per-world save files (saves/game_*.txt, foods_*.txt, creatures_*.txt) across peers via SDK v1.1 blobs and world files.",
        "Синхронизировать файлы сохранений мира SporeEat (saves/game_*.txt, foods_*.txt, creatures_*.txt) между игроками через блобы и мировые файлы SDK v1.1.",
        0u, nullptr, nullptr,
    },
    {
        kOptAutosaveGuard,
        SC_OPT_TOGGLE,
        1, 0, 1,
        false,
        "External Autosave Guard",
        "Защита внешних автосейвов",
        "Pause external autosavers (such as SporeAutoSave) on guests and during host world-sync or stage transitions.",
        "Приостанавливать внешние автосохранения (например, SporeAutoSave) у гостей, а также на хосте во время синхронизации мира и смены этапа.",
        0u, nullptr, nullptr,
    },
    {
        kOptLaaWarn,
        SC_OPT_TOGGLE,
        1, 0, 1,
        false,
        "4GB LAA Memory Warnings",
        "Предупреждения памяти 4GB LAA",
        "Warn when heavy texture/part/overhaul mods run without the 4GB Large Address Aware patch or when 32-bit VA runs low.",
        "Предупреждать, когда тяжелые моды текстур, деталей или переработок запущены без патча 4GB LAA или при нехватке 32-битного адресного пространства.",
        0u, nullptr, nullptr,
    },
};

inline constexpr size_t kCompatHubOptionCount =
    sizeof(kCompatHubOptionSpecs) / sizeof(kCompatHubOptionSpecs[0]);

} // namespace compathub
