/* -*- mode: C; c-file-style: "gnu"; indent-tabs-mode: nil; -*- */
/*
 * meta-background-actor.h:  for painting the root window background
 *
 * Copyright 2010 Red Hat, Inc.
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

#pragma once

#include <gdesktop-enums.h>

#include "clutter/clutter.h"
#include "meta/display.h"
#include "meta/meta-window-actor.h"

/**
 * MetaBackground:
 *
 * This class handles tracking and painting the root window background.
 *
 * By integrating with [class@Meta.WindowGroup] we can avoid painting parts of
 * the background that are obscured by other windows.
 */

#define META_TYPE_BACKGROUND (meta_background_get_type ())

META_EXPORT
G_DECLARE_FINAL_TYPE (MetaBackground,
                      meta_background,
                      META, BACKGROUND,
                      GObject)


META_EXPORT
MetaBackground *meta_background_new (MetaDisplay *display);

META_EXPORT
void meta_background_set_color    (MetaBackground            *self,
                                   CoglColor                 *color);

META_EXPORT
void meta_background_set_gradient (MetaBackground            *self,
                                   GDesktopBackgroundShading  shading_direction,
                                   CoglColor                 *color,
                                   CoglColor                 *second_color);

META_EXPORT
void meta_background_set_texture (MetaBackground          *self,
                                  CoglTexture             *texture,
                                  GDesktopBackgroundStyle  style,
                                  ClutterColorState       *color_state);

META_EXPORT
void meta_background_set_window_source (MetaBackground          *self,
                                        MetaWindowActor         *window_actor,
                                        GDesktopBackgroundStyle  style);

META_EXPORT
gboolean meta_background_get_occluded (MetaBackground *self);

META_EXPORT
CoglTexture * meta_background_get_frame (MetaBackground *self,
                                         int             monitor_index);

META_EXPORT
ClutterColorState * meta_background_get_color_state (MetaBackground *self);

META_EXPORT
gboolean meta_background_set_shader (MetaBackground  *self,
                                     const char      *source,
                                     GError         **error);

META_EXPORT
void meta_background_set_shader_params (MetaBackground *self,
                                        int             max_fps,
                                        double          render_scale);

META_EXPORT
void meta_background_set_shader_paused (MetaBackground *self,
                                        gboolean        paused);

META_EXPORT
void meta_background_set_blend_textures (MetaBackground          *self,
                                         CoglTexture             *texture1,
                                         CoglTexture             *texture2,
                                         double                   blend_factor,
                                         GDesktopBackgroundStyle  style,
                                         ClutterColorState       *color_state);
