#!/usr/bin/env bash
# Repack SporeCoop release archives (.pack and .zip) and standalone SporeCoopSetup.exe with
# Authenticode-signed Windows PE binaries downloaded from SignPath.
#
#   tools/repack_signed.sh <signed_dir> <dist_dir>
#
# Expects <signed_dir> to contain the 4 signed binaries returned by SignPath:
#   SporeCoopSetup.exe, steam_api.sporekit.dll, sporekit.dll, coop.dll
# (and optionally compathub.dll if included in SignPath's artifact config).
# Verifies every binary carries a non-empty PE Authenticode Security Directory and matching
# VERSIONINFO, rebuilds <dist_dir>/SporeCoop-<ver>.pack and <dist_dir>/SporeCoop-<ver>.zip
# preserving bundled SporeCoop/mods/coop_mods/sporecoop.compathub/{compathub.dll,mod.json},
# and verifies byte-identity across .pack, .zip, and <dist_dir>.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SIGNED="$(cd "${1:?usage: repack_signed.sh <signed_dir> <dist_dir>}" && pwd)"
DIST="$(cd "${2:?usage: repack_signed.sh <signed_dir> <dist_dir>}" && pwd)"
VER="$(grep -oP 'define COOP_VERSION "\K[^"]+' "$ROOT/mods/coop/coop.cpp")"

ZIP="$DIST/SporeCoop-$VER.zip"
PACK="$DIST/SporeCoop-$VER.pack"
SETUP="$DIST/SporeCoopSetup.exe"
SYM_TAR="$DIST/SporeCoop-$VER-debug-symbols.tar.xz"
test -s "$ZIP" || { echo "repack_signed: $ZIP is missing" >&2; exit 1; }

# 1. Verify all 4 signed files carry a valid PE Authenticode WIN_CERTIFICATE (PKCS#7 SignedData +
#    Authenticode SPC_INDIRECT_DATA OID + non-zero PE CheckSum), AND verify loader/SporeKit/coop
#    PE integrity (loader marker, every steam_api.def forwarder export, sporekit_boot, sporekit_mod_main).
python3 - "$SIGNED" "$ROOT/loader/steam_api.def" <<'PY'
import os, re, struct, sys

signed_dir, def_path = sys.argv[1:3]
names = ['SporeCoopSetup.exe', 'steam_api.sporekit.dll', 'sporekit.dll', 'coop.dll']
if os.path.isfile(os.path.join(signed_dir, 'compathub.dll')):
    names.append('compathub.dll')

OID_SIGNED_DATA = bytes.fromhex('06092a864886f70d010702')        # 1.2.840.113549.1.7.2
OID_SPC_INDIRECT = bytes.fromhex('060a2b060104018237020104')     # 1.3.6.1.4.1.311.2.1.4


def parse_pe_exports(data, label):
    pe = struct.unpack_from('<I', data, 0x3C)[0]
    nsec = struct.unpack_from('<H', data, pe + 6)[0]
    optsz = struct.unpack_from('<H', data, pe + 20)[0]
    opt = pe + 24
    magic = struct.unpack_from('<H', data, opt)[0]
    dd = opt + (96 if magic == 0x10B else 112)
    exp_rva, exp_size = struct.unpack_from('<II', data, dd)
    if exp_rva == 0 or exp_size < 40:
        sys.exit(f'repack_signed: {label} has no PE export directory')
    secs = []
    for i in range(nsec):
        o = opt + optsz + 40 * i
        vsize, va, rsize, raw = struct.unpack_from('<IIII', data, o + 8)
        secs.append((va, max(vsize, rsize), raw))

    def rva_to_off(rva):
        for va, sz, raw in secs:
            if va <= rva < va + sz:
                return raw + (rva - va)
        return None

    exp_off = rva_to_off(exp_rva)
    if exp_off is None or exp_off + 40 > len(data):
        sys.exit(f'repack_signed: {label} export directory outside sections')
    num_names = struct.unpack_from('<I', data, exp_off + 24)[0]
    names_rva = struct.unpack_from('<I', data, exp_off + 32)[0]
    names_off = rva_to_off(names_rva)
    if names_off is None or names_off + 4 * num_names > len(data):
        sys.exit(f'repack_signed: {label} export name table invalid')
    out = set()
    for i in range(num_names):
        nrva = struct.unpack_from('<I', data, names_off + 4 * i)[0]
        noff = rva_to_off(nrva)
        if noff is None or noff >= len(data):
            continue
        end = data.find(b'\x00', noff)
        if end < 0:
            continue
        out.add(data[noff:end].decode('ascii', errors='replace'))
    return out


def verify_der_sequence(blob, label):
    if len(blob) < 4 or blob[0] != 0x30:
        sys.exit(f'repack_signed: {label} Authenticode PKCS#7 blob does not start with ASN.1 SEQUENCE (0x30)')
    b1 = blob[1]
    if b1 < 0x80:
        der_len, hdr = b1, 2
    else:
        nlen = b1 & 0x7F
        if nlen == 0 or nlen > 4 or 2 + nlen > len(blob):
            sys.exit(f'repack_signed: {label} invalid ASN.1 DER length header')
        der_len = int.from_bytes(blob[2:2 + nlen], 'big')
        hdr = 2 + nlen
    if der_len < 32 or hdr + der_len > len(blob):
        sys.exit(f'repack_signed: {label} truncated ASN.1 DER SignedData ({hdr + der_len} > {len(blob)})')
    if OID_SIGNED_DATA not in blob[:hdr + der_len] or OID_SPC_INDIRECT not in blob[:hdr + der_len]:
        sys.exit(f'repack_signed: {label} WIN_CERTIFICATE missing PKCS#7 signedData / Authenticode SPC_INDIRECT_DATA OID')


blobs = {}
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
    checksum = struct.unpack_from('<I', data, opt + 64)[0]
    if checksum == 0:
        sys.exit(f'repack_signed: {p} PE OptionalHeader.CheckSum is 0 (expected signed PE checksum)')
    cert_off, cert_size = struct.unpack_from('<II', data, dd + 4 * 8)
    if cert_off == 0 or cert_size < 16 or cert_off + cert_size > len(data):
        sys.exit(f'repack_signed: {p} has no valid Authenticode Security Directory (cert_off={cert_off}, cert_size={cert_size})')
    dw_len, w_rev, w_type = struct.unpack_from('<IHH', data, cert_off)
    if dw_len < 64 or dw_len > cert_size or cert_off + dw_len > len(data):
        sys.exit(f'repack_signed: {p} invalid WIN_CERTIFICATE dwLength={dw_len} (cert_size={cert_size})')
    if w_rev not in (0x0100, 0x0200) or w_type != 0x0002:
        sys.exit(f'repack_signed: {p} unexpected WIN_CERTIFICATE revision=0x{w_rev:04x} type=0x{w_type:04x}')
    verify_der_sequence(data[cert_off + 8:cert_off + dw_len], p)
    blobs[name] = data
    print(f'repack_signed: Authenticode PKCS#7 verified on {name} ({dw_len} bytes @ 0x{cert_off:x}, checksum=0x{checksum:08x})')

# loader_pe_check on signed binaries (pure Python; works in CI jobs without llvm-mingw)
loader_raw = blobs['steam_api.sporekit.dll']
if b'sporekit-loader (SporeCoop)' not in loader_raw:
    sys.exit('repack_signed: loader marker string missing from signed steam_api.sporekit.dll')
want = re.findall(r'^\s*(\w+)\s*=\s*steam_api_orig\.\1\b', open(def_path, encoding='utf-8').read(), re.M)
if len(want) < 15:
    sys.exit(f'repack_signed: unexpected steam_api.def export count: {len(want)}')
loader_exports = parse_pe_exports(loader_raw, 'steam_api.sporekit.dll')
missing = [sym for sym in want if sym not in loader_exports]
if missing:
    sys.exit(f'repack_signed: signed steam_api.sporekit.dll missing exports: {missing}')
kit_exports = parse_pe_exports(blobs['sporekit.dll'], 'sporekit.dll')
if 'sporekit_boot' not in kit_exports:
    sys.exit('repack_signed: signed sporekit.dll missing sporekit_boot export')
coop_exports = parse_pe_exports(blobs['coop.dll'], 'coop.dll')
if 'sporekit_mod_main' not in coop_exports:
    sys.exit('repack_signed: signed coop.dll missing sporekit_mod_main export')
if 'compathub.dll' in blobs:
    ch_exports = parse_pe_exports(blobs['compathub.dll'], 'compathub.dll')
    if 'sporecoop_mod_main' not in ch_exports:
        sys.exit('repack_signed: signed compathub.dll missing sporecoop_mod_main export')
print(f'repack_signed: loader_pe_check OK ({len(want)} steam_api forwarders, loader marker, sporekit_boot, sporekit_mod_main)')
PY

# 2. Verify VERSIONINFO survived signing intact.
PE_VER_FILES=(
    "$SIGNED/SporeCoopSetup.exe"
    "$SIGNED/steam_api.sporekit.dll"
    "$SIGNED/sporekit.dll"
    "$SIGNED/coop.dll"
)
if [[ -f "$SIGNED/compathub.dll" ]]; then
    PE_VER_FILES+=("$SIGNED/compathub.dll")
fi
python3 "$ROOT/tools/pe_version.py" --expect "$VER" "${PE_VER_FILES[@]}"

# 3. Unpack existing release zip, splice in the signed binaries (preserving bundled CompatHub),
#    verify CompatHub DLL/manifest integrity, and rebuild .pack and .zip.
STAGE="$(mktemp -d)"
trap 'rm -rf "$STAGE"' EXIT
unzip -q "$ZIP" -d "$STAGE"

CH_STAGE_DIR="$STAGE/SporeCoop/mods/coop_mods/sporecoop.compathub"
test -s "$CH_STAGE_DIR/compathub.dll" || { echo "repack_signed: missing $CH_STAGE_DIR/compathub.dll in $ZIP" >&2; exit 1; }
test -s "$CH_STAGE_DIR/mod.json" || { echo "repack_signed: missing $CH_STAGE_DIR/mod.json in $ZIP" >&2; exit 1; }

cp "$SIGNED/SporeCoopSetup.exe" "$STAGE/SporeCoopSetup.exe"
cp "$SIGNED/steam_api.sporekit.dll" "$STAGE/SporeCoop/steam_api.sporekit.dll"
cp "$SIGNED/sporekit.dll" "$STAGE/SporeCoop/sporekit.dll"
cp "$SIGNED/coop.dll" "$STAGE/SporeCoop/mods/coop.dll"
if [[ -f "$SIGNED/compathub.dll" ]]; then
    cp "$SIGNED/compathub.dll" "$CH_STAGE_DIR/compathub.dll"
fi

python3 "$ROOT/tools/pe_version.py" --expect "$VER" "$CH_STAGE_DIR/compathub.dll"
python3 - "$CH_STAGE_DIR/compathub.dll" <<'PY'
import struct, sys

p = sys.argv[1]
data = open(p, 'rb').read()
if len(data) < 0x40 or data[:2] != b'MZ':
    sys.exit(f'repack_signed: {p} is not a PE file')
pe = struct.unpack_from('<I', data, 0x3C)[0]
if pe + 24 > len(data) or data[pe:pe + 4] != b'PE\0\0':
    sys.exit(f'repack_signed: {p} invalid PE header')
nsec = struct.unpack_from('<H', data, pe + 6)[0]
optsz = struct.unpack_from('<H', data, pe + 20)[0]
opt = pe + 24
magic = struct.unpack_from('<H', data, opt)[0]
dd = opt + (96 if magic == 0x10B else 112)
exp_rva, exp_size = struct.unpack_from('<II', data, dd)
if exp_rva == 0 or exp_size < 40:
    sys.exit(f'repack_signed: {p} has no PE export directory')
secs = []
for i in range(nsec):
    o = opt + optsz + 40 * i
    vsize, va, rsize, raw = struct.unpack_from('<IIII', data, o + 8)
    secs.append((va, max(vsize, rsize), raw))
def rva_to_off(rva):
    for va, sz, raw in secs:
        if va <= rva < va + sz:
            return raw + (rva - va)
    return None
exp_off = rva_to_off(exp_rva)
if exp_off is None or exp_off + 40 > len(data):
    sys.exit(f'repack_signed: {p} export directory outside sections')
num_names = struct.unpack_from('<I', data, exp_off + 24)[0]
names_rva = struct.unpack_from('<I', data, exp_off + 32)[0]
names_off = rva_to_off(names_rva)
if names_off is None or names_off + 4 * num_names > len(data):
    sys.exit(f'repack_signed: {p} export name table invalid')
exports = set()
for i in range(num_names):
    nrva = struct.unpack_from('<I', data, names_off + 4 * i)[0]
    noff = rva_to_off(nrva)
    if noff is None or noff >= len(data):
        continue
    end = data.find(b'\x00', noff)
    if end >= 0:
        exports.add(data[noff:end].decode('ascii', errors='replace'))
if 'sporecoop_mod_main' not in exports:
    sys.exit(f'repack_signed: {p} missing sporecoop_mod_main export')
PY

rm -f "$STAGE/SporeCoop-$VER.pack"
python3 "$ROOT/tools/mkpack.py" "$STAGE" "$VER" "$STAGE/SporeCoop-$VER.pack" >/dev/null

cp "$STAGE/SporeCoop-$VER.pack" "$PACK"
cp "$STAGE/SporeCoopSetup.exe" "$SETUP"
(cd "$STAGE" && rm -f "$ZIP.tmp" && zip -qr "$ZIP.tmp" . && mv "$ZIP.tmp" "$ZIP")

# 3b. ARC-03: refresh shipped DLL hashes in SYMBOLS.txt inside debug-symbols.tar.xz so signed
#     releases ship accurate sha256 / repro-sha256 metadata matching the signed binaries.
if [[ -s "$SYM_TAR" ]]; then
    SYM_STAGE="$(mktemp -d "$STAGE/sym.XXXXXX")"
    tar -xf "$SYM_TAR" -C "$SYM_STAGE"
    SYM_NAME="SporeCoop-$VER-debug-symbols"
    SYM_TXT="$SYM_STAGE/$SYM_NAME/SYMBOLS.txt"
    test -s "$SYM_TXT" || { echo "repack_signed: $SYM_TXT missing inside $SYM_TAR" >&2; exit 1; }
    python3 - "$SYM_TXT" "$SIGNED" "$ROOT/tools/pe_version.py" <<'PY'
import hashlib, os, subprocess, sys

sym_txt, signed_dir, pe_ver = sys.argv[1:4]
dlls = ['coop.dll', 'sporekit.dll', 'steam_api.sporekit.dll']
if os.path.isfile(os.path.join(signed_dir, 'compathub.dll')):
    dlls.append('compathub.dll')
new_shipped = {}
for name in dlls:
    p = os.path.join(signed_dir, name)
    sha = hashlib.sha256(open(p, 'rb').read()).hexdigest()
    repro = subprocess.check_output([sys.executable, pe_ver, '--repro-sha256', p], text=True).split()[0]
    new_shipped[name] = f'shipped {name} sha256 {sha} repro-sha256 {repro}\n'

lines = open(sym_txt, encoding='utf-8').readlines()
out, seen = [], set()
for ln in lines:
    parts = ln.split()
    if len(parts) >= 4 and parts[0] == 'shipped' and parts[1] in new_shipped:
        out.append(new_shipped[parts[1]])
        seen.add(parts[1])
    else:
        out.append(ln)
for name in dlls:
    if name not in seen:
        out.append(new_shipped[name])
open(sym_txt, 'w', encoding='utf-8').writelines(out)
PY
    mtime="${SOURCE_DATE_EPOCH:-$(git -C "$ROOT" log -1 --format=%ct 2>/dev/null || echo 0)}"
    tar --sort=name --owner=0 --group=0 --numeric-owner --mtime="@$mtime" -C "$SYM_STAGE" -cf - "$SYM_NAME" \
        | xz -T0 -6 > "$SYM_TAR.tmp"
    mv "$SYM_TAR.tmp" "$SYM_TAR"
    echo "repack_signed: refreshed shipped hashes in $(basename "$SYM_TAR")"
fi

# 4. End-to-end byte-identity check: signed inputs + bundled CompatHub == dist/SporeCoopSetup.exe == zip entries == pack entries == SYMBOLS.txt.
python3 - "$SIGNED" "$STAGE" "$SETUP" "$ZIP" "$PACK" "$SYM_TAR" "$VER" <<'PY'
import hashlib, os, struct, sys, tarfile, zipfile

signed_dir, stage_dir, setup_path, zip_path, pack_path, sym_tar, ver = sys.argv[1:8]
sha = lambda b: hashlib.sha256(b).hexdigest()

want = {
    name: sha(open(os.path.join(signed_dir, name), 'rb').read())
    for name in ('SporeCoopSetup.exe', 'steam_api.sporekit.dll', 'sporekit.dll', 'coop.dll')
}
ch_dll_stage = os.path.join(stage_dir, 'SporeCoop', 'mods', 'coop_mods', 'sporecoop.compathub', 'compathub.dll')
ch_json_stage = os.path.join(stage_dir, 'SporeCoop', 'mods', 'coop_mods', 'sporecoop.compathub', 'mod.json')
want_ch_dll = sha(open(ch_dll_stage, 'rb').read())
want_ch_json = sha(open(ch_json_stage, 'rb').read())
if os.path.isfile(os.path.join(signed_dir, 'compathub.dll')):
    signed_ch_sha = sha(open(os.path.join(signed_dir, 'compathub.dll'), 'rb').read())
    assert want_ch_dll == signed_ch_sha, 'staged compathub.dll does not match signed compathub.dll'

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
    assert sha(zf.read('SporeCoop/mods/coop_mods/sporecoop.compathub/compathub.dll')) == want_ch_dll, \
        'zip compathub.dll missing or mismatch'
    assert sha(zf.read('SporeCoop/mods/coop_mods/sporecoop.compathub/mod.json')) == want_ch_json, \
        'zip compathub mod.json missing or mismatch'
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
assert pack_hashes.get('SporebinEP1/mods/coop_mods/sporecoop.compathub/compathub.dll') == want_ch_dll, \
    'pack compathub.dll missing or mismatch'
assert pack_hashes.get('SporebinEP1/mods/coop_mods/sporecoop.compathub/mod.json') == want_ch_json, \
    'pack compathub mod.json missing or mismatch'

if os.path.isfile(sym_tar):
    with tarfile.open(sym_tar, 'r:xz') as tf:
        sym_txt = tf.extractfile(f'SporeCoop-{ver}-debug-symbols/SYMBOLS.txt').read().decode('utf-8')
    for name in ('coop.dll', 'sporekit.dll', 'steam_api.sporekit.dll'):
        needle = f'shipped {name} sha256 {want[name]} '
        assert needle in sym_txt, f'SYMBOLS.txt missing updated signed hash for {name}'
    if 'shipped compathub.dll ' in sym_txt:
        ch_needle = f'shipped compathub.dll sha256 {want_ch_dll} '
        assert ch_needle in sym_txt, 'SYMBOLS.txt shipped compathub.dll hash mismatch'

print('repack_signed: OK (signed PE binaries and bundled CompatHub verified in setup, zip, pack, and debug-symbols SYMBOLS.txt)')
PY
