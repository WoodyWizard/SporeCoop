#!/usr/bin/env python3
"""Static guard linter for SporeCoop native memory/vcall footguns.

Scans mods/**/*.cpp and mods/**/*.h for:
  1. Off-by-N / under-sized `readable(...)` guards:
     - `readable(base + X, N)` immediately followed (same statement or guarded next 2 lines)
       by `F<T>(base, Y)`, `field<T>(base, Y)`, or `*(T*)(base + Y)` where `Y < X` or
       `Y + sizeof(T) > X + N`.
     - `readable(base, N)` immediately followed (same statement or guarded next 2 lines)
       by `F<T>(base, Y)`, `field<T>(base, Y)`, or `*(T*)(base + Y)` where `Y + sizeof(T) > N`.
  2. Suspicious `vcall` cast calls:
     - Raw hex byte offset passed as vtable index without `/ 4` (e.g. `vcall<void*>(p, 0x0C, ...)`).
     - `vcall<void*>(spatial_ptr, 0x0C / 4, <typeId>)` on a `cSpatialObject*` pointer
       (`spatial`, `game::spatial(...)`, or `+ 0x70` / `+ 0xC0` subobject), where `Cast` lives
       at vtable `+0xB8` rather than `+0x0C` (unless annotated with `// lint:ok-vcall-0c` or
       an explicit `COOP_FIX` off-branch paired with `+0xB8` / `kSpatialCastVtableSlot`).
  3. Zero/negative `readable(...)` bounds, undersized `vcall` receiver guards, and multiline
     early-exit negative guards:
     - `readable(ptr, 0)` or `readable(ptr + X, 0)` or negative size.
     - `vcall<...>(ptr, ...)` immediately after `readable(ptr, N)` with `N < 4` or
       `readable(ptr + X, N)` with `X > 0`.
     - `if (!readable(base, N)) return/continue/break;` (single-line, next-line, or braced
       multiline block) followed within the same scope by `F<T>(base, OFF)` / `field<T>` /
       `*(T*)(base + OFF)` outside the guarded `[0, N)` or `[X, X + N)` range.

Run by `make test` (`unit-lint`). Supports `--self-test` to verify detection and zero false positives.
"""
import glob
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# Match readable((cast*)var + OFF, SIZE)
RX_READ_OFF = re.compile(
    r'\breadable\s*\(\s*(?:\([^)]+\)\s*)?([A-Za-z_]\w*)\s*\+\s*'
    r'(0x[0-9a-fA-F]+|\d+)[uUlL]*\s*,\s*(0x[0-9a-fA-F]+|\d+)[uUlL]*\s*\)'
)

# Match readable((cast*)var, SIZE)
RX_READ_BASE = re.compile(
    r'\breadable\s*\(\s*(?:\([^)]+\)\s*)?([A-Za-z_]\w*)\s*,\s*'
    r'(0x[0-9a-fA-F]+|\d+)[uUlL]*\s*\)'
)

# Match F<T>(var, OFF) / field<T>(var, OFF) / skg::field<T>(var, OFF)
RX_FIELD = re.compile(
    r'(?:(?:skg::)?(?:field|F))\s*<\s*([^>]+?)\s*>\s*\(\s*([A-Za-z_]\w*)\s*,\s*'
    r'(0x[0-9a-fA-F]+|\d+)[uUlL]*\s*\)'
)

# Match *(T*)((cast*)var + OFF)
RX_DEREF = re.compile(
    r'\*\s*\(\s*(?:const\s+)?([^)*]+?)\s*\*\s*\)\s*\(\s*(?:\([^)]+\)\s*)?'
    r'([A-Za-z_]\w*)\s*\+\s*(0x[0-9a-fA-F]+|\d+)[uUlL]*\s*\)'
)

# Match vcall<...>(expr, 0xHEX, ...) where the index is a raw hex literal without `/ 4`
RX_VCALL_RAW_HEX = re.compile(
    r'\bvcall\s*<[^>]+>\s*\([^,]+,\s*(0x[0-9a-fA-F]+)[uUlL]*\s*(?:,|\))'
)

# Match vcall<void*>(receiver, 0x0C / 4, <typeId>)
RX_VCALL_0C_CAST = re.compile(
    r'\bvcall\s*<\s*void\s*\*\s*>\s*\(\s*([^,]+?)\s*,\s*'
    r'(?:0x0*[cC]\s*/\s*4|3)\s*,\s*((?:\([^)]*\)\s*)?[^,)]+)\)'
)

