# The distribution's checks of the patches

Checks that Arf! Arch! kept of what its packages count on in this fork. The
[build job](../ci/README.md) runs them on its copy of the source, before it configures and compiles,
and lists each file with the count of what passed. Neither reads a built file of mutter or starts it.

## `test_cursor_halo.py`: the cursor patch (patch 14)

It compiles `src/backends/meta-cursor-halo.c` with its headers alone, with the address and
undefined-behaviour sanitizers, and reads cursor files with it.

| check | what it protects in the distribution |
| ----- | ------------------------------------ |
| the loader and the composer compile without a warning | the three files build outside mutter, against GLib only |
| redraws every 167 ms; the first and the 60 s pictures are one | the colour's period and tick, for the themes the distribution's generator writes |
| the drawn pictures against the generator's and the original drawing's | the pointer looks as the distribution's cursor theme was made to look |
| about the arrow's point | mutter draws there what the generator draws |
| broken, cut and absurd files are refused; at most 60 redraws a second | a bad theme file cannot crash mutter or make it spin |
| the step is taken from `g_get_monotonic_time () / 1000 / halo_slowdown ()` | the distribution's other programs tell the pointer's colour by the same clock (this reads the source text) |

`fixtures/` holds cursor files that the distribution's theme generator wrote (`*.cursor.gz`) and the
pictures they are compared with (`*.frames.gz`, `manifest.json`).

## `test_installed_files.py`: what mutter's build installs

No `meson.build` names the fork's own files (`ARF-README.md`, `AGENTS.md`, `arf/`, `.github/`) or
installs a whole source folder, so the distribution's mutter package has none of them.

## Locally

From the top of a clean checkout, with `gcc`, `pkgconf` and `glib2` installed:

```sh
python3 -B arf/tests/test_cursor_halo.py .
python3 -B arf/tests/test_installed_files.py .
```

They write only into temporary folders. `test_installed_files.py` reads every `meson.build` below the
folder it is given, so a `_arf-build` left in the checkout is read too.
