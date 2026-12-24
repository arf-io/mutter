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

#include <meta/display.h>
#include <meta/meta-window-actor.h>

#include "tests/background-test-utils.h"
#include "tests/meta-test-utils.h"
#include "tests/meta-wayland-test-utils.h"
#include "wayland/meta-wayland.h"
#include "wayland/meta-wayland-client-private.h"

static MetaContext *test_context;
static MetaWaylandTestDriver *test_driver;
static MetaVirtualMonitor *virtual_monitor;

static const char * const red[] = { "ffff0000", NULL };

static gboolean
is_in_tab_list (MetaWindow *window)
{
  MetaDisplay *display = meta_context_get_display (test_context);
  g_autoptr (GList) windows = NULL;

  windows = meta_display_get_tab_list (display, META_TAB_LIST_NORMAL_ALL, NULL);

  return g_list_find (windows, window) != NULL;
}

static gboolean
is_actor_visible (BackgroundTestClient *client)
{
  return clutter_actor_is_visible (CLUTTER_ACTOR (client->window_actor));
}

static void
test_role (void)
{
  g_autoptr (BackgroundTestClient) client = NULL;
  MetaWindow *window;

  client = background_test_client_new (test_context, TRUE, red);
  window = client->window;

  g_assert_true (meta_window_is_background_surface (window));
  g_assert_false (meta_window_is_background_surface_interactive (window));
  g_assert_cmpint (meta_window_get_window_type (window), ==,
                   META_WINDOW_DESKTOP);
  g_assert_true (meta_window_is_on_all_workspaces (window));
  g_assert_true (meta_window_is_skip_taskbar (window));
  g_assert_false (is_in_tab_list (window));

  /* Its own actor is only shown while it takes input */
  g_assert_false (is_actor_visible (client));
  meta_window_set_background_surface_interactive (window, TRUE);
  g_assert_true (meta_window_is_background_surface_interactive (window));
  background_test_wait_for (is_actor_visible (client));
  meta_window_set_background_surface_interactive (window, FALSE);
  g_assert_false (meta_window_is_background_surface_interactive (window));
  background_test_wait_for (!is_actor_visible (client));
}

static void
test_refused (void)
{
  g_autoptr (BackgroundTestClient) client = NULL;
  g_autoptr (MetaWaylandClient) created_client = NULL;
  g_autoptr (GError) error = NULL;
  MetaWindow *window;

  client = background_test_client_new (test_context, FALSE, red);
  window = client->window;

  /* Windows of other clients are ordinary windows */
  g_assert_false (meta_window_is_background_surface (window));
  background_test_wait_for (is_actor_visible (client));
  background_test_wait_for (is_in_tab_list (window));

  g_test_expect_message ("libmutter", G_LOG_LEVEL_CRITICAL,
                         "*window->background_surface*");
  meta_window_set_background_surface_interactive (window, TRUE);
  g_test_assert_expected_messages ();
  g_assert_false (meta_window_is_background_surface_interactive (window));

  /* Only clients launched by the compositor can be given the role */
  created_client = meta_wayland_client_new_create (test_context, getpid (),
                                                   &error);
  g_assert_no_error (error);
  g_test_expect_message ("libmutter", G_LOG_LEVEL_CRITICAL,
                         "*META_WAYLAND_CLIENT_KIND_SUBPROCESS*");
  meta_wayland_client_set_background_surfaces (created_client, TRUE);
  g_test_assert_expected_messages ();
}

static void
test_never_focused (void)
{
  g_autoptr (BackgroundTestClient) client = NULL;
  g_autoptr (BackgroundTestClient) other = NULL;
  MetaDisplay *display = meta_context_get_display (test_context);
  gboolean demands_attention;
  MetaWindow *window;
  uint32_t timestamp;

  client = background_test_client_new (test_context, TRUE, red);
  window = client->window;
  other = background_test_client_new (test_context, FALSE, red);

  /* Cover the background surface, so that an ordinary window in its place
   * would be allowed to demand attention */
  meta_window_move_frame (window, FALSE, 0, 0);
  meta_window_move_frame (other->window, FALSE, 0, 0);
  timestamp = meta_display_get_current_time_roundtrip (display);
  meta_window_focus (other->window, timestamp);
  background_test_wait_for (meta_display_get_focus_window (display) ==
                            other->window);

  timestamp = meta_display_get_current_time_roundtrip (display);
  meta_window_focus (window, timestamp);
  g_assert_true (meta_display_get_focus_window (display) == other->window);
  meta_window_activate (window, timestamp);
  g_assert_true (meta_display_get_focus_window (display) == other->window);
  meta_window_set_demands_attention (window);
  g_object_get (window, "demands-attention", &demands_attention, NULL);
  g_assert_false (demands_attention);
}

