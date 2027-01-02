#!/usr/bin/env bash
# Build a distributable zip for players (Windows or Wine): out/dist/SporeCoop-<ver>.zip
# Contents are extracted into SporebinEP1 and installed with install.bat.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
VER="$(grep -oP 'define COOP_VERSION "\K[^"]+' "$ROOT/mods/coop/coop.cpp")"
STAGE="$ROOT/out/dist/stage"
rm -rf "$STAGE"
mkdir -p "$STAGE/SporeCoop/mods/sporekit/symbols"
cp "$ROOT/build/steam_api.dll" "$STAGE/SporeCoop/steam_api.sporekit.dll"
cp "$ROOT/build/sporekit.dll" "$STAGE/SporeCoop/sporekit.dll"
cp "$ROOT/build/coop.dll" "$STAGE/SporeCoop/mods/coop.dll"
cp "$ROOT"/data/symbols/*.sym "$STAGE/SporeCoop/mods/sporekit/symbols/"
cp "$ROOT"/data/config/*.ini "$STAGE/SporeCoop/mods/"
cp "$ROOT/build/SporeCoop.package" "$STAGE/SporeCoop/SporeCoop.package"  # menu icon (Spore loads Data\*.package)
test -f "$ROOT/build/coop_mods/sporecoop.compathub/compathub.dll" || {
    echo "package.sh: missing build/coop_mods/sporecoop.compathub/compathub.dll (build with 'make compathub' or 'make all')" >&2
    exit 1
}
test -f "$ROOT/mods/compathub/mod.json" || {
    echo "package.sh: missing mods/compathub/mod.json" >&2
    exit 1
}
mkdir -p "$STAGE/SporeCoop/mods/coop_mods/sporecoop.compathub"
cp "$ROOT/build/coop_mods/sporecoop.compathub/compathub.dll" "$STAGE/SporeCoop/mods/coop_mods/sporecoop.compathub/compathub.dll"
cp "$ROOT/mods/compathub/mod.json" "$STAGE/SporeCoop/mods/coop_mods/sporecoop.compathub/mod.json"

# install.bat / uninstall.bat (installer/): install.bat keeps the player's .ini files (BUG-0080)
cp "$ROOT/installer/install.bat" "$ROOT/installer/uninstall.bat" "$STAGE/"
cp "$ROOT/installer/ini.exclude" "$STAGE/SporeCoop/ini.exclude"  # xcopy /exclude: names with ".ini"

cat > "$STAGE/README-SporeCoop.txt" <<EOF
SporeCoop $VER - co-op for every stage of SPORE (GOG "SPORE Collection" and Steam)
https://github.com/WoodyWizard/SporeCoop
Discord (players, help, reports): https://discord.gg/7Yre7u4b8x

Install: extract this zip into SPORE\\SporebinEP1 and run install.bat (step by step: INSTALL.txt).
Supported builds of SporebinEP1\\SporeApp.exe: GOG 2024 (sha256 dc04aee5...) and Steam (3010a413...: the
same game code under Steam's DRM). The old GOG 2016 build (922af7c7..., 24 888 320 bytes) is not supported:
please update it to the current GOG version (GOG Galaxy) or use Steam.
Tested: GOG 2024 on Linux (Wine) and Windows 11, Steam on Linux (Proton); EA app and disc not tested
(the full list: INSTALL.txt, section 2). All players need the same game build.

Host: main menu -> Co-op -> name -> Host, then load or start a game. The window shows the
addresses for friends (over the internet forward UDP port 47810 or use a VPN such as
ZeroTier / Radmin VPN / Tailscale).
Guest: main menu -> Co-op -> name -> click the host under "Games on your network" or type
its address -> Join. The host's world arrives and loads by itself.
In game F9 opens the lobby: players, stage, ping, ready, chat, "Send my world", "Leave".
Evolution (editor, next stage) is decided by a vote: everybody presses "I'm ready".
Cheat console (Ctrl+Shift+C) works too: coop host | coop join <ip> | coop leave.
EOF
# the toolchain the Makefile uses (tools/toolchain.env), unless set in the environment
LLVM_MINGW="${LLVM_MINGW:-$(make -s --no-print-directory -C "$ROOT" toolchain-path)}"
STRIP="$LLVM_MINGW/bin/llvm-strip"
cp "$ROOT/LICENSE" "$STAGE/LICENSE.txt"
cp "$ROOT/THIRD_PARTY_NOTICES.md" "$STAGE/THIRD_PARTY_NOTICES.txt"
cp "$ROOT/third_party/minhook/LICENSE.txt" "$STAGE/SporeCoop/MinHook-LICENSE.txt"
cp "$ROOT/docs/INSTALL.md" "$STAGE/INSTALL.txt"
"$STRIP" "$STAGE/SporeCoop/sporekit.dll" "$STAGE/SporeCoop/mods/coop.dll" "$STAGE/SporeCoop/steam_api.sporekit.dll" \
    "$STAGE/SporeCoop/mods/coop_mods/sporecoop.compathub/compathub.dll"
# the update pack (in-game updates and the setup) and the setup itself, also next to the zip
python3 "$ROOT/tools/mkpack.py" "$STAGE" "$VER" "$STAGE/SporeCoop-$VER.pack" >/dev/null
cp "$ROOT/build/SporeCoopSetup.exe" "$STAGE/SporeCoopSetup.exe"
"$STRIP" "$STAGE/SporeCoopSetup.exe"
# BUG-0784: every binary of the release carries a VERSIONINFO of this version (after the strip)
python3 "$ROOT/tools/pe_version.py" --expect "$VER" "$STAGE/SporeCoopSetup.exe" "$STAGE/SporeCoop/steam_api.sporekit.dll" \
    "$STAGE/SporeCoop/sporekit.dll" "$STAGE/SporeCoop/mods/coop.dll" \
    "$STAGE/SporeCoop/mods/coop_mods/sporecoop.compathub/compathub.dll" >&2
# Loader PE integrity check: marker string (BUG-0851) + every forwarder from loader/steam_api.def + sporekit_boot + compathub export
python3 - "$LLVM_MINGW/bin/llvm-readobj" "$ROOT/loader/steam_api.def" "$STAGE/SporeCoop/steam_api.sporekit.dll" "$STAGE/SporeCoop/sporekit.dll" \
    "$STAGE/SporeCoop/mods/coop_mods/sporecoop.compathub/compathub.dll" >&2 <<'PY'
import re, subprocess, sys
readobj, def_path, loader_dll, kit_dll, ch_dll = sys.argv[1:6]
raw = open(loader_dll, 'rb').read()
assert b'sporekit-loader (SporeCoop)' in raw, 'loader marker string missing from steam_api.sporekit.dll'
want = re.findall(r'^\s*(\w+)\s*=\s*steam_api_orig\.\1\b', open(def_path, encoding='utf-8').read(), re.M)
assert len(want) >= 15, f'unexpected steam_api.def export count: {len(want)}'
exp_loader = subprocess.check_output([readobj, '--coff-exports', loader_dll], text=True)
missing = [sym for sym in want if f'Name: {sym}\n' not in exp_loader]
assert not missing, f'steam_api.sporekit.dll missing exports: {missing}'
exp_kit = subprocess.check_output([readobj, '--coff-exports', kit_dll], text=True)
assert 'Name: sporekit_boot\n' in exp_kit, 'sporekit.dll missing sporekit_boot export'
exp_ch = subprocess.check_output([readobj, '--coff-exports', ch_dll], text=True)
assert 'Name: sporecoop_mod_main\n' in exp_ch, 'compathub.dll missing sporecoop_mod_main export'
print(f'loader_pe_check: OK ({len(want)} steam_api forwarders, loader marker, sporekit_boot, compathub sporecoop_mod_main)')
PY
cp "$STAGE/SporeCoop-$VER.pack" "$STAGE/SporeCoopSetup.exe" "$ROOT/out/dist/"
# Stage the exact 4 stripped Windows PE binaries for SignPath code signing (tools/signpath-artifact-config.xml).
UNSIGNED="$ROOT/out/dist/unsigned"
rm -rf "$UNSIGNED"
mkdir -p "$UNSIGNED"
cp "$STAGE/SporeCoopSetup.exe" "$UNSIGNED/SporeCoopSetup.exe"
cp "$STAGE/SporeCoop/steam_api.sporekit.dll" "$UNSIGNED/steam_api.sporekit.dll"
cp "$STAGE/SporeCoop/sporekit.dll" "$UNSIGNED/sporekit.dll"
cp "$STAGE/SporeCoop/mods/coop.dll" "$UNSIGNED/coop.dll"
# B5 (BUG-1123): the unstripped DLLs as the release's debug-symbols asset (for tools/crash_triage.py)
"$ROOT/tools/symbols_pack.sh" "$ROOT/build" "$VER" "$ROOT/out/dist" "$STAGE" >&2
sed -i 's/\r*$/\r/' "$STAGE"/*.bat "$STAGE"/*.txt "$STAGE/SporeCoop/ini.exclude"  # Windows line endings for cmd.exe and Notepad
(cd "$STAGE" && rm -f "../SporeCoop-$VER.zip" && zip -qr "../SporeCoop-$VER.zip" .)
echo "$ROOT/out/dist/SporeCoop-$VER.zip"
