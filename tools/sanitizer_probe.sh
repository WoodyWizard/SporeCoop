#!/usr/bin/env bash
# make test's sanitizer probe (BUG-0252): can $1 (HOSTCXX) build and run AddressSanitizer/UBSan and
# ThreadSanitizer programs? Writes the stamp $3 ("tsan=plain" or "tsan=setarch") or explains and fails.
# Usage: sanitizer_probe.sh <HOSTCXX> <dir> <stamp>
set -uo pipefail
cxx=$1 dir=$2 stamp=$3
mkdir -p "$dir"
tmp=$(mktemp -d "$dir/sanitizer-probe.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
src="$tmp/sanitizer-probe.cpp"
echo 'int main() { return 0; }' > "$src"
fail() {
    echo "make test: $cxx cannot build/run $1 programs."
    echo "  clang: install the compiler-rt runtimes (Ubuntu: libclang-rt-<N>-dev, Fedora: compiler-rt), or use HOSTCXX=g++"
    echo "  ThreadSanitizer \"unexpected memory mapping\": gcc < 14 / clang < 18 with vm.mmap_rnd_bits=32: sudo sysctl vm.mmap_rnd_bits=28"
    echo "  (a local machine may skip them on purpose: SKIP_SANITIZERS=1 make test; never in CI)"
    echo "--- the probe's output:"
    cat "$tmp/sanitizer-probe.log"
    exit 1
}
if ! { $cxx -fsanitize=address,undefined -fno-sanitize-recover=undefined -o "$tmp/sanitizer-probe-asan" "$src" && "$tmp/sanitizer-probe-asan"; } \
        > "$tmp/sanitizer-probe.log" 2>&1; then
    fail "AddressSanitizer"
fi
$cxx -fsanitize=thread -o "$tmp/sanitizer-probe-tsan" "$src" > "$tmp/sanitizer-probe.log" 2>&1 || fail "ThreadSanitizer"
if "$tmp/sanitizer-probe-tsan" >> "$tmp/sanitizer-probe.log" 2>&1; then
    echo tsan=plain > "$tmp/stamp" && mv -f "$tmp/stamp" "$stamp"
elif grep -q 'unexpected memory mapping' "$tmp/sanitizer-probe.log" \
        && setarch "$(uname -m)" -R "$tmp/sanitizer-probe-tsan" >> "$tmp/sanitizer-probe.log" 2>&1; then
    echo "make test: ThreadSanitizer runs only without address randomisation here: release_tsan under setarch -R"
    echo tsan=setarch > "$tmp/stamp" && mv -f "$tmp/stamp" "$stamp"
else
    fail "ThreadSanitizer"
fi
