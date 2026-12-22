// Copyright(c) 2026 Contributors to the Eclipse Foundation
//
// This program and the accompanying materials are made available under the
// terms of the Eclipse Public License v. 2.0 which is available at
// http://www.eclipse.org/legal/epl-2.0, or the Eclipse Distribution License
// v. 1.0 which is available at
// http://www.eclipse.org/org/documents/edl-v10.php.
//
// SPDX-License-Identifier: EPL-2.0 OR BSD-3-Clause

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dds/router/router.h"
#include "dds/version.h"

#define EXIT_USAGE 64

static void usage (FILE *fp, const char *argv0)
{
  fprintf (fp, "Usage: %s [OPTIONS]\n\n", argv0);
  fprintf (fp, "  -h, --help     display this help and exit\n");
  fprintf (fp, "  -V, --version  display version information and exit\n");
}

int main (int argc, char **argv)
{
  if (argc == 2 && (strcmp (argv[1], "-h") == 0 || strcmp (argv[1], "--help") == 0))
  {
    usage (stdout, argv[0]);
    return EXIT_SUCCESS;
  }
  if (argc == 2 && (strcmp (argv[1], "-V") == 0 || strcmp (argv[1], "--version") == 0))
  {
    printf ("cyclonedds-router %s (built with Cyclone DDS %s)\n", dds_router_version (), DDS_VERSION);
    return EXIT_SUCCESS;
  }
  usage (stderr, argv[0]);
  return EXIT_USAGE;
}
