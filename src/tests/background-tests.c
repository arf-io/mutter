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
#include <gio/gio.h>
#include <string.h>

#include <meta/display.h>
#include <meta/meta-background.h>
#include <meta/meta-background-actor.h>
#include <meta/meta-background-content.h>

#include "backends/meta-backend-private.h"
#include "compositor/meta-background-private.h"
#include "tests/background-test-utils.h"
#include "tests/meta-test-utils.h"
#include "tests/meta-wayland-test-utils.h"
#include "wayland/meta-wayland.h"

#define RED 0xff0000ff
#define GREEN 0x00ff00ff
#define BLUE 0x0000ffff

#define SOLID_SHADER(color) \
  "void mainImage (out vec4 c, in vec2 p) { c = " color "; }"

static MetaContext *test_context;
static MetaWaylandTestDriver *test_driver;
static MetaVirtualMonitor *virtual_monitor;

/* The pixel at (x, y), origin top left, as 0xRRGGBBAA */
static uint32_t
read_pixel (CoglTexture *texture,
            int          x,
            int          y)
{
  int width = cogl_texture_get_width (texture);
  int height = cogl_texture_get_height (texture);
  g_autofree uint8_t *data = g_malloc (width * height * 4);
  uint8_t *p;

  cogl_texture_get_data (texture, COGL_PIXEL_FORMAT_RGBA_8888_PRE,
                         width * 4, data);
  p = data + (y * width + x) * 4;

  return (uint32_t) p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
}

static uint32_t
read_frame_pixel (MetaBackground *background,
                  int             x,
                  int             y)
{
  g_autoptr (CoglTexture) frame = NULL;

  frame = meta_background_get_frame (background, 0);
  g_assert_nonnull (frame);

  return read_pixel (frame, x, y);
}

static gboolean
has_frame (MetaBackground *background)
{
  g_autoptr (CoglTexture) frame = NULL;

  frame = meta_background_get_frame (background, 0);

  return frame != NULL;
}

static void
assert_frame_size (MetaBackground *background,
                   int             width,
                   int             height)
{
  g_autoptr (CoglTexture) frame = NULL;

  frame = meta_background_get_frame (background, 0);
  g_assert_nonnull (frame);
  g_assert_cmpint (cogl_texture_get_width (frame), ==, width);
  g_assert_cmpint (cogl_texture_get_height (frame), ==, height);
}

static MetaBackground *
create_background (void)
{
  return meta_background_new (meta_context_get_display (test_context));
}

/* Something on the stage that shows the background, as the shell does */
static ClutterActor *
show_background (MetaBackground *background)
{
  MetaBackend *backend = meta_context_get_backend (test_context);
  ClutterActor *stage = meta_backend_get_stage (backend);
  ClutterContent *content;
  ClutterActor *actor;

  actor = meta_background_actor_new (meta_context_get_display (test_context),
                                     0);
  content = clutter_actor_get_content (actor);
  meta_background_content_set_background (META_BACKGROUND_CONTENT (content),
                                          background);
  clutter_actor_set_size (actor, 400, 400);
  clutter_actor_add_child (stage, actor);

  return actor;
}

static void
count_changed (MetaBackground *background,
               int            *n_changed)
{
  (*n_changed)++;
}

static void
test_window_source (void)
{
  static const char * const colors[] = { "ffff0000", "ff0000ff", NULL };
  g_autoptr (MetaBackground) background = create_background ();
  g_autoptr (BackgroundTestClient) client = NULL;

  client = background_test_client_new (test_context, TRUE, colors);

  /* A still background has no live frame */
  g_assert_false (has_frame (background));

  meta_background_set_window_source (background, client->window_actor,
                                     G_DESKTOP_BACKGROUND_STYLE_STRETCHED);
  assert_frame_size (background, 400, 400);
  g_assert_cmphex (read_frame_pixel (background, 200, 200), ==, RED);
  g_assert_null (meta_background_get_frame (background, -1));
  g_assert_null (meta_background_get_frame (background, 1));

  /* It follows the window's content */
  meta_wayland_test_driver_emit_sync_event (test_driver, 0);
  meta_wayland_test_driver_wait_for_sync_point (test_driver, 1);
  background_test_wait_for (read_frame_pixel (background, 200, 200) == BLUE);

  meta_background_set_window_source (background, NULL,
                                     G_DESKTOP_BACKGROUND_STYLE_STRETCHED);
  g_assert_false (has_frame (background));
}

