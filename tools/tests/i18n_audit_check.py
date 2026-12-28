#!/usr/bin/env python3
"""Phase 0 i18n & localization equivalence audit tool.

Parses mods/coop/i18n.h::kStrings[] and scans all mods/coop/*.cpp and
mods/coop/*.h (recursively, excluding i18n.h) for every localization call
(i18n::tr, i18n::tr_lang, spaceext::tr, T, add_static_label, and local tr
wrappers) as well as indirect/table-driven keys resolved against kStrings[].

Usage:
    python3 tools/tests/i18n_audit_check.py --capture
        Writes sorted {en: [en, ru, hu, es, zh]} to tests/golden_i18n_baseline.json.

    python3 tools/tests/i18n_audit_check.py [--verify]
        Default mode. Verifies that every active English string still used in
        code resolves to the exact same [en, ru, hu, es, zh] as the baseline,
        and validates kStrings[] integrity (no duplicates, no empty strings,
        no U+2014 em dashes, exact printf format specifier parity).
        Exits 0 on pass and 1 on any regression.
"""

from __future__ import annotations

import argparse
import json
import os
import re
import sys
from typing import Dict, List, Optional, Sequence, Set, Tuple

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
COOP_DIR = os.path.join(ROOT, "mods", "coop")
I18N_H = os.path.join(COOP_DIR, "i18n.h")
I18N_CPP = os.path.join(COOP_DIR, "i18n.cpp")
SETTINGS_CORE_H = os.path.join(COOP_DIR, "settings_core.h")
TESTS_DIR = os.path.join(ROOT, "tests")
DEFAULT_BASELINE = os.path.join(TESTS_DIR, "golden_i18n_baseline.json")

LANG_NAMES = ("en", "ru", "hu", "es", "zh")
EM_DASH = "\u2014"

# Standard printf conversion specifier (excluding space flag so literal "50% damage" is not misparsed).
PRINTF_SPEC_RE = re.compile(
    r"%[-+#0]*(?:\d+|\*)?(?:\.(?:\d+|\*))?(?:hh|h|ll|l|z|t|j)?[diuoxXfFeEgGaAcspn]"
)


def strip_cpp_comments(src: str) -> str:
    """Replace // and /* */ comments with spaces while preserving line numbers and strings."""
    out: List[str] = []
    i = 0
    n = len(src)
    while i < n:
        c = src[i]
        if c == '"':
            out.append(c)
            i += 1
            while i < n:
                ch = src[i]
                out.append(ch)
                if ch == "\\" and i + 1 < n:
                    out.append(src[i + 1])
                    i += 2
                elif ch == '"':
                    i += 1
                    break
                else:
                    i += 1
        elif c == "'":
            out.append(c)
            i += 1
            while i < n:
                ch = src[i]
                out.append(ch)
                if ch == "\\" and i + 1 < n:
                    out.append(src[i + 1])
                    i += 2
                elif ch == "'":
                    i += 1
                    break
                else:
                    i += 1
        elif c == "/" and i + 1 < n and src[i + 1] == "/":
            out.append("  ")
            i += 2
            while i < n and src[i] != "\n":
                out.append(" ")
                i += 1
        elif c == "/" and i + 1 < n and src[i + 1] == "*":
            out.append("  ")
            i += 2
            while i + 1 < n and not (src[i] == "*" and src[i + 1] == "/"):
                out.append("\n" if src[i] == "\n" else " ")
                i += 1
            if i + 1 < n:
                out.append("  ")
                i += 2
        else:
            out.append(c)
            i += 1
    return "".join(out)


