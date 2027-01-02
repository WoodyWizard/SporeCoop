#!/usr/bin/env python3
"""Offline validator for SporeCoop Modding SDK `mod.json` manifests (Python 3.10+).

Validates:
  - Strict UTF-8 encoding and zero U+2014 em-dash hygiene;
  - Manifest schema: id, name, version (semver), kind, tier, entry, packages,
    min_coop_version, dependencies, load_after, load_before, claims, options;
  - Folder-wide invariants: unique mod IDs, satisfied dependencies & min_version,
    dependency + load_after + load_before cycle detection, topological load order,
    and exclusive `claims` conflict detection.

Usage:
  python3 tools/mod_validate.py path/to/mod.json
  python3 tools/mod_validate.py path/to/mods/coop_mods [--show-order]
  python3 tools/mod_validate.py --self-test
"""
from __future__ import annotations

import argparse
import heapq
import json
import os
import re
import sys
import tempfile
from pathlib import Path
from typing import Any

EM_DASH = chr(0x2014)

MOD_ID_RE = re.compile(r"^[a-z0-9][a-z0-9._-]{1,35}$")
MAX_VERSION_LEN = 31
SEMVER_RE = re.compile(
    r"^(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)(?:\.(0|[1-9]\d*))?"
    r"(?:-([0-9A-Za-z-]+(?:\.[0-9A-Za-z-]+)*))?"
    r"(?:\+([0-9A-Za-z-]+(?:\.[0-9A-Za-z-]+)*))?$"
)
COOP_VER_RE = re.compile(r"^(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)(?:\.(0|[1-9]\d*))?$")
CLAIM_RE = re.compile(r"^[a-z][a-z0-9_]*(?:\.[a-z0-9_-]+)*$")
OPT_KEY_RE = re.compile(r"^[a-z0-9][a-z0-9._-]{0,47}$")

VALID_KINDS = frozenset({"sdk_dll", "modapi_bridge", "package", "hybrid", "external_loader"})
VALID_TIERS = frozenset({"client_only", "asset_compat", "gameplay_sync"})
VALID_OPTION_KINDS = frozenset({"toggle", "bool", "choice", "enum", "int", "int_range", "range", "integer"})

ALLOWED_TOP_KEYS = frozenset({
    "id",
    "name",
    "version",
    "author",
    "authors",
    "description",
    "kind",
    "tier",
    "entry",
    "packages",
    "min_coop_version",
    "dependencies",
    "load_after",
    "loadAfter",
    "load_before",
    "loadBefore",
    "claims",
    "channels",
    "options",
})

ALLOWED_DEP_KEYS = frozenset({"id", "min_version", "optional"})
ALLOWED_OPT_KEYS = frozenset({
    "key",
    "label",
    "kind",
    "default_val",
    "default",
    "min_val",
    "max_val",
    "choices",
    "host_synced",
    "tooltip",
})


def is_exact_int(val: Any) -> bool:
    return isinstance(val, int) and not isinstance(val, bool)


BUNDLED_OFFICIAL_MOD_IDS = frozenset({"sporecoop.compathub"})


def is_valid_mod_id(val: Any) -> bool:
    if not isinstance(val, str) or not MOD_ID_RE.match(val):
        return False
    if ".." in val:
        return False
    if val == "sporecoop" or (val.startswith("sporecoop.") and val not in BUNDLED_OFFICIAL_MOD_IDS):
        return False
    return True


def parse_semver(ver: str) -> tuple[int, int, int, int, tuple[tuple[int, int | str], ...]] | None:
    m = SEMVER_RE.match(ver)
    if not m:
        return None
    major, minor, patch = int(m.group(1)), int(m.group(2)), int(m.group(3))
    hotfix = int(m.group(4)) if m.group(4) is not None else 0
    pre_raw = m.group(5)
    if pre_raw is None:
        # Release sorts higher than any prerelease: use empty tuple sentinel handled in compare.
        return (major, minor, patch, hotfix, ())
    parts: list[tuple[int, int | str]] = []
    for token in pre_raw.split("."):
        if token.isdigit():
            parts.append((0, int(token)))
        else:
            parts.append((1, token))
    return (major, minor, patch, hotfix, tuple(parts))


def semver_gte(actual: str, required: str) -> bool:
    a = parse_semver(actual)
    b = parse_semver(required)
    if a is None or b is None:
        return False
    if a[:4] != b[:4]:
        return a[:4] > b[:4]
    a_pre, b_pre = a[4], b[4]
    if not a_pre and not b_pre:
        return True
    if not a_pre:
        return True   # release > prerelease
    if not b_pre:
        return False  # prerelease < release
    return a_pre >= b_pre


