#!/usr/bin/env bash
# Build this fork's mutter and run the tests that its patches add and the checks
# in arf/tests. For Arch Linux.
#
#   arf/ci/build.sh --deps        print the packages needed, one per line
#   arf/ci/build.sh [BUILD_DIR]   configure, compile and test
#                                 (default BUILD_DIR: _arf-build in the checkout)
#
# Everything written goes into BUILD_DIR. The only network use is meson's clone
# of the gvdb subproject (subprojects/gvdb.wrap, gitlab.gnome.org), and only
# when neither the checkout nor BUILD_DIR has it yet.
#
# Exit status 0 means that the build succeeded and every test case and check
# passed. One that failed, was skipped or did not run gives a non-zero status.

set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)

# The test programs that the patches add (src/tests/meson.build).
tests=(background-surface background)

if [[ ${1-} == --deps ]]; then
  sed -e 's/#.*//' -e '/^[[:space:]]*$/d' "$root/arf/ci/packages"
  exit 0
fi

if [[ ${1-} == -* || $# -gt 1 ]]; then
  echo "usage: $0 --deps | [BUILD_DIR]" >&2
  exit 2
fi

out=$(realpath -m -- "${1:-$root/_arf-build}")
if [[ $root/ == "$out"/* ]]; then
  echo "BUILD_DIR must not be the checkout or a directory above it: $out" >&2
  exit 2
fi
# This script deletes parts of BUILD_DIR, so it only takes one of its own.
if [[ -e $out && ! -e $out/.arf-build ]] && [[ -n $(ls -A -- "$out") ]]; then
  echo "BUILD_DIR exists, is not empty and was not made by this script: $out" >&2
  exit 2
fi
mkdir -p "$out/home" "$out/tmp"
touch "$out/.arf-build"
echo '*' > "$out/.gitignore"

src=$out/source
build=$out/build
cd "$root"

results=()
failed=0

# record STATUS NAME [REASON]
record () {
  results+=("$(printf '%-8s %s%s' "$1" "$2" "${3:+  ($3)}")")
  [[ $1 == passed ]] || failed=1
}

summary () {
  echo
  echo '== Summary'
  printf '%s\n' "${results[@]}"
  echo 'Patches 12 and 13 have no test in this fork: nothing above says anything about them.'
  echo 'Patch 14: arf/tests checks its loader and composer; nothing here draws the cursor in a running mutter.'
  if ((failed)); then
    echo 'RESULT: FAILED'
  else
    echo 'RESULT: passed'
  fi
  exit "$failed"
}

# A build or setup step failed: no test can run.
give_up () {
  record FAILED "$1"
  local t
  for t in "${tests[@]}"; do
    record 'not run' "$t" "$1 failed"
  done
  summary
}

# The git commands come first: below, HOME changes, and with it any
# safe.directory setting of the caller.
echo '== check-glib-sources'
# The upstream script reports "All good" when its `git grep` itself fails, so
# prove that git grep can search this tree.
if git grep -q g_timeout_add -- src; then
  if .gitlab-ci/check-glib-sources.sh; then
    record passed check-glib-sources
  else
    record FAILED check-glib-sources
  fi
else
  record 'not run' check-glib-sources 'git grep cannot search the checkout'
fi

# Meson puts subprojects into the source tree and Python its bytecode, so build
# from a copy of the work tree (tracked and new files, as they are now).
echo '== Copying the source'
if [[ -d $src/subprojects/gvdb ]]; then
  rm -rf "$out/gvdb"
  mv "$src/subprojects/gvdb" "$out/gvdb"
fi
rm -rf "$src"
mkdir -p "$src"
git ls-files -z --cached --others --exclude-standard |
  while IFS= read -r -d '' file; do
    if [[ -e $file || -L $file ]]; then
      printf '%s\0' "$file"
    fi
  done |
  tar --null --no-recursion --files-from=- -cf - |
  tar -C "$src" -xf -
for gvdb in "$root/subprojects/gvdb" "$out/gvdb"; do
  if [[ -f $gvdb/meson.build ]]; then
    rm -rf "$src/subprojects/gvdb"
    cp -a "$gvdb" "$src/subprojects/gvdb"
    break
  fi
done

# Sockets of the test session go below TMPDIR, and a socket path is limited to
# 107 bytes. This short name for $out/tmp keeps a deep BUILD_DIR working.
exec 9< "$out/tmp"
export TMPDIR=/proc/$$/fd/9
export HOME=$out/home
export XDG_CACHE_HOME=$out/home/.cache
export XDG_CONFIG_HOME=$out/home/.config
export XDG_DATA_HOME=$out/home/.local/share
export PYTHONDONTWRITEBYTECODE=1
export PATH=/usr/bin:$PATH

# The checks of arf/tests, on the copy of the source: they need no build, so a
# failure is seen early. The last line of each counts what passed; without that
# line it did not finish.
for check in cursor_halo installed_files; do
  name="arf/tests/test_$check.py"
  echo "== $name"
  checklog=$out/tmp/$check.log
  status=0
  python3 -B "$name" "$src" 2>&1 | tee "$checklog" || status=$?
  total=$(sed -n 's|^\([0-9]*/[0-9]*\) passed$|\1|p' "$checklog")
  if ((status == 0)) && [[ -n $total ]]; then
    record passed "$name" "$total"
  else
    record FAILED "$name" "${total:-it did not finish, status $status}"
  fi
done

echo '== Configuring'
options=(
  --wrap-mode=nofallback
  -Dbuildtype=debugoptimized
  -Dtests=enabled
  -Dcogl_tests=false
  -Dclutter_tests=false
  -Dinstalled_tests=false
  -Ddocs=false
  -Ddevkit=disabled
  -Dbash_completion=false
)
if [[ -f $build/build.ninja ]]; then
  meson setup --reconfigure "${options[@]}" "$build" "$src" || give_up configure
else
  rm -rf "$build"
  meson setup "${options[@]}" "$build" "$src" || give_up configure
fi

echo '== Compiling'
meson compile -C "$build" || give_up compile

echo '== Testing'
# The test session is private: nothing of the caller's desktop or logind.
unset DISPLAY WAYLAND_DISPLAY DBUS_SESSION_BUS_ADDRESS DBUS_SYSTEM_BUS_ADDRESS
unset META_DBUS_RUNNER_ACTIVE
export META_DBUS_RUNNER_DISABLE_LOGIND_PASSTHROUGH=1
# As in upstream's .gitlab-ci.yml
export G_SLICE=always-malloc
export MALLOC_CHECK_=3
export NO_AT_BRIDGE=1
export GTK_A11Y=none
export PIPEWIRE_DEBUG=2
export PIPEWIRE_LOG=$build/meson-logs/pipewire.log

log=$build/meson-logs/arf.json
rm -f "$log"
# The exit status is not enough (a skipped test gives 0); the log is read below.
status=0
meson test -C "$build" --no-rebuild --print-errorlogs --timeout-multiplier 5 \
  --logbase arf "${tests[@]}" || status=$?

# One line per test case: STATUS <tab> NAME <tab> REASON. The expected cases are
# those registered in the test's source, so one that never ran shows up too.
cases=$(python3 - "$log" "$src/src/tests" "${tests[@]}" <<'PY'
import json, re, sys
from pathlib import Path

log, sources, names = Path(sys.argv[1]), Path(sys.argv[2]), sys.argv[3:]
entries = [json.loads(line) for line in log.read_text().splitlines()] if log.exists() else []

for name in names:
    code = (sources / f'{name}-tests.c').read_text()
    expected = re.findall(r'g_test_add\w*\s*\(\s*"([^"]+)"', code)
    entry = next((e for e in entries if e['name'].split(' / ')[-1].split(':')[-1] == name), None)
    if entry is None:
        print(f'not run\t{name}\tmeson logged no result')
        continue
    output = entry.get('stdout', '') + '\n' + entry.get('stderr', '')
    seen = {}
    # "ok 1 /path", "ok 2 /path # SKIP why", "not ok /path - message" (a crash,
    # which has no number)
    for bad, case, rest in re.findall(r'^(not )?ok (?:\d+ )?(/\S+)(.*)$', output, re.M):
        if ' # SKIP' in rest:
            seen[case] = ('not run', 'skipped:' + rest.split(' # SKIP', 1)[1])
        elif bad:
            seen[case] = ('FAILED', rest.strip(' -')[:200])
        else:
            seen[case] = ('passed', '')
    for case in dict.fromkeys(expected + list(seen)):
        result, reason = seen.get(case, ('not run', f'no result; the program ended {entry["result"]}'))
        print(f'{result}\t{case}\t{reason}')
    if not expected:
        print(f'FAILED\t{name}\tno test case found in its source')
    if entry['result'] != 'OK':
        print(f'FAILED\t{name}\tmeson result {entry["result"]}')
    else:
        print(f'passed\t{name}\tmeson test, {entry["duration"]:.1f} s')
PY
) || give_up 'reading the test log'

while IFS=$'\t' read -r result name reason; do
  record "$result" "$name" "$reason"
done <<< "$cases"
if ((status)); then
  record FAILED 'meson test' "exit status $status"
fi

summary
