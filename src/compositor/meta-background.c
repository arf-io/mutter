/* -*- mode: C; c-file-style: "gnu"; indent-tabs-mode: nil; -*- */

/*
 * Copyright 2013 Red Hat, Inc.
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

#include "compositor/meta-background-private.h"

#include <string.h>

#include "backends/meta-backend-private.h"
#include "clutter/clutter-color-state.h"
#include "compositor/cogl-utils.h"
#include "meta/meta-multi-texture.h"
#include "meta/compositor.h"
#include "meta/display.h"
#include "meta/meta-shaped-texture.h"
#include "meta/meta-window-actor.h"
#include "meta/meta-background.h"
#include "meta/meta-monitor-manager.h"
#include "meta/util.h"
#include "mtk/mtk.h"

enum
{
  CHANGED,
  LAST_SIGNAL
};

static guint signals[LAST_SIGNAL] = { 0 };

typedef struct _MetaBackgroundMonitor MetaBackgroundMonitor;

struct _MetaBackgroundMonitor
{
  gboolean dirty;
  CoglTexture *texture;
  CoglFramebuffer *fbo;
};

struct _MetaBackground
{
  GObject parent;

  MetaDisplay *display;
  MetaBackgroundMonitor *monitors;
  int n_monitors;

  GDesktopBackgroundStyle   style;
  GDesktopBackgroundShading shading_direction;
  CoglColor                 color;
  CoglColor                 second_color;

  CoglTexture *texture1;
  CoglTexture *texture2;
  ClutterColorState *color_state;

  CoglTexture *color_texture;
  CoglTexture *wallpaper_texture;

  float blend_factor;

  guint wallpaper_allocation_failed : 1;

  /* Live source: the content of a background surface window, drawn over the
   * still textures above, which show through where it is see-through and
   * remain the fallback. */
  MetaWindowActor *window_actor;
  GDesktopBackgroundStyle window_style;

  /* Occlusion tracking for live sources: TRUE when we invalidated but no
   * consumer painted any part of this background for OCCLUSION_TIMEOUT_US */
  gboolean occluded;
  int64_t unanswered_since_us;
  guint occlusion_timeout_id;

  /* The window source went away (e.g. the helper crashed): keep showing its
   * last frame, until anything else changes */
  gboolean frozen;

  /* Live source: a fragment shader (Shadertoy mainImage subset) */
  CoglPipeline *shader_pipeline;
  int shader_max_fps;
  double shader_render_scale;
  gboolean shader_paused;
  guint shader_timeout_id;
  int64_t shader_last_tick_us;
  int64_t shader_time_us;
  int64_t shader_delta_us;
  int shader_frame;
};

/* How long invalidations may go unpainted before a live background counts as
 * fully occluded (covered, hidden, or on an inactive view). */
#define OCCLUSION_TIMEOUT_US (300 * 1000)

enum
{
  PROP_META_DISPLAY = 1,
  PROP_OCCLUDED,
  N_PROPS,
};

static GParamSpec *props[N_PROPS] = { 0, };

G_DEFINE_TYPE (MetaBackground, meta_background, G_TYPE_OBJECT)

static gboolean texture_has_alpha (CoglTexture *texture);

static void
free_fbos (MetaBackground *self)
{
  int i;

  for (i = 0; i < self->n_monitors; i++)
    {
      MetaBackgroundMonitor *monitor = &self->monitors[i];

      g_clear_object (&monitor->fbo);
      g_clear_object (&monitor->texture);
    }
}

static void
free_color_texture (MetaBackground *self)
{
  g_clear_object (&self->color_texture);
}

static void
free_wallpaper_texture (MetaBackground *self)
{
  g_clear_object (&self->wallpaper_texture);

  self->wallpaper_allocation_failed = FALSE;
}

static void
invalidate_monitor_backgrounds (MetaBackground *self)
{
  free_fbos (self);
  g_clear_pointer (&self->monitors, g_free);
  self->n_monitors = 0;
  /* The last frame of a window source that went away is gone with them */
  self->frozen = FALSE;

  if (self->display)
    {
      int i;

      self->n_monitors = meta_display_get_n_monitors (self->display);
      self->monitors = g_new0 (MetaBackgroundMonitor, self->n_monitors);

      for (i = 0; i < self->n_monitors; i++)
        self->monitors[i].dirty = TRUE;
    }
}

static void
on_monitors_changed (MetaBackground *self)
{
  invalidate_monitor_backgrounds (self);
}

static void
set_display (MetaBackground *self,
             MetaDisplay    *display)
{
  g_set_object (&self->display, display);

  invalidate_monitor_backgrounds (self);
}

static void
meta_background_set_property (GObject      *object,
                              guint         prop_id,
                              const GValue *value,
                              GParamSpec   *pspec)
{
  switch (prop_id)
    {
    case PROP_META_DISPLAY:
      set_display (META_BACKGROUND (object), g_value_get_object (value));
      break;
    default:
      G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
      break;
    }
}

static void
meta_background_get_property (GObject      *object,
                              guint         prop_id,
                              GValue       *value,
                              GParamSpec   *pspec)
{
  MetaBackground *self = META_BACKGROUND (object);

  switch (prop_id)
    {
    case PROP_META_DISPLAY:
      g_value_set_object (value, self->display);
      break;
    case PROP_OCCLUDED:
      g_value_set_boolean (value, self->occluded);
      break;
    default:
      G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
      break;
    }
}

static gboolean
need_prerender (MetaBackground *self)
{
  if (self->window_actor || self->frozen || self->shader_pipeline)
    return TRUE;

  if (self->texture1 == NULL && self->texture2 == NULL)
    return FALSE;

  if (self->texture2 == NULL && self->style == G_DESKTOP_BACKGROUND_STYLE_WALLPAPER)
    return FALSE;

  return TRUE;
}

static void
mark_changed (MetaBackground *self)
{
  int i;

  self->frozen = FALSE;

  if (!need_prerender (self))
    free_fbos (self);

  for (i = 0; i < self->n_monitors; i++)
    self->monitors[i].dirty = TRUE;

  g_signal_emit (self, signals[CHANGED], 0);
}

static void clear_window_source (MetaBackground *self);

static void
meta_background_dispose (GObject *object)
{
  MetaBackground *self = META_BACKGROUND (object);

  clear_window_source (self);
  meta_background_set_shader (self, NULL, NULL);

  free_color_texture (self);
  free_wallpaper_texture (self);

  g_clear_object (&self->texture1);
  g_clear_object (&self->texture2);
  g_clear_object (&self->color_state);

  set_display (self, NULL);

  G_OBJECT_CLASS (meta_background_parent_class)->dispose (object);
}

static void
meta_background_constructed (GObject *object)
{
  MetaBackground *self = META_BACKGROUND (object);
  MetaContext *context = meta_display_get_context (self->display);
  MetaBackend *backend = meta_context_get_backend (context);
  MetaMonitorManager *monitor_manager =
    meta_backend_get_monitor_manager (backend);

  G_OBJECT_CLASS (meta_background_parent_class)->constructed (object);

  g_signal_connect_object (monitor_manager, "monitors-changed",
                           G_CALLBACK (on_monitors_changed), self,
                           G_CONNECT_SWAPPED);
}