def is_safe_rel_path(raw: str, suffix: str) -> str | None:
    if not isinstance(raw, str) or not raw.strip():
        return "must be a non-empty relative path string"
    if raw != raw.strip():
        return "must not have leading or trailing whitespace"
    if raw.startswith(("/", "\\")) or ":" in raw:
        return "must be a relative path without drive letter or leading slash"
    parts = re.split(r"[/\\]", raw)
    if any(p in ("", ".", "..") for p in parts):
        return "must not contain '.', '..', or empty path segments"
    if not raw.lower().endswith(suffix):
        return f"must end with '{suffix}'"
    return None


def validate_manifest_dict(data: Any, label: str = "mod.json") -> list[str]:
    errors: list[str] = []

    def err(msg: str) -> None:
        errors.append(f"{label}: {msg}")

    if not isinstance(data, dict):
        err("root JSON value must be an object")
        return errors

    unknown_top = sorted(set(data.keys()) - ALLOWED_TOP_KEYS)
    if unknown_top:
        err(f"unknown top-level key(s): {', '.join(unknown_top)}")

    # id
    mod_id = data.get("id")
    if not is_valid_mod_id(mod_id):
        err("field 'id' must match ^[a-z0-9][a-z0-9._-]{1,35}$ without '..' or reserved 'sporecoop.*'")
        mod_id = None

    # name
    name = data.get("name")
    if not isinstance(name, str) or not name.strip():
        err("field 'name' must be a non-empty string")
    elif len(name.encode("utf-8")) > 95:
        err("field 'name' exceeds 95 UTF-8 bytes")

    # version
    version = data.get("version")
    if not isinstance(version, str) or parse_semver(version) is None:
        err("field 'version' must be valid semver (e.g. '1.0.0')")
    elif len(version.encode("utf-8")) > MAX_VERSION_LEN:
        err(f"field 'version' exceeds {MAX_VERSION_LEN} UTF-8 bytes")

    # author / authors / description (optional)
    if "author" in data:
        if not isinstance(data["author"], str) or not data["author"].strip():
            err("field 'author' must be a non-empty string when present")
        elif len(data["author"].encode("utf-8")) > 63:
            err("field 'author' exceeds 63 UTF-8 bytes")
    if "authors" in data:
        authors = data["authors"]
        if not isinstance(authors, list) or not all(isinstance(a, str) and a.strip() for a in authors):
            err("field 'authors' must be a list of non-empty strings")
    if "description" in data and not isinstance(data["description"], str):
        err("field 'description' must be a string when present")

    # kind & tier
    kind = data.get("kind")
    if not isinstance(kind, str) or kind not in VALID_KINDS:
        err(f"field 'kind' must be one of {sorted(VALID_KINDS)}")
        kind = None

    tier = data.get("tier")
    if not isinstance(tier, str) or tier not in VALID_TIERS:
        err(f"field 'tier' must be one of {sorted(VALID_TIERS)}")

    # entry
    entry = data.get("entry")
    if kind in ("sdk_dll", "hybrid"):
        if entry is None:
            err(f"field 'entry' is required for kind '{kind}'")
        else:
            p_err = is_safe_rel_path(entry, ".dll")
            if p_err:
                err(f"field 'entry' {p_err}")
    elif entry is not None:
        if kind == "package":
            err("field 'entry' is not allowed for kind 'package'")
        else:
            p_err = is_safe_rel_path(entry, ".dll")
            if p_err:
                err(f"field 'entry' {p_err}")

    # packages
    packages = data.get("packages")
    if packages is not None:
        if not isinstance(packages, list):
            err("field 'packages' must be a list of relative .package paths")
        else:
            seen_pkgs: set[str] = set()
            for idx, pkg in enumerate(packages):
                p_err = is_safe_rel_path(pkg, ".package")
                if p_err:
                    err(f"packages[{idx}] {p_err}")
                else:
                    norm = pkg.replace("\\", "/").lower()
                    if norm in seen_pkgs:
                        err(f"packages[{idx}] duplicates '{pkg}'")
                    seen_pkgs.add(norm)
    if kind in ("package", "hybrid"):
        if not isinstance(packages, list) or len(packages) == 0:
            err(f"field 'packages' must be a non-empty list for kind '{kind}'")

    # min_coop_version
    if "min_coop_version" in data:
        mcv = data["min_coop_version"]
        if not isinstance(mcv, str) or (mcv != "" and not COOP_VER_RE.match(mcv)):
            err("field 'min_coop_version' must match X.Y.Z or X.Y.Z.W")

    # dependencies
    if "dependencies" in data:
        deps = data["dependencies"]
        if not isinstance(deps, list):
            err("field 'dependencies' must be a list")
        else:
            seen_deps: set[str] = set()
            for idx, dep in enumerate(deps):
                if isinstance(dep, str):
                    dep_id = dep
                    if not is_valid_mod_id(dep_id):
                        err(f"dependencies[{idx}] must be a valid mod id")
                    else:
                        if mod_id and dep_id == mod_id:
                            err(f"dependencies[{idx}] cannot reference self '{mod_id}'")
                        if dep_id in seen_deps:
                            err(f"dependencies[{idx}] duplicates dependency '{dep_id}'")
                        seen_deps.add(dep_id)
                    continue
                if not isinstance(dep, dict):
                    err(f"dependencies[{idx}] must be an object or mod id string")
                    continue
                unk = sorted(set(dep.keys()) - ALLOWED_DEP_KEYS)
                if unk:
                    err(f"dependencies[{idx}] has unknown key(s): {', '.join(unk)}")
                dep_id = dep.get("id")
                if not is_valid_mod_id(dep_id):
                    err(f"dependencies[{idx}].id must be a valid mod id")
                else:
                    if mod_id and dep_id == mod_id:
                        err(f"dependencies[{idx}] cannot reference self '{mod_id}'")
                    if dep_id in seen_deps:
                        err(f"dependencies[{idx}] duplicates dependency '{dep_id}'")
                    seen_deps.add(dep_id)
                if "min_version" in dep:
                    mv = dep["min_version"]
                    if not isinstance(mv, str) or (mv != "" and parse_semver(mv) is None):
                        err(f"dependencies[{idx}].min_version must be valid semver")
                if "optional" in dep and not isinstance(dep["optional"], bool):
                    err(f"dependencies[{idx}].optional must be a boolean")

    # load_after / loadAfter / load_before / loadBefore
    for order_field in ("load_after", "loadAfter", "load_before", "loadBefore"):
        if order_field in data:
            arr = data[order_field]
            if not isinstance(arr, list):
                err(f"field '{order_field}' must be a list of mod ids")
            else:
                seen_ids: set[str] = set()
                for idx, ref_id in enumerate(arr):
                    if not is_valid_mod_id(ref_id):
                        err(f"{order_field}[{idx}] must be a valid mod id")
                    else:
                        if mod_id and ref_id == mod_id:
                            err(f"{order_field}[{idx}] cannot reference self '{mod_id}'")
                        if ref_id in seen_ids:
                            err(f"{order_field}[{idx}] duplicates '{ref_id}'")
                        seen_ids.add(ref_id)

    # claims
    if "claims" in data:
        claims = data["claims"]
        if not isinstance(claims, list):
            err("field 'claims' must be a list of subsystem claim strings")
        else:
            seen_claims: set[str] = set()
            for idx, cl in enumerate(claims):
                if not isinstance(cl, str) or not CLAIM_RE.match(cl):
                    err(f"claims[{idx}] must match ^[a-z][a-z0-9_]*(\\.[a-z0-9_-]+)*$")
                else:
                    if cl in seen_claims:
                        err(f"claims[{idx}] duplicates claim '{cl}'")
                    seen_claims.add(cl)

    # channels
    if "channels" in data:
        chans = data["channels"]
        if not isinstance(chans, list):
            err("field 'channels' must be a list of channel name strings")
        else:
            seen_chans: set[str] = set()
            for idx, ch in enumerate(chans):
                if not isinstance(ch, str) or not ch.strip():
                    err(f"channels[{idx}] must be a non-empty string")
                elif len(ch.encode("utf-8")) > 32:
                    err(f"channels[{idx}] exceeds 32 UTF-8 bytes")
                else:
                    if ch in seen_chans:
                        err(f"channels[{idx}] duplicates channel '{ch}'")
                    seen_chans.add(ch)

    # options
    if "options" in data:
        opts = data["options"]
        if not isinstance(opts, list):
            err("field 'options' must be a list of option objects")
        else:
            seen_keys: set[str] = set()
            for idx, opt in enumerate(opts):
                if not isinstance(opt, dict):
                    err(f"options[{idx}] must be an object")
                    continue
                unk = sorted(set(opt.keys()) - ALLOWED_OPT_KEYS)
                if unk:
                    err(f"options[{idx}] has unknown key(s): {', '.join(unk)}")
                okey = opt.get("key")
                if not isinstance(okey, str) or not OPT_KEY_RE.match(okey):
                    err(f"options[{idx}].key must match ^[a-z0-9][a-z0-9._-]{{0,47}}$")
                else:
                    if okey in seen_keys:
                        err(f"options[{idx}].key duplicates '{okey}'")
                    seen_keys.add(okey)
                olabel = opt.get("label")
                if not isinstance(olabel, str) or not olabel.strip():
                    err(f"options[{idx}].label must be a non-empty string")
                okind = opt.get("kind")
                if not isinstance(okind, str) or okind not in VALID_OPTION_KINDS:
                    err(f"options[{idx}].kind must be one of {sorted(VALID_OPTION_KINDS)}")
                    continue
                has_default = "default_val" in opt or "default" in opt
                dkey = "default_val" if "default_val" in opt else "default"
                dval = opt.get(dkey) if has_default else None
                if okind in ("toggle", "bool"):
                    if has_default:
                        if isinstance(dval, bool):
                            pass
                        elif is_exact_int(dval):
                            if dval not in (0, 1):
                                err(f"options[{idx}].{dkey} for toggle must be 0, 1, or boolean")
                        else:
                            err(f"options[{idx}].{dkey} for toggle must be 0, 1, or boolean")
                elif okind in ("choice", "enum"):
                    choices = opt.get("choices")
                    if (
                        not isinstance(choices, list)
                        or len(choices) < 2
                        or not all(isinstance(c, str) and c.strip() for c in choices)
                    ):
                        err(f"options[{idx}].choices must be a list of at least 2 non-empty strings")
                    elif has_default:
                        if isinstance(dval, str):
                            if dval not in choices:
                                err(f"options[{idx}].{dkey} ('{dval}') not found in choices")
                        elif is_exact_int(dval):
                            if not (0 <= dval < len(choices)):
                                err(f"options[{idx}].{dkey} ({dval}) out of range for {len(choices)} choices")
                        else:
                            err(f"options[{idx}].{dkey} for choice must be an index or choice name")
                elif okind in ("int", "int_range", "range", "integer"):
                    min_v = opt.get("min_val")
                    max_v = opt.get("max_val")
                    if not is_exact_int(min_v) or not is_exact_int(max_v):
                        err(f"options[{idx}] requires integer min_val and max_val")
                    elif min_v > max_v:
                        err(f"options[{idx}] min_val ({min_v}) > max_val ({max_v})")
                    elif has_default:
                        if not is_exact_int(dval):
                            err(f"options[{idx}].{dkey} must be an integer")
                        elif not (min_v <= dval <= max_v):
                            err(f"options[{idx}].{dkey} ({dval}) outside [{min_v}, {max_v}]")
                if "host_synced" in opt and not isinstance(opt["host_synced"], bool):
                    err(f"options[{idx}].host_synced must be a boolean")
                if "tooltip" in opt and not isinstance(opt["tooltip"], str):
                    err(f"options[{idx}].tooltip must be a string")

    return errors