static gboolean
has_frame_rect (MetaWindow   *window,
                MtkRectangle *expected)
{
  MtkRectangle rect;

  meta_window_get_frame_rect (window, &rect);

  return mtk_rectangle_equal (&rect, expected);
}

static void
test_not_constrained (void)
{
  static const char * const args[] = { "--max-size", "ffff0000", NULL };
  g_autoptr (BackgroundTestClient) client = NULL;
  MtkRectangle rect = MTK_RECTANGLE_INIT (-20, -30, 500, 600);

  /* Neither the monitor nor the size hints of the client limit the size the
   * shell picks */
  client = background_test_client_new (test_context, TRUE, args);

  meta_window_move_resize_frame (client->window, FALSE,
                                 rect.x, rect.y, rect.width, rect.height);
  background_test_wait_for (has_frame_rect (client->window, &rect));
}

/* The hidden actor of a background surface still paces its client */
static void
test_frame_callbacks (void)
{
  static const char * const colors[] = {
    "ffff0000", "ff00ff00", "ff0000ff", "ff00ff00", "ffff0000", NULL
  };
  int i;
  g_autoptr (BackgroundTestClient) client = NULL;

  client = background_test_client_new (test_context, TRUE, colors);
  g_assert_false (is_actor_visible (client));

  /* One callback can come from the flush that follows a configure, so ask for
   * several */
  for (i = 0; colors[i + 1]; i++)
    {
      meta_wayland_test_driver_emit_sync_event (test_driver, i);
      meta_wayland_test_driver_wait_for_sync_point (test_driver, i + 1);
    }
}

/* A window that is fullscreen before it is first shown must not trip over the
 * stack while the desktop holds a background surface */
static void
test_fullscreen_beside (void)
{
  static const char * const args[] = { "--fullscreen", "ff00ff00", NULL };
  g_autoptr (BackgroundTestClient) background = NULL;
  g_autoptr (BackgroundTestClient) client = NULL;

  background = background_test_client_new (test_context, TRUE, red);
  client = background_test_client_new (test_context, FALSE, args);

  g_assert_true (meta_window_is_fullscreen (client->window));
  g_assert_cmpint (meta_window_get_layer (client->window), >,
                   meta_window_get_layer (background->window));
}

static void
on_before_tests (void)
{
  MetaWaylandCompositor *compositor =
    meta_context_get_wayland_compositor (test_context);

  test_driver = meta_wayland_test_driver_new (compositor);
  virtual_monitor = meta_create_test_monitor (test_context, 400, 400, 60.0);
}

static void
on_after_tests (void)
{
  g_clear_object (&test_driver);
  g_clear_object (&virtual_monitor);
}

static void
init_tests (void)
{
  g_test_add_func ("/background-surface/role", test_role);
  g_test_add_func ("/background-surface/refused", test_refused);
  g_test_add_func ("/background-surface/never-focused", test_never_focused);
  g_test_add_func ("/background-surface/not-constrained",
                   test_not_constrained);
  g_test_add_func ("/background-surface/frame-callbacks",
                   test_frame_callbacks);
  g_test_add_func ("/background-surface/fullscreen-beside",
                   test_fullscreen_beside);
}

int
main (int    argc,
      char **argv)
{
  g_autoptr (MetaContext) context = NULL;

  context = meta_create_test_context (META_CONTEXT_TEST_TYPE_HEADLESS,
                                      META_CONTEXT_TEST_FLAG_NO_X11);
  g_assert_true (meta_context_configure (context, &argc, &argv, NULL));

  test_context = context;

  init_tests ();

  g_signal_connect (context, "before-tests",
                    G_CALLBACK (on_before_tests), NULL);
  g_signal_connect (context, "after-tests",
                    G_CALLBACK (on_after_tests), NULL);

  return meta_context_test_run_tests (META_CONTEXT_TEST (context),
                                      META_TEST_RUN_FLAG_CAN_SKIP);
}