static void
meta_background_class_init (MetaBackgroundClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);

  object_class->dispose = meta_background_dispose;
  object_class->constructed = meta_background_constructed;
  object_class->set_property = meta_background_set_property;
  object_class->get_property = meta_background_get_property;

  signals[CHANGED] =
    g_signal_new ("changed",
                  G_TYPE_FROM_CLASS (object_class),
                  G_SIGNAL_RUN_LAST,
                  0,
                  NULL, NULL, NULL,
                  G_TYPE_NONE, 0);

  props[PROP_META_DISPLAY] =
    g_param_spec_object ("meta-display", NULL, NULL,
                         META_TYPE_DISPLAY,
                         G_PARAM_READWRITE | G_PARAM_CONSTRUCT_ONLY | G_PARAM_STATIC_NAME);

  /**
   * MetaBackground:occluded:
   *
   * Whether an animated (live) background is currently not shown anywhere:
   * it was invalidated but no background actor painted any part of it for a
   * while, because it is covered by opaque windows, hidden, or the screen is
   * not being updated. Becomes %FALSE again as soon as any part of it is
   * painted. Always %FALSE for still backgrounds.
   */
  props[PROP_OCCLUDED] =
    g_param_spec_boolean ("occluded", NULL, NULL,
                          FALSE,
                          G_PARAM_READABLE | G_PARAM_STATIC_STRINGS |
                          G_PARAM_EXPLICIT_NOTIFY);

  g_object_class_install_properties (object_class, N_PROPS, props);
}

static void
meta_background_init (MetaBackground *self)
{
}

static void
set_texture_area_from_monitor_area (MtkRectangle *monitor_area,
                                    MtkRectangle *texture_area)
{
  texture_area->x = 0;
  texture_area->y = 0;
  texture_area->width = monitor_area->width;
  texture_area->height = monitor_area->height;
}

static void
get_texture_area (MetaBackground          *self,
                  GDesktopBackgroundStyle  style,
                  MtkRectangle            *monitor_rect,
                  float                    monitor_scale,
                  CoglTexture             *texture,
                  MtkRectangle            *texture_area)
{
  MtkRectangle image_area;
  int screen_width, screen_height;
  float texture_width, texture_height;
  float monitor_x_scale, monitor_y_scale;

  texture_width = cogl_texture_get_width (texture);
  texture_height = cogl_texture_get_height (texture);

  switch (style)
    {
    case G_DESKTOP_BACKGROUND_STYLE_STRETCHED:
    default:
      /* paint region is whole actor, and the texture
       * is scaled disproportionately to fit the actor
       */
      set_texture_area_from_monitor_area (monitor_rect, texture_area);
      break;
    case G_DESKTOP_BACKGROUND_STYLE_WALLPAPER:
      meta_display_get_size (self->display, &screen_width, &screen_height);

      /* Start off by centering a tile in the middle of the
       * total screen area taking care of the monitor scaling.
       */
      image_area.x = (int) ((screen_width - texture_width) / 2.0);
      image_area.y = (int) ((screen_height - texture_height) / 2.0);
      image_area.width = (int) texture_width;
      image_area.height = (int) texture_height;

      /* Translate into the coordinate system of the particular monitor */
      image_area.x -= monitor_rect->x;
      image_area.y -= monitor_rect->y;

      *texture_area = image_area;
      break;
    case G_DESKTOP_BACKGROUND_STYLE_CENTERED:
      /* paint region is the original image size centered in the actor,
       * and the texture is scaled to the original image size */
      image_area.width = (int) texture_width;
      image_area.height = (int) texture_height;
      image_area.x = monitor_rect->width / 2 - image_area.width / 2;
      image_area.y = monitor_rect->height / 2 - image_area.height / 2;

      *texture_area = image_area;
      break;
    case G_DESKTOP_BACKGROUND_STYLE_SCALED:
    case G_DESKTOP_BACKGROUND_STYLE_ZOOM:
      /* paint region is the actor size in one dimension, and centered and
       * scaled by proportional amount in the other dimension.
       *
       * SCALED forces the centered dimension to fit on screen.
       * ZOOM forces the centered dimension to grow off screen
       */
      monitor_x_scale = monitor_rect->width / texture_width;
      monitor_y_scale = monitor_rect->height / texture_height;

      if ((style == G_DESKTOP_BACKGROUND_STYLE_SCALED &&
           (monitor_x_scale < monitor_y_scale)) ||
          (style == G_DESKTOP_BACKGROUND_STYLE_ZOOM &&
           (monitor_x_scale > monitor_y_scale)))
        {
          /* Fill image to exactly fit actor horizontally */
          image_area.width = monitor_rect->width;
          image_area.height = (int) (texture_height * monitor_x_scale);

          /* Position image centered vertically in actor */
          image_area.x = 0;
          image_area.y = monitor_rect->height / 2 - image_area.height / 2;
        }
      else
        {
          /* Scale image to exactly fit actor vertically */
          image_area.width = (int) (texture_width * monitor_y_scale);
          image_area.height = monitor_rect->height;

          /* Position image centered horizontally in actor */
          image_area.x = monitor_rect->width / 2 - image_area.width / 2;
          image_area.y = 0;
        }

      *texture_area = image_area;
      break;

    case G_DESKTOP_BACKGROUND_STYLE_SPANNED:
      {
        /* paint region is the union of all monitors, with the origin
         * of the region set to align with monitor associated with the background.
         */
        meta_display_get_size (self->display, &screen_width, &screen_height);

        /* unclipped texture area is whole screen, scaled depending on monitor */
        image_area.width = (int) (screen_width * monitor_scale);
        image_area.height = (int) (screen_height * monitor_scale);

        /* But make (0,0) line up with the appropriate monitor */
        image_area.x = -monitor_rect->x;
        image_area.y = -monitor_rect->y;

        *texture_area = image_area;
        break;
      }
    }
}

static gboolean
draw_texture (MetaBackground          *self,
              GDesktopBackgroundStyle  style,
              CoglFramebuffer         *framebuffer,
              CoglPipeline            *pipeline,
              CoglTexture             *texture,
              MtkRectangle            *monitor_area,
              float                    monitor_scale)
{
  MtkRectangle texture_area;
  gboolean bare_region_visible;

  get_texture_area (self, style, monitor_area, monitor_scale, texture,
                    &texture_area);

  switch (style)
    {
    case G_DESKTOP_BACKGROUND_STYLE_STRETCHED:
    case G_DESKTOP_BACKGROUND_STYLE_WALLPAPER:
    case G_DESKTOP_BACKGROUND_STYLE_ZOOM:
    case G_DESKTOP_BACKGROUND_STYLE_SPANNED:
      /* Draw the entire monitor */
      cogl_framebuffer_draw_textured_rectangle (framebuffer,
                                                pipeline,
                                                0,
                                                0,
                                                monitor_area->width,
                                                monitor_area->height,
                                                - texture_area.x / (float)texture_area.width,
                                                - texture_area.y / (float)texture_area.height,
                                                (monitor_area->width - texture_area.x) / (float)texture_area.width,
                                                (monitor_area->height - texture_area.y) / (float)texture_area.height);

      bare_region_visible = texture_has_alpha (texture);

      /* Draw just the texture */
      break;
    case G_DESKTOP_BACKGROUND_STYLE_CENTERED:
    case G_DESKTOP_BACKGROUND_STYLE_SCALED:
      cogl_framebuffer_draw_textured_rectangle (framebuffer,
                                                pipeline,
                                                texture_area.x, texture_area.y,
                                                texture_area.x + texture_area.width,
                                                texture_area.y + texture_area.height,
                                                0, 0, 1.0, 1.0);
      bare_region_visible = texture_has_alpha (texture) || memcmp (&texture_area, monitor_area, sizeof (MtkRectangle)) != 0;
      break;
    case G_DESKTOP_BACKGROUND_STYLE_NONE:
      bare_region_visible = TRUE;
      break;
    default:
      g_return_val_if_reached(FALSE);
    }

  return bare_region_visible;
}