def load_manifest_file(path: Path) -> tuple[dict[str, Any] | None, list[str]]:
    errors: list[str] = []
    label = str(path)
    try:
        raw_bytes = path.read_bytes()
    except OSError as exc:
        return None, [f"{label}: cannot read file: {exc}"]

    try:
        text = raw_bytes.decode("utf-8")
    except UnicodeDecodeError as exc:
        return None, [f"{label}: invalid UTF-8 encoding: {exc}"]

    for lineno, line in enumerate(text.splitlines(), 1):
        if EM_DASH in line:
            errors.append(
                f"{label}:{lineno}: contains forbidden em dash (U+2014); use '-', ':', ',', or parentheses"
            )

    try:
        data = json.loads(text)
    except json.JSONDecodeError as exc:
        errors.append(f"{label}:{exc.lineno}: invalid JSON: {exc.msg}")
        return None, errors

    errors.extend(validate_manifest_dict(data, label))
    if isinstance(data, dict) and not errors:
        return data, []
    return (data if isinstance(data, dict) else None), errors


def validate_collection(manifests: list[tuple[str, dict[str, Any]]]) -> tuple[list[str], list[str]]:
    """Validate cross-mod dependencies, cycles, and exclusive claims.

    Returns (errors, resolved_load_order).
    """
    errors: list[str] = []
    by_id: dict[str, tuple[str, dict[str, Any]]] = {}

    for label, m in manifests:
        mid = m.get("id")
        if not is_valid_mod_id(mid):
            continue
        if mid in by_id:
            errors.append(f"{label}: duplicate mod id '{mid}' (also defined in {by_id[mid][0]})")
            continue
        by_id[mid] = (label, m)

    # Exclusive claims conflicts.
    claim_owners: dict[str, list[str]] = {}
    for mid, (_, m) in sorted(by_id.items()):
        for cl in m.get("claims", []) or []:
            if isinstance(cl, str):
                claim_owners.setdefault(cl, []).append(mid)
    for cl, owners in sorted(claim_owners.items()):
        if len(owners) > 1:
            errors.append(f"claim conflict on '{cl}': claimed by {', '.join(owners)}")

    # Build directed precedence graph: edge A -> B means A must load BEFORE B.
    adj: dict[str, set[str]] = {mid: set() for mid in by_id}
    indeg: dict[str, int] = {mid: 0 for mid in by_id}

    def add_edge(before_id: str, after_id: str) -> None:
        if before_id in by_id and after_id in by_id and before_id != after_id:
            if after_id not in adj[before_id]:
                adj[before_id].add(after_id)
                indeg[after_id] += 1

    for mid, (label, m) in sorted(by_id.items()):
        # Dependencies (object or mod id string; optional dependencies do not fail when absent).
        for dep in m.get("dependencies", []) or []:
            if isinstance(dep, str):
                dep_id = dep
                min_ver = None
                is_opt = False
            elif isinstance(dep, dict):
                dep_id = dep.get("id")
                min_ver = dep.get("min_version")
                is_opt = bool(dep.get("optional", False))
            else:
                continue
            if not isinstance(dep_id, str):
                continue
            if dep_id not in by_id:
                if not is_opt:
                    errors.append(f"{label} ({mid}): missing required dependency '{dep_id}'")
                continue
            if not is_opt and isinstance(min_ver, str) and min_ver:
                dep_ver = by_id[dep_id][1].get("version", "")
                if isinstance(dep_ver, str) and not semver_gte(dep_ver, min_ver):
                    errors.append(
                        f"{label} ({mid}): dependency '{dep_id}' version {dep_ver} < required {min_ver}"
                    )
            add_edge(dep_id, mid)

        # Soft ordering hints (only create edges if the peer mod is present).
        for key in ("load_after", "loadAfter"):
            for after_target in m.get(key, []) or []:
                if isinstance(after_target, str):
                    add_edge(after_target, mid)
        for key in ("load_before", "loadBefore"):
            for before_target in m.get(key, []) or []:
                if isinstance(before_target, str):
                    add_edge(mid, before_target)

    # Deterministic Kahn's topological sort (lexicographical tie-break by mod id).
    heap: list[str] = [mid for mid, d in indeg.items() if d == 0]
    heapq.heapify(heap)
    order: list[str] = []
    while heap:
        cur = heapq.heappop(heap)
        order.append(cur)
        for nxt in sorted(adj[cur]):
            indeg[nxt] -= 1
            if indeg[nxt] == 0:
                heapq.heappush(heap, nxt)

    if len(order) != len(by_id):
        # Extract an exact cycle for clear diagnostics.
        remaining = sorted(mid for mid in by_id if indeg[mid] > 0)
        cycle_path = find_cycle(remaining, adj)
        if cycle_path:
            errors.append(f"dependency/load-order cycle detected: {' -> '.join(cycle_path)}")
        else:
            errors.append(f"dependency/load-order cycle involving: {', '.join(remaining)}")
        return errors, []

    return errors, order


