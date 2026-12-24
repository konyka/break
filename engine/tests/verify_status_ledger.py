#!/usr/bin/env python3
"""Git-dependent half of the status ledger verification.

For every Delivered row of docs/cross_engine/cryengine_parity_status.md:

- the commit is an ancestor of HEAD (`git merge-base --is-ancestor`);
- the anchor literal was introduced in the anchor file by that commit
  (`git log --reverse -S <literal> -- <file>` lists it first).

Needs the full object database: a shallow clone cannot answer either. It is
not a CTest test; run it once at delivery from the full clone.

Usage: verify_status_ledger.py [REPOSITORY_ROOT]
Exit codes: 0 clean, 1 findings, 2 unreadable input.
"""
import re
import subprocess
import sys
from pathlib import Path

LEDGER = 'docs/cross_engine/cryengine_parity_status.md'
ROW = re.compile(r'^\|\s*(.+?)\s*\|\s*`([0-9a-f]{8})`\s*\|\s*`([^`]+)`\s*\|\s*`([^`]+)`\s*\|\s*`([A-Za-z0-9_]+)`\s*\|$')


def git(root, *args):
    return subprocess.run(['git', '-C', str(root), *args], capture_output=True, text=True)


def main(argv):
    root = Path(argv[1]).resolve() if len(argv) > 1 else Path(__file__).resolve().parents[2]
    try:
        ledger = (root / LEDGER).read_text(encoding='utf-8')
    except OSError as error:
        print(f'{LEDGER}: cannot read: {error}')
        return 2
    if git(root, 'rev-parse', '--is-shallow-repository').stdout.strip() == 'true':
        print('repository is shallow; the Git half cannot be verified here')
        return 2
    rows = []
    section = ''
    for line in ledger.split('\n'):
        if line.startswith('## '):
            section = line[3:].strip()
            continue
        match = ROW.match(line)
        if match and section in ('交付', '已交付'):
            rows.append(match.groups())
    findings = []
    for capability, commit, anchor_file, literal, _test in rows:
        if git(root, 'merge-base', '--is-ancestor', commit, 'HEAD').returncode != 0:
            findings.append(f'{capability}: {commit} is not an ancestor of HEAD')
            continue
        history = git(root, 'log', '--reverse', '--format=%h', '-S', literal, '--', anchor_file).stdout.split()
        first = history[0][:8] if history else None
        if first != commit:
            findings.append(f'{capability}: {literal!r} first appears in {anchor_file} at {first}, not {commit}')
    for finding in findings:
        print(finding)
    print(f'status ledger git half: {len(rows)} rows, {len(findings)} findings')
    return 1 if findings else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