static void
ensure_color_texture (MetaBackground *self)
{
  if (self->color_texture == NULL)
    {
      MetaContext *context = meta_display_get_context (self->display);
      MetaBackend *backend = meta_context_get_backend (context);
      ClutterBackend *clutter_backend = meta_backend_get_clutter_backend (backend);
      CoglContext *ctx = clutter_backend_get_cogl_context (clutter_backend);
      g_autoptr (GError) error = NULL;
      uint8_t pixels[6];
      int width, height;

      if (self->shading_direction == G_DESKTOP_BACKGROUND_SHADING_SOLID)
        {
          width = 1;
          height = 1;

          pixels[0] = self->color.red;
          pixels[1] = self->color.green;
          pixels[2] = self->color.blue;
        }
      else
        {
          switch (self->shading_direction)
            {
            case G_DESKTOP_BACKGROUND_SHADING_VERTICAL:
              width = 1;
              height = 2;
              break;
            case G_DESKTOP_BACKGROUND_SHADING_HORIZONTAL:
              width = 2;
              height = 1;
              break;
            default:
              g_return_if_reached ();
            }

          pixels[0] = self->color.red;
          pixels[1] = self->color.green;
          pixels[2] = self->color.blue;
          pixels[3] = self->second_color.red;
          pixels[4] = self->second_color.green;
          pixels[5] = self->second_color.blue;
        }

      self->color_texture = cogl_texture_2d_new_from_data (ctx, width, height,
                                                           COGL_PIXEL_FORMAT_RGB_888,
                                                           width * 3,
                                                           pixels,
                                                           &error);

      if (error != NULL)
        g_warning ("Failed to allocate color texture: %s", error->message);
    }
}

typedef enum
{
  PIPELINE_REPLACE,
  PIPELINE_ADD,
  PIPELINE_OVER_REVERSE,
  PIPELINE_OVER,
} PipelineType;

static CoglPipeline *
create_pipeline (CoglContext  *cogl_context,
                 PipelineType  type)
{
  const char * const blend_strings[4] = {
    [PIPELINE_REPLACE] = "RGBA = ADD (SRC_COLOR, 0)",
    [PIPELINE_ADD] = "RGBA = ADD (SRC_COLOR, DST_COLOR)",
    [PIPELINE_OVER_REVERSE] = "RGBA = ADD (SRC_COLOR * (1 - DST_COLOR[A]), DST_COLOR)",
    [PIPELINE_OVER] = "RGBA = ADD (SRC_COLOR, DST_COLOR * (1 - SRC_COLOR[A]))",
  };
  static CoglPipeline *templates[4];

  if (templates[type] == NULL)
    {
      templates[type] = meta_create_texture_pipeline (cogl_context, NULL);
      cogl_pipeline_set_blend (templates[type], blend_strings[type], NULL);
    }

  cogl_pipeline_set_layer_filters (templates[type],
                                   0,
                                   COGL_PIPELINE_FILTER_LINEAR_MIPMAP_LINEAR,
                                   COGL_PIPELINE_FILTER_LINEAR);

  return cogl_pipeline_copy (templates[type]);
}

static gboolean
texture_has_alpha (CoglTexture *texture)
{
  if (!texture)
    return FALSE;

  switch (cogl_texture_get_components (texture))
    {
    case COGL_TEXTURE_COMPONENTS_A:
    case COGL_TEXTURE_COMPONENTS_RGBA:
      return TRUE;
    case COGL_TEXTURE_COMPONENTS_RG:
    case COGL_TEXTURE_COMPONENTS_RGB:
    case COGL_TEXTURE_COMPONENTS_DEPTH:
      return FALSE;
    default:
      g_assert_not_reached ();
      return FALSE;
    }
}

static gboolean
ensure_wallpaper_texture (MetaBackground *self,
                          CoglTexture    *texture)
{
  if (self->wallpaper_texture == NULL && !self->wallpaper_allocation_failed)
    {
      int width = cogl_texture_get_width (texture);
      int height = cogl_texture_get_height (texture);
      CoglContext *cogl_context =
        cogl_texture_get_context (texture);
      CoglOffscreen *offscreen;
      CoglFramebuffer *fbo;
      g_autoptr (GError) catch_error = NULL;
      CoglPipeline *pipeline;

      self->wallpaper_texture = meta_create_texture (width, height, cogl_context,
                                                     COGL_TEXTURE_COMPONENTS_RGBA,
                                                     META_TEXTURE_FLAGS_NONE);
      offscreen = cogl_offscreen_new_with_texture (self->wallpaper_texture);
      fbo = COGL_FRAMEBUFFER (offscreen);

      if (!cogl_framebuffer_allocate (fbo, &catch_error))
        {
          /* This probably means that the size of the wallpapered texture is larger
           * than the maximum texture size; we treat it as permanent until the
           * background is changed again.
           */
          g_clear_object (&self->wallpaper_texture);
          g_object_unref (fbo);

          self->wallpaper_allocation_failed = TRUE;
          return FALSE;
        }

      cogl_framebuffer_orthographic (fbo, 0, 0,
                                     width, height, -1., 1.);

      pipeline = create_pipeline (cogl_context, PIPELINE_REPLACE);
      cogl_pipeline_set_layer_texture (pipeline, 0, texture);
      cogl_framebuffer_draw_textured_rectangle (fbo, pipeline, 0, 0, width, height,
                                                0., 0., 1., 1.);
      g_object_unref (pipeline);

      if (texture_has_alpha (texture))
        {
          ensure_color_texture (self);

          pipeline = create_pipeline (cogl_context, PIPELINE_OVER_REVERSE);
          cogl_pipeline_set_layer_texture (pipeline, 0, self->color_texture);
          cogl_framebuffer_draw_rectangle (fbo, pipeline, 0, 0, width, height);
          g_object_unref (pipeline);
        }

      g_object_unref (fbo);
    }

  return self->wallpaper_texture != NULL;
}

static CoglPipelineWrapMode
get_wrap_mode (GDesktopBackgroundStyle style)
{
  switch (style)
    {
      case G_DESKTOP_BACKGROUND_STYLE_WALLPAPER:
          return COGL_PIPELINE_WRAP_MODE_REPEAT;
      case G_DESKTOP_BACKGROUND_STYLE_NONE:
      case G_DESKTOP_BACKGROUND_STYLE_STRETCHED:
      case G_DESKTOP_BACKGROUND_STYLE_CENTERED:
      case G_DESKTOP_BACKGROUND_STYLE_SCALED:
      case G_DESKTOP_BACKGROUND_STYLE_ZOOM:
      case G_DESKTOP_BACKGROUND_STYLE_SPANNED:
      default:
          return COGL_PIPELINE_WRAP_MODE_CLAMP_TO_EDGE;
    }
}

static int
get_best_mipmap_level (CoglTexture *texture,
                       int          visible_width,
                       int          visible_height)
{
  int mipmap_width = cogl_texture_get_width (texture);
  int mipmap_height = cogl_texture_get_height (texture);
  int halves = 0;

  while (mipmap_width >= visible_width && mipmap_height >= visible_height)
    {
      halves++;
      mipmap_width /= 2;
      mipmap_height /= 2;
    }

  return MAX (0, halves - 1);
}

static CoglTexture *
get_window_texture (MetaBackground *self)
{
  MetaShapedTexture *stex;
  MetaMultiTexture *multi_texture;

  stex = meta_window_actor_get_texture (self->window_actor);
  if (!stex)
    return NULL;

  multi_texture = meta_shaped_texture_get_texture (stex);
  if (!multi_texture || !meta_multi_texture_is_simple (multi_texture))
    return NULL;

  return meta_multi_texture_get_plane (multi_texture, 0);
}