def parse_cpp_string(s: str, idx: int) -> Tuple[str, int]:
    """Decode one C++ double-quoted string literal starting at s[idx] == '\"'."""
    if idx >= len(s) or s[idx] != '"':
        raise ValueError(f"Expected opening quote at index {idx}")
    buf = bytearray()
    i = idx + 1
    n = len(s)
    while i < n:
        ch = s[i]
        if ch == "\\":
            i += 1
            if i >= n:
                break
            esc = s[i]
            if esc == "n":
                buf.append(10)
            elif esc == "r":
                buf.append(13)
            elif esc == "t":
                buf.append(9)
            elif esc == "\\":
                buf.append(92)
            elif esc == '"':
                buf.append(34)
            elif esc == "'":
                buf.append(39)
            elif esc == "a":
                buf.append(7)
            elif esc == "b":
                buf.append(8)
            elif esc == "f":
                buf.append(12)
            elif esc == "v":
                buf.append(11)
            elif esc == "x":
                j = i + 1
                while j < n and s[j] in "0123456789abcdefABCDEF":
                    j += 1
                if j > i + 1:
                    buf.append(int(s[i + 1 : j], 16) & 0xFF)
                    i = j - 1
                else:
                    buf.extend(b"x")
            elif esc in "01234567":
                j = i
                while j < n and j < i + 3 and s[j] in "01234567":
                    j += 1
                buf.append(int(s[i:j], 8) & 0xFF)
                i = j - 1
            else:
                buf.extend(esc.encode("utf-8"))
            i += 1
        elif ch == '"':
            i += 1
            break
        else:
            buf.extend(ch.encode("utf-8"))
            i += 1
    return buf.decode("utf-8", errors="surrogateescape"), i


def skip_ws(s: str, i: int) -> int:
    n = len(s)
    while i < n and s[i] in " \t\r\n":
        i += 1
    return i


def read_concat_string(s: str, i: int) -> Tuple[Optional[str], int]:
    """Read one or more adjacent C++ string literals (\"a\" \"b\") and concatenate them."""
    i = skip_ws(s, i)
    if i >= len(s) or s[i] != '"':
        return None, i
    parts: List[str] = []
    while i < len(s) and s[i] == '"':
        piece, i = parse_cpp_string(s, i)
        parts.append(piece)
        i = skip_ws(s, i)
    return "".join(parts), i


def is_pure_string_expr(expr: str) -> Optional[str]:
    """Return decoded string if expr is purely one or more adjacent string literals."""
    expr = expr.strip()
    if not expr or expr[0] != '"':
        return None
    val, end = read_concat_string(expr, 0)
    if val is not None and skip_ws(expr, end) == len(expr):
        return val
    return None


def split_call_args(s: str, open_paren_idx: int) -> Tuple[Optional[List[str]], int]:
    """Split top-level comma-separated arguments inside (...) starting at open_paren_idx."""
    if open_paren_idx >= len(s) or s[open_paren_idx] != "(":
        return None, open_paren_idx
    i = open_paren_idx + 1
    n = len(s)
    depth = 1
    args: List[str] = []
    cur_start = i
    while i < n and depth > 0:
        c = s[i]
        if c == '"':
            _, i = parse_cpp_string(s, i)
            continue
        if c == "'":
            i += 1
            while i < n:
                if s[i] == "\\" and i + 1 < n:
                    i += 2
                elif s[i] == "'":
                    i += 1
                    break
                else:
                    i += 1
            continue
        if c in "([{":
            depth += 1
        elif c in ")]}":
            depth -= 1
            if depth == 0:
                tail = s[cur_start:i].strip()
                if tail or args:
                    args.append(tail)
                return args, i + 1
        elif c == "," and depth == 1:
            args.append(s[cur_start:i].strip())
            cur_start = i + 1
        i += 1
    return None, i


def extract_all_narrow_literals(src: str) -> Set[str]:
    """Extract every narrow (non-L/u/U prefixed) C++ string literal from comment-stripped source."""
    out: Set[str] = set()
    i = 0
    n = len(src)
    while i < n:
        c = src[i]
        if c == '"':
            # Skip wide/char16/char32 literals (L"...", u"...", U"...")
            is_wide = i > 0 and src[i - 1] in "LuU" and (
                i == 1 or not (src[i - 2].isalnum() or src[i - 2] == "_")
            )
            val, i = read_concat_string(src, i)
            if val is not None and not is_wide:
                out.add(val)
        elif c == "'":
            i += 1
            while i < n:
                if src[i] == "\\" and i + 1 < n:
                    i += 2
                elif src[i] == "'":
                    i += 1
                    break
                else:
                    i += 1
        else:
            i += 1
    return out


def extract_printf_tokens(text: str) -> Tuple[List[str], List[str]]:
    """Return (conversion_specs, all_pct_tokens) for printf format parity checking."""
    specs: List[str] = []
    all_pct: List[str] = []
    i = 0
    n = len(text)
    while i < n:
        if text[i] == "%":
            if i + 1 < n and text[i + 1] == "%":
                all_pct.append("%%")
                i += 2
                continue
            m = PRINTF_SPEC_RE.match(text, i)
            if m:
                tok = m.group(0)
                specs.append(tok)
                all_pct.append(tok)
                i = m.end()
                continue
            all_pct.append("STRAY%")
            i += 1
        else:
            i += 1
    return specs, all_pct