# Receivers that indicate a cSpatialObject* subobject (Cast is at +0xB8, not +0x0C)
RX_SPATIAL_RECV = re.compile(
    r'(?:\bspatial\w*\b|\bgame::spatial\s*\(|\+\s*0x(?:70|c0|C0)\b)'
)

# Match readable(expr, 0) or readable(expr, -N)
RX_READ_BAD_SZ = re.compile(
    r'\breadable\s*\([^,]+,\s*(-\s*(?:0x[0-9a-fA-F]+|\d+)|0x0+|0)[uUlL]*\s*\)'
)

# Match negated !readable((cast*)var + OFF, SIZE) and !readable((cast*)var, SIZE)
RX_NEG_READ_OFF = re.compile(
    r'!\s*(?:skg::)?readable\s*\(\s*(?:\([^)]+\)\s*)?([A-Za-z_]\w*)\s*\+\s*'
    r'(0x[0-9a-fA-F]+|\d+)[uUlL]*\s*,\s*(0x[0-9a-fA-F]+|\d+)[uUlL]*\s*\)'
)
RX_NEG_READ_BASE = re.compile(
    r'!\s*(?:skg::)?readable\s*\(\s*(?:\([^)]+\)\s*)?([A-Za-z_]\w*)\s*,\s*'
    r'(0x[0-9a-fA-F]+|\d+)[uUlL]*\s*\)'
)

# Match vcall<...>(var, ...) receiver variable
RX_VCALL_RECV = re.compile(
    r'\bvcall\s*<[^>]+>\s*\(\s*(?:\([^)]+\)\s*)?([A-Za-z_]\w*)\s*,'
)

# 4-byte type ID argument (hex literal or k*TypeId constant)
RX_TYPE_ID_ARG = re.compile(
    r'(?:0x[0-9a-fA-F]{4,}[uUlL]*|\bk[A-Z]\w*Type(?:Id)?\b)'
)

TYPE_SIZES = {
    'uint8_t': 1, 'int8_t': 1, 'char': 1, 'unsigned char': 1, 'bool': 1, 'BYTE': 1,
    'uint16_t': 2, 'int16_t': 2, 'short': 2, 'unsigned short': 2, 'WORD': 2,
    'uint32_t': 4, 'int32_t': 4, 'int': 4, 'unsigned': 4, 'unsigned int': 4,
    'float': 4, 'DWORD': 4, 'uintptr_t': 4, 'intptr_t': 4, 'long': 4, 'unsigned long': 4,
    'uint64_t': 8, 'int64_t': 8, 'double': 8,
}


def strip_comment(line):
    return line.split('//', 1)[0]


def type_size(t):
    t = t.strip()
    if '*' in t:
        return 4
    t = re.sub(r'\b(?:const|volatile)\b', '', t).strip()
    return TYPE_SIZES.get(t, 0)


def is_guard_line(code):
    s = code.lstrip()
    return s.startswith('if') or s.startswith('else if') or s.startswith('while') or s.startswith('} else if')


def iter_accesses(text):
    for m in RX_FIELD.finditer(text):
        yield m.group(1), m.group(2), int(m.group(3), 0)
    for m in RX_DEREF.finditer(text):
        yield m.group(1), m.group(2), int(m.group(3), 0)


def has_readable_for(text, var):
    return bool(re.search(rf'\breadable\s*\((?:[^()]|\([^)]*\))*\b{re.escape(var)}\b', text))


def is_negated_readable(code, start):
    prefix = code[:start].rstrip()
    if prefix.endswith('skg::'):
        prefix = prefix[:-5].rstrip()
    return prefix.endswith('!')


def extract_if_condition(lines, idx):
    """Return (cond_text, tail_after_paren, end_idx) for a single- or multi-line `if (...)`
    starting at `idx`, or (None, None, idx)."""
    code = strip_comment(lines[idx])
    s = code.lstrip()
    if not re.match(r'^(?:\}\s*)?(?:else\s+)?if\b', s):
        return None, None, idx
    pos = code.find('(')
    if pos == -1:
        return None, None, idx
    depth = 0
    parts = []
    max_end = min(len(lines), idx + 12)
    for li in range(idx, max_end):
        lc = strip_comment(lines[li])
        start_c = pos if li == idx else 0
        for ci in range(start_c, len(lc)):
            ch = lc[ci]
            if ch == '(':
                depth += 1
                if depth == 1:
                    continue
            elif ch == ')':
                depth -= 1
                if depth == 0:
                    return ''.join(parts), lc[ci + 1:], li
            if depth >= 1:
                parts.append(ch)
        parts.append(' ')
    return None, None, idx