static void
set_shader_uniforms (MetaBackground *self,
                     CoglPipeline   *pipeline,
                     int             width,
                     int             height)
{
  g_autoptr (GDateTime) now = g_date_time_new_now_local ();
  float resolution[3] = { width, height, 1.0f };
  float date[4] = {
    g_date_time_get_year (now),
    g_date_time_get_month (now) - 1,
    g_date_time_get_day_of_month (now),
    (float) (g_date_time_get_hour (now) * 3600 +
             g_date_time_get_minute (now) * 60 +
             g_date_time_get_seconds (now)),
  };
  float mouse[4] = { 0.0f, 0.0f, 0.0f, 0.0f };

#define LOCATION(name) cogl_pipeline_get_uniform_location (pipeline, name)
  cogl_pipeline_set_uniform_float (pipeline, LOCATION ("iResolution"),
                                   3, 1, resolution);
  cogl_pipeline_set_uniform_1f (pipeline, LOCATION ("iTime"),
                                self->shader_time_us / 1e6f);
  cogl_pipeline_set_uniform_1f (pipeline, LOCATION ("iTimeDelta"),
                                self->shader_delta_us / 1e6f);
  cogl_pipeline_set_uniform_1f (pipeline, LOCATION ("iFrameRate"),
                                self->shader_max_fps);
  cogl_pipeline_set_uniform_1i (pipeline, LOCATION ("iFrame"),
                                self->shader_frame);
  cogl_pipeline_set_uniform_float (pipeline, LOCATION ("iDate"), 4, 1, date);
  cogl_pipeline_set_uniform_float (pipeline, LOCATION ("iMouse"), 4, 1, mouse);
#undef LOCATION
}

/* Renders the shader at render scale into a texture of the monitor's aspect;
 * the background content scales it up. */
static CoglTexture *
get_shader_texture (MetaBackground        *self,
                    MetaBackgroundMonitor *monitor,
                    MtkRectangle          *geometry,
                    float                  monitor_scale)
{
  MetaContext *context = meta_display_get_context (self->display);
  MetaBackend *backend = meta_context_get_backend (context);
  ClutterBackend *clutter_backend = meta_backend_get_clutter_backend (backend);
  CoglContext *cogl_context = clutter_backend_get_cogl_context (clutter_backend);
  g_autoptr (GError) error = NULL;
  float device_scale;
  int width, height;

  device_scale = meta_backend_is_stage_views_scaled (backend) ? monitor_scale : 1.0f;
  width = MAX (1, (int) (geometry->width * device_scale *
                         self->shader_render_scale));
  height = MAX (1, (int) (geometry->height * device_scale *
                          self->shader_render_scale));

  if (!monitor->dirty && monitor->texture &&
      cogl_texture_get_width (monitor->texture) == width &&
      cogl_texture_get_height (monitor->texture) == height)
    return monitor->texture;

  if (monitor->texture &&
      (cogl_texture_get_width (monitor->texture) != width ||
       cogl_texture_get_height (monitor->texture) != height))
    {
      g_clear_object (&monitor->fbo);
      g_clear_object (&monitor->texture);
    }

  if (!monitor->texture)
    {
      monitor->texture = meta_create_texture (width, height, cogl_context,
                                              COGL_TEXTURE_COMPONENTS_RGBA,
                                              META_TEXTURE_FLAGS_NONE);
      monitor->fbo = COGL_FRAMEBUFFER (cogl_offscreen_new_with_texture (monitor->texture));
    }

  if (!cogl_framebuffer_allocate (monitor->fbo, &error))
    {
      g_clear_object (&monitor->fbo);
      g_clear_object (&monitor->texture);
      return NULL;
    }

  set_shader_uniforms (self, self->shader_pipeline, width, height);
  cogl_framebuffer_orthographic (monitor->fbo, 0, 0, width, height, -1.0f, 1.0f);
  cogl_framebuffer_draw_textured_rectangle (monitor->fbo, self->shader_pipeline,
                                            0, 0, width, height,
                                            0.0f, 0.0f, 1.0f, 1.0f);
  monitor->dirty = FALSE;

  return monitor->texture;
}

/* The still background, its textures and colors, drawn over all of a
 * monitor-sized framebuffer. texture_width and texture_height are the
 * framebuffer's size. */
static void
draw_still (MetaBackground  *self,
            CoglFramebuffer *fbo,
            MtkRectangle    *geometry,
            float            monitor_scale,
            int              texture_width,
            int              texture_height)
{
  CoglContext *cogl_context = cogl_framebuffer_get_context (fbo);
  MtkRectangle monitor_area = *geometry;
  gboolean bare_region_visible = FALSE;

  if (self->style != G_DESKTOP_BACKGROUND_STYLE_WALLPAPER)
    {
      monitor_area.x = (int) (monitor_area.x * monitor_scale);
      monitor_area.y = (int) (monitor_area.y * monitor_scale);
      monitor_area.width = (int) (monitor_area.width * monitor_scale);
      monitor_area.height = (int) (monitor_area.height * monitor_scale);
    }

  cogl_framebuffer_orthographic (fbo, 0, 0,
                                 monitor_area.width, monitor_area.height,
                                 -1.0f, 1.0f);

  /* A color or gradient alone is all bare */
  if (self->texture1 == NULL && self->texture2 == NULL)
    bare_region_visible = TRUE;

  if (self->texture2 != NULL && self->blend_factor != 0.0f)
    {
      CoglPipeline *pipeline = create_pipeline (cogl_context, PIPELINE_REPLACE);
      int mipmap_level;
      CoglColor color;

      mipmap_level = get_best_mipmap_level (self->texture2,
                                            texture_width,
                                            texture_height);

      cogl_color_init_from_4f (&color,
                               self->blend_factor, self->blend_factor,
                               self->blend_factor, self->blend_factor);
      cogl_pipeline_set_color (pipeline, &color);
      cogl_pipeline_set_layer_texture (pipeline, 0, self->texture2);
      cogl_pipeline_set_layer_wrap_mode (pipeline, 0, get_wrap_mode (self->style));
      cogl_pipeline_set_layer_max_mipmap_level (pipeline, 0, mipmap_level);

      bare_region_visible |= draw_texture (self, self->style,
                                          fbo, pipeline,
                                          self->texture2, &monitor_area,
                                          monitor_scale);

      g_object_unref (pipeline);
    }
  else
    {
      cogl_framebuffer_clear4f (fbo,
                                COGL_BUFFER_BIT_COLOR,
                                0.0, 0.0, 0.0, 0.0);
    }

  if (self->texture1 != NULL && self->blend_factor != 1.0)
    {
      CoglPipeline *pipeline = create_pipeline (cogl_context, PIPELINE_ADD);
      int mipmap_level;
      CoglColor color;

      mipmap_level = get_best_mipmap_level (self->texture1,
                                            texture_width,
                                            texture_height);

      cogl_color_init_from_4f (&color,
                               (1 - self->blend_factor), (1 - self->blend_factor),
                               (1 - self->blend_factor), (1 - self->blend_factor));
      cogl_pipeline_set_color (pipeline, &color);
      cogl_pipeline_set_layer_texture (pipeline, 0, self->texture1);
      cogl_pipeline_set_layer_wrap_mode (pipeline, 0, get_wrap_mode (self->style));
      cogl_pipeline_set_layer_max_mipmap_level (pipeline, 0, mipmap_level);

      bare_region_visible |= draw_texture (self, self->style,
                                           fbo, pipeline,
                                           self->texture1, &monitor_area,
                                           monitor_scale);

      g_object_unref (pipeline);
    }

  if (bare_region_visible)
    {
      CoglPipeline *pipeline = create_pipeline (cogl_context, PIPELINE_OVER_REVERSE);

      ensure_color_texture (self);
      cogl_pipeline_set_layer_texture (pipeline, 0, self->color_texture);
      cogl_framebuffer_draw_rectangle (fbo,
                                       pipeline,
                                       0, 0,
                                       monitor_area.width, monitor_area.height);
      g_object_unref (pipeline);
    }
}