def parse_kstrings(i18n_path: str) -> Tuple[List[Tuple[str, str, str, str, str]], str]:
    """Parse kStrings[] rows from i18n.cpp (fallback i18n.h) and return (rows, i18n.h helper tail)."""
    table_path = I18N_CPP if (i18n_path == I18N_H and os.path.isfile(I18N_CPP)) else i18n_path
    with open(table_path, encoding="utf-8") as f:
        raw = f.read()
    clean = strip_cpp_comments(raw)
    m = re.search(r"kStrings\s*\[\s*\]\s*=\s*\{(.*?)\n\};", clean, re.S)
    if not m:
        raise RuntimeError(f"Could not locate kStrings[] in {table_path}")
    body = m.group(1)
    if table_path != I18N_H and os.path.isfile(I18N_H):
        with open(I18N_H, encoding="utf-8") as hf:
            hclean = strip_cpp_comments(hf.read())
        tp = hclean.find("tr_lang(")
        tail = hclean[tp:] if tp >= 0 else hclean
    else:
        tail = clean[m.end() :]
    rows: List[Tuple[str, str, str, str, str]] = []
    i = 0
    n = len(body)
    while i < n:
        i = skip_ws(body, i)
        if i >= n:
            break
        if body[i] == "{":
            i += 1
            cols: List[str] = []
            for col in range(5):
                val, i = read_concat_string(body, i)
                if val is None:
                    snippet = body[i : i + 60]
                    raise RuntimeError(f"Failed parsing kStrings col {col} near {snippet!r}")
                cols.append(val)
                i = skip_ws(body, i)
                if col < 4:
                    if i >= n or body[i] != ",":
                        snippet = body[i : i + 40]
                        raise RuntimeError(f"Expected comma after col {col} near {snippet!r}")
                    i += 1
            i = skip_ws(body, i)
            if i < n and body[i] == ",":
                i += 1
            i = skip_ws(body, i)
            if i >= n or body[i] != "}":
                snippet = body[i : i + 40]
                raise RuntimeError(f"Expected closing brace in kStrings near {snippet!r}")
            i += 1
            rows.append((cols[0], cols[1], cols[2], cols[3], cols[4]))
        elif body[i] == ",":
            i += 1
        else:
            snippet = body[i : i + 40]
            raise RuntimeError(f"Unexpected token in kStrings near {snippet!r}")
    return rows, tail


def check_kstrings_integrity(rows: Sequence[Tuple[str, str, str, str, str]]) -> List[str]:
    """Validate duplicate keys, empty entries, UTF-8 validity, U+2014 ban, and printf parity."""
    errors: List[str] = []
    seen: Set[str] = set()
    for idx, row in enumerate(rows):
        en = row[0]
        if en in seen:
            errors.append(f"kStrings[{idx}]: duplicate English key {en!r}")
        seen.add(en)
        for col_i, val in enumerate(row):
            lang = LANG_NAMES[col_i]
            if not val:
                errors.append(f"kStrings[{idx}] ({en!r}): empty {lang} translation")
            try:
                val.encode("utf-8", errors="strict")
            except UnicodeEncodeError:
                errors.append(f"kStrings[{idx}] ({en!r}): invalid UTF-8 in {lang}")
            if EM_DASH in val:
                errors.append(f"kStrings[{idx}] ({en!r}): U+2014 em dash in {lang}")

        en_specs, en_all_pct = extract_printf_tokens(en)
        for col_i in range(1, 5):
            lang = LANG_NAMES[col_i]
            tr_specs, tr_all_pct = extract_printf_tokens(row[col_i])
            if tr_specs != en_specs:
                errors.append(
                    f"kStrings[{idx}] ({en!r}): printf spec mismatch in {lang}: "
                    f"en={en_specs} vs {lang}={tr_specs}"
                )
            elif en_specs and tr_all_pct != en_all_pct:
                errors.append(
                    f"kStrings[{idx}] ({en!r}): stray/% escape mismatch in {lang}: "
                    f"en={en_all_pct} vs {lang}={tr_all_pct}"
                )
    return errors


