# SporeCoop build (Linux host, llvm-mingw cross toolchain, 32-bit Windows targets)
# the pinned toolchain version (and its tarball's SHA-256 for CI): tools/toolchain.env (A3, BUG-1121)
include tools/toolchain.env
LLVM_MINGW ?= $(HOME)/.local/opt/llvm-mingw-$(LLVM_MINGW_VERSION)-ucrt-ubuntu-22.04-x86_64
CC  := $(LLVM_MINGW)/bin/i686-w64-mingw32-clang
CXX := $(LLVM_MINGW)/bin/i686-w64-mingw32-clang++
HOSTCXX ?= clang++

B := build
comma := ,
# A4 (BUG-1122): the code reads and writes game objects through casts at fixed offsets and SporeKit lets code go on
# after a repaired fault: no type-based aliasing assumptions, no null checks dropped after a dereference. Warnings
# are errors (the toolchain is pinned, tools/toolchain.env); printf-style functions carry format attributes (SK_PRINTF).
COMMON  := -O2 -g -fno-strict-aliasing -fno-delete-null-pointer-checks -Wall -Wimplicit-fallthrough -Werror -Wno-unused-function -Wno-missing-braces -D_WIN32_WINNT=0x0601 -DUNICODE -D_UNICODE
CFLAGS  := $(COMMON)
CXXFLAGS:= $(COMMON) -std=c++20
LDDLL   := -shared -static -Wl,--kill-at -Wl,--enable-stdcall-fixup

MINHOOK := third_party/minhook
MH_SRC  := $(MINHOOK)/src/hook.c $(MINHOOK)/src/buffer.c $(MINHOOK)/src/trampoline.c $(MINHOOK)/src/hde/hde32.c
MH_OBJ  := $(patsubst %.c,$(B)/obj/%.o,$(MH_SRC))