/* The live (window) source for one monitor, copied into a monitor-sized
 * texture of our own, laid out with the window style. A window with an alpha
 * channel is drawn over the still background, which so shows through where the
 * window is see-through, and keeps changing under it (a blend of two textures
 * that follows the time of day); one without is drawn over the background
 * color. The copy is needed even when the window matches the monitor pixel for
 * pixel: consumers that scale the background down (overview, workspace
 * thumbnails) sample it with mipmaps, which client (dmabuf) buffers can't have,
 * and it decouples us from the client's buffer release. */
static CoglTexture *
get_live_texture (MetaBackground        *self,
                  MetaBackgroundMonitor *monitor,
                  CoglTexture           *window_texture,
                  MtkRectangle          *geometry,
                  float                  monitor_scale)
{
  MetaContext *context = meta_display_get_context (self->display);
  MetaBackend *backend = meta_context_get_backend (context);
  CoglContext *cogl_context = cogl_texture_get_context (window_texture);
  GDesktopBackgroundStyle style = self->window_style;
  MtkRectangle monitor_area = *geometry;
  int texture_width, texture_height;
  g_autoptr (GError) error = NULL;
  g_autoptr (CoglPipeline) pipeline = NULL;
  gboolean see_through = texture_has_alpha (window_texture);

  if (meta_backend_is_stage_views_scaled (backend))
    {
      texture_width = (int) (geometry->width * monitor_scale);
      texture_height = (int) (geometry->height * monitor_scale);
    }
  else
    {
      texture_width = geometry->width;
      texture_height = geometry->height;
    }

  if (!monitor->dirty && monitor->texture)
    return monitor->texture;

  if (monitor->texture &&
      (cogl_texture_get_width (monitor->texture) != texture_width ||
       cogl_texture_get_height (monitor->texture) != texture_height))
    {
      g_clear_object (&monitor->fbo);
      g_clear_object (&monitor->texture);
    }

  if (!monitor->texture)
    {
      monitor->texture = meta_create_texture (texture_width, texture_height,
                                              cogl_context,
                                              COGL_TEXTURE_COMPONENTS_RGBA,
                                              META_TEXTURE_FLAGS_NONE);
      monitor->fbo = COGL_FRAMEBUFFER (cogl_offscreen_new_with_texture (monitor->texture));
    }

  if (!cogl_framebuffer_allocate (monitor->fbo, &error))
    {
      g_clear_object (&monitor->fbo);
      g_clear_object (&monitor->texture);
      return NULL;
    }

  if (style != G_DESKTOP_BACKGROUND_STYLE_WALLPAPER)
    {
      monitor_area.x = (int) (monitor_area.x * monitor_scale);
      monitor_area.y = (int) (monitor_area.y * monitor_scale);
      monitor_area.width = texture_width;
      monitor_area.height = texture_height;
    }

  if (see_through)
    {
      draw_still (self, monitor->fbo, geometry, monitor_scale,
                  texture_width, texture_height);
    }

  cogl_framebuffer_orthographic (monitor->fbo, 0, 0,
                                 monitor_area.width, monitor_area.height,
                                 -1.0f, 1.0f);
  if (!see_through)
    {
      cogl_framebuffer_clear4f (monitor->fbo, COGL_BUFFER_BIT_COLOR,
                                0.0, 0.0, 0.0, 0.0);
    }

  pipeline = create_pipeline (cogl_context,
                              see_through ? PIPELINE_OVER : PIPELINE_REPLACE);
  cogl_pipeline_set_layer_texture (pipeline, 0, window_texture);
  cogl_pipeline_set_layer_wrap_mode (pipeline, 0, get_wrap_mode (style));
  /* Client buffers have no mipmaps */
  cogl_pipeline_set_layer_filters (pipeline, 0,
                                   COGL_PIPELINE_FILTER_LINEAR,
                                   COGL_PIPELINE_FILTER_LINEAR);

  if (draw_texture (self, style, monitor->fbo, pipeline, window_texture,
                    &monitor_area, monitor_scale))
    {
      g_autoptr (CoglPipeline) color_pipeline = NULL;

      ensure_color_texture (self);
      color_pipeline = create_pipeline (cogl_context, PIPELINE_OVER_REVERSE);
      cogl_pipeline_set_layer_texture (color_pipeline, 0, self->color_texture);
      cogl_framebuffer_draw_rectangle (monitor->fbo, color_pipeline,
                                       0, 0,
                                       monitor_area.width, monitor_area.height);
    }

  monitor->dirty = FALSE;

  return monitor->texture;
}

CoglTexture *
meta_background_get_texture (MetaBackground       *self,
                             int                   monitor_index,
                             MtkRectangle         *texture_area,
                             CoglPipelineWrapMode *wrap_mode)
{
  MetaBackgroundMonitor *monitor;
  MtkRectangle geometry;
  MtkRectangle monitor_area;
  float monitor_scale;
  MetaContext *context = meta_display_get_context (self->display);
  MetaBackend *backend = meta_context_get_backend (context);
  ClutterBackend *clutter_backend = meta_backend_get_clutter_backend (backend);
  CoglContext *cogl_context = clutter_backend_get_cogl_context (clutter_backend);

  g_return_val_if_fail (META_IS_BACKGROUND (self), NULL);
  g_return_val_if_fail (monitor_index >= 0 && monitor_index < self->n_monitors, NULL);

  monitor = &self->monitors[monitor_index];

  meta_display_get_monitor_geometry (self->display, monitor_index, &geometry);
  monitor_scale = meta_display_get_monitor_scale (self->display, monitor_index);
  monitor_area.x = geometry.x;
  monitor_area.y = geometry.y;
  monitor_area.width = geometry.width;
  monitor_area.height = geometry.height;

  if (self->frozen && !monitor->dirty && monitor->texture)
    {
      if (texture_area)
        set_texture_area_from_monitor_area (&geometry, texture_area);
      if (wrap_mode)
        *wrap_mode = COGL_PIPELINE_WRAP_MODE_CLAMP_TO_EDGE;
      return monitor->texture;
    }

  if (self->shader_pipeline)
    {
      CoglTexture *texture;

      texture = get_shader_texture (self, monitor, &geometry, monitor_scale);
      if (texture)
        {
          if (texture_area)
            set_texture_area_from_monitor_area (&geometry, texture_area);
          if (wrap_mode)
            *wrap_mode = COGL_PIPELINE_WRAP_MODE_CLAMP_TO_EDGE;
          return texture;
        }
    }

  if (self->window_actor)
    {
      CoglTexture *window_texture = get_window_texture (self);

      if (window_texture)
        {
          CoglTexture *texture;

          texture = get_live_texture (self, monitor, window_texture,
                                      &geometry, monitor_scale);
          if (texture)
            {
              if (texture_area)
                set_texture_area_from_monitor_area (&geometry, texture_area);
              if (wrap_mode)
                *wrap_mode = COGL_PIPELINE_WRAP_MODE_CLAMP_TO_EDGE;
              return texture;
            }
        }
    }

  if (self->texture1 == NULL && self->texture2 == NULL)
    {
      ensure_color_texture (self);
      if (texture_area)
        set_texture_area_from_monitor_area (&monitor_area, texture_area);
      if (wrap_mode)
        *wrap_mode = COGL_PIPELINE_WRAP_MODE_CLAMP_TO_EDGE;
      return self->color_texture;
    }

  if (self->texture2 == NULL && self->style == G_DESKTOP_BACKGROUND_STYLE_WALLPAPER &&
      self->shading_direction == G_DESKTOP_BACKGROUND_SHADING_SOLID &&
      ensure_wallpaper_texture (self, self->texture1))
    {
      if (texture_area)
        get_texture_area (self, self->style, &monitor_area, monitor_scale,
                          self->wallpaper_texture, texture_area);
      if (wrap_mode)
        *wrap_mode = COGL_PIPELINE_WRAP_MODE_REPEAT;
      return self->wallpaper_texture;
    }

  if (monitor->dirty)
    {
      g_autoptr (GError) catch_error = NULL;
      int texture_width, texture_height;

      if (meta_backend_is_stage_views_scaled (backend))
        {
          texture_width = (int) (monitor_area.width * monitor_scale);
          texture_height = (int) (monitor_area.height * monitor_scale);
        }
      else
        {
          texture_width = monitor_area.width;
          texture_height = monitor_area.height;
        }

      /* A shader rendered at a reduced scale leaves a smaller texture */
      if (monitor->texture &&
          (cogl_texture_get_width (monitor->texture) != texture_width ||
           cogl_texture_get_height (monitor->texture) != texture_height))
        {
          g_clear_object (&monitor->fbo);
          g_clear_object (&monitor->texture);
        }

      if (monitor->texture == NULL)
        {
          CoglOffscreen *offscreen;

          monitor->texture = meta_create_texture (texture_width,
                                                  texture_height,
                                                  cogl_context,
                                                  COGL_TEXTURE_COMPONENTS_RGBA,
                                                  META_TEXTURE_FLAGS_NONE);
          offscreen = cogl_offscreen_new_with_texture (monitor->texture);
          monitor->fbo = COGL_FRAMEBUFFER (offscreen);
        }

      if (!cogl_framebuffer_allocate (monitor->fbo, &catch_error))
        {
          /* Texture or framebuffer allocation failed; it's unclear why this happened;
           * we'll try again the next time this is called. (MetaBackgroundActor
           * caches the result, so user might be left without a background.)
           */
          g_clear_object (&monitor->texture);
          g_clear_object (&monitor->fbo);

          return NULL;
        }

      draw_still (self, monitor->fbo, &geometry, monitor_scale,
                  texture_width, texture_height);

      monitor->dirty = FALSE;
    }

  if (texture_area)
    set_texture_area_from_monitor_area (&geometry, texture_area);

  if (wrap_mode)
    *wrap_mode = COGL_PIPELINE_WRAP_MODE_CLAMP_TO_EDGE;
  return monitor->texture;
}

