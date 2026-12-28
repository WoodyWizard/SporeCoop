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
  `--require-hashes`), and does not pin a second toolchain version of its own.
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
    for p in problems:
        print('ci_lint: ' + p)
    print(f'ci_lint: {len(flows)} workflow(s), {len(problems)} problem(s)')
    return 1 if problems else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
