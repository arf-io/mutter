/* -*- mode: C; c-file-style: "gnu"; indent-tabs-mode: nil; -*- */

#pragma once

#include "cogl/cogl.h"
#include "core/util-private.h"
#include "meta/meta-background.h"

META_EXPORT_TEST
CoglTexture * meta_background_get_texture (MetaBackground         *self,
                                           int                     monitor_index,
                                           MtkRectangle           *texture_area,
                                           CoglPipelineWrapMode   *wrap_mode);


void meta_background_painted (MetaBackground *self);
