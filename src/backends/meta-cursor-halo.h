#pragma once

#include <glib.h>
#include <stdint.h>

typedef struct _MetaCursorHalo MetaCursorHalo;

MetaCursorHalo * meta_cursor_halo_load (const char *name,
                                        const char *theme,
                                        int         size,
                                        int         width,
                                        int         height);

void meta_cursor_halo_free (MetaCursorHalo *halo);

void meta_cursor_halo_draw (MetaCursorHalo *halo,
                            uint32_t       *pixels,
                            int64_t         time_ms);

unsigned int meta_cursor_halo_get_delay (MetaCursorHalo *halo);
