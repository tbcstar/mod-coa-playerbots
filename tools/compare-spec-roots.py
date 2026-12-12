"""Diff the rotation roots every spec's combat profiles declare, between two profile trees.

    python -I compare-spec-roots.py <old-profile-dir> <new-profile-dir>
    python -I compare-spec-roots.py <profile-dir> --git <REV> [--repo <module-root>]

A spec can only cast what its profiles declare: each ability is a `d.name` /
`d.rootSpellId` block inside one `p.classId` / `p.specId` / `p.profileName` profile, and the
battle rotation never invents a spell id. When a profile loses a descriptor the spec cannot
cast that ability in the game any more, whatever the talent build grants; when one is added
it needs a talent entry that a level-60 build can actually buy. This diff is therefore the
profile-side answer to "which spec's root set changed", and it needs no live server and no
Spell.dbc -- only the profile sources.

With `--git REV` the old tree is read from `<repo>:<REV>` for every file present in the new
tree, so a working copy can be compared against any revision (default repo is the module root
above `tools/`).

Exit status: 0 when the two trees declare the same roots, 1 when anything changed, 2 on a
usage error. Findings are hypotheses about intent, not proof of a dead or live rotation: a
descriptor can be a trigger or dummy whose real effect lives in a spell script.
"""
import re
import subprocess
import sys
from pathlib import Path

BLOCK = re.compile(r'd\.name = "(?P<name>[^"]*)";(?P<body>.*?)p\.abilities\.push_back\(d\);', re.S)
HEADER = re.compile(
    r'p\.classId = (?P<cls>\d+)[^\n]*\n\s*p\.specId = (?P<spec>\d+)[^\n]*\n'
    r'\s*p\.role = BotRole::(?P<role>\w+);\s*\n\s*p\.profileName = "(?P<pname>[^"]+)"'
)
ROOT = re.compile(r'd\.rootSpellId = (\d+);')


def parse(text):
    """Yield (class, spec, profile, ability, rootSpellId) for every descriptor in one file."""
    for block in BLOCK.finditer(text):
        heads = list(HEADER.finditer(text[:block.start()]))
        if not heads:
            continue
        head = heads[-1]
        root = ROOT.search(block.group('body'))
        yield (int(head.group('cls')), int(head.group('spec')), head.group('pname'),
               block.group('name'), int(root.group(1)) if root else 0)


def collect(files, read):
    found = {}
    for path in files:
        for cls, spec, profile, ability, root in parse(read(path)):
            if root:
                found.setdefault((cls, spec), {})[root] = (profile, ability)
    return found


def main(argv):
    if not argv:
        print(__doc__.splitlines()[2].strip(), file=sys.stderr)
        return 2

    new_dir = Path(argv[0])
    if '--git' in argv:
        rev = argv[argv.index('--git') + 1]
        repo = Path(argv[argv.index('--repo') + 1]) if '--repo' in argv else new_dir.parents[1]
        files = sorted(new_dir.glob('Profile*.cpp'))
        rel = {path: path.relative_to(repo).as_posix() for path in files}

        def old_read(path):
            return subprocess.run(['git', '-C', str(repo), 'show', f'{rev}:{rel[path]}'],
                                  capture_output=True, text=True, check=True).stdout

        old = collect(files, old_read)
        new = collect(files, lambda path: path.read_text(encoding='utf-8'))
        old_label, new_label = rev, 'working tree'
    else:
        old_dir = Path(argv[1])
        old_files = sorted(old_dir.glob('Profile*.cpp'))
        new_files = sorted(new_dir.glob('Profile*.cpp'))
        old = collect(old_files, lambda path: path.read_text(encoding='utf-8'))
        new = collect(new_files, lambda path: path.read_text(encoding='utf-8'))
        old_label, new_label = old_dir.name, new_dir.name

    changed = 0
    for key in sorted(set(old) | set(new)):
        before, after = old.get(key, {}), new.get(key, {})
        removed = sorted(set(before) - set(after))
        added = sorted(set(after) - set(before))
        if not removed and not added:
            continue
        changed += 1
        profile = (after or before)[next(iter(after or before))][0]
        print(f'class {key[0]} spec {key[1]} ({profile}): -{len(removed)} +{len(added)}')
        for root in removed:
            print(f'  - {root:7d} {before[root][1]}')
        for root in added:
            print(f'  + {root:7d} {after[root][1]}')

    total = sum(len(roots) for roots in new.values())
    if changed:
        print(f'{changed} spec(s) changed between {old_label} and {new_label}; '
              f'{total} roots declared by {new_label}')
        return 1
    print(f'no spec changed between {old_label} and {new_label}; {total} roots declared')
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
