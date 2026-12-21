#!/usr/bin/env bash
# Repack SporeCoop release archives (.pack and .zip) and standalone SporeCoopSetup.exe with
# Authenticode-signed Windows PE binaries downloaded from SignPath.
#
#   tools/repack_signed.sh <signed_dir> <dist_dir>
#
# Expects <signed_dir> to contain the 4 signed binaries returned by SignPath:
#   SporeCoopSetup.exe, steam_api.sporekit.dll, sporekit.dll, coop.dll
# Verifies every binary carries a non-empty PE Authenticode Security Directory and matching
# VERSIONINFO, rebuilds <dist_dir>/SporeCoop-<ver>.pack and <dist_dir>/SporeCoop-<ver>.zip
# so both the manual zip and the installer/updater pack ship signed DLLs, and verifies that
# every binary in .pack, .zip, and <dist_dir> matches the signed inputs byte-for-byte.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SIGNED="$(cd "${1:?usage: repack_signed.sh <signed_dir> <dist_dir>}" && pwd)"
DIST="$(cd "${2:?usage: repack_signed.sh <signed_dir> <dist_dir>}" && pwd)"
VER="$(grep -oP 'define COOP_VERSION "\K[^"]+' "$ROOT/mods/coop/coop.cpp")"

ZIP="$DIST/SporeCoop-$VER.zip"
PACK="$DIST/SporeCoop-$VER.pack"
SETUP="$DIST/SporeCoopSetup.exe"
test -s "$ZIP" || { echo "repack_signed: $ZIP is missing" >&2; exit 1; }

# 1. Verify all 4 signed files exist and carry a valid PE Authenticode Security Directory (DataDirectory[4]).
python3 - "$SIGNED" <<'PY'
import os, struct, sys

signed_dir = sys.argv[1]
names = ['SporeCoopSetup.exe', 'steam_api.sporekit.dll', 'sporekit.dll', 'coop.dll']
for name in names:
    p = os.path.join(signed_dir, name)
    if not os.path.isfile(p):
        sys.exit(f'repack_signed: missing signed binary {p}')
    data = open(p, 'rb').read()
    if len(data) < 0x40 or data[:2] != b'MZ':
        sys.exit(f'repack_signed: {p} is not a PE file (missing MZ)')
    pe = struct.unpack_from('<I', data, 0x3C)[0]
    if pe + 24 > len(data) or data[pe:pe + 4] != b'PE\0\0':
        sys.exit(f'repack_signed: {p} is not a PE file (missing PE header)')
    opt = pe + 24
    magic = struct.unpack_from('<H', data, opt)[0]
    dd = opt + (96 if magic == 0x10B else 112)
    if dd + 5 * 8 > len(data):
        sys.exit(f'repack_signed: {p} PE optional header too short')
    cert_off, cert_size = struct.unpack_from('<II', data, dd + 4 * 8)
    if cert_off == 0 or cert_size < 8 or cert_off + cert_size > len(data):
        sys.exit(f'repack_signed: {p} has no valid Authenticode signature (cert_off={cert_off}, cert_size={cert_size})')
    print(f'repack_signed: Authenticode signature present on {name} ({cert_size} bytes @ 0x{cert_off:x})')
PY

# 2. Verify VERSIONINFO survived signing intact.
python3 "$ROOT/tools/pe_version.py" --expect "$VER" \
    "$SIGNED/SporeCoopSetup.exe" \
    "$SIGNED/steam_api.sporekit.dll" \
    "$SIGNED/sporekit.dll" \
    "$SIGNED/coop.dll"

# 3. Unpack existing release zip, splice in the 4 signed binaries, rebuild .pack and .zip.
STAGE="$(mktemp -d)"
trap 'rm -rf "$STAGE"' EXIT
unzip -q "$ZIP" -d "$STAGE"

cp "$SIGNED/SporeCoopSetup.exe" "$STAGE/SporeCoopSetup.exe"
cp "$SIGNED/steam_api.sporekit.dll" "$STAGE/SporeCoop/steam_api.sporekit.dll"
cp "$SIGNED/sporekit.dll" "$STAGE/SporeCoop/sporekit.dll"
cp "$SIGNED/coop.dll" "$STAGE/SporeCoop/mods/coop.dll"

rm -f "$STAGE/SporeCoop-$VER.pack"
python3 "$ROOT/tools/mkpack.py" "$STAGE" "$VER" "$STAGE/SporeCoop-$VER.pack" >/dev/null

cp "$STAGE/SporeCoop-$VER.pack" "$PACK"
cp "$STAGE/SporeCoopSetup.exe" "$SETUP"
(cd "$STAGE" && rm -f "$ZIP.tmp" && zip -qr "$ZIP.tmp" . && mv "$ZIP.tmp" "$ZIP")

# 4. End-to-end byte-identity check: signed inputs == dist/SporeCoopSetup.exe == zip entries == pack entries.
python3 - "$SIGNED" "$SETUP" "$ZIP" "$PACK" <<'PY'
import hashlib, os, struct, sys, zipfile

signed_dir, setup_path, zip_path, pack_path = sys.argv[1:5]
sha = lambda b: hashlib.sha256(b).hexdigest()

want = {
    name: sha(open(os.path.join(signed_dir, name), 'rb').read())
    for name in ('SporeCoopSetup.exe', 'steam_api.sporekit.dll', 'sporekit.dll', 'coop.dll')
}

assert sha(open(setup_path, 'rb').read()) == want['SporeCoopSetup.exe'], 'dist SporeCoopSetup.exe mismatch'

with zipfile.ZipFile(zip_path) as zf:
    zip_map = {
        'SporeCoopSetup.exe': 'SporeCoopSetup.exe',
        'steam_api.sporekit.dll': 'SporeCoop/steam_api.sporekit.dll',
        'sporekit.dll': 'SporeCoop/sporekit.dll',
        'coop.dll': 'SporeCoop/mods/coop.dll',
    }
    for name, zpath in zip_map.items():
        got = sha(zf.read(zpath))
        assert got == want[name], f'zip {zpath} hash mismatch: {got} != {want[name]}'
    assert sha(zf.read(os.path.basename(pack_path))) == sha(open(pack_path, 'rb').read()), 'zip .pack differs from dist .pack'

raw = open(pack_path, 'rb').read()
assert raw[:4] == b'SCUP', 'invalid pack magic'
off = 8
vlen = struct.unpack_from('<H', raw, off)[0]
off += 2 + vlen
count = struct.unpack_from('<I', raw, off)[0]
off += 4
meta = []
for _ in range(count):
    plen = struct.unpack_from('<H', raw, off)[0]
    off += 2
    path = raw[off:off + plen].decode('utf-8')
    off += plen + 1
    size = struct.unpack_from('<I', raw, off)[0]
    off += 4
    digest = raw[off:off + 32].hex()
    off += 32
    meta.append((path, size, digest))
pack_hashes = {}
for path, size, digest in meta:
    blob = raw[off:off + size]
    off += size
    assert sha(blob) == digest, f'pack entry {path} corrupt'
    pack_hashes[path] = digest

pack_map = {
    'steam_api.sporekit.dll': 'SporebinEP1/steam_api.dll',
    'sporekit.dll': 'SporebinEP1/sporekit.dll',
    'coop.dll': 'SporebinEP1/mods/coop.dll',
}
for name, ppath in pack_map.items():
    assert pack_hashes.get(ppath) == want[name], f'pack {ppath} hash mismatch'

print(f'repack_signed: OK (all 4 signed PE binaries verified in setup, zip, and pack)')
PY