static CoglTexture *
create_solid_texture (uint8_t red,
                      uint8_t green,
                      uint8_t blue)
{
  MetaBackend *backend = meta_context_get_backend (test_context);
  ClutterBackend *clutter_backend = meta_backend_get_clutter_backend (backend);
  CoglContext *cogl_context =
    clutter_backend_get_cogl_context (clutter_backend);
  uint8_t data[] = { red, green, blue, 0xff };
  g_autoptr (GError) error = NULL;
  CoglTexture *texture;

  texture = cogl_texture_2d_new_from_data (cogl_context, 1, 1,
                                           COGL_PIXEL_FORMAT_RGBA_8888_PRE,
                                           4, data, &error);
  g_assert_no_error (error);

  return texture;
}

static void
assert_channel (uint32_t pixel,
                int      shift,
                int      expected)
{
  g_assert_cmpint (abs ((int) ((pixel >> shift) & 0xff) - expected), <=, 2);
}

/* A window with an alpha channel lies over the still background, whose blend
 * of two textures goes on changing under it */
static void
test_window_see_through (void)
{
  /* nothing, then half blue (premultiplied) */
  static const char * const colors[] = { "00000000", "80000080", NULL };
  g_autoptr (MetaBackground) background = create_background ();
  g_autoptr (BackgroundTestClient) client = NULL;
  g_autoptr (CoglTexture) red = create_solid_texture (0xff, 0, 0);
  g_autoptr (CoglTexture) green = create_solid_texture (0, 0xff, 0);
  CoglColor color = { 0, 255, 0, 255 };
  uint32_t pixel;

  client = background_test_client_new (test_context, TRUE, colors);

  /* over a color alone */
  meta_background_set_color (background, &color);
  meta_background_set_window_source (background, client->window_actor,
                                     G_DESKTOP_BACKGROUND_STYLE_STRETCHED);
  g_assert_cmphex (read_frame_pixel (background, 200, 200), ==, GREEN);

  /* over a picture, and over a blend of two */
  meta_background_set_texture (background, red,
                               G_DESKTOP_BACKGROUND_STYLE_STRETCHED, NULL);
  g_assert_cmphex (read_frame_pixel (background, 200, 200), ==, RED);
  meta_background_set_blend_textures (background, red, green, 0.5,
                                      G_DESKTOP_BACKGROUND_STYLE_STRETCHED,
                                      NULL);
  pixel = read_frame_pixel (background, 200, 200);
  assert_channel (pixel, 24, 0x80);
  assert_channel (pixel, 16, 0x80);
  assert_channel (pixel, 8, 0);
  assert_channel (pixel, 0, 0xff);

  /* what the window does draw is mixed in by its alpha */
  meta_background_set_texture (background, red,
                               G_DESKTOP_BACKGROUND_STYLE_STRETCHED, NULL);
  meta_wayland_test_driver_emit_sync_event (test_driver, 0);
  meta_wayland_test_driver_wait_for_sync_point (test_driver, 1);
  background_test_wait_for (read_frame_pixel (background, 200, 200) != RED);
  pixel = read_frame_pixel (background, 200, 200);
  assert_channel (pixel, 24, 0x7f);
  assert_channel (pixel, 16, 0);
  assert_channel (pixel, 8, 0x80);
  assert_channel (pixel, 0, 0xff);
}