def find_cycle(nodes: list[str], adj: dict[str, set[str]]) -> list[str]:
    node_set = set(nodes)
    state: dict[str, int] = {}  # 0=unvisited, 1=visiting, 2=done
    stack: list[str] = []

    def dfs(u: str) -> list[str] | None:
        state[u] = 1
        stack.append(u)
        for v in sorted(adj.get(u, ())):
            if v not in node_set:
                continue
            st = state.get(v, 0)
            if st == 1:
                idx = stack.index(v)
                return stack[idx:] + [v]
            if st == 0:
                res = dfs(v)
                if res:
                    return res
        stack.pop()
        state[u] = 2
        return None

    for start in nodes:
        if state.get(start, 0) == 0:
            res = dfs(start)
            if res:
                return res
    return []


def discover_manifests(target: Path) -> list[Path]:
    if target.is_file():
        return [target]
    if not target.is_dir():
        return []
    found: list[Path] = []
    direct = target / "mod.json"
    if direct.is_file():
        found.append(direct)
    for child in sorted(target.iterdir()):
        if child.is_dir():
            sub = child / "mod.json"
            if sub.is_file():
                found.append(sub)
    return found


def validate_paths(paths: list[Path], show_order: bool = False) -> int:
    files: list[Path] = []
    missing: list[str] = []
    for p in paths:
        if not p.exists():
            missing.append(f"{p}: path does not exist")
            continue
        discovered = discover_manifests(p)
        if not discovered:
            missing.append(f"{p}: no mod.json manifests found")
            continue
        files.extend(discovered)

    all_errors: list[str] = list(missing)
    loaded: list[tuple[str, dict[str, Any]]] = []
    for f in files:
        data, errs = load_manifest_file(f)
        all_errors.extend(errs)
        if data is not None:
            loaded.append((str(f), data))

    is_collection = len(files) > 1 or any(p.is_dir() for p in paths)
    order: list[str] = []
    if is_collection and loaded:
        col_errs, order = validate_collection(loaded)
        all_errors.extend(col_errs)

    for e in all_errors:
        print(f"ERROR: {e}")

    if not all_errors:
        print(f"mod_validate: OK ({len(files)} manifest(s))")
        if show_order and order:
            print("load_order: " + ", ".join(order))
        return 0
    print(f"mod_validate: FAILED ({len(all_errors)} error(s) in {len(files)} manifest(s))")
    return 1


