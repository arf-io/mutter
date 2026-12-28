/*
 * arf_titlebar_v1: a window is told how much room the shell's shared row takes
 * at each end of its top bar, and answers whether it keeps that room.
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License as
 * published by the Free Software Foundation; either version 2 of the
 * License, or (at your option) any later version.
 */

#include "config.h"

#include "wayland/meta-wayland-titlebar-room.h"

#include "core/window-private.h"
#include "wayland/meta-wayland-private.h"
#include "wayland/meta-wayland-surface-private.h"
#include "wayland/meta-wayland-versions.h"

#include "arf-titlebar-v1-server-protocol.h"

#define RESOURCE_KEY "-meta-wayland-titlebar-room"

static void
set_window_state (MetaWaylandSurface *surface,
                  unsigned int        state)
{
  MetaWindow *window = meta_wayland_surface_get_window (surface);

  if (window)
    meta_window_set_titlebar_room_state (window, state);
}

void
meta_wayland_titlebar_room_send (MetaWaylandSurface *surface,
                                 GVariant           *room)
{
  struct wl_resource *resource;
  uint32_t left = 0, right = 0, height = 0;

  resource = g_object_get_data (G_OBJECT (surface), RESOURCE_KEY);
  if (!resource)
    return;

  if (room)
    g_variant_get (room, "(uuu)", &left, &right, &height);

  arf_titlebar_v1_send_room (resource, left, right, height);
}

static void
titlebar_destructor (struct wl_resource *resource)
{
  MetaWaylandSurface *surface = wl_resource_get_user_data (resource);

  if (!surface)
    return;

  g_object_remove_weak_pointer (G_OBJECT (surface),
                                (gpointer *) &resource->data);
  g_object_set_data (G_OBJECT (surface), RESOURCE_KEY, NULL);
  set_window_state (surface, 0);
}

static void
titlebar_destroy (struct wl_client   *client,
                  struct wl_resource *resource)
{
  wl_resource_destroy (resource);
}

static void
titlebar_set_state (struct wl_client   *client,
                    struct wl_resource *resource,
                    uint32_t            state)
{
  MetaWaylandSurface *surface = wl_resource_get_user_data (resource);

  if (surface)
    set_window_state (surface, MIN (state, 2));
}

static const struct arf_titlebar_v1_interface titlebar_implementation = {
  titlebar_destroy,
  titlebar_set_state,
};

static void
manager_destroy (struct wl_client   *client,
                 struct wl_resource *resource)
{
  wl_resource_destroy (resource);
}

static void
manager_get_titlebar (struct wl_client   *client,
                      struct wl_resource *manager,
                      uint32_t            id,
                      struct wl_resource *surface_resource)
{
  MetaWaylandSurface *surface = wl_resource_get_user_data (surface_resource);
  struct wl_resource *resource;
  MetaWindow *window;

  resource = wl_resource_create (client, &arf_titlebar_v1_interface,
                                 wl_resource_get_version (manager), id);
  if (g_object_get_data (G_OBJECT (surface), RESOURCE_KEY))
    {
      /* A second object for one surface is never told anything. */
      wl_resource_set_implementation (resource, &titlebar_implementation,
                                      NULL, NULL);
      return;
    }

  wl_resource_set_implementation (resource, &titlebar_implementation,
                                  surface, titlebar_destructor);
  g_object_add_weak_pointer (G_OBJECT (surface), (gpointer *) &resource->data);
  g_object_set_data (G_OBJECT (surface), RESOURCE_KEY, resource);

  window = meta_wayland_surface_get_window (surface);
  if (window && window->titlebar_room)
    meta_wayland_titlebar_room_send (surface, window->titlebar_room);
}

static const struct arf_titlebar_manager_v1_interface manager_implementation = {
  manager_destroy,
  manager_get_titlebar,
};

static void
bind_manager (struct wl_client *client,
              void             *data,
              uint32_t          version,
              uint32_t          id)
{
  struct wl_resource *resource;

  resource = wl_resource_create (client, &arf_titlebar_manager_v1_interface,
                                 version, id);
  wl_resource_set_implementation (resource, &manager_implementation,
                                  data, NULL);
}

void
meta_wayland_init_titlebar_room (MetaWaylandCompositor *compositor)
{
  if (!wl_global_create (compositor->wayland_display,
                         &arf_titlebar_manager_v1_interface, 1,
                         compositor, bind_manager))
    g_error ("Failed to register arf_titlebar_manager_v1");
}