def resolve_runtime(
    kmap: Dict[str, Tuple[str, str, str, str, str]],
    en: str,
    ru_arg: Optional[str] = None,
) -> List[str]:
    """Mirror i18n::tr_lang(l, en, ru) in mods/coop/i18n.h for all 5 languages."""
    entry = kmap.get(en)
    if entry is not None:
        ru = entry[1] if entry[1] else (ru_arg if ru_arg else en)
        hu = entry[2] if entry[2] else en
        es = entry[3] if entry[3] else en
        zh = entry[4] if entry[4] else en
        return [en, ru, hu, es, zh]
    ru = ru_arg if ru_arg else en
    return [en, ru, en, en, en]


def _extract_ternary_pair(expr: str) -> Optional[Tuple[str, str]]:
    """Extract (a, b) if expr has the shape `cond ? \"a\" : \"b\"`."""
    q = expr.find("?")
    if q < 0:
        return None
    rest = expr[q + 1 :]
    # Split on top-level ':' outside strings
    i = 0
    n = len(rest)
    depth = 0
    colon_idx = -1
    while i < n:
        c = rest[i]
        if c == '"':
            _, i = parse_cpp_string(rest, i)
            continue
        if c == "'":
            i += 1
            while i < n:
                if rest[i] == "\\" and i + 1 < n:
                    i += 2
                elif rest[i] == "'":
                    i += 1
                    break
                else:
                    i += 1
            continue
        if c in "([{":
            depth += 1
        elif c in ")]}":
            depth -= 1
        elif c == ":" and depth == 0:
            colon_idx = i
            break
        i += 1
    if colon_idx < 0:
        return None
    left = is_pure_string_expr(rest[:colon_idx])
    right = is_pure_string_expr(rest[colon_idx + 1 :])
    if left is not None and right is not None:
        return left, right
    return None


# Call patterns matching all localization helpers across mods/coop/ (survives file splits).
CALL_PATTERNS: Sequence[Tuple[re.Pattern[str], str, int, int]] = (
    (re.compile(r"\bi18n::tr\s*\("), "i18n::tr", 0, 1),  # re_lint: not-a-sym
    (re.compile(r"\bi18n::tr_lang\s*\("), "i18n::tr_lang", 1, 2),  # re_lint: not-a-sym
    (re.compile(r"\bspaceext::tr\s*\("), "spaceext::tr", 0, 1),  # re_lint: not-a-sym
    (re.compile(r"(?<![A-Za-z0-9_:.>])T\s*\("), "T", 0, 1),
    (re.compile(r"(?<![A-Za-z0-9_:.>])tr\s*\("), "tr", 0, 1),
    (re.compile(r"\badd_static_label\s*\("), "add_static_label", 2, 3),
)


class DirectCall:
    __slots__ = ("rel_path", "line", "kind", "en", "ru_arg", "has_second_arg")

    def __init__(
        self,
        rel_path: str,
        line: int,
        kind: str,
        en: str,
        ru_arg: Optional[str],
        has_second_arg: bool,
    ) -> None:
        self.rel_path = rel_path
        self.line = line
        self.kind = kind
        self.en = en
        self.ru_arg = ru_arg
        self.has_second_arg = has_second_arg