MetaBackground *
meta_background_new (MetaDisplay *display)
{
  return g_object_new (META_TYPE_BACKGROUND,
                       "meta-display", display,
                       NULL);
}

void
meta_background_set_color (MetaBackground *self,
                           CoglColor      *color)
{
  CoglColor dummy = { 0 };

  g_return_if_fail (META_IS_BACKGROUND (self));
  g_return_if_fail (color != NULL);

  meta_background_set_gradient (self,
                                G_DESKTOP_BACKGROUND_SHADING_SOLID,
                                color, &dummy);
}

void
meta_background_set_gradient (MetaBackground            *self,
                              GDesktopBackgroundShading  shading_direction,
                              CoglColor                 *color,
                              CoglColor                 *second_color)
{
  g_return_if_fail (META_IS_BACKGROUND (self));
  g_return_if_fail (color != NULL);
  g_return_if_fail (second_color != NULL);

  self->shading_direction = shading_direction;
  self->color = *color;
  self->second_color = *second_color;

  free_color_texture (self);
  free_wallpaper_texture (self);
  mark_changed (self);
}

/**
 * meta_background_set_texture:
 * @self: a #MetaBackground
 * @texture: (nullable): a #CoglTexture representing the background
 * @style: the background style to apply
 * @color_state: (nullable): the color state of the texture
 *
 * Set the background to a single texture.
 */
void
meta_background_set_texture (MetaBackground          *self,
                             CoglTexture             *texture,
                             GDesktopBackgroundStyle  style,
                             ClutterColorState       *color_state)
{
  g_return_if_fail (META_IS_BACKGROUND (self));

  meta_background_set_blend_textures (self, texture, NULL, 0.0, style, color_state);
}

/**
 * meta_background_set_blend_textures:
 * @self: a #MetaBackground
 * @texture1: (nullable): first #CoglTexture
 * @texture2: (nullable): second #CoglTexture
 * @blend_factor: blend factor between 0.0 and 1.0
 * @style: the background style to apply
 * @color_state: (nullable): the color state of the textures
 *
 * Set the background to a blend of two textures.
 */
void
meta_background_set_blend_textures (MetaBackground          *self,
                                    CoglTexture             *texture1,
                                    CoglTexture             *texture2,
                                    double                   blend_factor,
                                    GDesktopBackgroundStyle  style,
                                    ClutterColorState       *color_state)
{
  g_return_if_fail (META_IS_BACKGROUND (self));
  g_return_if_fail (blend_factor >= 0.0 && blend_factor <= 1.0);

  if (self->texture1 == texture1 &&
      self->texture2 == texture2 &&
      self->style == style &&
      clutter_color_state_equals (self->color_state, color_state) &&
      G_APPROX_VALUE (self->blend_factor, (float) blend_factor, FLT_EPSILON))
    return;

  if (g_set_object (&self->texture1, texture1))
    free_wallpaper_texture (self);

  if (g_set_object (&self->texture2, texture2))
    free_wallpaper_texture (self);

  g_set_object (&self->color_state, color_state);

  self->blend_factor = (float) blend_factor;
  self->style = style;

  mark_changed (self);
}

/**
 * meta_background_get_color_state:
 * @self: a #MetaBackground
 *
 * Returns: (transfer none): the color state of the background's content,
 *   e.g. of the frames meta_background_get_frame() returns
 */
ClutterColorState *
meta_background_get_color_state (MetaBackground *self)
{
  g_return_val_if_fail (META_IS_BACKGROUND (self), NULL);

  return self->color_state;
}

static void
set_occluded (MetaBackground *self,
              gboolean        occluded)
{
  if (self->occluded == occluded)
    return;

  self->occluded = occluded;
  g_object_notify_by_pspec (G_OBJECT (self), props[PROP_OCCLUDED]);
}

static void
mark_monitors_dirty (MetaBackground *self)
{
  int i;

  for (i = 0; i < self->n_monitors; i++)
    self->monitors[i].dirty = TRUE;
}

static gboolean
on_occlusion_timeout (gpointer user_data)
{
  MetaBackground *self = META_BACKGROUND (user_data);
  int64_t now_us = g_get_monotonic_time ();

  self->occlusion_timeout_id = 0;

  if (self->unanswered_since_us == 0)
    return G_SOURCE_REMOVE;

  if (now_us - self->unanswered_since_us >= OCCLUSION_TIMEOUT_US)
    {
      set_occluded (self, TRUE);
    }
  else
    {
      int64_t remaining_us;

      remaining_us = OCCLUSION_TIMEOUT_US - (now_us - self->unanswered_since_us);
      self->occlusion_timeout_id =
        mtk_timeout_add (MAX (1, (guint) (remaining_us / 1000)),
                         on_occlusion_timeout, self);
    }

  return G_SOURCE_REMOVE;
}

/* A live source has new content. Repaint, unless nobody painted this
 * background for a while after it was invalidated: then it counts as
 * occluded, and we only remember that the content is stale, so that an
 * occluded background causes no repaints. A timer, not the next update,
 * decides, because a background surface whose updates are not painted also
 * gets no frame callbacks, so it may well not update again. */
