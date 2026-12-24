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

#pragma once

#include <meta/meta-wayland-client.h>
#include <meta/meta-window-actor.h>

#include "meta-test/meta-context-test.h"
#include "meta/window.h"
#include "tests/meta-wayland-test-driver.h"

#define BACKGROUND_TEST_TIMEOUT_US (10 * G_USEC_PER_SEC)

/* Iterates the main context until condition holds, failing after a while */
#define background_test_wait_for(condition) \
  G_STMT_START { \
    int64_t deadline_us = g_get_monotonic_time () + BACKGROUND_TEST_TIMEOUT_US; \
    while (!(condition)) \
      { \
        g_assert_cmpint (g_get_monotonic_time (), <, deadline_us); \
        background_test_iterate (); \
      } \
  } G_STMT_END

typedef struct _BackgroundTestClient
{
  MetaContext *context;
  MetaWaylandClient *client;
  MetaWindow *window;
  MetaWindowActor *window_actor;
} BackgroundTestClient;

void background_test_iterate (void);

void background_test_run_for (unsigned int ms);

BackgroundTestClient * background_test_client_new (MetaContext        *context,
                                                   gboolean            background_surface,
                                                   const char * const *args);

void background_test_client_destroy (BackgroundTestClient *client);

G_DEFINE_AUTOPTR_CLEANUP_FUNC (BackgroundTestClient,
                               background_test_client_destroy)