def scan_coop_sources(
    coop_dir: str,
    i18n_tail: str,
    kmap: Dict[str, Tuple[str, str, str, str, str]],
) -> Tuple[List[DirectCall], Dict[str, Set[str]]]:
    """Scan all mods/coop/*.cpp and *.h (excluding i18n.h) for direct calls and all literals."""
    calls: List[DirectCall] = []
    literal_sources: Dict[str, Set[str]] = {}

    # Literals used inside i18n.h helper functions after kStrings[] (setting_value, parts_count_text, etc.)
    for lit in extract_all_narrow_literals(i18n_tail):
        literal_sources.setdefault(lit, set()).add("i18n.h")

    # Pipe-delimited setting value lists in settings_core.h (passed through i18n::setting_value)
    if os.path.isfile(SETTINGS_CORE_H):
        with open(SETTINGS_CORE_H, encoding="utf-8", errors="replace") as f:
            sc_clean = strip_cpp_comments(f.read())
        for lit in extract_all_narrow_literals(sc_clean):
            if "|" in lit:
                for part in lit.split("|"):
                    if part:
                        literal_sources.setdefault(part, set()).add("settings_core.h:pipe")

    source_files: List[Tuple[str, str]] = []
    for dp, _, fns in os.walk(coop_dir):
        for fn in sorted(fns):
            if not fn.endswith((".cpp", ".h")):
                continue
            if dp == coop_dir and fn in ("i18n.h", "i18n.cpp"):
                continue
            full_path = os.path.join(dp, fn)
            rel_path = os.path.relpath(full_path, coop_dir).replace(os.sep, "/")
            source_files.append((rel_path, full_path))
    source_files.sort()

    for rel_path, full_path in source_files:
        with open(full_path, encoding="utf-8", errors="replace") as f:
            raw = f.read()
        clean = strip_cpp_comments(raw)

        for lit in extract_all_narrow_literals(clean):
            literal_sources.setdefault(lit, set()).add(rel_path)

        for pat, kind, en_idx, ru_idx in CALL_PATTERNS:
            for mm in pat.finditer(clean):
                open_paren = mm.end() - 1
                args, _ = split_call_args(clean, open_paren)
                if not args or len(args) <= en_idx:
                    continue
                en_expr = args[en_idx]
                if "const char*" in en_expr:
                    continue
                ru_expr = args[ru_idx] if len(args) > ru_idx else None
                line = clean.count("\n", 0, mm.start()) + 1

                en_val = is_pure_string_expr(en_expr)
                if en_val is not None:
                    ru_val = is_pure_string_expr(ru_expr) if ru_expr is not None else None
                    calls.append(
                        DirectCall(
                            rel_path=rel_path,
                            line=line,
                            kind=kind,
                            en=en_val,
                            ru_arg=ru_val,
                            has_second_arg=ru_expr is not None,
                        )
                    )
                    continue

                tern = _extract_ternary_pair(en_expr)
                if tern is not None:
                    ru_tern = _extract_ternary_pair(ru_expr) if ru_expr is not None else None
                    calls.append(
                        DirectCall(
                            rel_path=rel_path,
                            line=line,
                            kind=kind + ":ternary",
                            en=tern[0],
                            ru_arg=ru_tern[0] if ru_tern else None,
                            has_second_arg=ru_expr is not None,
                        )
                    )
                    calls.append(
                        DirectCall(
                            rel_path=rel_path,
                            line=line,
                            kind=kind + ":ternary",
                            en=tern[1],
                            ru_arg=ru_tern[1] if ru_tern else None,
                            has_second_arg=ru_expr is not None,
                        )
                    )

    return calls, literal_sources


def scan_tests_literals(tests_dir: str) -> Set[str]:
    """Collect string literals from tests/ (for diagnostic reporting of dead keys referenced by tests)."""
    out: Set[str] = set()
    if not os.path.isdir(tests_dir):
        return out
    for fn in sorted(os.listdir(tests_dir)):
        if not fn.endswith((".cpp", ".h")):
            continue
        p = os.path.join(tests_dir, fn)
        with open(p, encoding="utf-8", errors="replace") as f:
            clean = strip_cpp_comments(f.read())
        out |= extract_all_narrow_literals(clean)
    return out


def build_active_dictionary(
    kmap: Dict[str, Tuple[str, str, str, str, str]],
    calls: Sequence[DirectCall],
    literal_sources: Dict[str, Set[str]],
) -> Tuple[Dict[str, List[str]], Set[str], Set[str]]:
    """Compute exact sorted {en: [en, ru, hu, es, zh]} for all active direct and indirect keys."""
    resolved: Dict[str, List[str]] = {}
    direct_keys: Set[str] = set()

    for c in calls:
        direct_keys.add(c.en)
        val = resolve_runtime(kmap, c.en, c.ru_arg)
        prev = resolved.get(c.en)
        if prev is None:
            resolved[c.en] = val
        elif prev != val:
            # Prefer a call with a non-fallback Russian translation if mixed outside kStrings[]
            if prev[1] == c.en and val[1] != c.en:
                resolved[c.en] = val

    indirect_keys: Set[str] = set()
    for en in kmap:
        if en not in direct_keys and en in literal_sources:
            indirect_keys.add(en)
            resolved[en] = resolve_runtime(kmap, en, None)

    sorted_dict = {k: resolved[k] for k in sorted(resolved.keys())}
    return sorted_dict, direct_keys, indirect_keys