def run_self_test() -> int:
    failures: list[str] = []

    def check(cond: bool, msg: str) -> None:
        if not cond:
            failures.append(msg)

    # 1. Valid SDK DLL manifest
    valid_sdk = {
        "id": "demo.combat-tuning",
        "name": "Combat Tuning",
        "version": "1.2.0",
        "author": "SporeModder",
        "description": "Adjusts creature stage combat scaling.",
        "kind": "sdk_dll",
        "tier": "gameplay_sync",
        "entry": "combat_tuning.dll",
        "min_coop_version": "0.8.18",
        "claims": ["combat.damage"],
        "options": [
            {"key": "enabled", "label": "Enabled", "kind": "toggle", "default_val": 1, "host_synced": True},
            {"key": "preset", "label": "Preset", "kind": "choice", "default_val": 0, "choices": ["Mild", "Hard"]},
            {"key": "scale_pct", "label": "Scale %", "kind": "int_range", "min_val": 50, "max_val": 400, "default_val": 150},
        ],
    }
    check(validate_manifest_dict(valid_sdk, "valid_sdk") == [], "valid_sdk should pass")

    # 2. Valid pure .package manifest
    valid_pkg = {
        "id": "community.bot-parts",
        "name": "Bot Parts Pack",
        "version": "1.0.6",
        "kind": "package",
        "tier": "asset_compat",
        "packages": ["BP2_Data.package"],
    }
    check(validate_manifest_dict(valid_pkg, "valid_pkg") == [], "valid_pkg should pass")

    # 3. Valid hybrid manifest
    valid_hybrid = {
        "id": "author.rattler-spore",
        "name": "RattlerSPORE",
        "version": "2.1.0-beta.1",
        "kind": "hybrid",
        "tier": "gameplay_sync",
        "entry": "bin/rattler.dll",
        "packages": ["data/rattler.package"],
        "dependencies": [{"id": "demo.combat-tuning", "min_version": "1.0.0"}],
    }
    check(validate_manifest_dict(valid_hybrid, "valid_hybrid") == [], "valid_hybrid should pass")

    # 4. Invalid id, semver, kind, tier, path traversal, package+entry, unknown keys
    bad_schema = {
        "id": "Bad_ID!",
        "name": "",
        "version": "1.2",
        "kind": "package",
        "tier": "bogus",
        "entry": "../evil.dll",
        "packages": ["../bad.txt"],
        "min_coop_version": "v0.8",
        "bogus_key": 1,
    }
    bad_errs = validate_manifest_dict(bad_schema, "bad_schema")
    check(len(bad_errs) >= 8, f"bad_schema expected >= 8 errors, got {len(bad_errs)}: {bad_errs}")

    # 5. Invalid options (bad toggle default, out-of-range choice, unknown choice name, bool int default, inverted range, duplicate key)
    bad_opts = dict(valid_pkg)
    bad_opts["options"] = [
        {"key": "a", "label": "Toggle", "kind": "toggle", "default_val": 2},
        {"key": "b", "label": "Choice", "kind": "choice", "default_val": 2, "choices": ["One", "Two"]},
        {"key": "b2", "label": "ChoiceStr", "kind": "choice", "default": "Three", "choices": ["One", "Two"]},
        {"key": "c", "label": "Range", "kind": "int", "min_val": 10, "max_val": 5, "default_val": 7},
        {"key": "d", "label": "RangeBool", "kind": "int_range", "min_val": 0, "max_val": 10, "default": True},
        {"key": "a", "label": "Dup", "kind": "toggle", "default_val": 0},
    ]
    opt_errs = validate_manifest_dict(bad_opts, "bad_opts")
    check(len(opt_errs) >= 6, f"bad_opts expected >= 6 errors, got {len(opt_errs)}: {opt_errs}")

    # 5b. Reserved sporecoop.* namespace and '..' path-like segments rejected in mod IDs
    #     (official bundled 'sporecoop.compathub' is explicitly permitted)
    for bad_id in ("sporecoop", "sporecoop.diag", "sporecoop.limits", "sporecoop.custom", "bad..id"):
        res_m = dict(valid_pkg, id=bad_id)
        res_errs = validate_manifest_dict(res_m, f"bad_id:{bad_id}")
        check(len(res_errs) >= 1, f"bad id '{bad_id}' should be rejected")
    ch_m = dict(valid_sdk, id="sporecoop.compathub", entry="compathub.dll", tier="asset_compat")
    check(validate_manifest_dict(ch_m, "official_compathub") == [], "official sporecoop.compathub should pass")

    # 5c. Schema parity with C++ parse_mod_json(): authors, channels, loadAfter/loadBefore, string/optional deps,
    #     'default' alias, boolean toggle default, choice-name string default, 4-component hotfix versions.
    parity_mod = {
        "id": "demo.parity-test",
        "name": "Parity Mod",
        "version": "1.2.3.1",
        "authors": ["Alice", "Bob"],
        "kind": "sdk_dll",
        "tier": "gameplay_sync",
        "entry": "parity.dll",
        "min_coop_version": "0.8.18.1",
        "channels": ["sync", "events"],
        "dependencies": [
            "demo.combat-tuning",
            {"id": "community.optional-addon", "min_version": "1.0.0.1", "optional": True},
        ],
        "loadAfter": ["community.bot-parts"],
        "loadBefore": ["author.rattler-spore"],
        "options": [
            {"key": "flag", "label": "Flag", "kind": "toggle", "default": True},
            {"key": "mode", "label": "Mode", "kind": "choice", "default_val": "Hard", "choices": ["Mild", "Hard"]},
            {"key": "limit", "label": "Limit", "kind": "int_range", "min_val": 1, "max_val": 10, "default": 5},
        ],
    }
    p_errs = validate_manifest_dict(parity_mod, "parity_mod")
    check(p_errs == [], f"parity_mod should pass, got {p_errs}")
    check(validate_manifest_dict(dict(valid_pkg, min_coop_version=""), "empty_mcv") == [],
          "empty min_coop_version should pass (parity with C++ parse_mod_json)")
    check(semver_gte("0.8.18.1", "0.8.18") and semver_gte("0.8.18.2", "0.8.18.1") and not semver_gte("0.8.18", "0.8.18.1"),
          "4-component hotfix semver_gte failed")
    # 5d. P0-6 max version length (31 bytes max so wire & ScModQueryInfo::version[32] never truncate)
    #     and P1-27 SemVer 2.0 prerelease identifier precedence parity with C++ compare_semver().
    ver_31 = "1.0.0+" + ("a" * 25)
    ver_32 = "1.0.0+" + ("a" * 26)
    check(len(ver_31) == 31 and validate_manifest_dict(dict(valid_pkg, version=ver_31), "ver_31") == [],
          "31-byte version should pass")
    ver_32_errs = validate_manifest_dict(dict(valid_pkg, version=ver_32), "ver_32")
    check(len(ver_32_errs) >= 1 and any("31" in e for e in ver_32_errs),
          f"32-byte version should be rejected, got {ver_32_errs}")
    check(semver_gte("1.0.0-beta.10", "1.0.0-beta.2") and not semver_gte("1.0.0-beta.2", "1.0.0-beta.10"),
          "SemVer 2.0 numeric prerelease ordering failed (beta.10 > beta.2)")
    check(semver_gte("1.0.0-alpha.beta", "1.0.0-alpha.1") and not semver_gte("1.0.0-alpha.1", "1.0.0-alpha.beta"),
          "SemVer 2.0 numeric-vs-alnum prerelease ordering failed (alpha.beta > alpha.1)")
    check(semver_gte("1.0.0", "1.0.0-rc.1") and not semver_gte("1.0.0-rc.1", "1.0.0"),
          "SemVer 2.0 release-vs-prerelease ordering failed")
    p_col_errs, p_order = validate_collection([("sdk", valid_sdk), ("pkg", valid_pkg), ("par", parity_mod), ("hyb", valid_hybrid)])
    check(p_col_errs == [], f"parity collection (missing optional dep) should pass, got {p_col_errs}")
    check(
        p_order.index("community.bot-parts") < p_order.index("demo.parity-test") < p_order.index("author.rattler-spore"),
        f"loadAfter/loadBefore ordering violated: {p_order}",
    )

    # 6. Collection: valid topological order
    errs, order = validate_collection([("a", valid_sdk), ("b", valid_pkg), ("c", valid_hybrid)])
    check(errs == [], f"valid collection should pass, got {errs}")
    check(
        order.index("demo.combat-tuning") < order.index("author.rattler-spore"),
        f"dependency order violated: {order}",
    )

    # 7. Collection: dependency cycle via dependencies + load_after/load_before
    cyc_a = dict(valid_pkg, id="mod.alpha", load_after=["mod.beta"])
    cyc_b = dict(valid_pkg, id="mod.beta", dependencies=[{"id": "mod.alpha"}])
    cyc_errs, cyc_order = validate_collection([("a", cyc_a), ("b", cyc_b)])
    check(any("cycle" in e for e in cyc_errs), f"expected cycle error, got {cyc_errs}")
    check(cyc_order == [], "cycle must produce empty order")

    # 8. Collection: claims conflict
    cl_a = dict(valid_sdk, id="mod.one", claims=["combat.damage"])
    cl_b = dict(valid_sdk, id="mod.two", claims=["combat.damage"])
    cl_errs, _ = validate_collection([("a", cl_a), ("b", cl_b)])
    check(any("claim conflict" in e for e in cl_errs), f"expected claim conflict, got {cl_errs}")

    # 9. Collection: missing dependency & version mismatch
    dep_low = dict(valid_hybrid, id="mod.child", dependencies=[{"id": "demo.combat-tuning", "min_version": "2.0.0"}])
    dep_miss = dict(valid_hybrid, id="mod.orphan", dependencies=[{"id": "mod.missing"}])
    dep_errs, _ = validate_collection([("base", valid_sdk), ("low", dep_low), ("miss", dep_miss)])
    check(any("version 1.2.0 < required 2.0.0" in e for e in dep_errs), f"expected version error, got {dep_errs}")
    check(any("missing required dependency 'mod.missing'" in e for e in dep_errs), f"expected missing dep, got {dep_errs}")

    # 10. File-level UTF-8 & zero-em-dash hygiene
    with tempfile.TemporaryDirectory() as tmp:
        td = Path(tmp)
        good_dir = td / "good_mod"
        good_dir.mkdir()
        (good_dir / "mod.json").write_text(json.dumps(valid_sdk, indent=2), encoding="utf-8")
        _, g_errs = load_manifest_file(good_dir / "mod.json")
        check(g_errs == [], f"disk valid manifest failed: {g_errs}")

        em_dir = td / "emdash_mod"
        em_dir.mkdir()
        bad_em = dict(valid_pkg, description=f"Has an em dash {EM_DASH} forbidden")
        (em_dir / "mod.json").write_text(json.dumps(bad_em, ensure_ascii=False), encoding="utf-8")
        _, em_errs = load_manifest_file(em_dir / "mod.json")
        check(any("U+2014" in e for e in em_errs), f"expected U+2014 error, got {em_errs}")

        bad_utf8 = td / "bad_utf8.json"
        bad_utf8.write_bytes(b'{"id": "\xff\xfe"}')
        _, u_errs = load_manifest_file(bad_utf8)
        check(any("UTF-8" in e for e in u_errs), f"expected UTF-8 error, got {u_errs}")

    if failures:
        for f in failures:
            print(f"SELF-TEST FAIL: {f}")
        return 1
    print("mod_validate self-test: ok (13 checks)")
    return 0


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description="Validate SporeCoop mod.json manifests.")
    parser.add_argument("paths", nargs="*", type=Path, help="mod.json file(s) or mods folder(s)")
    parser.add_argument("--show-order", action="store_true", help="print resolved topological load order")
    parser.add_argument("--self-test", action="store_true", help="run built-in self-tests")
    args = parser.parse_args(argv)

    if args.self_test:
        return run_self_test()
    if not args.paths:
        parser.print_help()
        return 2
    return validate_paths(args.paths, show_order=args.show_order)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
