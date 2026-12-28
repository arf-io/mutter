#!/usr/bin/env python3
"""Nothing of the fork's own files gets into what mutter's build installs.
    python3 arf/tests/test_installed_files.py TREE"""
import re
import sys
from pathlib import Path

results = []


def check(name, ok, detail=""):
    results.append(bool(ok))
    print(("PASS  " if ok else "FAIL  ") + name + ("" if ok or not detail else f"\n      {str(detail)[:600]}"))


def finish():
    print(f"\n{sum(results)}/{len(results)} passed")
    sys.exit(0 if results and all(results) else 1)


if len(sys.argv) != 2:
    sys.exit(__doc__)
TREE = Path(sys.argv[1]).resolve()


def need(name):
    """A file of the fork's tree; without it there is nothing to check."""
    path = TREE / name
    check(f"the tree has {name}", path.is_file(), path)
    if not path.is_file():
        finish()
    return path


# the fork's own files (ARF-README.md, AGENTS*.md, arf/, .github/) are no part of what the build installs
OWN = re.compile(r"""ARF-README|AGENTS|\.github|['"/]arf['"/]""")
WHOLE = re.compile(r"""install_subdir\s*\(\s*(['"]\.{1,2}/?['"]|meson\.(project_)?source_root)""")
builds = [p for p in TREE.rglob("meson.build") if p.relative_to(TREE).parts[0] not in ("arf", ".github")]
need("meson.build")
named = [f"{p.relative_to(TREE)}: {line.strip()}" for p in builds for line in p.read_text(errors="replace").splitlines()
         if OWN.search(line) or WHOLE.search(line)]
check(f"none of the {len(builds)} meson.build files names the fork's own files or installs a whole source folder",
      builds and not named, named[:5])

finish()
