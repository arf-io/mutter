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

#include "tests/background-test-utils.h"

#include <meta/display.h>
#include <meta/meta-shaped-texture.h>
#include <meta/meta-window-actor.h>

#include "compositor/meta-window-actor-private.h"

static gboolean
wake_up (gpointer user_data)
{
  return G_SOURCE_CONTINUE;
}

void
background_test_iterate (void)
{
  static unsigned int wake_up_id;

  if (!wake_up_id)
    wake_up_id = g_timeout_add (10, wake_up, NULL);

  g_main_context_iteration (NULL, TRUE);
}

void
background_test_run_for (unsigned int ms)
{
  int64_t end_us = g_get_monotonic_time () + ms * 1000;

  while (g_get_monotonic_time () < end_us)
    background_test_iterate ();
}

static MetaWindow *
find_window (BackgroundTestClient *client)
{
  MetaDisplay *display = meta_context_get_display (client->context);
  g_autoptr (GList) windows = NULL;
  GList *l;

  windows = meta_display_list_all_windows (display);
  for (l = windows; l; l = l->next)
    {
      if (meta_wayland_client_owns_window (client->client, l->data))
        return l->data;
    }

  return NULL;
}

static gboolean
has_content (BackgroundTestClient *client)
{
  MetaShapedTexture *shaped_texture;

  if (!client->window_actor)
    return FALSE;

  shaped_texture = meta_window_actor_get_texture (client->window_actor);

  return shaped_texture && meta_shaped_texture_get_texture (shaped_texture);
}

BackgroundTestClient *
background_test_client_new (MetaContext        *context,
                            gboolean            background_surface,
                            const char * const *args)
{
  g_autoptr (GSubprocessLauncher) launcher = NULL;
  g_autoptr (GPtrArray) argv = NULL;
  g_autofree char *path = NULL;
  g_autoptr (GError) error = NULL;
  BackgroundTestClient *client;
  int i;

  path = g_test_build_filename (G_TEST_BUILT, "wayland-test-clients",
                                "background-surface", NULL);
  argv = g_ptr_array_new ();
  g_ptr_array_add (argv, path);
  for (i = 0; args[i]; i++)
    g_ptr_array_add (argv, (char *) args[i]);
  g_ptr_array_add (argv, NULL);

  client = g_new0 (BackgroundTestClient, 1);
  client->context = context;

  launcher = g_subprocess_launcher_new (G_SUBPROCESS_FLAGS_NONE);
  client->client =
    meta_wayland_client_new_subprocess (context, launcher,
                                        (const char * const *) argv->pdata,
                                        &error);
  g_assert_no_error (error);

  /* The role has to be given before returning to the main loop */
  if (background_surface)
    meta_wayland_client_set_background_surfaces (client->client, TRUE);

  background_test_wait_for ((client->window = find_window (client)));
  g_object_add_weak_pointer (G_OBJECT (client->window),
                             (gpointer *) &client->window);
  background_test_wait_for ((client->window_actor =
                               meta_window_actor_from_window (client->window)));
  g_object_add_weak_pointer (G_OBJECT (client->window_actor),
                             (gpointer *) &client->window_actor);
  background_test_wait_for (has_content (client));

  return client;
}

void
background_test_client_destroy (BackgroundTestClient *client)
{
  GSubprocess *subprocess;

  subprocess = meta_wayland_client_get_subprocess (client->client);
  g_subprocess_force_exit (subprocess);
  background_test_wait_for (!client->window && !client->window_actor);
  g_object_unref (client->client);
  g_free (client);
}
