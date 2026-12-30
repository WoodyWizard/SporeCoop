#!/usr/bin/env python3
"""CI supply-chain lint (A3, BUG-1121; in `make test`):

  python3 tools/ci_lint.py [workflow.yml ...]     (default: .github/workflows/*.yml and *.yaml)
  python3 tools/ci_lint.py --self-test

* every `uses:` names its action by a full commit SHA with the tag in a comment
  (`actions/checkout@<40 hex> # v4.4.0`): a moved or hijacked tag cannot change what CI runs;
* every workflow declares explicit top-level `permissions:` and never grants `write-all`;
* tools/toolchain.env pins the llvm-mingw version and its tarball's SHA-256, the CI Python and Pillow;
* the workflow checks the tarball with `sha256sum -c` against LLVM_MINGW_SHA256, installs Pillow
  as `pillow==${PILLOW_VERSION}`, pins every other `pip install` package with `==` (or `-r` with
  `--require-hashes`), and does not pin a second toolchain version of its own;
* active release markers in README.md match COOP_VERSION in mods/coop/coop.cpp and the latest
  release section in CHANGELOG.md (BUG-2138), leaving historical release highlights untouched.
Exit 1 with one line per problem."""
import glob
import os
import re
import shlex
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
USES = re.compile(r'^\s*(?:-\s+)?uses:\s*(\S+)(.*)$')
PINNED = re.compile(r'^[\w.-]+/[\w./-]+@[0-9a-f]{40}$')
TAG_COMMENT = re.compile(r'^\s+#\s+v\d+(?:\.\d+)*\s*$')
PIP_INSTALL = re.compile(r'\b(?:python3?\s+-m\s+pip|pip3?)\s+install\b([^\n#]*)')
PIP_FLAGS_WITH_ARG = {
    '-c', '--constraint', '-i', '--index-url', '--extra-index-url', '-f', '--find-links',
    '-t', '--target', '--prefix', '--root', '--src', '--platform', '--python-version',
    '--implementation', '--abi', '--cache-dir', '--config-settings', '--global-option',
    '--install-option', '--trusted-host',
}
ENV_KEYS = {
    'LLVM_MINGW_VERSION': r'\d{8}',
    'LLVM_MINGW_SHA256': r'[0-9a-f]{64}',
    'CI_PYTHON': r'3\.\d+',
    'PILLOW_VERSION': r'\d+\.\d+\.\d+',
}


def read_env(path):
    env, bad = {}, []
    with open(path, encoding='utf-8') as f:
        for n, line in enumerate(f, 1):
            line = line.rstrip('\n')
            if not line.strip() or line.startswith('#'):
                continue
            m = re.match(r'^([A-Z_][A-Z0-9_]*)=(\S*)$', line)
            if not m:
                bad.append(f'{os.path.relpath(path, ROOT)}:{n}: not a KEY=value line (no quotes, no spaces): {line!r}')
                continue
            env[m.group(1)] = m.group(2)
    return env, bad


def _check_pip_install(rel, lineno, full_cmd, args_str):
    out = []
    if 'pillow' in full_cmd.lower():
        if 'pillow==${PILLOW_VERSION}' not in full_cmd:
            out.append(f'{rel}:{lineno}: Pillow is installed unpinned ({full_cmd.strip()}); '
                       'use "pillow==${PILLOW_VERSION}"')
        return out
    try:
        tokens = shlex.split(args_str)
    except ValueError:
        tokens = args_str.split()
    has_req_file = False
    has_require_hashes = '--require-hashes' in tokens
    pkgs = []
    i = 0
    while i < len(tokens):
        tok = tokens[i]
        if tok in ('&&', '||', ';', '|'):
            break
        if tok in ('-r', '--requirement'):
            has_req_file = True
            i += 2
            continue
        if tok.startswith('--requirement='):
            has_req_file = True
            i += 1
            continue
        if tok in PIP_FLAGS_WITH_ARG:
            i += 2
            continue
        if tok.startswith('-'):
            i += 1
            continue
        pkgs.append(tok)
        i += 1
    if has_req_file and not has_require_hashes:
        out.append(f'{rel}:{lineno}: pip install -r must pass --require-hashes ({full_cmd.strip()})')
    for pkg in pkgs:
        if '==' not in pkg and '@' not in pkg:
            out.append(f'{rel}:{lineno}: unpinned pip package {pkg!r} ({full_cmd.strip()}); pin exact version with ==')
    return out


