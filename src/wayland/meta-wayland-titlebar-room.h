#pragma once

#include <glib.h>

#include "wayland/meta-wayland-types.h"

void meta_wayland_init_titlebar_room (MetaWaylandCompositor *compositor);

void meta_wayland_titlebar_room_send (MetaWaylandSurface *surface,
                                      GVariant           *room);
