# mutter, the Arf! Arch! fork

## What this fork is and is not

This is [GNOME mutter](https://gitlab.gnome.org/GNOME/mutter) with a small series of patches for
Arf! Arch!, a distribution of Arch Linux for Intel Macs. It is not part of GNOME and GNOME does not
support it. Report problems with it in [this fork's issues](https://github.com/arf-io/mutter/issues),
not to GNOME.

## Original intent

Mutter is GNOME's compositor and window manager: it puts windows and the wallpaper on the screen.
The distribution patches it for four things that need the compositor's help. In the text below, "the
shell" is GNOME Shell, including the distribution's extensions that run inside it.

**Live wallpapers drawn by a helper.** The desktop background can be something that moves: a video, a
web page, a shader or a drawn scene. A *helper* is a separate program that the shell starts and that
draws into an ordinary Wayland window. Mutter never shows that window; it copies the window's
content into its own wallpaper object, `MetaBackground`. The idea: the desktop, the overview and the
workspace switcher already draw that object, so they show the live picture without clones, and a
crashed helper does not take the compositor with it. Only a client that the shell itself started and
marked may do this. A *shader* (a small program run on the graphics processor) is the exception: it
needs no helper, and mutter runs it itself.

**Room in a window's title bar for the shell's bar.** On a small screen, the top bar and a window's
header bar (its title bar with buttons and tabs) take two rows. The idea of the *shared row*: the
program keeps drawing its own header at the very top of the screen, and the shell's bar sits in room
that the header leaves free at its ends. Geometry goes from the shell to the toolkit; no widgets move.
It is opt-in: a window whose program does not answer stays below the top bar, so no control of a
program is covered.

**A turning cursor hue.** Parts of the distribution's look slowly turn through the colour wheel, and
the mouse pointer is one of them. The idea: the theme stores one picture and a description of how to
colour it, and mutter composes each step, so that an animated pointer does not need a stored frame per
step.

**The still wallpaper seen through a see-through window.** A helper may draw only words, graphs or
stars and leave the rest of its window transparent. The idea: the compositor mixes the two, drawing
the person's own still wallpaper first and the window over it, so that the helper does not have to
find, time and scale the wallpaper a second time.

## The modifications

Sixteen patches, listed in the order in which they are applied. The *series* is these patches as
commits on top of an upstream tag. Test names are cases of the two test programs the fork adds to
upstream's `wayland` test suite, `background-surface` and `background`.

### Live wallpapers

**1. `window: Add background surfaces for trusted Wayland clients`**

A client that the shell launched can be given the *background surface* role. Its windows are never
focused, activated or demanding attention, are in no window list, are on all workspaces, have the
desktop type (bottom layer) and are not constrained: the shell sizes each to its monitor. Their own
window actor is not shown, so they get no input, unless the shell makes them interactive. Mutter
never suspends them and paces their frame callbacks by the view of their monitor.

- Adds: `meta_wayland_client_set_background_surfaces()`, `meta_window_is_background_surface()`,
  `meta_window_set_background_surface_interactive()`,
  `meta_window_is_background_surface_interactive()`.
- Areas: `src/core/window.c`, `src/compositor/meta-window-actor.c`,
  `src/compositor/meta-surface-actor-wayland.c`, `src/wayland/`, `src/meta/`.
- Tested by patch 5.

**2. `background: Add a live window source and occlusion tracking`**

A `MetaBackground` can show the content of such a window and follow its changes. The content is
copied per monitor into a texture, laid out in the chosen wallpaper style, so that scaled-down views
can use mipmaps. The still textures and colours are the fallback while the window has no usable
buffer. When the window goes away, its last frame is kept until the background changes in another
way. A live background that changed and was not painted for 300 ms counts as *occluded* (covered,
not seen anywhere) and causes no further repaints.

- Adds: `meta_background_set_window_source()`, `meta_background_get_frame()` (the frame now shown on
  a monitor, so the shell can show a still of it, as on the lock screen),
  `meta_background_get_occluded()` and the property `MetaBackground:occluded`.
- Areas: `src/compositor/meta-background.c`, `meta-background-content.c`,
  `src/meta/meta-background.h`.
- Tested by patch 6.

**3. `background: Add fragment shader sources (Shadertoy subset)`**

A background can be drawn by a GLSL function `mainImage(out vec4, in vec2)` with the single-pass
uniforms of the Shadertoy web site (`iResolution`, `iTime`, `iMouse` and so on). It renders at a
fraction of the monitor's resolution and at a capped frame rate, only while not occluded, and can be
paused. A shader is checked when it is set, by drawing one pixel: one that does not compile is refused
with an error. The check does not limit how heavy a shader may be.

- Adds: `meta_background_set_shader()`, `meta_background_set_shader_params()`,
  `meta_background_set_shader_paused()`.
- Areas: `src/compositor/meta-background.c`, `src/meta/meta-background.h`.
- Tested by patch 6.

**4. `background: Make meta_background_get_color_state() public`**

So that a still copy of a live frame can be set on another background with the right colour state.

- Areas: `src/compositor/meta-background.c`, `src/meta/meta-background.h`.
- Tested by `/background/color-state` (patch 6).

### Tests of the above

**5. `tests: Cover background surfaces`**

Adds a Wayland test client that can be launched as a background surface, and checks the role it gets
and that other clients cannot use it.

- Files: `src/tests/background-surface-tests.c`, `background-test-utils.c` and `.h`,
  `wayland-test-clients/background-surface.c`, the meson files.

**6. `tests: Cover live and shader backgrounds`**

Checks window sources (live frames, the kept last frame, occlusion), shader sources (rendering,
parameters, rejected input, pausing) and the colour state getter.

- Files: `src/tests/background-tests.c`, `src/tests/meson.build`.

### Fixes to the live wallpaper code

**7. `background: Attach timers to the thread default main context`**

The occlusion and shader timers and the repaint idle used the default main context helpers, which
upstream's `.gitlab-ci/check-glib-sources.sh` rejects. They now use the MTK helpers.

- Areas: `src/compositor/meta-background.c`.
- Tested by that script.

**8. `stack: Don't raise a window that is not in the stack yet`**

A window that asks to be fullscreen before it is first shown was raised before it was added to the
stack, which trips an assertion whenever another window exists, such as a background surface. There is
nothing to raise: it is added on top of its layer.

- Areas: `src/core/stack.c`.
- Tested by `/background-surface/fullscreen-beside`.

**9. `background: Clear occlusion when the shader is removed`**

Removing a shader left the occlusion timer running and the background marked as occluded, although a
still background is never occluded.

- Areas: `src/compositor/meta-background.c`.
- Tested by `/background/shader/stopped/occlusion`.

**10. `background: Recreate the monitor texture when its size changes`**

After a shader that rendered at a reduced scale was removed, the still background that replaced it was
drawn into the same, smaller texture.

- Areas: `src/compositor/meta-background.c`, `meta-background-private.h`.
- Tested by `/background/shader/stopped/size`.

**11. `background: Drop the frozen frame when monitors change`**

The kept last frame of a window that went away stayed marked as frozen after a monitor change, so
`meta_background_get_frame()` returned a copy of the fallback as if it were a live frame.

- Areas: `src/compositor/meta-background.c`.
- Tested by `/background/window-source/monitors-changed`.

### The shared row

**12. `window: Let a maximized or tiled window reach above its work area`**

The *work area* is the part of a monitor left for windows once panels have reserved their strips
(*struts*). A window can now be allowed to reach up over such a strip, by a given height and never
past its monitor, while it is maximized vertically or tiled side by side; the constraints that would
push it back are lifted for it. Floating and full-screen windows, and windows with the value 0,
behave as before. The shell sets the value on the windows that share the row with the top bar.

- Adds: `meta_window_set_top_extension()` and the property `MetaWindow:top-extension`.
- Areas: `src/core/window.c`, `src/core/constraints.c`, `src/meta/window.h`.
- No test in this fork. The distribution has a trial in a headless shell, with a built mutter and its
  GTK 4 fork, that checks how far windows reach up and that nothing of a program is covered.

**13. `wayland: Ask windows to keep room in their title bar`**

A new private Wayland protocol, `arf_titlebar_v1`, tells a window how much to keep free at each end
of its header (`room`: left, right, height), and the window answers (`set_state`): not keeping it,
keeping it, or keeping it beside a sidebar. Programs that do not bind the global keep nothing, and the
shell leaves them below its bar. The narrowest width a window reports includes that room; because the
shell changes the room when it tiles a window, the room does not count against tiling.

- Adds: the interfaces `arf_titlebar_manager_v1` and `arf_titlebar_v1`, version 1
  (`src/wayland/protocol/arf-titlebar-v1.xml`), and the properties `MetaWindow:titlebar-room`
  (written by the shell) and `MetaWindow:titlebar-room-state` (read by it).
- Areas: `src/wayland/meta-wayland-titlebar-room.c` and `.h`, `src/core/window.c`,
  `src/core/constraints.c`, `src/meson.build`.
- No test in this fork. The same headless trial checks that the room set by the shell is the room GTK
  is told over the protocol.

### The cursor

**14. `cursor: Turn a theme's hues without stored frames`**

An XCursor theme file may carry, beside each size's image, an extra chunk of type `0xfffd5a01`: three
coverage masks, two colour tables and their periods. Mutter composes the picture from them at each
tick. Other readers of the file skip the chunk and show the stored image. The picture rests, and no
timer runs, when animations are off, when reduced motion is asked for and while the screens are off.
On battery saver it turns and redraws half as often.

- Areas: `src/backends/meta-cursor-halo.c`, `.h`, `meta-cursor-halo-compose.h`,
  `meta-cursor-xcursor.c`, `src/third_party/xcursor/`, `src/meson.build`.
- No test in upstream's suite. [`arf/tests/test_cursor_halo.py`](arf/tests/README.md) compiles the
  loader and the composing code and checks them against files and pictures from the distribution's
  theme generator. Nothing draws the cursor in a running mutter.

### See-through windows

**15. `background: Show the still background through a see-through window`**

A window source used to replace the still wallpaper, so whatever the window left see-through was
black. A window with an alpha channel is now drawn over the still background's textures and colours,
including a blend of two textures. A window without one is drawn as before.

- Areas: `src/compositor/meta-background.c`.
- Tested by patch 16.

**16. `tests: Cover a see-through window over the still background`**

Adds `/background/window-source/see-through`: a see-through window lies over a plain colour, a
picture and a blend of two pictures, which show through it, and what the window does draw is mixed in
by its alpha.

- Files: `src/tests/background-tests.c`.

## How this fork relates to the others

- The distribution's **gnome-shell fork**
  ([arf-io/gnome-shell](https://github.com/arf-io/gnome-shell)) uses the functions added here. It
  needs this fork at the same upstream version, and the two are released as a pair.
- The distribution's **GTK 4 fork** implements the client side of `arf_titlebar_v1`: GTK programs
  keep the room free in their header bars. Both forks carry the protocol, and the copies must stay
  identical. The shell side, which sets the room and the top extension, is a shell extension of the
  distribution.

In packages, the package version is the upstream version and the package release is the fork's build
number.

## Lines, releases and tags

The fork has two *lines* (long-lived branches):

- `main` is what Arf! Arch! ships. It takes the upstream tags that continue it (51.3, 51.4).
- `next` takes the tags of future releases (52.alpha, 52.beta, 52.rc, 52.0).

Moving `main` to a new series is one deliberate step.

A tag belongs to `main` when it is of the same series (the same major number) as the release that
`main` ships; every other newer tag belongs to `next`.

A *release* of the fork is a tag `<upstream tag>-arf-<build>`, for example `51.2-arf-8`, that a
line's history bears out: its commit is on the line's first-parent chain and has two parents: first
the line's previous head, second the upstream tag with the patch commits replayed on it (the
series). Its content is upstream's tag, plus the patches, plus the fork's own files. A line
therefore only moves forward (fast-forward) and is never force-pushed. A tag of that form that the
history does not bear out is a *stray* and releases nothing (the program's model says how it tells).

The first build number for 51.2 is 8, because the distribution's mutter package was at release 7 when
the fork began to number releases, and the build number becomes the package release.

The fork's own files are `ARF-README.md`, the fork's agents file (`AGENTS.md`, or `AGENTS-override.md`
once upstream has an `AGENTS.md` of its own), everything under `arf/`, `.github/README.md`,
`.github/workflows/arf-*.yml` and `.github/workflows/sync-upstream.yml`. They live on the line itself
and are never part of the series.

To read the history (with release 51.2-arf-8 as the example):

```sh
git log --first-parent main        # releases and changes to the fork's files, then older history
git log 51.2..51.2-arf-8^2         # the patches of a release, one commit each
git log --first-parent main -- ARF-README.md AGENTS.md arf .github   # the fork's own files
```

And everything a release changes against upstream:

```sh
git diff 51.2 51.2-arf-8
```

The `upstream/` branches are exact copies of upstream's `main` and of its stable branches from
`gnome-51` on, kept by [`sync-upstream.yml`](.github/workflows/sync-upstream.yml), which also copies
upstream's tags.
`arf-forks` does not read upstream's tags from there: it fetches them from upstream itself.

## How a new upstream tag is taken

The workflow [arf take upstream](.github/workflows/arf-take-upstream.yml) looks for a new upstream tag
every day, and can be started by hand, also for one named tag. It runs the program
[arf-forks](https://github.com/arf-io/arf-forks), which replays the series on the new tag and builds
the release commit as a candidate. The candidate is built and tested with the build job's script before
it is published: the line and the tag are pushed together. The job that publishes runs nothing of this
repository: it makes the release commit again from the same tag and date, and publishes it only when it
is the very commit that was built.

When a patch conflicts, the program stops and reports the patch and the files; nothing is published,
the run fails, and its artifact `arf-result` says which step it was. A person or a coding agent then
adapts the series and hands it back in. The rules for that are in [AGENTS.md](AGENTS.md).

The workflow's file is the same in every Arf! Arch! fork and comes from the program's repository
(`fork/arf-take-upstream.yml`); here it has its time of day and the release of the program filled in.

## Change log

Newest first. Entries above the line "Before the fork had releases" are written by `arf-forks` at each release.

<!-- arf:changelog -->
- **51.2-arf-10** (2027-01-02): upstream 51.2; 16 patches, every name follows the distribution's, arf-arch: the settings schema is org.arf-arch.look
- **51.2-arf-9** (2026-12-31): upstream 51.2; 16 patches, series carried unchanged; the cursor check and its fixtures follow the distribution's pointer of 30 December
- **51.2-arf-8** (2026-12-28): upstream 51.2; 16 patches

### Before the fork had releases

The patches were then kept as files with the distribution's mutter package. "Package release" is the
number of that package, built on upstream 51.2.

- **2026-12-27**, package release 7: patches 15 and 16 (a see-through live window over the still
  wallpaper).
- **2026-12-26**, package release 6: patch 14 (turning cursor hues).
- **2026-12-25**, package release 5: patch 13 (`arf_titlebar_v1`).
- **2026-12-25**, package release 4: patch 12 (a window may reach above its work area).
- **2026-12-24**, package release 3: patches 5 to 11 (tests and fixes). Patches 1 to 4 changed only in
  their patch-file headers (author and numbering).
- **2026-12-22**, package release 2: no patch change. The package records the `libdisplay-info`
  library version it was built against, so that an upgrade of that library cannot leave the desktop
  unable to start.
- **2026-12-21**, package release 1: patches 1 to 4 (live wallpapers).
