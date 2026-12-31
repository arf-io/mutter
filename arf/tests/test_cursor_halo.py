#!/usr/bin/env python3
"""Mutter's halo cursor loader and composer, compiled here: they read the themes the distribution's
generator writes (fixtures/), draw what it draws, and refuse broken files. Needs gcc and glib2.
    python3 arf/tests/test_cursor_halo.py TREE"""
import atexit
import gzip
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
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


HERE = Path(__file__).resolve().parent / "fixtures"
HALO_HEADER_SIZE, HALO_CHUNK = 48, 0xfffd5a01


def fixture(name):
    path = HERE / (name + ".gz")
    if not path.is_file():
        check(f"the fixture {name} is there", False, path)
        finish()
    return gzip.decompress(path.read_bytes())


if not (HERE / "manifest.json").is_file():
    check("the fixtures are there", False, HERE)
    finish()
MANIFEST = json.loads((HERE / "manifest.json").read_text())
check("there is a C compiler and pkg-config", shutil.which("gcc") and shutil.which("pkg-config"))
if not results[-1]:
    finish()
tmp = Path(tempfile.mkdtemp(prefix="arf-halo."))
atexit.register(shutil.rmtree, tmp, ignore_errors=True)
(tmp / "backends").mkdir()
(tmp / "third_party/xcursor").mkdir(parents=True)
for name in ("meta-cursor-halo.c", "meta-cursor-halo.h", "meta-cursor-halo-compose.h"):
    shutil.copy(need(f"src/backends/{name}"), tmp / "backends" / name)
(tmp / "config.h").write_text("")
(tmp / "third_party/xcursor/xcursor.h").write_text(
    "#include <stdio.h>\nFILE *xcursor_library_open (const char *file, const char *theme);\n")
(tmp / "main.c").write_text(r"""
#include <stdio.h>
#include <stdlib.h>
#include "backends/meta-cursor-halo.h"
#include "third_party/xcursor/xcursor.h"

FILE *xcursor_library_open (const char *file, const char *theme) { (void) theme; return fopen (file, "rb"); }

int main (int argc, char **argv)
{
  int size = atoi (argv[2]), w = atoi (argv[3]), h = atoi (argv[4]);
  MetaCursorHalo *halo = meta_cursor_halo_load (argv[1], "none", size, w, h);
  uint32_t *pixels;
  int i;
  (void) argc;
  if (!halo)
    return 3;
  fprintf (stderr, "%u\n", meta_cursor_halo_get_delay (halo));
  pixels = malloc ((size_t) w * h * 4);
  for (i = 5; argv[i]; i++)
    {
      meta_cursor_halo_draw (halo, pixels, atoll (argv[i]));
      fwrite (pixels, 4, (size_t) w * h, stdout);
    }
  meta_cursor_halo_free (halo);
  free (pixels);
  return 0;
}
""")
flags = subprocess.run(["pkg-config", "--cflags", "--libs", "glib-2.0"], capture_output=True, text=True,
                       check=True).stdout.split()
build = subprocess.run(["gcc", "-std=gnu11", "-O1", "-g", "-Wall", "-Wextra", "-Wno-unused-parameter", "-Werror",
                        "-fsanitize=address,undefined", "-fno-sanitize-recover", f"-I{tmp}",
                        str(tmp / "main.c"), str(tmp / "backends/meta-cursor-halo.c"), "-o", str(tmp / "halo"),
                        *flags, "-lm"], capture_output=True, text=True)
print(build.stderr, end="")
check("the loader and the composer compile without a warning", build.returncode == 0)
if build.returncode:
    finish()


def run(file, size, times, w=None, h=None):
    r = subprocess.run([str(tmp / "halo"), str(file), str(size), str(size if w is None else w), str(size if h is None else h), *map(str, times)],
                       capture_output=True)
    n = max(1, (size if w is None else w) * (size if h is None else h) * 4)
    return r.returncode, [r.stdout[i:i + n] for i in range(0, len(r.stdout), n)], r.stderr.decode().strip()


def difference(a, b):
    return max(abs(x - y) for x, y in zip(a, b))




def cursor(name):
    path = tmp / (name + ".cursor")
    path.write_bytes(fixture(name + ".cursor"))
    return path


def run(file, size, times, w=None, h=None):
    r = subprocess.run([str(tmp / "halo"), str(file), str(size), str(size if w is None else w), str(size if h is None else h), *map(str, times)],
                       capture_output=True)
    n = max(1, (size if w is None else w) * (size if h is None else h) * 4)
    return r.returncode, [r.stdout[i:i + n] for i in range(0, len(r.stdout), n)], r.stderr.decode().strip()


def difference(a, b):
    return max(abs(x - y) for x, y in zip(a, b))


TIMES = tuple(MANIFEST["times"])


def cut(data, n=128 * 128 * 4):
    return [data[i:i + n] for i in range(0, len(data), n)]


def differences(a, b, pixels):
    return sorted(max(abs(a[i + k] - b[i + k]) for k in range(4)) for i in pixels if a[i + 3] or b[i + 3])


