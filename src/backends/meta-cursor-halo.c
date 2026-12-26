/*
 * A cursor whose hues turn without stored frames.
 *
 * An XCursor file may carry, beside the image of each size, a chunk of type
 * META_HALO_CHUNK: three coverage masks, two colour tables and how long each
 * takes to turn. The picture for any moment is composed from those. Every other
 * reader of XCursor files skips the chunk and shows the stored image.
 */

#include "config.h"

#include "backends/meta-cursor-halo.h"

#include <stdio.h>
#include <string.h>

#include "backends/meta-cursor-halo-compose.h"
#include "third_party/xcursor/xcursor.h"

#define META_HALO_CHUNK 0xfffd5a01u
#define META_HALO_MAX_SIZE 1024

enum
{
  HALO_HEADER_SIZE,
  HALO_TYPE,
  HALO_SUBTYPE,
  HALO_VERSION,
  HALO_WIDTH,
  HALO_HEIGHT,
  HALO_CENTRE_X,
  HALO_CENTRE_Y,
  HALO_FILL_PERIOD,
  HALO_RING_PERIOD,
  HALO_DELAY,
  HALO_RIM,
  HALO_N_FIELDS,
};

struct _MetaCursorHalo
{
  int n_pixels;
  uint32_t fill_period;
  uint32_t ring_period;
  uint32_t delay;
  uint32_t rim;
  uint32_t fill[META_HALO_FILL_STEPS];
  uint32_t ring[META_HALO_RING_STEPS];
  uint8_t *planes;
  uint16_t *angle;
};

static gboolean
read_words (FILE     *f,
            uint32_t *words,
            int       n)
{
  int i;

  if (fread (words, sizeof (uint32_t), n, f) != (size_t) n)
    return FALSE;

  for (i = 0; i < n; i++)
    words[i] = GUINT32_FROM_LE (words[i]);

  return TRUE;
}

/* Leaves f at the chunk of this size, if the file has one */
static gboolean
seek_chunk (FILE *f,
            int   size)
{
  uint32_t file_header[4];
  uint32_t i;

  if (!read_words (f, file_header, 4) ||
      file_header[0] != GUINT32_FROM_LE (0x72756358) || /* "Xcur" */
      file_header[3] > 0x10000 ||
      fseek (f, file_header[1], SEEK_SET) != 0)
    return FALSE;

  for (i = 0; i < file_header[3]; i++)
    {
      uint32_t toc[3];

      if (!read_words (f, toc, 3))
        return FALSE;

      if (toc[0] == META_HALO_CHUNK && toc[1] == (uint32_t) size)
        return fseek (f, toc[2], SEEK_SET) == 0;
    }

  return FALSE;
}

static MetaCursorHalo *
read_chunk (FILE *f,
            int   size,
            int   width,
            int   height)
{
  g_autofree MetaCursorHalo *halo = NULL;
  uint32_t header[HALO_N_FIELDS];
  double centre_x, centre_y;
  int x, y;

  if (width <= 0 || height <= 0 ||
      width > META_HALO_MAX_SIZE || height > META_HALO_MAX_SIZE ||
      !seek_chunk (f, size) ||
      !read_words (f, header, HALO_N_FIELDS) ||
      header[HALO_HEADER_SIZE] != HALO_N_FIELDS * sizeof (uint32_t) ||
      header[HALO_TYPE] != META_HALO_CHUNK ||
      header[HALO_VERSION] != 1 ||
      header[HALO_WIDTH] != (uint32_t) width ||
      header[HALO_HEIGHT] != (uint32_t) height ||
      header[HALO_DELAY] == 0)
    return NULL;

  halo = g_new0 (MetaCursorHalo, 1);
  halo->n_pixels = width * height;
  halo->fill_period = header[HALO_FILL_PERIOD];
  halo->ring_period = header[HALO_RING_PERIOD];
  /* never more than 60 redraws a second, whatever the file asks for */
  halo->delay = MAX (header[HALO_DELAY], 16);
  halo->rim = header[HALO_RIM];

  if (!read_words (f, halo->fill, META_HALO_FILL_STEPS) ||
      !read_words (f, halo->ring, META_HALO_RING_STEPS))
    return NULL;

  halo->planes = g_malloc (3 * halo->n_pixels);
  if (fread (halo->planes, halo->n_pixels, 3, f) != 3)
    {
      g_free (halo->planes);
      return NULL;
    }

  centre_x = header[HALO_CENTRE_X] / 256.0;
  centre_y = header[HALO_CENTRE_Y] / 256.0;
  halo->angle = g_new (uint16_t, halo->n_pixels);
  for (y = 0; y < height; y++)
    {
      for (x = 0; x < width; x++)
        halo->angle[y * width + x] = meta_halo_angle (x, y, centre_x, centre_y);
    }

  return g_steal_pointer (&halo);
}

MetaCursorHalo *
meta_cursor_halo_load (const char *name,
                       const char *theme,
                       int         size,
                       int         width,
                       int         height)
{
  MetaCursorHalo *halo;
  FILE *f;

  f = xcursor_library_open (name, theme);
  if (!f)
    return NULL;

  halo = read_chunk (f, size, width, height);
  fclose (f);

  return halo;
}

void
meta_cursor_halo_free (MetaCursorHalo *halo)
{
  g_free (halo->planes);
  g_free (halo->angle);
  g_free (halo);
}

/* The picture at time_ms; 0 is the still picture */
void
meta_cursor_halo_draw (MetaCursorHalo *halo,
                       uint32_t       *pixels,
                       int64_t         time_ms)
{
  meta_halo_compose (pixels, halo->n_pixels, halo->planes, halo->angle,
                     halo->rim,
                     halo->fill[meta_halo_step (time_ms, halo->fill_period,
                                                META_HALO_FILL_STEPS)],
                     halo->ring,
                     meta_halo_step (time_ms, halo->ring_period,
                                     META_HALO_RING_STEPS));
}

unsigned int
meta_cursor_halo_get_delay (MetaCursorHalo *halo)
{
  return halo->delay;
}