KIT_SRC := $(wildcard sporekit/*.cpp)
KIT_OBJ := $(patsubst %.cpp,$(B)/obj/%.o,$(KIT_SRC))

COOP_SRC := $(wildcard mods/coop/*.cpp) $(wildcard mods/coop/net/*.cpp) $(wildcard updater/*.cpp)
COOP_OBJ := $(patsubst %.cpp,$(B)/obj/%.o,$(COOP_SRC))

.PHONY: test-win test-asan test-tsan all loader sporekit coop res setup examples compathub clean test sanitizer-probe
all: loader sporekit coop res setup examples compathub $(B)/test/rtsshooks.dll

# game resources (icons, Sporepedia Shared Creations tab, ...) for SporeCoop: Data/SporeCoop.package
UI_PNG := $(wildcard data/ui/*.png)
res: $(B)/SporeCoop.package
$(B)/SporeCoop.package: tools/mkpackage.py tools/gen_library_res.py $(UI_PNG)
	@mkdir -p $(B)/libres
	python3 tools/gen_library_res.py $(B)/libres
	python3 tools/mkpackage.py $@ \
		$(foreach f,$(UI_PNG),sporecoop!$(basename $(notdir $(f))).png=$(f)) \
		0x02FABF01!0xA7C9F2B2.0x02FAC0B6=$(B)/libres/library.locale \
		0x06B38241!0x11C77D4C.prop=$(B)/libres/category.prop \
		0x4E5892EB!0x0BA43291.prop=$(B)/libres/item.prop

# tests: a do-nothing DLL under another program's name (BUG-0782, coop_rtss_note.py)
$(B)/test/rtsshooks.dll: tests/dll/stand_in.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -shared -o $@ $<

loader: $(B)/steam_api.dll
sporekit: $(B)/sporekit.dll
coop: $(B)/coop.dll

$(B)/steam_api.dll: loader/loader.c loader/steam_api.def updater/pending.h $(B)/obj/loader/loader_rc.o
	@mkdir -p $(B)
	$(CC) $(CFLAGS) -shared -o $@ loader/loader.c loader/steam_api.def $(B)/obj/loader/loader_rc.o -Wl,--kill-at

# BUG-0784: a VERSIONINFO resource in every binary (installer/version.rc), its version from
# COOP_VERSION: build/version.h is rewritten only when the version changes
WINDRES := $(LLVM_MINGW)/bin/i686-w64-mingw32-windres
COOP_VERSION = $(shell sed -n 's/^\#define COOP_VERSION "\(.*\)"/\1/p' mods/coop/coop.cpp)
VER_NUM = $(shell echo "$(COOP_VERSION)" | awk -F. '{printf "%d,%d,%d,%d", $$1, $$2, $$3, $$4}')
_VER_H_CUR := $(if $(wildcard $(B)/version.h),$(shell sed -n 's/^\#define SC_VER_STR "\(.*\)"/\1/p' "$(B)/version.h"),)
ifneq ($(_VER_H_CUR),$(COOP_VERSION))
.PHONY: $(B)/version.h
endif
$(B)/version.h: mods/coop/coop.cpp
	@mkdir -p $(B)
	@printf '#define SC_VER_NUM %s\n#define SC_VER_STR "%s"\n' "$(VER_NUM)" "$(COOP_VERSION)" > $@.tmp
	@if cmp -s $@.tmp $@; then rm -f $@.tmp; else mv -f $@.tmp $@; echo "version.h: $(COOP_VERSION) ($(VER_NUM))"; fi
$(B)/obj/%_rc.o: %.rc installer/version.rc $(B)/version.h
	@mkdir -p $(dir $@)
	$(WINDRES) -i $< -o $@ -I$(B) -Iinstaller

$(B)/obj/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -I$(MINHOOK)/include -c $< -o $@ -MMD -MP

$(B)/obj/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -I$(MINHOOK)/include -Isdk/include -c $< -o $@ -MMD -MP

$(B)/sporekit.dll: $(KIT_OBJ) $(MH_OBJ) $(B)/obj/sporekit/sporekit_rc.o
	$(CXX) $(LDDLL) -o $@ $^ -lws2_32 -luser32 -lshell32 -ladvapi32 -ld3d9 -Wl,--out-implib,$(B)/libsporekit.a

# session_glue.cpp and modsdk.cpp take COOP_VERSION from build/version.h (it is defined in coop.cpp, where the tools read it)
$(B)/obj/mods/coop/session_glue.o: $(B)/version.h
$(B)/obj/mods/coop/session_glue.o: CXXFLAGS += -I$(B)
$(B)/obj/mods/coop/modsdk.o: $(B)/version.h
$(B)/obj/mods/coop/modsdk.o: CXXFLAGS += -I$(B)

$(B)/coop.dll: $(COOP_OBJ) $(B)/obj/mods/coop/coop_rc.o
	$(CXX) $(LDDLL) -o $@ $^ -lws2_32 -luser32 -liphlpapi -lwinhttp -lshell32

examples: $(B)/examples/hello_coop_mod.dll
$(B)/examples/hello_coop_mod.dll: sdk/examples/hello_coop_mod/hello_coop_mod.cpp sdk/include/sporecoop_mod_sdk.h sdk/include/sporecoop_mod.hpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -Isdk/include $(LDDLL) -o $@ $<

# Bundled SporeCoop CompatHub standalone SDK v1.1 DLL (zero dependency on coop.dll)
COMPATHUB_SRC := \
	mods/compathub/compathub_catalog.cpp \
	mods/compathub/compathub_entries_a.cpp \
	mods/compathub/compathub_entries_b.cpp \
	mods/compathub/compathub_entries_c.cpp \
	mods/compathub/compathub_shim_sporeeat.cpp \
	mods/compathub/compathub_shim_editor.cpp \
	mods/compathub/compathub_shim_stages.cpp \
	mods/compathub/compathub_shim_d3d_sys.cpp \
	mods/compathub/compathub_main.cpp
COMPATHUB_OBJ := $(patsubst %.cpp,$(B)/obj/%.o,$(COMPATHUB_SRC))
COMPATHUB_DIR := $(B)/coop_mods/sporecoop.compathub
compathub: $(COMPATHUB_DIR)/compathub.dll $(COMPATHUB_DIR)/mod.json
$(B)/obj/mods/compathub/%.o: mods/compathub/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -Wextra -Isdk/include -Imods/compathub -c $< -o $@ -MMD -MP
$(B)/obj/mods/compathub/compathub_rc.o: mods/compathub/compathub_rc.rc installer/version.rc $(B)/version.h
	@mkdir -p $(dir $@)
	$(WINDRES) -i $< -o $@ -I$(B) -Iinstaller
$(COMPATHUB_DIR)/compathub.dll: $(COMPATHUB_OBJ) $(B)/obj/mods/compathub/compathub_rc.o
	@mkdir -p $(dir $@)
	$(CXX) $(LDDLL) -o $@ $^ -lshell32
$(COMPATHUB_DIR)/mod.json: mods/compathub/mod.json
	@mkdir -p $(dir $@)
	cp $< $@

# SporeCoopSetup.exe: install / update / uninstall (installer/, updater/)
SETUP_SRC := installer/setup.cpp installer/install.cpp updater/winupdate.cpp updater/pack.cpp updater/sha256.cpp
SETUP_OBJ := $(patsubst %.cpp,$(B)/obj/setup/%.o,$(SETUP_SRC))
SETUP_VERSION ?= $(COOP_VERSION)
SETUP_VER_FILE := $(B)/obj/setup/.version
_SETUP_VER_CUR := $(if $(wildcard $(SETUP_VER_FILE)),$(shell cat "$(SETUP_VER_FILE)"),)
ifneq ($(_SETUP_VER_CUR),$(SETUP_VERSION))
.PHONY: $(SETUP_VER_FILE)
endif
$(SETUP_VER_FILE):
	@mkdir -p $(dir $@)
	@printf '%s\n' '$(SETUP_VERSION)' > $@.tmp && mv -f $@.tmp $@
setup: $(B)/SporeCoopSetup.exe
$(B)/setup.ico: data/ui/coop_icon.png tools/make_ico.py
	@mkdir -p $(B)
	python3 tools/make_ico.py $< $@
# the manifest's assemblyIdentity version is COOP_VERSION too (BUG-0784; it was 1.0.0.0)
$(B)/setup.manifest: installer/setup.manifest $(B)/version.h
	@mkdir -p $(B)
	sed 's/name="SporeCoop.Setup" version="[0-9.]*"/name="SporeCoop.Setup" version="$(subst $(comma),.,$(VER_NUM))"/' $< > $@.tmp
	grep -q 'version="$(subst $(comma),.,$(VER_NUM))"' $@.tmp
	mv -f $@.tmp $@
$(B)/obj/installer/setup_rc.o: installer/setup.rc installer/version.rc $(B)/setup.manifest $(B)/setup.ico $(B)/version.h
	@mkdir -p $(dir $@)
	$(WINDRES) -i installer/setup.rc -o $@ -I$(B) -Iinstaller
$(B)/obj/setup/%.o: %.cpp $(SETUP_VER_FILE)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -Isdk/include -DSETUP_VERSION='"$(SETUP_VERSION)"' -c $< -o $@ -MMD -MP
$(B)/SporeCoopSetup.exe: $(SETUP_OBJ) $(B)/obj/installer/setup_rc.o
	@mkdir -p $(B)
	$(CXX) $(CXXFLAGS) -municode -mwindows -static -o $@ $^ \
		-lwinhttp -lcomctl32 -lshell32 -lole32 -ladvapi32 -luser32 -lgdi32

# The sanitizer builds need the compiler's runtimes: one probe (a stamp per HOSTCXX) says what is
# missing before any test runs (BUG-0252). SKIP_SANITIZERS=1: a local machine skips them on purpose,
# loudly; refused in CI (GitHub sets CI=true).
SAN_STAMP := $(B)/host/sanitizer-probe.$(subst /,_,$(HOSTCXX)).ok
ifeq ($(SKIP_SANITIZERS),1)
ifneq ($(CI),)
$(error SKIP_SANITIZERS=1 is not allowed in CI: the sanitizer tests must run there)
endif
SAN :=
TSAN_RUN :=
else
SAN := -fsanitize=address,undefined -fno-sanitize-recover=undefined
TSAN_RUN = $(if $(shell grep -s setarch $(SAN_STAMP)),setarch $(shell uname -m) -R )
endif

sanitizer-probe:
ifneq ($(SKIP_SANITIZERS),1)
	@test -f $(SAN_STAMP) || tools/sanitizer_probe.sh "$(HOSTCXX)" $(B)/host $(SAN_STAMP)
endif

# native Linux unit tests for portable netcode. The parts below are independent and mostly wait (sessions over
# localhost UDP, the lab self-test's fake runs): `make test` runs them at once (TEST_JOBS, output per part as it ends;
# docs/06-testing.md#testing-lab-speed). `make test TEST_JOBS=1` runs them one after the other.
TEST_JOBS ?= 8
NET_SHARDS ?= 8
UNIT_PARTS := unit-net unit-lab unit-cpp unit-lint unit-tools unit-symbols unit-verdict
ifneq ($(SKIP_SANITIZERS),1)
UNIT_PARTS += test-asan test-tsan unit-fuzz
endif
.PHONY: $(UNIT_PARTS) unit-parts
test: sanitizer-probe
	@mkdir -p $(B)/host
ifeq ($(SKIP_SANITIZERS),1)
	@echo "WARNING: SKIP_SANITIZERS=1: the ASan/UBSan/TSan tests are NOT RUN"
endif
	@$(MAKE) --no-print-directory -j$(TEST_JOBS) -Otarget unit-parts
ifeq ($(SKIP_SANITIZERS),1)
	@echo "WARNING: SANITIZER TESTS NOT RUN (SKIP_SANITIZERS=1)"
endif
	@echo "make test: all parts passed ($(UNIT_PARTS))"

unit-parts: $(UNIT_PARTS)

# Separate host test build directories per instrumentation mode + compiler/flags stamp (BUG-1993):
# switching between SKIP_SANITIZERS=1 and normal builds, or upgrading HOSTCXX, never reuses stale binaries.
HOST_REGULAR := $(B)/host/regular
HOST_ASAN    := $(B)/host/asan-ubsan
HOST_TSAN    := $(B)/host/tsan
HOST_UNIT_DIR := $(if $(filter 1,$(SKIP_SANITIZERS)),$(HOST_REGULAR),$(HOST_ASAN))
HOSTCXX_VER  := $(shell $(HOSTCXX) --version 2>/dev/null | head -1)
HOST_CFG_SIG_RAW := $(HOSTCXX)|$(HOSTCXX_VER)|$(SAN)
HOST_CFG_SIG := $(subst ','\'',$(HOST_CFG_SIG_RAW))
HOST_CFG_STAMP := $(HOST_UNIT_DIR)/.build_cfg
_HOST_CFG_CUR := $(if $(wildcard $(HOST_CFG_STAMP)),$(shell cat "$(HOST_CFG_STAMP)"),)
ifneq ($(filter clean,$(MAKECMDGOALS)),)
.PHONY: $(HOST_CFG_STAMP)
else ifneq ($(_HOST_CFG_CUR),$(HOST_CFG_SIG_RAW))
.PHONY: $(HOST_CFG_STAMP)
endif
$(HOST_CFG_STAMP):
	@mkdir -p $(dir $@)
	@printf '%s\n' '$(HOST_CFG_SIG)' > $@.tmp && mv -f $@.tmp $@

unit-net:
	@mkdir -p $(HOST_REGULAR)
	$(HOSTCXX) -std=c++20 -O1 -g -Wall -Imods/coop -o $(HOST_REGULAR)/net_tests mods/coop/net/*.cpp updater/pack.cpp updater/sha256.cpp tests/net_tests.cpp
	python3 tools/tests/net_runner_selftest.py $(HOST_REGULAR)/net_tests
	python3 tools/tests/shards.py $(NET_SHARDS) $(HOST_REGULAR)/net_tests
	python3 tools/tests/fakepeer_check.py $(HOST_REGULAR)/net_tests

unit-lab:
	python3 tools/tests/lab_selftest.py
	python3 tools/tests/gates_selftest.py
	python3 tools/tests/walk_selftest.py
	python3 tools/tests/savekeys_selftest.py
	python3 tools/tests/dash_selftest.py
	python3 tools/tests/labstart_selftest.py

# the lab's verdicts, reasons, flaky ledger, repeat rule and impact selection (0.7.15 A6-A8, A15, D5): its own part (its
# fake lab runs wait ~40 s, beside unit-lab's)
unit-verdict:
	python3 tools/tests/labverdict_selftest.py

unit-fuzz: sanitizer-probe
	@mkdir -p $(HOST_ASAN)
	$(HOSTCXX) -std=c++20 -O1 -g -Wall -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer -Imods/coop -o $(HOST_ASAN)/fuzz_decoders mods/coop/net/*.cpp updater/pack.cpp updater/sha256.cpp tests/fuzz_decoders.cpp
	ASAN_OPTIONS=detect_leaks=0 UBSAN_OPTIONS=halt_on_error=1 $(HOST_ASAN)/fuzz_decoders

# Incremental, parallel C++ host unit tests: each binary compiles with -MMD -MP only when its sources/headers or
# compiler/flags stamp ($(HOST_CFG_STAMP)) change, isolated into $(HOST_UNIT_DIR) (regular vs asan-ubsan).
UNIT_CPP_SIMPLE := validate_tests cell_tests cell_rivals_tests npc_tests social_tests space_tests civ_tests store_tests \
	species_tests core_tests dna_tests own_progress_tests revive_tests party_tests display_fov_tests adventure_tests rivals_tests \
	adv_editor_tests creature_rivals_tests civ_rivals_tests space_rivals_tests history_rivals_tests \
	editor_depth_tests library_tests tribe_tests tribe_rivals_tests wire_tests text_tests \
	wire_golden_tests i18n_golden_tests rivals_equivalence_tests pump_tests ui_input_tests ui_mods_layout_tests
UNIT_CPP_BINS := $(addprefix $(HOST_UNIT_DIR)/,$(UNIT_CPP_SIMPLE)) \
	$(HOST_UNIT_DIR)/path_mask_tests $(HOST_UNIT_DIR)/jpeg_tests $(HOST_UNIT_DIR)/fixes_tests $(HOST_UNIT_DIR)/readable_cache_tests \
	$(HOST_UNIT_DIR)/sim_chaos_tests $(HOST_UNIT_DIR)/infra_crypto_equivalence_tests \
	$(HOST_UNIT_DIR)/modsdk_abi_tests $(HOST_UNIT_DIR)/modsdk_core_tests $(HOST_UNIT_DIR)/compathub_tests
UNIT_CPP_SIMPLE_OBJ := $(patsubst %,$(HOST_UNIT_DIR)/obj/tests/%.o,$(UNIT_CPP_SIMPLE))
UNIT_I18N_OBJ := $(HOST_UNIT_DIR)/obj/mods/coop/i18n.o
UNIT_CPP_DEPS := $(addsuffix .d,$(HOST_UNIT_DIR)/path_mask_tests $(HOST_UNIT_DIR)/readable_cache_tests) \
	$(UNIT_CPP_SIMPLE_OBJ:.o=.d) $(UNIT_I18N_OBJ:.o=.d)

$(addprefix $(HOST_UNIT_DIR)/,$(UNIT_CPP_SIMPLE)): $(HOST_UNIT_DIR)/%: $(HOST_UNIT_DIR)/obj/tests/%.o $(UNIT_I18N_OBJ) | $(HOST_UNIT_DIR)
	$(HOSTCXX) -std=c++20 -O1 -g -Wall $(SAN) -o $@ $(HOST_UNIT_DIR)/obj/tests/$*.o $(UNIT_I18N_OBJ)

$(HOST_UNIT_DIR)/path_mask_tests: tests/path_mask_tests.cpp $(HOST_CFG_STAMP) | $(HOST_UNIT_DIR)
	$(HOSTCXX) -std=c++20 -O1 -g -Wall $(SAN) -MMD -MP -MF $@.d -o $@ $<

$(HOST_UNIT_DIR)/obj/%.o: %.cpp $(HOST_CFG_STAMP)
	@mkdir -p $(dir $@)
	$(HOSTCXX) -std=c++20 -O1 -g -Wall $(SAN) -Imods/coop -Isdk/include -Imods/compathub -c $< -o $@ -MMD -MP

JPEG_TEST_OBJ := $(patsubst %.cpp,$(HOST_UNIT_DIR)/obj/%.o,tests/jpeg_tests.cpp sporekit/jpeg.cpp)
FIXES_TEST_OBJ := $(patsubst %.cpp,$(HOST_UNIT_DIR)/obj/%.o,tests/fixes_tests.cpp mods/coop/fixes.cpp)
SIM_CHAOS_OBJ := $(patsubst %.cpp,$(HOST_UNIT_DIR)/obj/%.o,tests/sim_chaos_tests.cpp $(wildcard mods/coop/net/*.cpp) updater/sha256.cpp)
INFRA_CRYPTO_OBJ := $(patsubst %.cpp,$(HOST_UNIT_DIR)/obj/%.o,tests/infra_crypto_equivalence_tests.cpp mods/coop/net/crc32.cpp updater/sha256.cpp)
MODSDK_ABI_OBJ := $(patsubst %.cpp,$(HOST_UNIT_DIR)/obj/%.o,tests/modsdk_abi_tests.cpp mods/coop/modsdk_hooks.cpp)
MODSDK_CORE_OBJ := $(patsubst %.cpp,$(HOST_UNIT_DIR)/obj/%.o,tests/modsdk_core_tests.cpp mods/coop/modsdk_types.cpp mods/coop/net/dbpf.cpp mods/coop/net/crc32.cpp)
COMPATHUB_TEST_OBJ := $(patsubst %.cpp,$(HOST_UNIT_DIR)/obj/%.o,tests/compathub_tests.cpp mods/compathub/compathub_catalog.cpp mods/compathub/compathub_entries_a.cpp mods/compathub/compathub_entries_b.cpp mods/compathub/compathub_entries_c.cpp mods/compathub/compathub_shim_editor.cpp mods/compathub/compathub_shim_stages.cpp)
HOST_UNIT_MULTI_OBJ := $(sort $(JPEG_TEST_OBJ) $(FIXES_TEST_OBJ) $(SIM_CHAOS_OBJ) $(INFRA_CRYPTO_OBJ) $(MODSDK_ABI_OBJ) $(MODSDK_CORE_OBJ) $(COMPATHUB_TEST_OBJ))

$(HOST_UNIT_DIR)/jpeg_tests: $(JPEG_TEST_OBJ) | $(HOST_UNIT_DIR)
	$(HOSTCXX) -std=c++20 -O1 -g -Wall $(SAN) -o $@ $(JPEG_TEST_OBJ)

$(HOST_UNIT_DIR)/fixes_tests: $(FIXES_TEST_OBJ) | $(HOST_UNIT_DIR)
	$(HOSTCXX) -std=c++20 -O1 -g -Wall $(SAN) -o $@ $(FIXES_TEST_OBJ)

$(HOST_UNIT_DIR)/readable_cache_tests: tests/readable_cache_tests.cpp $(HOST_CFG_STAMP) | $(HOST_UNIT_DIR)
	$(HOSTCXX) -std=c++20 -O1 -g -Wall $(SAN) -Isdk/include -MMD -MP -MF $@.d -o $@ $<

$(HOST_UNIT_DIR)/sim_chaos_tests: $(SIM_CHAOS_OBJ) | $(HOST_UNIT_DIR)
	$(HOSTCXX) -std=c++20 -O1 -g -Wall $(SAN) -o $@ $(SIM_CHAOS_OBJ)

$(HOST_UNIT_DIR)/infra_crypto_equivalence_tests: $(INFRA_CRYPTO_OBJ) | $(HOST_UNIT_DIR)
	$(HOSTCXX) -std=c++20 -O1 -g -Wall $(SAN) -o $@ $(INFRA_CRYPTO_OBJ)

$(HOST_UNIT_DIR)/modsdk_abi_tests: $(MODSDK_ABI_OBJ) | $(HOST_UNIT_DIR)
	$(HOSTCXX) -std=c++20 -O1 -g -Wall $(SAN) -o $@ $(MODSDK_ABI_OBJ)

$(HOST_UNIT_DIR)/modsdk_core_tests: $(MODSDK_CORE_OBJ) | $(HOST_UNIT_DIR)
	$(HOSTCXX) -std=c++20 -O1 -g -Wall $(SAN) -o $@ $(MODSDK_CORE_OBJ)

$(HOST_UNIT_DIR)/compathub_tests: $(COMPATHUB_TEST_OBJ) | $(HOST_UNIT_DIR)
	$(HOSTCXX) -std=c++20 -O1 -g -Wall $(SAN) -o $@ $(COMPATHUB_TEST_OBJ)

$(HOST_UNIT_DIR):
	@mkdir -p $(HOST_UNIT_DIR)/jpeg

unit-cpp: sanitizer-probe $(UNIT_CPP_BINS)
	@mkdir -p $(HOST_UNIT_DIR)/jpeg
	@for t in $(UNIT_CPP_SIMPLE); do $(HOST_UNIT_DIR)/$$t || exit 1; done
	$(HOST_UNIT_DIR)/path_mask_tests
	@! $(HOST_UNIT_DIR)/path_mask_tests --old > $(HOST_UNIT_DIR)/path_mask_tests_old.txt || { echo "path_mask_tests --old must fail (BUG-1124)"; exit 1; }
	$(HOST_UNIT_DIR)/jpeg_tests $(HOST_UNIT_DIR)/jpeg
	python3 tools/tests/jpeg_check.py $(HOST_UNIT_DIR)/jpeg
	$(HOST_UNIT_DIR)/fixes_tests $(wildcard mods/coop/*.cpp mods/coop/*.h mods/coop/net/*.cpp mods/coop/net/*.h updater/*.cpp updater/*.h)
	$(HOST_UNIT_DIR)/readable_cache_tests
	ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 $(HOST_UNIT_DIR)/sim_chaos_tests
	ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 $(HOST_UNIT_DIR)/infra_crypto_equivalence_tests
	ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 $(HOST_UNIT_DIR)/modsdk_abi_tests
	ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 $(HOST_UNIT_DIR)/modsdk_core_tests
	ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 $(HOST_UNIT_DIR)/compathub_tests

unit-lint:
	@mkdir -p $(B)/host
	python3 tools/re_lint.py
	python3 tools/docs_lint.py
	python3 tools/glyph_lint.py
	python3 tools/static_guard_lint.py
	python3 tools/static_guard_lint.py --self-test
	python3 tools/tickets.py check
	python3 tools/ci_lint.py
	python3 tools/ratchet_lint.py
	python3 tools/conflict_lint.py
	python3 tools/ratchet_lint.py --self-test
	python3 tools/fix_retire.py check
	python3 tools/fix_retire.py check --self-test
	python3 tools/msg_manifest.py check
	python3 tools/msg_manifest.py --self-test > $(B)/host/msg_manifest_selftest.txt || { cat $(B)/host/msg_manifest_selftest.txt; exit 1; }
	python3 tools/mod_validate.py --self-test
	python3 tools/mod_validate.py sdk/examples/hello_coop_mod/mod.json
	python3 tools/mod_validate.py mods/compathub/mod.json
	python3 tools/labimpact.py --check

unit-tools:
	python3 tools/tests/tools_selftest.py
	python3 tools/tests/visual_selftest.py
	python3 tools/tests/state_fields_check.py
	python3 tools/tests/test_lint.py
	python3 tools/tests/harness_selftest.py
	python3 tools/tests/mcp_selftest.py
	python3 tools/tests/binary_truth_check.py
	python3 tools/tests/i18n_audit_check.py --verify
	python3 tools/refactor_oracle.py --verify
	python3 tools/refactor_oracle.py --self-test
	python3 tools/dep_cycles.py --self-test

# B5 (BUG-1123): crash_triage.py symbolises coop.dll / sporekit.dll frames with the debug symbols of the
# report's version (symbols_pack.sh of the local build, a fake gh for the download; no network)
unit-symbols: $(B)/coop.dll $(B)/sporekit.dll $(B)/steam_api.dll
	python3 tools/tests/triage_symbols_check.py $(B) $(LLVM_MINGW)
	python3 tools/dep_cycles.py --obj-dir $(B)/obj/mods/coop --nm $(LLVM_MINGW)/bin/llvm-nm \
		--forbid-net-out \
		--forbid store.cpp:world.cpp \
		--forbid creations.cpp:species_line.cpp \
		--forbid space_map.cpp:spacecoop.cpp \
		--forbid adventure.cpp:mirror_fx.cpp \
		--forbid modes.cpp:cellsync.cpp \
		--forbid game.cpp:puppets.cpp \
		--forbid space_allies.cpp:space_contracts.cpp \
		--forbid world.cpp:civ_rivals.cpp

# the same unit tests under AddressSanitizer: a freed object used later fails here (BUG-0029)
# Positive and --nofix shards halt on UB via UBSAN_OPTIONS=halt_on_error=1; --old-dbbf intentionally
# runs without halt_on_error so the pointer wrap reaches the OOB read and is reported by AddressSanitizer.
test-asan: sanitizer-probe
	@mkdir -p $(HOST_ASAN)
	$(HOSTCXX) -std=c++20 -O1 -g -Wall -fsanitize=address,undefined -fno-omit-frame-pointer -Imods/coop -o $(HOST_ASAN)/net_tests_asan mods/coop/net/*.cpp updater/pack.cpp updater/sha256.cpp tests/net_tests.cpp
	ASAN_OPTIONS=detect_leaks=0 UBSAN_OPTIONS=halt_on_error=1 python3 tools/tests/shards.py $(NET_SHARDS) $(HOST_ASAN)/net_tests_asan
	@# --nofix: every fix test runs to the end and fails (BUG-0214: it used to abort at test_dbbf_wrap); every shard
	@# must reach its end, the FAILs counted over all of them
	@ASAN_OPTIONS=detect_leaks=0 UBSAN_OPTIONS=halt_on_error=1 python3 tools/tests/shards.py $(NET_SHARDS) \
	  $(HOST_ASAN)/net_tests_asan --nofix --expect-fail --out $(HOST_ASAN)/net_tests_nofix.txt \
	  || { echo "net_tests_asan --nofix: expected FAILs to the end"; exit 1; }
	@# the decoder bounds fixes' off side reads out of bounds: ASan must stop it (BUG-0208, BUG-0047)
	@! ASAN_OPTIONS=detect_leaks=0 $(HOST_ASAN)/net_tests_asan --old-dbbf > $(HOST_ASAN)/net_tests_old_dbbf.txt 2>&1 \
	  && grep -q 'AddressSanitizer' $(HOST_ASAN)/net_tests_old_dbbf.txt || { echo "net_tests_asan --old-dbbf: ASan did not report"; exit 1; }
	@! ASAN_OPTIONS=detect_leaks=0 $(HOST_ASAN)/net_tests_asan --old-refpack > $(HOST_ASAN)/net_tests_old_refpack.txt 2>&1 \
	  && grep -q 'AddressSanitizer' $(HOST_ASAN)/net_tests_old_refpack.txt || { echo "net_tests_asan --old-refpack: ASan did not report"; exit 1; }
	@echo "net_tests_asan: --nofix ran to the end, --old-dbbf and --old-refpack died under ASan"

# the setup's shared release state under ThreadSanitizer (BUG-0077; `release_tsan --old` must fail)
test-tsan: sanitizer-probe
	@mkdir -p $(HOST_TSAN)
	$(HOSTCXX) -std=c++20 -O1 -g -Wall -fsanitize=thread -o $(HOST_TSAN)/release_tsan tests/release_tsan.cpp updater/pack.cpp updater/sha256.cpp
	TSAN_OPTIONS=halt_on_error=1 $(TSAN_RUN)$(HOST_TSAN)/release_tsan
	$(HOSTCXX) -std=c++20 -O1 -g -Wall -fsanitize=thread -Imods/coop -o $(HOST_TSAN)/core_tests_tsan tests/core_tests.cpp mods/coop/i18n.cpp
	TSAN_OPTIONS=halt_on_error=1 $(TSAN_RUN)$(HOST_TSAN)/core_tests_tsan
	$(HOSTCXX) -std=c++20 -O1 -g -Wall -fsanitize=thread -Imods/coop -o $(HOST_TSAN)/net_tests_tsan mods/coop/net/*.cpp updater/pack.cpp updater/sha256.cpp tests/net_tests.cpp
	TSAN_OPTIONS=halt_on_error=1 python3 tools/tests/shards.py $(NET_SHARDS) $(TSAN_RUN)$(HOST_TSAN)/net_tests_tsan
	@! TSAN_OPTIONS=halt_on_error=1 $(TSAN_RUN)$(HOST_TSAN)/release_tsan --old-merge > $(HOST_TSAN)/release_tsan_old_merge.txt 2>&1 \
	  || { cat $(HOST_TSAN)/release_tsan_old_merge.txt; echo "release_tsan --old-merge must fail (BUG-0244)"; exit 1; }

# Windows-side unit tests (file handling of the updater and of received worlds), run under Wine in
# a lane's bottle by tools/tests/win_unit.py (lab test win_unit)
WIN_TEST_SRC := tests/win_tests.cpp installer/install.cpp mods/coop/slotfs.cpp updater/winupdate.cpp updater/pack.cpp updater/sha256.cpp sporekit/inifile.cpp
WIN_TEST_OBJ := $(patsubst %.cpp,$(B)/obj/win_tests/%.o,$(WIN_TEST_SRC))
$(B)/obj/win_tests/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -I$(MINHOOK)/include -Isdk/include -c $< -o $@ -MMD -MP
test-win: $(B)/win_tests.exe $(B)/SporeCoopSetup.exe
$(B)/win_tests.exe: $(WIN_TEST_OBJ)
	@mkdir -p $(B)
	$(CXX) $(CXXFLAGS) -static -o $@ $^ -lwinhttp -lws2_32

clean:
	rm -rf $(B)

# A2 (BUG-1120): the release build of HEAD as CI makes it (a git archive copy, CI's Python and toolchain,
# every step of the tag workflow that runs locally); before every tag: docs/10-dev-pipeline.md#pipeline-release-dry
.PHONY: release-dry
release-dry:
	tools/release_dry.sh

# C6 (NET-10, BUG-1133): tests/fuzz_decoders.cpp as a libFuzzer target (clang): coverage-guided, every decoder of the
# protocol and of mods/coop/wire, under ASan + UBSan. Not part of `make test` (that runs the fixed-seed build); CI runs it
# on every push for FUZZ_SECONDS and weekly for longer (.github/workflows/fuzz.yml). Corpus: $(B)/host/fuzz-corpus (kept
# between local runs; CI starts empty). A finding is a crash-* file in $(B)/host: `$(HOST_ASAN)/fuzz_lib <file>` replays it.
FUZZ_CXX ?= clang++
FUZZ_SECONDS ?= 60
.PHONY: fuzz
fuzz:
	@mkdir -p $(B)/host/fuzz-corpus $(HOST_ASAN)
	$(FUZZ_CXX) -std=c++20 -O1 -g -Wall -Wno-unused-function -DFUZZ_LIBFUZZER -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer -Imods/coop -o $(HOST_ASAN)/fuzz_lib mods/coop/net/*.cpp updater/pack.cpp updater/sha256.cpp tests/fuzz_decoders.cpp
	cd $(B)/host && ASAN_OPTIONS=detect_leaks=0 ./asan-ubsan/fuzz_lib -max_total_time=$(FUZZ_SECONDS) -max_len=4096 -timeout=10 -rss_limit_mb=2048 -print_final_stats=1 fuzz-corpus

# the toolchain folder this Makefile uses (tools/package.sh, tools/tests/update_check.py ask here)
.PHONY: toolchain-path
toolchain-path:
	@echo $(LLVM_MINGW)

-include $(KIT_OBJ:.o=.d) $(MH_OBJ:.o=.d) $(COOP_OBJ:.o=.d) $(COMPATHUB_OBJ:.o=.d) $(SETUP_OBJ:.o=.d) $(UNIT_CPP_DEPS) $(HOST_UNIT_MULTI_OBJ:.o=.d) $(WIN_TEST_OBJ:.o=.d)