ALL = range(0, 128 * 128 * 4, 4)
means, p99s, arrow, worst = [], [], [], 0
for key in ("defaults", "ocean"):
    for name in ("default", "text"):
        code, frames, delay = run(cursor(f"{key}-{name}"), 128, TIMES)
        for a, b in zip(frames, cut(fixture(f"{key}-{name}.frames"))):
            d = differences(a, b, ALL)
            means.append(sum(d) / len(d))
            p99s.append(d[len(d) * 99 // 100])
            worst = max(worst, d[-1])
            if name == "default":
                arrow.append(sum(d) / len(d))
        check(f"{name}, {key}: redraws every 167 ms and the first and 60 s pictures are one",
              code == 0 and delay == "167" and len(frames) == len(TIMES) and frames[0] == frames[-1] != frames[1])
check("the arrow mutter draws is the theme generator's: mean within 1.5 of 255",
      len(arrow) == 2 * len(TIMES) and max(arrow) <= 1.5, arrow)
check("and every shape tried: mean within 3, 99 of 100 pixels within 36, none past 50 of 255",
      len(means) == 4 * len(TIMES) and max(means) <= 3 and max(p99s) <= 36 and worst <= 50,
      (max(means), max(p99s), worst))

against = []
for name in ("default", "pointer", "text"):
    code, frames, _ = run(cursor(f"defaults-{name}"), 128, TIMES[:4])
    for a, b in zip(frames, cut(fixture(f"original-{name}.frames"))):
        d = differences(a, b, ALL)
        against.append((sum(d) / len(d), d[len(d) * 99 // 100], d[-1]))
check("default, pointer and text as mutter draws them are the original drawing's: mean within 3, 99 of 100 pixels "
      "within 36, none past 50 of 255", len(against) == 12 and max(x[0] for x in against) <= 3
      and max(x[1] for x in against) <= 36 and max(x[2] for x in against) <= 50, against)



def hot_spot(data, size):
    """Where the picture of this size clicks, as the cursor file says it."""
    for n in range(struct.unpack_from("<I", data, 12)[0]):
        kind, nominal, at = struct.unpack_from("<3I", data, 16 + 12 * n)
        if (kind, nominal) == (0xfffd0002, size):
            return struct.unpack_from("<2I", data, at + 24)
    return None


code, frames, _ = run(cursor("faint-default"), 128, TIMES[:2])
spot = hot_spot(cursor("faint-default").read_bytes(), 128)
hx, hy = spot or (0, 0)
near = [4 * (y * 128 + x) for y in range(max(hy - 4, 0), hy + 8) for x in range(max(hx - 4, 0), hx + 8)]
tips = list(zip(frames, cut(fixture("faint-default.frames"))))
check("about the arrow's point mutter draws what the generator draws",
      code == 0 and spot is not None and len(tips) == 2 and
      all(max(abs(a[i + k] - b[i + k]) for i in near for k in range(4)) <= 8 for a, b in tips), spot)

good = cursor("defaults-default").read_bytes()
at = good.index(struct.pack("<3I", HALO_HEADER_SIZE, HALO_CHUNK, 48))


def refused(data, size=48, w=None, h=None):
    (tmp / "bad").write_bytes(data)
    code, _, err = run(tmp / "bad", size, (0,), w, h)
    return code == 3 and "Sanitizer" not in err


def patched(offset, value):
    return good[:at + offset] + struct.pack("<I", value) + good[at + offset + 4:]


check("the good file is read at 48", run(cursor("defaults-default"), 48, (0,))[0] == 0)
check("no file, an empty one, not a cursor file",
      run(tmp / "nothing", 48, (0,))[0] == 3 and refused(b"") and refused(b"x" * 400))
check("a size the file has no halo for", refused(good, size=64))
check("an image of another size than the halo", refused(good, w=47, h=48) and refused(good, w=48, h=47))
check("sizes out of bounds", refused(good, w=0, h=48) and refused(good, w=2000, h=2000))
check("another version, header length or type",
      refused(patched(12, 2)) and refused(patched(0, 40)) and refused(patched(4, 7)))
check("a redraw time of nothing", refused(patched(40, 0)))
check("a file cut anywhere inside the halo", all(refused(good[:at + n]) for n in (4, 40, 1000, 5000, 7000)))
check("an absurd table of contents", refused(good[:12] + struct.pack("<I", 0x7fffffff) + good[16:]))
(tmp / "bad").write_bytes(patched(40, 1))
check("it never redraws more than 60 times a second, whatever a file asks", run(tmp / "bad", 48, (0,))[2] == "16")


# the pointer's colour is told by the monotonic clock, as arch-mac-look's shared clock assumes
sources = "".join(p.read_text(errors="replace") for p in (TREE / "src").rglob("*.c"))
check("the step is taken from g_get_monotonic_time () / 1000 / halo_slowdown ()",
      "g_get_monotonic_time () / 1000 / halo_slowdown ()" in sources)

finish()
