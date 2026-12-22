# mutter, with live wallpapers

This is a fork of [GNOME mutter](https://gitlab.gnome.org/GNOME/mutter). It carries four changes that let
shaders, videos, web pages and Apple dynamic HEIC files be used as the desktop wallpaper. It needs
the matching fork of gnome-shell, [arf-io/gnome-shell](https://github.com/arf-io/gnome-shell).

It is not part of GNOME and GNOME does not support it. Report problems with it
[here](https://github.com/arf-io/mutter/issues), not to GNOME. Upstream's own description of the
project is in [README.md](../README.md).

## What is changed

Four commits on top of upstream mutter 51.2:

- `background: Make meta_background_get_color_state() public`
- `background: Add fragment shader sources (Shadertoy subset)`: a background can be drawn by a fragment shader.
- `background: Add a live window source and occlusion tracking`: a background can show the surface of a client, and is not drawn while it is fully covered.
- `window: Add background surfaces for trusted Wayland clients`: a helper process started by the shell can provide the surface that is shown as the wallpaper.

To see them exactly: `git log 51.2..gnome-51`.

## Branches

| Branch | What it is |
|---|---|
| `gnome-51` | Upstream's 51 series plus the four changes. The Arch packages `arch-mac-mutter` and `arch-mac-gnome-shell` are built from this line. |
| `main` | The default branch. Today it holds the same commits as `gnome-51`; the changes have not been ported to upstream's development branch yet. |
| `upstream/main`, `upstream/gnome-51`, ... | Exact copies of upstream's branches. Only the workflow below moves them. |

Upstream's tags are copied as they are.

## How upstream gets here

[.github/workflows/sync-upstream.yml](workflows/sync-upstream.yml) runs every six hours. It copies
upstream's `main` and `gnome-*` branches from gitlab.gnome.org to the `upstream/` branches here, and
copies the tags. It never forces a push and never touches `main` or `gnome-51`.

Merging upstream's changes into `gnome-51` and `main` is not automatic in this repository.

## License

The same as upstream: GPL-2.0-or-later. See [COPYING](../COPYING).