static void
queue_live_update (MetaBackground *self)
{
  if (self->occluded)
    {
      mark_monitors_dirty (self);
      return;
    }

  if (self->unanswered_since_us == 0)
    {
      self->unanswered_since_us = g_get_monotonic_time ();
      if (!self->occlusion_timeout_id)
        {
          self->occlusion_timeout_id =
            mtk_timeout_add (OCCLUSION_TIMEOUT_US / 1000,
                             on_occlusion_timeout, self);
        }
    }

  mark_changed (self);
}

static gboolean
emit_changed_idle (gpointer user_data)
{
  MetaBackground *self = META_BACKGROUND (user_data);

  mark_changed (self);

  return G_SOURCE_REMOVE;
}

/*
 * meta_background_painted:
 *
 * Called by a #MetaBackgroundContent whenever it paints a non-empty part of
 * this background.
 */
void
meta_background_painted (MetaBackground *self)
{
  self->unanswered_since_us = 0;

  if (self->occluded)
    {
      set_occluded (self, FALSE);
      /* Pick up the content that changed while occluded, outside the paint */
      mtk_idle_add_full (G_PRIORITY_DEFAULT, emit_changed_idle,
                         g_object_ref (self), g_object_unref);
    }
}

static void
on_window_actor_damaged (MetaWindowActor *window_actor,
                         MetaBackground  *self)
{
  queue_live_update (self);
}

static void
clear_window_source (MetaBackground *self)
{
  g_clear_handle_id (&self->occlusion_timeout_id, mtk_source_remove);

  if (!self->window_actor)
    return;

  g_signal_handlers_disconnect_by_data (self->window_actor, self);
  g_clear_weak_pointer (&self->window_actor);
}

static void
on_window_actor_destroy (MetaWindowActor *window_actor,
                         MetaBackground  *self)
{
  int i;

  clear_window_source (self);
  self->unanswered_since_us = 0;
  set_occluded (self, FALSE);

  /* Keep the last frame where we have an up to date one */
  for (i = 0; i < self->n_monitors; i++)
    {
      if (self->monitors[i].dirty || !self->monitors[i].texture)
        {
          mark_changed (self);
          return;
        }
    }

  self->frozen = self->n_monitors > 0;
}

/**
 * meta_background_set_window_source:
 * @self: a #MetaBackground
 * @window_actor: (nullable): the actor of a background surface window
 * @style: how to lay out the window content on the monitor
 *
 * Shows the content of a window, typically a background surface of a trusted
 * helper (meta_window_is_background_surface()), as this background, following
 * every update of it. The textures and colors set with the other setters are
 * shown where the window is see-through (its buffer has an alpha channel),
 * and remain the fallback: they alone are shown while the window has no usable
 * buffer.
 * When the window goes away (for instance, its client crashed), its last frame
 * stays until the background changes in any other way (including monitor
 * changes), then the fallback is shown.
 *
 * Updates of an occluded live background are not painted, see
 * #MetaBackground:occluded.
 */
void
meta_background_set_window_source (MetaBackground          *self,
                                   MetaWindowActor         *window_actor,
                                   GDesktopBackgroundStyle  style)
{
  g_return_if_fail (META_IS_BACKGROUND (self));
  g_return_if_fail (!window_actor || META_IS_WINDOW_ACTOR (window_actor));

  if (self->window_actor == window_actor && self->window_style == style)
    return;

  clear_window_source (self);

  if (window_actor)
    {
      g_set_weak_pointer (&self->window_actor, window_actor);
      g_signal_connect (window_actor, "damaged",
                        G_CALLBACK (on_window_actor_damaged), self);
      g_signal_connect (window_actor, "destroy",
                        G_CALLBACK (on_window_actor_destroy), self);
    }

  self->window_style = style;
  self->unanswered_since_us = 0;
  set_occluded (self, FALSE);
  mark_changed (self);
}

/**
 * meta_background_get_occluded:
 * @self: a #MetaBackground
 *
 * Returns: the value of #MetaBackground:occluded
 */
gboolean
meta_background_get_occluded (MetaBackground *self)
{
  g_return_val_if_fail (META_IS_BACKGROUND (self), FALSE);

  return self->occluded;
}

/**
 * meta_background_get_frame:
 * @self: a #MetaBackground
 * @monitor_index: a monitor index
 *
 * Copies the frame a live background (see meta_background_set_window_source())
 * currently shows on a monitor, laid out for that monitor, for instance to show
 * a still of it on the lock screen. Its color state is the one of @self.
 *
 * Returns: (transfer full) (nullable): a monitor-sized texture, or %NULL if
 *   @self is not a live background or has no frame for that monitor.
 */
CoglTexture *
meta_background_get_frame (MetaBackground *self,
                           int             monitor_index)
{
  CoglTexture *texture;
  CoglContext *cogl_context;
  g_autoptr (CoglTexture) copy = NULL;
  g_autoptr (CoglOffscreen) offscreen = NULL;
  g_autoptr (CoglPipeline) pipeline = NULL;
  g_autoptr (GError) error = NULL;
  int width, height;

  g_return_val_if_fail (META_IS_BACKGROUND (self), NULL);

  if (!self->window_actor && !self->frozen && !self->shader_pipeline)
    return NULL;

  if (monitor_index < 0 || monitor_index >= self->n_monitors)
    return NULL;

  texture = meta_background_get_texture (self, monitor_index, NULL, NULL);
  if (!texture || texture != self->monitors[monitor_index].texture)
    return NULL;

  cogl_context = cogl_texture_get_context (texture);
  width = cogl_texture_get_width (texture);
  height = cogl_texture_get_height (texture);

  copy = meta_create_texture (width, height, cogl_context,
                              COGL_TEXTURE_COMPONENTS_RGBA,
                              META_TEXTURE_FLAGS_NONE);
  offscreen = cogl_offscreen_new_with_texture (copy);
  if (!cogl_framebuffer_allocate (COGL_FRAMEBUFFER (offscreen), &error))
    {
      g_warning ("Failed to copy background frame: %s", error->message);
      return NULL;
    }

  cogl_framebuffer_orthographic (COGL_FRAMEBUFFER (offscreen),
                                 0, 0, width, height, -1.0f, 1.0f);
  pipeline = create_pipeline (cogl_context, PIPELINE_REPLACE);
  cogl_pipeline_set_layer_texture (pipeline, 0, texture);
  cogl_pipeline_set_layer_filters (pipeline, 0,
                                   COGL_PIPELINE_FILTER_NEAREST,
                                   COGL_PIPELINE_FILTER_NEAREST);
  cogl_framebuffer_draw_rectangle (COGL_FRAMEBUFFER (offscreen), pipeline,
                                   0, 0, width, height);

  return g_steal_pointer (&copy);
}

#define SHADER_DECLARATIONS \
  "uniform vec3 iResolution;\n" \
  "uniform float iTime;\n" \
  "uniform float iTimeDelta;\n" \
  "uniform float iFrameRate;\n" \
  "uniform int iFrame;\n" \
  "uniform vec4 iDate;\n" \
  "uniform vec4 iMouse;\n" \
  "#line 1\n"

/* Shadertoy's fragCoord: pixels, origin bottom left. The alpha of the
 * result is forced to 1: a wallpaper is opaque. */
#define SHADER_MAIN \
  "vec4 shadertoy_color = vec4 (0.0, 0.0, 0.0, 1.0);\n" \
  "mainImage (shadertoy_color,\n" \
  "           vec2 (cogl_tex_coord0_in.x, 1.0 - cogl_tex_coord0_in.y) *\n" \
  "           iResolution.xy);\n" \
  "cogl_color_out = vec4 (clamp (shadertoy_color.rgb, 0.0, 1.0), 1.0);\n"

