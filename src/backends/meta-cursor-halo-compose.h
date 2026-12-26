/*
 * The arithmetic of a "halo" cursor: three coverage masks and two colour tables
 * make one premultiplied ARGB picture. Plain C, so that it can be tested alone.
 */

#pragma once

#include <math.h>
#include <stdint.h>

#define META_HALO_FILL_STEPS 360
#define META_HALO_RING_STEPS 1024

/* Where a time falls in a turn of period ms, in steps; no period means still */
static inline int
meta_halo_step (int64_t  time_ms,
                uint32_t period,
                int      steps)
{
  if (!period)
    return 0;

  return (int) ((time_ms % period) * steps / period);
}

/* A pixel's place round the centre: 0 to the right, clockwise on the screen */
static inline uint16_t
meta_halo_angle (int    x,
                 int    y,
                 double centre_x,
                 double centre_y)
{
  double turn = atan2 (y + 0.5 - centre_y, x + 0.5 - centre_x) /
                6.283185307179586;

  return (int) floor (turn * META_HALO_RING_STEPS) & (META_HALO_RING_STEPS - 1);
}

static inline uint32_t
meta_halo_div255 (uint32_t v)
{
  v += 128;
  return (v + (v >> 8)) >> 8;
}

/* A straight (not premultiplied) colour at coverage cov over a premultiplied pixel */
static inline uint32_t
meta_halo_over (uint32_t under,
                uint32_t colour,
                uint32_t cov)
{
  uint32_t a = meta_halo_div255 ((colour >> 24) * cov);
  uint32_t keep = 255 - a;
  uint32_t out;
  int shift;

  if (!a)
    return under;

  out = (a + meta_halo_div255 ((under >> 24) * keep)) << 24;
  for (shift = 0; shift <= 16; shift += 8)
    out |= (meta_halo_div255 (((colour >> shift) & 0xff) * a) +
            meta_halo_div255 (((under >> shift) & 0xff) * keep)) << shift;

  return out;
}

/*
 * planes holds three masks of n bytes each: rim, fill, outline. angle is each
 * pixel's place round the outline's centre, 0 to META_HALO_RING_STEPS - 1.
 */
static inline void
meta_halo_compose (uint32_t       *out,
                   int             n,
                   const uint8_t  *planes,
                   const uint16_t *angle,
                   uint32_t        rim,
                   uint32_t        fill,
                   const uint32_t *ring,
                   int             turned)
{
  int i;

  for (i = 0; i < n; i++)
    {
      uint32_t p = meta_halo_over (0, rim, planes[i]);

      p = meta_halo_over (p, fill, planes[n + i]);
      if (planes[2 * n + i])
        p = meta_halo_over (p,
                            ring[(angle[i] - turned) & (META_HALO_RING_STEPS - 1)],
                            planes[2 * n + i]);
      out[i] = p;
    }
}
