# Building and testing the fork

`build.sh` builds this tree with meson and runs the tests that the patches add and the checks in
[arf/tests](../tests/README.md). It is what the
`build` check runs ([arf-build.yml](../../.github/workflows/arf-build.yml)), in an
`archlinux:base-devel` container. On GitHub's runner the job has taken three and a half to six
minutes, most of it compiling.

## Locally

On Arch Linux, with `base-devel` installed, from the top of a checkout:

```sh
arf/ci/build.sh --deps | sudo pacman -S --needed -
arf/ci/build.sh [BUILD_DIR]        # default: _arf-build
```

It builds a copy of the work tree, uncommitted changes included, and leaves files only in
`BUILD_DIR` (the programs under test also use shared memory in `/dev/shm` while they run).
The only network use is meson's clone of the `gvdb` subproject from gitlab.gnome.org, the first
time, unless the checkout already has `subprojects/gvdb`. A second run in the same `BUILD_DIR`
compiles only what changed. No running desktop, seat or GPU is needed, and the desktop you are
logged in to is left alone.

## What it runs

- upstream's `.gitlab-ci/check-glib-sources.sh` (timers and idles must not use the default main
  context);
- the checks of [arf/tests](../tests/README.md), on the copy of the source before it is configured:
  `test_cursor_halo.py` (the cursor patch's loader and composer) and `test_installed_files.py`
  (nothing of the fork's own files is installed), each listed with the count that passed;
- the meson tests `background-surface` and `background` of the `mutter/wayland` suite, in upstream's
  mocked D-Bus session, with a headless mutter.

It ends with a summary of every test case and check file. The status is 0 only when the build
succeeded and every case and check passed: a case that was skipped or did not run is listed as "not run" and fails the run.
The logs are in `BUILD_DIR/build/meson-logs/`.

## What it does not run

- Upstream's other tests (and the cogl and clutter tests, which are not built). The patches change
  code that they cover; this check does not tell whether they still pass. They are left out because
  the check is about what the fork adds. They have not been tried in this container, and upstream
  runs some of them in a virtual machine with its own kernel.
- Anything for patches 12 and 13 (top extension, title bar room): the fork has no test for them.
- Patch 14 (cursor hue) in a running mutter: `test_cursor_halo.py` compiles its loader and composer
  alone.