static void
test_window_gone (void)
{
  static const char * const red[] = { "ffff0000", NULL };
  g_autoptr (MetaBackground) background = create_background ();
  BackgroundTestClient *client;
  CoglColor green = { 0, 255, 0, 255 };

  client = background_test_client_new (test_context, TRUE, red);
  meta_background_set_window_source (background, client->window_actor,
                                     G_DESKTOP_BACKGROUND_STYLE_STRETCHED);
  g_assert_cmphex (read_frame_pixel (background, 200, 200), ==, RED);

  g_clear_pointer (&client, background_test_client_destroy);

  /* The last frame stays until the background changes in another way */
  g_assert_cmphex (read_frame_pixel (background, 200, 200), ==, RED);
  meta_background_set_color (background, &green);
  g_assert_false (has_frame (background));
}

static void
test_occlusion (void)
{
  g_autoptr (MetaBackground) background = create_background ();
  g_autoptr (MetaBackground) still_background = create_background ();
  g_autoptr (GError) error = NULL;
  ClutterActor *actor;
  int n_changed = 0;

  meta_background_set_shader (background,
                              SOLID_SHADER ("vec4 (1.0, 0.0, 0.0, 1.0)"),
                              &error);
  g_assert_no_error (error);
  actor = show_background (background);

  background_test_run_for (800);
  g_assert_false (meta_background_get_occluded (background));

  clutter_actor_hide (actor);
  background_test_wait_for (meta_background_get_occluded (background));

  /* While occluded, updates cause no repaints */
  g_signal_connect (background, "changed",
                    G_CALLBACK (count_changed), &n_changed);
  background_test_run_for (200);
  g_assert_cmpint (n_changed, ==, 0);

  clutter_actor_show (actor);
  background_test_wait_for (!meta_background_get_occluded (background));
  background_test_wait_for (n_changed > 0);

  /* A still background is never occluded */
  g_assert_false (meta_background_get_occluded (still_background));
  background_test_run_for (500);
  g_assert_false (meta_background_get_occluded (still_background));

  clutter_actor_destroy (actor);
}

static void
test_shader_render (void)
{
  g_autoptr (MetaBackground) background = create_background ();
  g_autoptr (GError) error = NULL;
  static const char halves[] =
    "void mainImage (out vec4 c, in vec2 p) {\n"
    "  c = p.y < iResolution.y / 2.0 ? vec4 (1.0, 0.0, 0.0, 0.0)\n"
    "                                : vec4 (0.0, 0.0, 1.0, 0.5);\n"
    "}";

  /* fragCoord counts from the bottom left, and the wallpaper is opaque */
  g_assert_true (meta_background_set_shader (background, halves, &error));
  g_assert_no_error (error);
  assert_frame_size (background, 400, 400);
  g_assert_cmphex (read_frame_pixel (background, 200, 390), ==, RED);
  g_assert_cmphex (read_frame_pixel (background, 200, 10), ==, BLUE);

  g_assert_true (meta_background_set_shader (background, NULL, &error));
  g_assert_false (has_frame (background));
}

static void
test_shader_params (void)
{
  g_autoptr (MetaBackground) background = create_background ();
  g_autoptr (GError) error = NULL;

  meta_background_set_shader (
    background, SOLID_SHADER ("vec4 (iResolution.x / 400.0, 0.0, 0.0, 1.0)"),
    &error);
  g_assert_no_error (error);

  meta_background_set_shader_params (background, 30, 0.5);
  assert_frame_size (background, 200, 200);
  g_assert_cmpuint (read_frame_pixel (background, 100, 100) >> 24, >=, 127);
  g_assert_cmpuint (read_frame_pixel (background, 100, 100) >> 24, <=, 128);

  /* The render scale is limited to 0.1 - 1 */
  meta_background_set_shader_params (background, 30, 5.0);
  assert_frame_size (background, 400, 400);
  meta_background_set_shader_params (background, -1, 0.0);
  assert_frame_size (background, 40, 40);
}