def find_early_exit_body(lines, idx, tail):
    """If the `if (...)` statement at `idx` unconditionally exits (return/continue/break),
    return the first line index immediately after the `if` statement."""
    n_lines = len(lines)
    t = tail.strip()
    if t:
        if '{' in t:
            after = t.split('{', 1)[1]
            if '}' in after:
                inside = after.split('}', 1)[0]
                return (idx + 1) if re.search(r'\b(?:return|continue|break)\b', inside) else None
            depth = t.count('{') - t.count('}')
            has_exit = bool(re.search(r'\b(?:return|continue|break)\b', after))
            for k in range(idx + 1, min(n_lines, idx + 9)):
                ck = strip_comment(lines[k])
                if re.search(r'\b(?:return|continue|break)\b', ck):
                    has_exit = True
                depth += ck.count('{') - ck.count('}')
                if depth <= 0:
                    return (k + 1) if has_exit else None
            return None
        return (idx + 1) if re.search(r'\b(?:return|continue|break)\b', t) else None
    if idx + 1 >= n_lines:
        return None
    nxt = strip_comment(lines[idx + 1]).strip()
    if nxt.startswith('{'):
        depth = nxt.count('{') - nxt.count('}')
        has_exit = bool(re.search(r'\b(?:return|continue|break)\b', nxt))
        if depth <= 0:
            return (idx + 2) if has_exit else None
        for k in range(idx + 2, min(n_lines, idx + 10)):
            ck = strip_comment(lines[k])
            if re.search(r'\b(?:return|continue|break)\b', ck):
                has_exit = True
            depth += ck.count('{') - ck.count('}')
            if depth <= 0:
                return (k + 1) if has_exit else None
        return None
    if re.search(r'\b(?:return|continue|break)\b', nxt):
        return idx + 2
    return None