def lint_workflow(path):
    out = []
    rel = os.path.relpath(path, ROOT)
    with open(path, encoding='utf-8') as f:
        text = f.read()
    lines = text.splitlines()
    if not re.search(r'^permissions\s*:', text, re.M):
        out.append(f'{rel}: missing top-level `permissions:` block (set explicit least privilege, e.g. `contents: read`)')
    for n, line in enumerate(lines, 1):
        if re.match(r'^\s*permissions\s*:\s*write-all\b', line):
            out.append(f'{rel}:{n}: overly broad `permissions: write-all` is forbidden')
        m = USES.match(line)
        if m:
            ref, rest = m.group(1), m.group(2)
            if not ref.startswith('./'):
                if not PINNED.match(ref):
                    out.append(f'{rel}:{n}: {ref}: pin the action by its commit SHA '
                               f'(gh api repos/<owner>/<action>/commits/<tag> --jq .sha)')
                elif not TAG_COMMENT.match(rest):
                    out.append(f'{rel}:{n}: {ref}: the tag the SHA was resolved from goes into a comment (# vX.Y.Z)')
        if line.lstrip().startswith('#'):
            continue
        for pm in PIP_INSTALL.finditer(line):
            out.extend(_check_pip_install(rel, n, pm.group(0), pm.group(1)))
    if 'llvm-mingw' in text:
        if not re.search(r'sha256sum -c', text) or '${LLVM_MINGW_SHA256}' not in text:
            out.append(f'{rel}: the llvm-mingw tarball is not checked with sha256sum -c against ${{LLVM_MINGW_SHA256}}')
        if re.search(r'^\s*LLVM_MINGW_VERSION:', text, re.M):
            out.append(f'{rel}: LLVM_MINGW_VERSION is set in the workflow; it lives in tools/toolchain.env only')
        if 'tools/toolchain.env' not in text:
            out.append(f'{rel}: the workflow does not read tools/toolchain.env')
    return out


COOP_VERSION_RE = re.compile(r'^#define\s+COOP_VERSION\s+"([^"]+)"', re.M)
CHANGELOG_VER_RE = re.compile(r'^##\s+\[(\d+(?:\.\d+)+)\]', re.M)
README_MARKERS = (
    ('current release marker', re.compile(r'\*\*Current release:\s*`v?([^`]+)`\*\*')),
    ('update instruction marker', re.compile(r'updated to the latest\s+\*\*`v?([^`]+)`\*\*\s+release')),
    ('What\'s new heading', re.compile(r'^##\s+What\'s new in\s+v?(\d+(?:\.\d+)+)\b', re.M)),
)


def lint_release_version_markers(root=ROOT):
    """BUG-2138: keep active README release markers aligned with COOP_VERSION and CHANGELOG.md
    without flagging historical release highlights."""
    out = []
    coop_path = os.path.join(root, 'mods', 'coop', 'coop.cpp')
    changelog_path = os.path.join(root, 'CHANGELOG.md')
    readme_path = os.path.join(root, 'README.md')
    if not (os.path.isfile(coop_path) and os.path.isfile(changelog_path) and os.path.isfile(readme_path)):
        return out
    coop_text = open(coop_path, encoding='utf-8').read()
    m_coop = COOP_VERSION_RE.search(coop_text)
    if not m_coop:
        return ['mods/coop/coop.cpp: missing #define COOP_VERSION "..."']
    coop_ver = m_coop.group(1).strip()

    changelog_text = open(changelog_path, encoding='utf-8').read()
    m_cl = CHANGELOG_VER_RE.search(changelog_text)
    if not m_cl:
        out.append('CHANGELOG.md: missing release section heading "## [X.Y.Z]"')
    elif m_cl.group(1) != coop_ver:
        out.append(f'CHANGELOG.md: latest release [{m_cl.group(1)}] does not match COOP_VERSION {coop_ver}')

    readme_text = open(readme_path, encoding='utf-8').read()
    for label, rx in README_MARKERS:
        m = rx.search(readme_text)
        if not m:
            out.append(f'README.md: missing {label}')
        elif m.group(1).strip() != coop_ver:
            out.append(f'README.md: {label} names {m.group(1).strip()!r}, expected {coop_ver!r} (COOP_VERSION)')
    return out