static gboolean
on_shader_tick (gpointer user_data)
{
  MetaBackground *self = META_BACKGROUND (user_data);
  int64_t now_us = g_get_monotonic_time ();

  self->shader_delta_us = now_us - self->shader_last_tick_us;
  self->shader_time_us += self->shader_delta_us;
  self->shader_last_tick_us = now_us;
  self->shader_frame++;

  queue_live_update (self);

  return G_SOURCE_CONTINUE;
}

static void
update_shader_timer (MetaBackground *self)
{
  g_clear_handle_id (&self->shader_timeout_id, mtk_source_remove);

  if (!self->shader_pipeline || self->shader_paused)
    return;

  self->shader_last_tick_us = g_get_monotonic_time ();
  self->shader_timeout_id = mtk_timeout_add (MAX (1, 1000 / self->shader_max_fps),
                                             on_shader_tick, self);
}

/* Cogl compiles lazily and only warns about errors; find out whether the
 * shader works by drawing one pixel of it, with its opaque result, over a
 * transparent one. */
static gboolean
check_shader_pipeline (CoglContext   *cogl_context,
                       CoglPipeline  *pipeline,
                       GError       **error)
{
  g_autoptr (CoglTexture) texture = NULL;
  g_autoptr (CoglOffscreen) offscreen = NULL;
  g_autoptr (GError) local_error = NULL;
  uint8_t pixel[4] = { 0, 0, 0, 0 };

  texture = meta_create_texture (1, 1, cogl_context,
                                 COGL_TEXTURE_COMPONENTS_RGBA,
                                 META_TEXTURE_FLAGS_NONE);
  offscreen = cogl_offscreen_new_with_texture (texture);
  if (!cogl_framebuffer_allocate (COGL_FRAMEBUFFER (offscreen), &local_error))
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                   "Cannot test the shader: %s", local_error->message);
      return FALSE;
    }

  cogl_framebuffer_orthographic (COGL_FRAMEBUFFER (offscreen),
                                 0, 0, 1, 1, -1.0f, 1.0f);
  cogl_framebuffer_clear4f (COGL_FRAMEBUFFER (offscreen),
                            COGL_BUFFER_BIT_COLOR, 0.0f, 0.0f, 0.0f, 0.0f);
  cogl_framebuffer_draw_textured_rectangle (COGL_FRAMEBUFFER (offscreen),
                                            pipeline, 0, 0, 1, 1,
                                            0.0f, 0.0f, 1.0f, 1.0f);
  if (!cogl_framebuffer_read_pixels (COGL_FRAMEBUFFER (offscreen), 0, 0, 1, 1,
                                     COGL_PIXEL_FORMAT_RGBA_8888_PRE, pixel) ||
      pixel[3] != 255)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                   "The shader does not compile or link (see the "
                   "\"Shader compilation failed\" message for details)");
      return FALSE;
    }

  return TRUE;
}

/**
 * meta_background_set_shader:
 * @self: a #MetaBackground
 * @source: (nullable): GLSL code defining
 *   `void mainImage (out vec4 fragColor, in vec2 fragCoord)`, or %NULL
 * @error: return location for a #GError
 *
 * Makes the background a fragment shader, rendered for each monitor, using
 * the single pass Shadertoy conventions: mainImage() gets the pixel
 * coordinates (origin bottom left), and can use the uniforms iResolution,
 * iTime, iTimeDelta, iFrameRate, iFrame, iDate and iMouse (always zero).
 * Textures (iChannel0..3) are not available.
 *
 * The shader is checked right away; if it does not compile, it is not used,
 * @error is set, and the background keeps showing its other content.
 * The textures and colors set with the other setters remain the fallback.
 *
 * Returns: %TRUE if the shader is in use (or @source was %NULL)
 */
gboolean
meta_background_set_shader (MetaBackground  *self,
                            const char      *source,
                            GError         **error)
{
  MetaContext *context;
  MetaBackend *backend;
  ClutterBackend *clutter_backend;
  CoglContext *cogl_context;
  g_autoptr (CoglPipeline) pipeline = NULL;
  g_autoptr (CoglSnippet) globals = NULL;
  g_autoptr (CoglSnippet) main_snippet = NULL;
  g_autofree char *declarations = NULL;

  g_return_val_if_fail (META_IS_BACKGROUND (self), FALSE);

  if (!source)
    {
      if (!self->shader_pipeline)
        return TRUE;

      g_clear_handle_id (&self->shader_timeout_id, mtk_source_remove);
      g_clear_object (&self->shader_pipeline);
      /* A still background is never occluded */
      g_clear_handle_id (&self->occlusion_timeout_id, mtk_source_remove);
      self->unanswered_since_us = 0;
      set_occluded (self, FALSE);
      mark_changed (self);
      return TRUE;
    }

  context = meta_display_get_context (self->display);
  backend = meta_context_get_backend (context);
  clutter_backend = meta_backend_get_clutter_backend (backend);
  cogl_context = clutter_backend_get_cogl_context (clutter_backend);

  ensure_color_texture (self);

  declarations = g_strconcat (SHADER_DECLARATIONS, source, "\n", NULL);
  pipeline = cogl_pipeline_new (cogl_context);
  cogl_pipeline_set_layer_texture (pipeline, 0, self->color_texture);
  globals = cogl_snippet_new (COGL_SNIPPET_HOOK_FRAGMENT_GLOBALS,
                              declarations, NULL);
  cogl_pipeline_add_snippet (pipeline, globals);
  main_snippet = cogl_snippet_new (COGL_SNIPPET_HOOK_FRAGMENT, NULL,
                                   SHADER_MAIN);
  cogl_pipeline_add_snippet (pipeline, main_snippet);

  if (self->shader_max_fps <= 0)
    self->shader_max_fps = 30;
  if (self->shader_render_scale <= 0.0)
    self->shader_render_scale = 1.0;

  set_shader_uniforms (self, pipeline, 1, 1);
  if (!check_shader_pipeline (cogl_context, pipeline, error))
    return FALSE;

  g_set_object (&self->shader_pipeline, pipeline);
  self->shader_time_us = 0;
  self->shader_frame = 0;
  self->unanswered_since_us = 0;
  set_occluded (self, FALSE);
  mark_changed (self);
  update_shader_timer (self);

  return TRUE;
}

/**
 * meta_background_set_shader_params:
 * @self: a #MetaBackground
 * @max_fps: the highest frame rate to render the shader at
 * @render_scale: the fraction (0.1 to 1) of the monitor resolution to render
 *   the shader at; it is scaled up to the monitor
 */
void
meta_background_set_shader_params (MetaBackground *self,
                                   int             max_fps,
                                   double          render_scale)
{
  g_return_if_fail (META_IS_BACKGROUND (self));

  self->shader_max_fps = CLAMP (max_fps, 1, 240);
  self->shader_render_scale = CLAMP (render_scale, 0.1, 1.0);

  if (self->shader_pipeline)
    {
      mark_changed (self);
      update_shader_timer (self);
    }
}

/**
 * meta_background_set_shader_paused:
 * @self: a #MetaBackground
 * @paused: whether to stop animating the shader
 *
 * A paused shader keeps showing its last frame and costs nothing.
 */
void
meta_background_set_shader_paused (MetaBackground *self,
                                   gboolean        paused)
{
  g_return_if_fail (META_IS_BACKGROUND (self));

  if (self->shader_paused == paused)
    return;

  self->shader_paused = paused;
  update_shader_timer (self);
}