static void
test_shader_invalid (void)
{
  g_autoptr (MetaBackground) background = create_background ();
  g_autoptr (GError) error = NULL;
  GLogLevelFlags fatal_mask;

  meta_background_set_shader (background,
                              SOLID_SHADER ("vec4 (1.0, 0.0, 0.0, 1.0)"),
                              &error);
  g_assert_no_error (error);

  /* Cogl reports the details itself, then draws with the program that failed
   * to link while the shader is checked, which raises a driver dependent
   * number of GL error warnings */
  fatal_mask = g_log_set_always_fatal (G_LOG_FATAL_MASK);
  g_test_expect_message (NULL, G_LOG_LEVEL_WARNING,
                         "Shader compilation failed*");
  g_test_expect_message (NULL, G_LOG_LEVEL_WARNING,
                         "Failed to link GLSL program*");
  g_assert_false (meta_background_set_shader (background, "not GLSL", &error));
  g_test_assert_expected_messages ();
  g_log_set_always_fatal (fatal_mask);
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);

  /* The shader in use stays */
  g_assert_cmphex (read_frame_pixel (background, 200, 200), ==, RED);
}

static void
test_shader_paused (void)
{
  g_autoptr (MetaBackground) background = create_background ();
  g_autoptr (GError) error = NULL;
  uint32_t first;

  meta_background_set_shader (
    background,
    SOLID_SHADER ("vec4 (mod (float (iFrame), 256.0) / 255.0, 0.0, 0.0, 1.0)"),
    &error);
  g_assert_no_error (error);

  first = read_frame_pixel (background, 200, 200);
  background_test_wait_for (read_frame_pixel (background, 200, 200) != first);

  meta_background_set_shader_paused (background, TRUE);
  first = read_frame_pixel (background, 200, 200);
  background_test_run_for (200);
  g_assert_cmphex (read_frame_pixel (background, 200, 200), ==, first);

  meta_background_set_shader_paused (background, FALSE);
  background_test_wait_for (read_frame_pixel (background, 200, 200) != first);
}

/* Stopping a shader leaves a still background, which is never occluded */
static void
test_shader_stopped_occlusion (void)
{
  g_autoptr (MetaBackground) background = create_background ();
  g_autoptr (MetaBackground) pending_background = create_background ();
  g_autoptr (GError) error = NULL;

  /* Occluded when the shader is stopped */
  meta_background_set_shader (background,
                              SOLID_SHADER ("vec4 (1.0, 0.0, 0.0, 1.0)"),
                              &error);
  g_assert_no_error (error);
  background_test_wait_for (meta_background_get_occluded (background));
  meta_background_set_shader (background, NULL, &error);
  g_assert_false (meta_background_get_occluded (background));

  /* About to be found occluded when the shader is stopped */
  meta_background_set_shader (pending_background,
                              SOLID_SHADER ("vec4 (1.0, 0.0, 0.0, 1.0)"),
                              &error);
  g_assert_no_error (error);
  background_test_run_for (100);
  meta_background_set_shader (pending_background, NULL, &error);
  background_test_run_for (600);
  g_assert_false (meta_background_get_occluded (pending_background));
}

static void
set_still_texture (MetaBackground *background)
{
  MetaBackend *backend = meta_context_get_backend (test_context);
  ClutterBackend *clutter_backend = meta_backend_get_clutter_backend (backend);
  CoglContext *cogl_context =
    clutter_backend_get_cogl_context (clutter_backend);
  ClutterActor *stage = meta_backend_get_stage (backend);
  static const uint8_t data[] = { 255, 0, 0, 255 };
  g_autoptr (CoglTexture) texture = NULL;
  g_autoptr (GError) error = NULL;

  texture = cogl_texture_2d_new_from_data (cogl_context, 1, 1,
                                           COGL_PIXEL_FORMAT_RGBA_8888_PRE,
                                           4, data, &error);
  g_assert_no_error (error);
  meta_background_set_blend_textures (background, texture, NULL, 0.0,
                                      G_DESKTOP_BACKGROUND_STYLE_STRETCHED,
                                      clutter_actor_get_color_state (stage));
}