def print_stats(
    kmap: Dict[str, Tuple[str, str, str, str, str]],
    calls: Sequence[DirectCall],
    direct_keys: Set[str],
    indirect_keys: Set[str],
    literal_sources: Dict[str, Set[str]],
    list_dead: bool = False,
    list_live_fallbacks: bool = False,
) -> Tuple[List[DirectCall], List[DirectCall], List[str]]:
    """Print audit statistics and return (redundant_2arg, live_fallback_2arg, dead_keys)."""
    redundant_2arg = [c for c in calls if c.has_second_arg and c.en in kmap]
    live_fallback_2arg = [c for c in calls if c.has_second_arg and c.en not in kmap]
    one_arg_calls = [c for c in calls if not c.has_second_arg]
    dead_keys = sorted(k for k in kmap if k not in direct_keys and k not in literal_sources)

    tests_lits = scan_tests_literals(TESTS_DIR)
    dead_in_tests = [k for k in dead_keys if k in tests_lits]

    active_total = len(direct_keys) + len(indirect_keys)
    print(f"i18n_audit_check: kStrings[] entries   : {len(kmap)}")
    print(f"i18n_audit_check: active keys total    : {active_total} (direct={len(direct_keys)}, indirect={len(indirect_keys)})")
    print(f"i18n_audit_check: direct calls total   : {len(calls)} (1-arg={len(one_arg_calls)}, 2-arg={len(calls) - len(one_arg_calls)})")
    print(f"i18n_audit_check: redundant 2-arg calls: {len(redundant_2arg)} (en already in kStrings[])")
    print(f"i18n_audit_check: live fallback 2-arg  : {len(live_fallback_2arg)} (en NOT in kStrings[], 2nd arg is live RU)")
    print(f"i18n_audit_check: dead keys in kStrings: {len(dead_keys)} ({len(dead_in_tests)} referenced only in tests/)")

    if list_live_fallbacks and live_fallback_2arg:
        print("  Live fallback 2-arg calls (must add to kStrings[] before dropping 2nd arg):")
        for c in live_fallback_2arg:
            print(f"    {c.rel_path}:{c.line} [{c.kind}] {c.en!r} -> ru={c.ru_arg!r}")

    if list_dead and dead_keys:
        print("  Dead keys in kStrings[]:")
        for k in dead_keys:
            tag = " [tests/]" if k in tests_lits else ""
            print(f"    {k!r}{tag}")

    return redundant_2arg, live_fallback_2arg, dead_keys


def cmd_capture(baseline_path: str, list_dead: bool, list_live_fallbacks: bool) -> int:
    rows, i18n_tail = parse_kstrings(I18N_H)
    integrity_errors = check_kstrings_integrity(rows)
    if integrity_errors:
        print(f"FAIL: {len(integrity_errors)} kStrings[] integrity error(s):")
        for err in integrity_errors[:30]:
            print(f"  {err}")
        return 1

    kmap = {r[0]: r for r in rows}
    calls, literal_sources = scan_coop_sources(COOP_DIR, i18n_tail, kmap)
    active_dict, direct_keys, indirect_keys = build_active_dictionary(kmap, calls, literal_sources)

    os.makedirs(os.path.dirname(os.path.abspath(baseline_path)), exist_ok=True)
    with open(baseline_path, "w", encoding="utf-8", newline="\n") as f:
        json.dump(active_dict, f, ensure_ascii=False, indent=2, sort_keys=True)
        f.write("\n")

    print_stats(kmap, calls, direct_keys, indirect_keys, literal_sources, list_dead, list_live_fallbacks)
    print(f"CAPTURED {len(active_dict)} active keys -> {baseline_path}")
    return 0