def self_test():
    bad = 0
    with tempfile.TemporaryDirectory(prefix='ci_lint_') as d:
        good_p = os.path.join(d, 'good.yaml')
        open(good_p, 'w', encoding='utf-8').write(
            'name: ok\npermissions:\n  contents: read\njobs:\n  t:\n    steps:\n'
            '      - uses: actions/checkout@11d5960a326750d5838078e36cf38b85af677262 # v4.4.0\n'
            '      - run: python3 -m pip install --user "pillow==${PILLOW_VERSION}"\n'
            '      - run: pip install requests==2.32.3\n'
        )
        g = lint_workflow(good_p)
        if g:
            print(f'ci_lint --self-test FAIL: good workflow flagged: {g}')
            bad += 1
        bad_p = os.path.join(d, 'bad.yaml')
        open(bad_p, 'w', encoding='utf-8').write(
            'name: bad\njobs:\n  t:\n    permissions: write-all\n    steps:\n'
            '      - uses: actions/checkout@v4\n'
            '      - run: pip install requests\n'
            '      - run: pip install -r requirements.txt\n'
        )
        b = lint_workflow(bad_p)
        for want in ('missing top-level `permissions:`', 'write-all', 'pin the action',
                     'unpinned pip package', '--require-hashes'):
            if not any(want in x for x in b):
                print(f'ci_lint --self-test FAIL: missed {want!r} in {b}')
                bad += 1
        # BUG-2138: release version marker checks (positive control + single-marker mutations)
        rel_root = os.path.join(d, 'repo')
        os.makedirs(os.path.join(rel_root, 'mods', 'coop'))
        open(os.path.join(rel_root, 'mods', 'coop', 'coop.cpp'), 'w', encoding='utf-8').write(
            '#define COOP_VERSION "0.8.15"\n'
        )
        open(os.path.join(rel_root, 'CHANGELOG.md'), 'w', encoding='utf-8').write(
            '# Changelog\n\n## [Unreleased]\n\n## [0.8.15] - 2026-12-28\n\n## [0.8.14] - 2026-12-26\n'
        )
        good_readme = (
            '## What\'s new in 0.8.15\n\n'
            '- Historical highlights (`0.8.14`) remain untouched.\n\n'
            'Make sure every player is updated to the latest **`v0.8.15`** release (press **F9 -> Update**).\n\n'
            '**Current release: `v0.8.15`** ([latest release](https://example.invalid))\n'
        )
        readme_p = os.path.join(rel_root, 'README.md')
        open(readme_p, 'w', encoding='utf-8').write(good_readme)
        rv_ok = lint_release_version_markers(rel_root)
        if rv_ok:
            print(f'ci_lint --self-test FAIL: aligned README flagged: {rv_ok}')
            bad += 1
        for desc, old, new, expect in (
            ('current release marker', '**Current release: `v0.8.15`**', '**Current release: `v0.8.14`**',
             'current release marker'),
            ('update instruction marker', 'latest **`v0.8.15`** release', 'latest **`v0.8.14`** release',
             'update instruction marker'),
            ('What\'s new heading', '## What\'s new in 0.8.15', '## What\'s new in 0.8.14',
             'What\'s new heading'),
            ('missing current release marker', '**Current release: `v0.8.15`**', 'Current build info',
             'missing current release marker'),
        ):
            open(readme_p, 'w', encoding='utf-8').write(good_readme.replace(old, new, 1))
            rv_bad = lint_release_version_markers(rel_root)
            if not any(expect in x for x in rv_bad):
                print(f'ci_lint --self-test FAIL: mutation {desc!r} missed ({rv_bad})')
                bad += 1
        open(readme_p, 'w', encoding='utf-8').write(good_readme)
        open(os.path.join(rel_root, 'CHANGELOG.md'), 'w', encoding='utf-8').write(
            '# Changelog\n\n## [0.8.14] - 2026-12-26\n'
        )
        rv_cl = lint_release_version_markers(rel_root)
        if not any('CHANGELOG.md' in x for x in rv_cl):
            print(f'ci_lint --self-test FAIL: stale CHANGELOG missed ({rv_cl})')
            bad += 1
    print(f'ci_lint --self-test: {bad} problem(s)')
    return 1 if bad else 0


def main(argv):
    if '--self-test' in argv:
        return self_test()
    flows = argv or sorted(
        glob.glob(os.path.join(ROOT, '.github', 'workflows', '*.yml'))
        + glob.glob(os.path.join(ROOT, '.github', 'workflows', '*.yaml'))
    )
    env_path = os.environ.get('CI_LINT_ENV', os.path.join(ROOT, 'tools', 'toolchain.env'))
    problems = []
    env, bad = read_env(env_path)
    problems += bad
    for k, rx in ENV_KEYS.items():
        if not re.fullmatch(rx, env.get(k, '')):
            problems.append(f'{os.path.relpath(env_path, ROOT)}: {k} missing or malformed (want {rx}): {env.get(k)!r}')
    for p in flows:
        problems += lint_workflow(p)
    if not argv:
        problems += lint_release_version_markers(ROOT)
    for p in problems:
        print('ci_lint: ' + p)
    print(f'ci_lint: {len(flows)} workflow(s), {len(problems)} problem(s)')
    return 1 if problems else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