/* A reduced render scale applies to the shader, not to what replaces it */
static void
test_shader_stopped_size (void)
{
  g_autoptr (MetaBackground) background = create_background ();
  g_autoptr (GError) error = NULL;
  CoglTexture *texture;

  set_still_texture (background);
  meta_background_set_shader_params (background, 30, 0.5);
  meta_background_set_shader (background,
                              SOLID_SHADER ("vec4 (0.0, 1.0, 0.0, 1.0)"),
                              &error);
  g_assert_no_error (error);
  assert_frame_size (background, 200, 200);

  meta_background_set_shader (background, NULL, &error);
  texture = meta_background_get_texture (background, 0, NULL, NULL);
  g_assert_cmpint (cogl_texture_get_width (texture), ==, 400);
  g_assert_cmpint (cogl_texture_get_height (texture), ==, 400);
}

/* The last frame of a window that went away does not survive a monitor
 * change */
static void
test_window_source_monitors_changed (void)
{
  static const char * const args[] = { "ffff0000", NULL };
  g_autoptr (MetaBackground) background = create_background ();
  g_autoptr (MetaVirtualMonitor) second_monitor = NULL;
  g_autoptr (BackgroundTestClient) client = NULL;

  set_still_texture (background);
  client = background_test_client_new (test_context, TRUE, args);
  meta_background_set_window_source (background, client->window_actor,
                                     G_DESKTOP_BACKGROUND_STYLE_ZOOM);
  background_test_wait_for (has_frame (background));
  g_clear_pointer (&client, background_test_client_destroy);
  g_assert_true (has_frame (background));

  second_monitor = meta_create_test_monitor (test_context, 400, 400, 60.0);
  background_test_wait_for (
    meta_display_get_n_monitors (meta_context_get_display (test_context)) == 2);
  g_assert_false (has_frame (background));

  g_clear_object (&second_monitor);
  background_test_wait_for (
    meta_display_get_n_monitors (meta_context_get_display (test_context)) == 1);
}

static void
test_color_state (void)
{
  MetaBackend *backend = meta_context_get_backend (test_context);
  ClutterActor *stage = meta_backend_get_stage (backend);
  ClutterContext *clutter_context = clutter_actor_get_context (stage);
  g_autoptr (MetaBackground) background = create_background ();
  g_autoptr (ClutterColorState) color_state = NULL;

  g_assert_null (meta_background_get_color_state (background));

  color_state =
    clutter_color_state_params_new (clutter_context,
                                    CLUTTER_COLORSPACE_BT2020,
                                    CLUTTER_TRANSFER_FUNCTION_PQ);
  meta_background_set_texture (background, NULL,
                               G_DESKTOP_BACKGROUND_STYLE_ZOOM, color_state);
  g_assert_true (meta_background_get_color_state (background) == color_state);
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
  g_test_add_func ("/background/window-source", test_window_source);
  g_test_add_func ("/background/window-source/see-through",
                   test_window_see_through);
  g_test_add_func ("/background/window-source/gone", test_window_gone);
  g_test_add_func ("/background/occlusion", test_occlusion);
  g_test_add_func ("/background/shader/render", test_shader_render);
  g_test_add_func ("/background/shader/params", test_shader_params);
  g_test_add_func ("/background/shader/invalid", test_shader_invalid);
  g_test_add_func ("/background/shader/paused", test_shader_paused);
  g_test_add_func ("/background/window-source/monitors-changed",
                   test_window_source_monitors_changed);
  g_test_add_func ("/background/shader/stopped/occlusion",
                   test_shader_stopped_occlusion);
  g_test_add_func ("/background/shader/stopped/size",
                   test_shader_stopped_size);
  g_test_add_func ("/background/color-state", test_color_state);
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