def check_lines(rel, lines):
    findings = []
    n_lines = len(lines)

    for idx, raw_line in enumerate(lines):
        lineno = idx + 1
        code = strip_comment(raw_line)
        if not code.strip():
            continue

        # --- Check 1 & Check 3: readable(...) bounds & negative early-exit guards ---
        if 'readable' in code:
            # Check 3a: readable(ptr, 0) or negative size
            if 'lint:ok-readable' not in raw_line:
                for m in RX_READ_BAD_SZ.finditer(code):
                    findings.append(
                        f'{rel}:{lineno}: readable(...) called with non-positive size {m.group(1).strip()}'
                    )

            # --- Check 1a: readable(var + OFF, SIZE) ---
            for m in RX_READ_OFF.finditer(code):
                var = m.group(1)
                off = int(m.group(2), 0)
                sz = int(m.group(3), 0)
                if 'lint:ok-readable' in raw_line:
                    continue
                is_neg = is_negated_readable(code, m.start())

                # Check remainder of same statement up to ';' or next readable on var
                rest = code[m.end():]
                stmt_part = rest.split(';', 1)[0]
                if not is_neg and not has_readable_for(stmt_part, var):
                    for t, fvar, foff in iter_accesses(stmt_part):
                        if fvar != var:
                            continue
                        tsz = type_size(t)
                        if foff < off or (tsz and foff + tsz > off + sz):
                            findings.append(
                                f'{rel}:{lineno}: readable({var} + 0x{off:X}, {sz}) does not cover '
                                f'<{t.strip()}>({var}, 0x{foff:X})'
                            )
                    if off > 0:
                        for vm in RX_VCALL_RECV.finditer(stmt_part):
                            if vm.group(1) == var:
                                findings.append(
                                    f'{rel}:{lineno}: readable({var} + 0x{off:X}, {sz}) does not cover '
                                    f'vcall<{var}> vtable pointer at +0x0'
                                )

                # If this line is a positive guard (if / else if / while), also check next 2 lines
                if is_guard_line(code) and not is_neg:
                    for j in range(1, 3):
                        if idx + j >= n_lines:
                            break
                        nxt_raw = lines[idx + j]
                        nxt = strip_comment(nxt_raw)
                        if 'lint:ok-readable' in nxt_raw:
                            continue
                        if '}' in nxt:
                            break
                        if has_readable_for(nxt, var):
                            break
                        if re.search(rf'\b{re.escape(var)}\s*=(?!=)', nxt):
                            break
                        for t, fvar, foff in iter_accesses(nxt):
                            if fvar != var:
                                continue
                            tsz = type_size(t)
                            if foff < off or (tsz and foff + tsz > off + sz):
                                findings.append(
                                    f'{rel}:{lineno}->{lineno + j}: readable({var} + 0x{off:X}, {sz}) '
                                    f'does not cover <{t.strip()}>({var}, 0x{foff:X})'
                                )

            # --- Check 1b: readable(var, SIZE) ---
            for m in RX_READ_BASE.finditer(code):
                var = m.group(1)
                sz = int(m.group(2), 0)
                if 'lint:ok-readable' in raw_line:
                    continue
                is_neg = is_negated_readable(code, m.start())

                rest = code[m.end():]
                stmt_part = rest.split(';', 1)[0]
                if not is_neg and not has_readable_for(stmt_part, var):
                    for t, fvar, foff in iter_accesses(stmt_part):
                        if fvar != var:
                            continue
                        tsz = type_size(t) or 1
                        if foff + tsz > sz:
                            findings.append(
                                f'{rel}:{lineno}: readable({var}, 0x{sz:X}) does not cover '
                                f'<{t.strip()}>({var}, 0x{foff:X}) (needs 0x{foff + tsz:X})'
                            )
                    if 0 < sz < 4:
                        for vm in RX_VCALL_RECV.finditer(stmt_part):
                            if vm.group(1) == var:
                                findings.append(
                                    f'{rel}:{lineno}: readable({var}, 0x{sz:X}) does not cover '
                                    f'vcall<{var}> vtable pointer (needs 0x4)'
                                )

                if is_guard_line(code) and not is_neg:
                    for j in range(1, 3):
                        if idx + j >= n_lines:
                            break
                        nxt_raw = lines[idx + j]
                        nxt = strip_comment(nxt_raw)
                        if 'lint:ok-readable' in nxt_raw:
                            continue
                        if '}' in nxt:
                            break
                        if has_readable_for(nxt, var):
                            break
                        if re.search(rf'\b{re.escape(var)}\s*=(?!=)', nxt):
                            break
                        for t, fvar, foff in iter_accesses(nxt):
                            if fvar != var:
                                continue
                            tsz = type_size(t) or 1
                            if foff + tsz > sz:
                                findings.append(
                                    f'{rel}:{lineno}->{lineno + j}: readable({var}, 0x{sz:X}) '
                                    f'does not cover <{t.strip()}>({var}, 0x{foff:X}) (needs 0x{foff + tsz:X})'
                                )
                        if not is_neg and 0 < sz < 4:
                            for vm in RX_VCALL_RECV.finditer(nxt):
                                if vm.group(1) == var:
                                    findings.append(
                                        f'{rel}:{lineno}->{lineno + j}: readable({var}, 0x{sz:X}) does not cover '
                                        f'vcall<{var}> vtable pointer (needs 0x4)'
                                    )

        # --- Check 3c: single- or multi-line early-exit negative guards (`if (!readable(...)) return/continue/break;`) ---
        cond_text, cond_tail, cond_end = extract_if_condition(lines, idx)
        if cond_text is not None and 'readable' in cond_text and '&&' not in cond_text:
            cond_ok_annotated = any('lint:ok-readable' in lines[k] for k in range(idx, cond_end + 1))
            neg_body_start = find_early_exit_body(lines, cond_end, cond_tail) if not cond_ok_annotated else None
            if neg_body_start is not None:
                by_var = {}
                for m in RX_NEG_READ_OFF.finditer(cond_text):
                    by_var.setdefault(m.group(1), []).append((int(m.group(2), 0), int(m.group(3), 0)))
                for m in RX_NEG_READ_BASE.finditer(cond_text):
                    by_var.setdefault(m.group(1), []).append((0, int(m.group(2), 0)))
                for var, ranges in by_var.items():
                    depth = 0
                    skip_until_depth = None
                    skip_stmt_lines = 0
                    for j in range(neg_body_start, min(n_lines, neg_body_start + 25)):
                        nxt_raw = lines[j]
                        nxt = strip_comment(nxt_raw)
                        opens = nxt.count('{')
                        closes = nxt.count('}')
                        if depth == 0 and closes > opens:
                            break
                        if skip_until_depth is not None:
                            depth += opens - closes
                            if depth <= skip_until_depth:
                                skip_until_depth = None
                            if depth < 0:
                                break
                            continue
                        if skip_stmt_lines > 0:
                            if opens > closes:
                                skip_until_depth = depth
                                skip_stmt_lines = 0
                                depth += opens - closes
                                continue
                            skip_stmt_lines -= 1
                            depth += opens - closes
                            if depth < 0:
                                break
                            continue
                        if 'lint:ok-readable' in nxt_raw:
                            depth += opens - closes
                            if depth < 0:
                                break
                            continue
                        if has_readable_for(nxt, var):
                            # An outer-level early-exit negative guard on `var` supersedes the outer range
                            # (and gets checked by its own Check 3c pass). A nested positive/inline readable
                            # guard only covers its own inner block or statement, not subsequent outer lines.
                            sub_cond, sub_tail, sub_end = extract_if_condition(lines, j)
                            if (
                                depth == 0
                                and sub_cond is not None
                                and '&&' not in sub_cond
                                and (RX_NEG_READ_OFF.search(sub_cond) or RX_NEG_READ_BASE.search(sub_cond))
                                and find_early_exit_body(lines, sub_end, sub_tail) is not None
                            ):
                                break
                            if opens > closes:
                                skip_until_depth = depth
                            elif sub_cond is not None:
                                st = sub_tail.strip()
                                if '{' in st and '}' not in st:
                                    skip_until_depth = depth
                                elif not st:
                                    skip_stmt_lines = (sub_end - j) + 1
                                elif sub_end > j:
                                    skip_stmt_lines = sub_end - j
                            depth += opens - closes
                            if depth < 0:
                                break
                            continue
                        if re.search(rf'\b{re.escape(var)}\s*=(?!=)', nxt):
                            break
                        for t, fvar, foff in iter_accesses(nxt):
                            if fvar != var:
                                continue
                            tsz = type_size(t) or 1
                            if not any(off <= foff and foff + tsz <= off + sz for off, sz in ranges):
                                if len(ranges) == 1 and ranges[0][0] == 0:
                                    gdesc = f'readable({var}, 0x{ranges[0][1]:X})'
                                    need = f' (needs 0x{foff + tsz:X})'
                                elif len(ranges) == 1:
                                    gdesc = f'readable({var} + 0x{ranges[0][0]:X}, {ranges[0][1]})'
                                    need = ''
                                else:
                                    gdesc = ', '.join(
                                        f'0x{o:X}+0x{s:X}' for o, s in ranges
                                    )
                                    gdesc = f'readable({var} [{gdesc}])'
                                    need = ''
                                findings.append(
                                    f'{rel}:{lineno}->{j + 1}: {gdesc} does not cover '
                                    f'<{t.strip()}>({var}, 0x{foff:X}){need}'
                                )
                        if all(o == 0 and 0 < s < 4 for o, s in ranges):
                            for vm in RX_VCALL_RECV.finditer(nxt):
                                if vm.group(1) == var:
                                    findings.append(
                                        f'{rel}:{lineno}->{j + 1}: readable({var}, 0x{ranges[0][1]:X}) '
                                        f'does not cover vcall<{var}> vtable pointer (needs 0x4)'
                                    )
                        depth += opens - closes
                        if depth < 0:
                            break

        # --- Check 2: Suspicious vcall cast / raw hex byte-offset slot ---
        if 'vcall' in code and 'lint:ok-vcall-0c' not in raw_line:
            for m in RX_VCALL_RAW_HEX.finditer(code):
                raw_hex = m.group(1)
                findings.append(
                    f'{rel}:{lineno}: vcall passes raw hex byte offset {raw_hex} instead of vtable index ({raw_hex} / 4)'
                )

            for m in RX_VCALL_0C_CAST.finditer(code):
                recv = m.group(1).strip()
                arg = m.group(2).strip()
                if not RX_TYPE_ID_ARG.search(arg):
                    continue
                if not RX_SPATIAL_RECV.search(recv):
                    continue
                # Allow an explicit COOP_FIX off-branch directly paired with the +0xB8 / kSpatialCastVtableSlot branch
                prev_code = strip_comment(lines[idx - 1]) if idx > 0 else ''
                if code.lstrip().startswith(':') and (
                    'kSpatialCastVtableSlot' in prev_code or '0xB8' in prev_code or '0xb8' in prev_code
                ):
                    continue
                findings.append(
                    f'{rel}:{lineno}: suspicious vcall<void*>({recv}, 0x0C / 4, {arg}) on spatial object '
                    f'(cSpatialObject::Cast is at +0xB8, not +0x0C; annotate // lint:ok-vcall-0c if real Object::Cast)'
                )

    return findings


