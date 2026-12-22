// Copyright(c) 2026 Contributors to the Eclipse Foundation
//
// This program and the accompanying materials are made available under the
// terms of the Eclipse Public License v. 2.0 which is available at
// http://www.eclipse.org/legal/epl-2.0, or the Eclipse Distribution License
// v. 1.0 which is available at
// http://www.eclipse.org/org/documents/edl-v10.php.
//
// SPDX-License-Identifier: EPL-2.0 OR BSD-3-Clause

#if !defined (_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined (_WIN32)
#define WIN32_LEAN_AND_MEAN /* no winsock.h, it conflicts with winsock2.h */
#include <windows.h>
#else
#include <signal.h>
#endif

#include "dds/ddsrt/log.h"
#include "dds/router/router.h"
#include "dds/version.h"

#define EXIT_USAGE 64

static void usage (FILE *fp, const char *argv0)
{
  fprintf (fp, "Usage: %s -c CONFIG [OPTIONS]\n\n", argv0);
  fprintf (fp, "Forwards data between DDS domains until interrupted.\n\n");
  fprintf (fp, "  -c, --config CONFIG  file with the configuration, or the configuration itself if it\n");
  fprintf (fp, "                       starts with a '<'. Can be repeated for combining several.\n");
  fprintf (fp, "      --check          only check the configuration, then exit\n");
  fprintf (fp, "  -v, --verbose        report which topics are forwarded\n");
  fprintf (fp, "  -h, --help           display this help and exit\n");
  fprintf (fp, "  -V, --version        display version information and exit\n");
}

/*** waiting for a signal ***/

#if defined (_WIN32)

static HANDLE stop_event;

static BOOL WINAPI ctrl_handler (DWORD type)
{
  (void) type;
  (void) SetEvent (stop_event);
  return TRUE;
}

static void prepare_signals (void)
{
  stop_event = CreateEvent (NULL, TRUE, FALSE, NULL);
  (void) SetConsoleCtrlHandler (ctrl_handler, TRUE);
}

static void wait_signal (void)
{
  (void) WaitForSingleObject (stop_event, INFINITE);
  /* a second one terminates the process, in case stopping takes too long */
  (void) SetConsoleCtrlHandler (ctrl_handler, FALSE);
}

#else

static sigset_t stop_signals, original_signals;

/* Must be called before there are any other threads, these inherit the signal mask */
static void prepare_signals (void)
{
  (void) sigemptyset (&stop_signals);
  (void) sigaddset (&stop_signals, SIGINT);
  (void) sigaddset (&stop_signals, SIGTERM);
  (void) sigprocmask (SIG_BLOCK, &stop_signals, &original_signals);
  /* else a plugin writing to a connection that got closed would terminate the router */
  (void) signal (SIGPIPE, SIG_IGN);
}

static void wait_signal (void)
{
  int sig;
  (void) sigwait (&stop_signals, &sig);
  /* a second one terminates the process, in case stopping takes too long */
  (void) pthread_sigmask (SIG_SETMASK, &original_signals, NULL);
}

#endif

static int run (uint32_t n_sources, const char * const *sources, int check)
{
  dds_router_t *router;
  if (dds_router_create (&router, n_sources, sources) != DDS_RETCODE_OK)
    return EXIT_FAILURE;
  int result = EXIT_SUCCESS;
  if (check)
    printf ("configuration is valid\n");
  else
  {
    prepare_signals ();
    if (dds_router_start (router) != DDS_RETCODE_OK)
      result = EXIT_FAILURE;
    else
    {
      printf ("cyclonedds-router %s is running\n", dds_router_version ());
      (void) fflush (stdout);
      wait_signal ();
    }
  }
  dds_router_delete (router);
  return result;
}

int main (int argc, char **argv)
{
  const char **sources = calloc ((size_t) argc, sizeof (*sources));
  uint32_t n_sources = 0;
  int check = 0, result = EXIT_USAGE;
  if (sources == NULL)
    return EXIT_FAILURE;
  for (int i = 1; i < argc; i++)
  {
    const char *arg = argv[i];
    if (strcmp (arg, "-h") == 0 || strcmp (arg, "--help") == 0)
    {
      usage (stdout, argv[0]);
      result = EXIT_SUCCESS;
      goto done;
    }
    else if (strcmp (arg, "-V") == 0 || strcmp (arg, "--version") == 0)
    {
      printf ("cyclonedds-router %s (built with Cyclone DDS %s)\n", dds_router_version (), DDS_VERSION);
      result = EXIT_SUCCESS;
      goto done;
    }
    else if (strcmp (arg, "--check") == 0)
      check = 1;
    else if (strcmp (arg, "-v") == 0 || strcmp (arg, "--verbose") == 0)
      dds_set_log_mask (dds_get_log_mask () | DDS_LC_INFO);
    else if ((strcmp (arg, "-c") == 0 || strcmp (arg, "--config") == 0) && i + 1 < argc)
      sources[n_sources++] = argv[++i];
    else
    {
      fprintf (stderr, "%s: invalid argument or missing value: %s\n", argv[0], arg);
      goto done;
    }
  }
  if (n_sources == 0)
    usage (stderr, argv[0]);
  else
    result = run (n_sources, sources, check);
done:
  free (sources);
  return result;
}
