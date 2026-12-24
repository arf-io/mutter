/*
 * Copyright 2026 the mutter authors
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License as
 * published by the Free Software Foundation; either version 2 of the
 * License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, see <http://www.gnu.org/licenses/>.
 */

#include "config.h"

#include <glib.h>
#include <stdlib.h>
#include <string.h>

#include "wayland-test-client-utils.h"

/*
 * Usage: background-surface [--fullscreen|--max-size] COLOR...
 *
 * Maps a toplevel painted with the first ARGB color. Each sync event N from
 * the test (counting from 0) paints the next color, waits for the frame
 * callback of that update and answers with sync point N + 1. Runs until
 * killed. --max-size asks for a maximum size of 100x100.
 */

static void
on_frame (void               *data,
          struct wl_callback *callback,
          uint32_t            time)
{
  gboolean *done = data;

  wl_callback_destroy (callback);
  *done = TRUE;
}

static const struct wl_callback_listener frame_listener = {
  on_frame,
};

static uint32_t
parse_color (const char *string)
{
  return (uint32_t) g_ascii_strtoull (string, NULL, 16);
}

int
main (int    argc,
      char **argv)
{
  g_autoptr (WaylandDisplay) display = NULL;
  g_autoptr (WaylandSurface) surface = NULL;
  gboolean fullscreen;
  gboolean max_size;
  int first_color;
  int i;

  fullscreen = argc > 1 && strcmp (argv[1], "--fullscreen") == 0;
  max_size = argc > 1 && strcmp (argv[1], "--max-size") == 0;
  first_color = fullscreen || max_size ? 2 : 1;
  g_assert_cmpint (argc, >, first_color);

  display = wayland_display_new (WAYLAND_DISPLAY_CAPABILITY_TEST_DRIVER);
  surface = wayland_surface_new (display, "background-surface",
                                 100, 100,
                                 parse_color (argv[first_color]));
  if (fullscreen)
    xdg_toplevel_set_fullscreen (surface->xdg_toplevel, NULL);
  if (max_size)
    xdg_toplevel_set_max_size (surface->xdg_toplevel, 100, 100);
  wl_surface_commit (surface->wl_surface);

  for (i = first_color + 1; i < argc; i++)
    {
      int serial = i - first_color - 1;
      struct wl_callback *callback;
      gboolean done = FALSE;

      wait_for_sync_event (display, serial);

      surface->color = parse_color (argv[i]);
      draw_surface (display, surface->wl_surface,
                    surface->width, surface->height, surface->color);
      callback = wl_surface_frame (surface->wl_surface);
      wl_callback_add_listener (callback, &frame_listener, &done);
      wl_surface_commit (surface->wl_surface);

      while (!done)
        wayland_display_dispatch (display);

      test_driver_sync_point (display->test_driver, serial + 1, NULL);
    }

  while (TRUE)
    wayland_display_dispatch (display);

  return EXIT_SUCCESS;
}
