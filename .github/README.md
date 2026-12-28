# mutter, the Arf! Arch! fork

This is a fork of [GNOME mutter](https://gitlab.gnome.org/GNOME/mutter) for Arf! Arch!, a distribution
of Arch Linux for Intel Macs. It adds live wallpapers, room in window title bars for the shell's top
bar, and a pointer whose colours turn. The matching fork of gnome-shell,
[arf-io/gnome-shell](https://github.com/arf-io/gnome-shell), needs this one; the two are released as a
pair.

It is not part of GNOME and GNOME does not support it. Report problems with it
[here](https://github.com/arf-io/mutter/issues), not to GNOME. Upstream's own description of the
project is in [README.md](../README.md).

- What is changed and why, and how releases are numbered: [ARF-README.md](../ARF-README.md).
- Rules for coding agents and people who adapt the patches: [AGENTS.md](../AGENTS.md).

The `upstream/` branches are copies of upstream's branches, made once a day by
[sync-upstream.yml](workflows/sync-upstream.yml), which also copies upstream's tags
(the program that makes releases, `arf-forks`, fetches them from upstream itself).

The license is upstream's: GPL-2.0-or-later, see [COPYING](../COPYING).