def cmd_verify(baseline_path: str, list_dead: bool, list_live_fallbacks: bool) -> int:
    if not os.path.isfile(baseline_path):
        print(f"FAIL: baseline file not found: {baseline_path}")
        print("Run with --capture first to generate the golden baseline.")
        return 1

    with open(baseline_path, encoding="utf-8") as f:
        baseline: Dict[str, List[str]] = json.load(f)

    rows, i18n_tail = parse_kstrings(I18N_H)
    failures: List[str] = []
    warnings: List[str] = []

    integrity_errors = check_kstrings_integrity(rows)
    failures.extend(integrity_errors)

    kmap = {r[0]: r for r in rows}
    calls, literal_sources = scan_coop_sources(COOP_DIR, i18n_tail, kmap)
    _, direct_keys, indirect_keys = build_active_dictionary(kmap, calls, literal_sources)

    # 1. Verify every direct localization callsite in mods/coop/
    seen_new_warned: Set[str] = set()
    for c in calls:
        actual = resolve_runtime(kmap, c.en, c.ru_arg)
        expected = baseline.get(c.en)
        if expected is not None:
            if actual != expected:
                upgraded_fallback = (
                    c.en in kmap
                    and expected[2] == c.en
                    and expected[3] == c.en
                    and expected[4] == c.en
                    and actual[0] == expected[0]
                    and actual[1] == expected[1]
                    and all(bool(actual[i]) for i in range(2, 5))
                )
                if not upgraded_fallback:
                    diffs = [
                        f"{LANG_NAMES[i]}: expected={expected[i]!r} got={actual[i]!r}"
                        for i in range(5)
                        if expected[i] != actual[i]
                    ]
                    failures.append(
                        f"{c.rel_path}:{c.line} [{c.kind}] key {c.en!r} regressed: " + "; ".join(diffs)
                    )
        else:
            if c.en not in kmap and not c.ru_arg:
                failures.append(
                    f"{c.rel_path}:{c.line} [{c.kind}] key {c.en!r} is neither in baseline, "
                    "kStrings[], nor given a 2nd-arg RU fallback (possible typo or lost key)"
                )
            elif c.en not in seen_new_warned:
                seen_new_warned.add(c.en)
                warnings.append(f"new active key not in baseline: {c.en!r} ({c.rel_path}:{c.line})")

    # 2. Verify every indirect/table-driven key from baseline whose literal is still active in mods/coop/
    for en, expected in sorted(baseline.items()):
        if en in direct_keys:
            continue
        if en in literal_sources:
            actual = resolve_runtime(kmap, en, None)
            if actual != expected:
                srcs = ", ".join(sorted(literal_sources[en])[:4])
                diffs = [
                    f"{LANG_NAMES[i]}: expected={expected[i]!r} got={actual[i]!r}"
                    for i in range(5)
                    if expected[i] != actual[i]
                ]
                failures.append(
                    f"indirect key {en!r} (referenced in {srcs}) regressed: " + "; ".join(diffs)
                )

    _, live_fallback_2arg, _ = print_stats(
        kmap, calls, direct_keys, indirect_keys, literal_sources, list_dead, list_live_fallbacks
    )
    for c in live_fallback_2arg:
        failures.append(
            f"{c.rel_path}:{c.line} [{c.kind}] key {c.en!r} is missing from kStrings[] "
            "(live 2-arg RU fallback lacks HU/ES/ZH translations)"
        )

    if warnings:
        print(f"WARN: {len(warnings)} warning(s):")
        for w in warnings[:20]:
            print(f"  {w}")

    if failures:
        print(f"FAIL: {len(failures)} i18n equivalence regression(s) detected:")
        for err in failures[:40]:
            print(f"  {err}")
        if len(failures) > 40:
            print(f"  ... and {len(failures) - 40} more")
        return 1

    print(f"PASS: all active i18n keys match {baseline_path} across all 5 languages (en, ru, hu, es, zh)")
    return 0


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = argparse.ArgumentParser(description="SporeCoop 5-language i18n equivalence audit")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--capture", action="store_true", help="Capture active translations to golden baseline JSON")
    mode.add_argument("--verify", action="store_true", help="Verify current repo against golden baseline JSON (default)")
    parser.add_argument("--baseline", default=DEFAULT_BASELINE, help="Path to golden_i18n_baseline.json")
    parser.add_argument("--list-dead", action="store_true", help="List dead keys in kStrings[]")
    parser.add_argument("--list-live-fallbacks", action="store_true", help="List 2-arg calls whose key is not in kStrings[]")
    args = parser.parse_args(argv)

    if args.capture:
        return cmd_capture(args.baseline, args.list_dead, args.list_live_fallbacks)
    return cmd_verify(args.baseline, args.list_dead, args.list_live_fallbacks)


if __name__ == "__main__":
    sys.exit(main())