def self_test():
    bad_cases = [
        (
            'off_by_4_sp',
            [
                '    if (!sp || !readable((uint8_t*)sp + 0x570, 4))\n',
                '        return false;\n',
                '    float bhp = field<float>(sp, 0x56C);\n',
            ],
        ),
        (
            'off_by_4_comb',
            [
                '    if (!cancel_hostile && skg::readable((uint8_t*)c + 0xE80, 4)) {\n',
                '        void* comb = F<void*>(c, 0xE7C);\n',
                '    }\n',
            ],
        ),
        (
            'undersized_base',
            [
                '    if (obj && readable(obj, 0x10)) {\n',
                '        uint32_t v = F<uint32_t>(obj, 0x10);\n',
                '    }\n',
            ],
        ),
        (
            'raw_hex_vcall',
            [
                '    void* gd = vcall<void*>(obj, 0x0C, 0x17F243Bu);\n',
            ],
        ),
        (
            'spatial_vcall_0c',
            [
                '    void* gd = vcall<void*>(spatial, 0x0C / 4, (uint32_t)0x17F243Bu);\n',
            ],
        ),
        (
            'spatial_subobj_vcall_0c',
            [
                '    void* gd = vcall<void*>((uint8_t*)c + 0xC0, 0xC / 4, 0x17F243Bu);\n',
            ],
        ),
        (
            'readable_zero_size',
            [
                '    if (readable(obj, 0)) {\n',
                '        return;\n',
                '    }\n',
            ],
        ),
        (
            'readable_negative_size',
            [
                '    if (skg::readable((uint8_t*)obj + 0x10, -4)) {\n',
                '        return;\n',
                '    }\n',
            ],
        ),
        (
            'vcall_after_undersized_readable',
            [
                '    if (readable(obj, 2)) vcall<void>(obj, 1);\n',
            ],
        ),
        (
            'vcall_after_offset_readable',
            [
                '    if (readable((uint8_t*)obj + 0x10, 4)) vcall<void>(obj, 1);\n',
            ],
        ),
        (
            'neg_guard_multiline_return_base',
            [
                '    if (!readable(s, 0x98)) {\n',
                '        log_err();\n',
                '        return;\n',
                '    }\n',
                '    uint32_t a = F<uint32_t>(s, 0x70);\n',
                '    uint32_t b = F<uint32_t>(s, 0x80);\n',
                '    uint8_t c = F<uint8_t>(s, 0xAC);\n',
            ],
        ),
        (
            'neg_guard_continue_base',
            [
                '    for (void* s : list) {\n',
                '        if (!readable(s, 0x98))\n',
                '            continue;\n',
                '        uint32_t star = F<uint32_t>(s, 0x70);\n',
                '        uint8_t flag = F<uint8_t>(s, 0xAC);\n',
                '    }\n',
            ],
        ),
        (
            'neg_guard_multiline_return_off',
            [
                '    if (!st || !readable((uint8_t*)st + 0xE0, 4)) {\n',
                '        sent = false;\n',
                '        return;\n',
                '    }\n',
                '    field<uint8_t>(st, 0xDE) = 1;\n',
            ],
        ),
        (
            'neg_guard_vcall_undersized',
            [
                '    if (!readable(obj, 2)) return;\n',
                '    vcall<void>(obj, 1);\n',
            ],
        ),
        (
            'neg_guard_multiline_cond',
            [
                '    if (!obj ||\n',
                '        !skg::readable(obj, 0x20))\n',
                '        return;\n',
                '    uint32_t bad = F<uint32_t>(obj, 0x40);\n',
            ],
        ),
        (
            'neg_guard_nested_readable_then_oob',
            [
                '    if (!readable(p, 0x20)) return;\n',
                '    if (readable(p, 0x80)) {\n',
                '        uint32_t ok = F<uint32_t>(p, 0x60);\n',
                '    }\n',
                '    uint32_t bad = F<uint32_t>(p, 0x60);\n',
            ],
        ),
    ]

    good_cases = [
        (
            'exact_readable_off',
            [
                '    if (!sp || !readable((uint8_t*)sp + 0x56C, 4))\n',
                '        return false;\n',
                '    float bhp = field<float>(sp, 0x56C);\n',
            ],
        ),
        (
            'per_line_readable_or',
            [
                '    bool inv = (skg::readable((uint8_t*)obj + 0x5DC, 4) && *(uint32_t*)((uint8_t*)obj + 0x5DC) == 2u) ||\n',
                '               (skg::readable((uint8_t*)obj + 0x628, 1) && *(uint8_t*)((uint8_t*)obj + 0x628) != 0);\n',
            ],
        ),
        (
            'ternary_non_guard',
            [
                '    void* hut = best && skg::readable(best, 0x36C) ? F<void*>(best, 0x368) : nullptr;\n',
                '    int r = best && !F<uint8_t>(best, 0x556) ? 1 : 0;\n',
            ],
        ),
        (
            'object_cast_0c',
            [
                '    void* gd = vcall<void*>(obj, 0xC / 4, (uint32_t)0x17F243Bu);\n',
            ],
        ),
        (
            'annotated_spatial_0c',
            [
                '    void* gd = vcall<void*>(spatial, 0x0C / 4, 0x17F243Bu); // lint:ok-vcall-0c\n',
            ],
        ),
        (
            'coop_fix_off_branch',
            [
                '    void* gd = g_fix\n',
                '                   ? vcall<void*>(spatial, kSpatialCastVtableSlot, kTribeToolTypeId)\n',
                '                   : vcall<void*>(spatial, 0xC / 4, (uint32_t)0x17F243Bu);\n',
            ],
        ),
        (
            'neg_guard_multiline_covered',
            [
                '    if (!readable(s, 0xB0)) {\n',
                '        return;\n',
                '    }\n',
                '    uint32_t star = F<uint32_t>(s, 0x70);\n',
                '    uint8_t flag = F<uint8_t>(s, 0xAC);\n',
            ],
        ),
        (
            'neg_guard_multi_range_or',
            [
                '    if (!readable(p, 0x20) || !readable((uint8_t*)p + 0xA0, 4)) return;\n',
                '    uint32_t a = F<uint32_t>(p, 0x10);\n',
                '    uint32_t b = F<uint32_t>(p, 0xA0);\n',
            ],
        ),
        (
            'neg_guard_rechecked',
            [
                '    if (!readable(p, 0x20)) return;\n',
                '    uint32_t a = F<uint32_t>(p, 0x10);\n',
                '    if (readable(p, 0x80)) {\n',
                '        uint32_t b = F<uint32_t>(p, 0x60);\n',
                '    }\n',
            ],
        ),
        (
            'neg_guard_reassigned',
            [
                '    if (!readable(p, 0x10)) return;\n',
                '    p = other;\n',
                '    uint32_t b = F<uint32_t>(p, 0x60);\n',
            ],
        ),
        (
            'neg_guard_and_condition',
            [
                '    if (flag && !readable(p, 0x10)) return;\n',
                '    uint32_t b = F<uint32_t>(p, 0x60);\n',
            ],
        ),
    ]

    failed = 0
    for name, lines in bad_cases:
        res = check_lines(f'<bad:{name}>', lines)
        if not res:
            print(f'static_guard_lint --self-test FAIL: expected finding for {name}')
            failed += 1
    for name, lines in good_cases:
        res = check_lines(f'<good:{name}>', lines)
        if res:
            print(f'static_guard_lint --self-test FAIL: unexpected finding for {name}: {res}')
            failed += 1
    if failed:
        return 1
    print(f'static_guard_lint --self-test: {len(bad_cases)} bad + {len(good_cases)} good cases passed')
    return 0


def main():
    if '--self-test' in sys.argv[1:]:
        return self_test()

    files = sorted(
        glob.glob(os.path.join(ROOT, 'mods', '**', '*.cpp'), recursive=True)
        + glob.glob(os.path.join(ROOT, 'mods', '**', '*.h'), recursive=True)
    )
    all_findings = []
    for path in files:
        rel = os.path.relpath(path, ROOT)
        with open(path, encoding='utf-8') as fh:
            lines = fh.readlines()
        all_findings.extend(check_lines(rel, lines))

    for f in all_findings:
        print(f)
    print(f'static_guard_lint: {len(files)} files, {len(all_findings)} problem(s)')
    return 1 if all_findings else 0


if __name__ == '__main__':
    sys.exit(main())
