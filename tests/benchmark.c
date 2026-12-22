// Copyright(c) 2026 Contributors to the Eclipse Foundation
//
// This program and the accompanying materials are made available under the
// terms of the Eclipse Public License v. 2.0 which is available at
// http://www.eclipse.org/legal/epl-2.0, or the Eclipse Distribution License
// v. 1.0 which is available at
// http://www.eclipse.org/org/documents/edl-v10.php.
//
// SPDX-License-Identifier: EPL-2.0 OR BSD-3-Clause

/* Measures the cost of a bridge. The router, the source and the target application each run in a
   process of their own, communicating over the loopback interface. */

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#if defined (__APPLE__)
#include <malloc/malloc.h>
#elif defined (__GLIBC__)
#include <malloc.h>
#endif

#include "dds/dds.h"
#include "dds/ddsrt/heap.h"

#include "TestTypes.h"
#include "dds__router_bridge.h"

#define TOPIC "benchmark"
#define DURATION DDS_SECS (5)

static const char *tag;

static void check (dds_return_t rc, const char *what)
{
  if (rc < 0)
  {
    (void) fprintf (stderr, "%s: %s\n", what, dds_strretcode (rc));
    exit (1);
  }
}

static double heap_in_use (void)
{
#if defined (__APPLE__)
  malloc_statistics_t st;
  malloc_zone_statistics (NULL, &st);
  return (double) st.size_in_use;
#elif defined (__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 33))
  return (double) mallinfo2 ().uordblks;
#else
  return 0;
#endif
}

static dds_entity_t create_participant (uint32_t wire_domain)
{
  char config[1024];
  (void) snprintf (config, sizeof (config),
    "<General><Interfaces><NetworkInterface address=\"127.0.0.1\"/></Interfaces><AllowMulticast>false</AllowMulticast></General>"
    "<Discovery><ExternalDomainId>%u</ExternalDomainId><Tag>%s</Tag><ParticipantIndex>auto</ParticipantIndex>"
    "<Peers><Peer address=\"127.0.0.1\"/></Peers></Discovery>", wire_domain, tag);
  check (dds_create_domain (wire_domain, config), "domain");
  const dds_entity_t pp = dds_create_participant (wire_domain, NULL, NULL);
  check (pp, "participant");
  return pp;
}

static dds_qos_t *create_qos (void)
{
  dds_qos_t *qos = dds_create_qos ();
  dds_qset_reliability (qos, DDS_RELIABILITY_RELIABLE, DDS_SECS (10));
  dds_qset_history (qos, DDS_HISTORY_KEEP_ALL, 0);
  return qos;
}

static void wait_matched (dds_entity_t wr)
{
  while (dds_get_matched_subscriptions (wr, NULL, 0) < 1)
    dds_sleepfor (DDS_MSECS (10));
}

static const char *topic_name (char *buf, size_t size, uint32_t index)
{
  if (index == 0)
    return TOPIC;
  (void) snprintf (buf, size, TOPIC "_%u", index);
  return buf;
}

/*** applications ***/

static int source_idle (uint32_t n, uint32_t n_topics)
{
  const dds_entity_t pp = create_participant (1);
  dds_qos_t *qos = create_qos ();
  for (uint32_t i = 0; i < n; i++)
  {
    char name[32];
    const dds_entity_t tp = dds_create_topic (pp, &RouterTest_Blob_desc, topic_name (name, sizeof (name), i % n_topics), NULL, NULL);
    check (tp, "topic");
    check (dds_create_writer (pp, tp, qos, NULL), "writer");
  }
  dds_delete_qos (qos);
  dds_sleepfor (DDS_INFINITY);
  return 0;
}

/* interval 0: as fast as possible */
static int source_write (uint32_t size, dds_duration_t interval)
{
  const dds_entity_t pp = create_participant (1);
  dds_qos_t *qos = create_qos ();
  const dds_entity_t wr = dds_create_writer (pp, dds_create_topic (pp, &RouterTest_Blob_desc, TOPIC, NULL, NULL), qos, NULL);
  check (wr, "writer");
  dds_delete_qos (qos);
  wait_matched (wr);
  dds_sleepfor (DDS_SECS (1));
  RouterTest_Blob blob = { .id = 0, .data = { ._length = size, ._maximum = size, ._buffer = ddsrt_calloc (1, size) } };
  const dds_time_t tend = dds_time () + DURATION;
  uint32_t n = 0;
  while (dds_time () < tend)
  {
    check (dds_write (wr, &blob), "write");
    n++;
    if (interval)
      dds_sleepfor (interval);
  }
  (void) printf ("  written %u\n", n);
  (void) fflush (stdout);
  /* until everything has been received */
  dds_sleepfor (DDS_SECS (2));
  ddsrt_free (blob.data._buffer);
  (void) dds_delete (DDS_CYCLONEDDS_HANDLE);
  return 0;
}

static int compare (const void *va, const void *vb)
{
  const dds_duration_t a = *(const dds_duration_t *) va, b = *(const dds_duration_t *) vb;
  return (a > b) - (a < b);
}

static int target_read (uint32_t wire_domain, uint32_t size, bool latency)
{
  const dds_entity_t pp = create_participant (wire_domain);
  dds_qos_t *qos = create_qos ();
  const dds_entity_t rd = dds_create_reader (pp, dds_create_topic (pp, &RouterTest_Blob_desc, TOPIC, NULL, NULL), qos, NULL);
  check (rd, "reader");
  dds_delete_qos (qos);
  const dds_entity_t ws = dds_create_waitset (pp);
  const dds_entity_t cond = dds_create_readcondition (rd, DDS_ANY_STATE);
  check (dds_waitset_attach (ws, cond, 0), "attach");
  dds_duration_t *latencies = ddsrt_malloc (10000000 * sizeof (*latencies));
  uint32_t n = 0;
  dds_time_t tfirst = 0, tlast = 0;
  /* until there is nothing for a while */
  while (dds_waitset_wait (ws, NULL, 0, n ? DDS_SECS (1) : DDS_SECS (20)) > 0)
  {
    void *samples[100] = { NULL };
    dds_sample_info_t si[100];
    const dds_return_t k = dds_take (rd, samples, si, 100, 100);
    check (k, "take");
    tlast = dds_time ();
    if (n == 0)
      tfirst = tlast;
    for (dds_return_t i = 0; i < k; i++)
      if (si[i].valid_data && n < 10000000)
        latencies[n++] = tlast - si[i].source_timestamp;
    (void) dds_return_loan (rd, samples, k);
  }
  if (n == 0)
    (void) printf ("  nothing received\n");
  else if (latency)
  {
    qsort (latencies, n, sizeof (*latencies), compare);
    (void) printf ("  latency us: median %.0f 99%% %.0f\n", (double) latencies[n / 2] / 1e3, (double) latencies[n - n / 100 - 1] / 1e3);
  }
  else
  {
    const double t = (double) (tlast - tfirst) / 1e9;
    (void) printf ("  received %u: %.0f samples/s, %.0f MB/s\n", n, n / t, n / t * size / 1e6);
  }
  ddsrt_free (latencies);
  (void) dds_delete (DDS_CYCLONEDDS_HANDLE);
  return 0;
}

/*** router ***/

static const char *program;

static pid_t start (const char *role, uint32_t arg1, uint32_t arg2)
{
  char str1[16], str2[16];
  (void) snprintf (str1, sizeof (str1), "%u", arg1);
  (void) snprintf (str2, sizeof (str2), "%u", arg2);
  (void) fflush (stdout);
  const pid_t pid = fork ();
  if (pid == 0)
  {
    (void) execl (program, program, role, tag, str1, str2, (char *) NULL);
    _exit (127);
  }
  return pid;
}

static struct dds__router_bridge *create_bridge (dds_entity_t source, dds_entity_t target, uint32_t topic)
{
  char name[32];
  dds_qos_t *qos = create_qos ();
  const struct dds__router_bridge_config config = {
    .source = source, .target = target, .topic_name = topic_name (name, sizeof (name), topic), .type_name = RouterTest_Blob_desc.m_typename,
    .has_key = true, .reader_qos = qos, .max_samples = 10000, .overflow = DDS__ROUTER_OVERFLOW_DROP_OLDEST
  };
  struct dds__router_bridge *b;
  check (dds__router_bridge_new (&b, &config), "bridge");
  dds_delete_qos (qos);
  return b;
}

static uint32_t count_mirrors (struct dds__router_bridge *b)
{
  struct dds__router_bridge_stats stats;
  dds__router_bridge_get_stats (b, &stats);
  return stats.mirrors;
}

/* Returns the time it took, waiting for at most 60s */
static double wait_mirrors (struct dds__router_bridge **b, uint32_t n_bridges, uint32_t n)
{
  const dds_time_t t0 = dds_time ();
  while (1)
  {
    uint32_t count = 0;
    for (uint32_t i = 0; i < n_bridges; i++)
      count += count_mirrors (b[i]);
    if (count == n)
      break;
    if (dds_time () - t0 > DDS_SECS (60))
    {
      (void) printf ("  timeout: %u mirrors instead of %u\n", count, n);
      break;
    }
    dds_sleepfor (DDS_MSECS (1));
  }
  return (double) (dds_time () - t0) / 1e9;
}

static void measure_scale (uint32_t n, uint32_t n_topics)
{
  const dds_entity_t source = create_participant (1), target = create_participant (2);
  const pid_t target_pid = start ("throughput", 2, 1);
  const double heap0 = heap_in_use ();
  struct dds__router_bridge **b = ddsrt_malloc (n_topics * sizeof (*b));
  for (uint32_t i = 0; i < n_topics; i++)
    b[i] = create_bridge (source, target, i);
  const pid_t source_pid = start ("idle", n, n_topics);
  /* discovering the source writers */
  dds_sleepfor (DDS_SECS (4));
  const double heap1 = heap_in_use ();
  const dds_time_t t0 = dds_time ();
  for (uint32_t i = 0; i < n_topics; i++)
    check (dds__router_bridge_start (b[i]), "start");
  (void) wait_mirrors (b, n_topics, n);
  const double tcreate = (double) (dds_time () - t0) / 1e9;
  dds_sleepfor (DDS_SECS (2));
  const double heap2 = heap_in_use ();
  (void) kill (source_pid, SIGTERM);
  (void) waitpid (source_pid, NULL, 0);
  const double tdelete = wait_mirrors (b, n_topics, 0);
  (void) printf ("%u writers, %u topics: before start %.1f kB, mirrors %.1f kB per writer, created in %.3f s, gone %.1f s after killing the source\n",
    n, n_topics, (heap1 - heap0) / n / 1024, (heap2 - heap1) / n / 1024, tcreate, tdelete);
  (void) kill (target_pid, SIGTERM);
  (void) waitpid (target_pid, NULL, 0);
  for (uint32_t i = 0; i < n_topics; i++)
    dds__router_bridge_free (b[i]);
  ddsrt_free (b);
}

#define MAX_TARGETS 8u

/* Without targets the application reads directly from the source domain */
static void measure_data (uint32_t size, uint32_t interval_us, uint32_t n_targets)
{
  (void) printf ("%u bytes, %s, %u target domains\n", size, interval_us ? "periodic" : "maximum rate", n_targets);
  struct dds__router_bridge *b[MAX_TARGETS];
  pid_t target_pid[MAX_TARGETS];
  const dds_entity_t source = n_targets ? create_participant (1) : 0;
  for (uint32_t i = 0; i < n_targets; i++)
  {
    b[i] = create_bridge (source, create_participant (2 + i), 0);
    check (dds__router_bridge_start (b[i]), "start");
  }
  const uint32_t n_apps = n_targets ? n_targets : 1;
  for (uint32_t i = 0; i < n_apps; i++)
    target_pid[i] = start (interval_us ? "latency" : "throughput", n_targets ? 2 + i : 1, size);
  dds_sleepfor (DDS_MSECS (500));
  const pid_t source_pid = start ("write", size, interval_us);
  (void) waitpid (source_pid, NULL, 0);
  for (uint32_t i = 0; i < n_apps; i++)
    (void) waitpid (target_pid[i], NULL, 0);
  for (uint32_t i = 0; i < n_targets; i++)
  {
    struct dds__router_bridge_stats stats;
    dds__router_bridge_get_stats (b[i], &stats);
    (void) printf ("  router: received %llu forwarded %llu dropped %llu failed %llu\n", (unsigned long long) stats.input.received,
      (unsigned long long) stats.forwarded, (unsigned long long) stats.input.dropped, (unsigned long long) stats.write_failed);
    dds__router_bridge_free (b[i]);
  }
}

int main (int argc, char **argv)
{
  char tagbuf[32];
  (void) snprintf (tagbuf, sizeof (tagbuf), "benchmark_%d", (int) getpid ());
  program = argv[0];
  tag = tagbuf;
  if (argc == 5)
  {
    /* one of the applications */
    const uint32_t arg1 = (uint32_t) strtoul (argv[3], NULL, 10), arg2 = (uint32_t) strtoul (argv[4], NULL, 10);
    tag = argv[2];
    if (strcmp (argv[1], "idle") == 0)
      return source_idle (arg1, arg2);
    if (strcmp (argv[1], "write") == 0)
      return source_write (arg1, DDS_USECS (arg2));
    return target_read (arg1, arg2, strcmp (argv[1], "latency") == 0);
  }
  const uint32_t arg3 = (argc == 4) ? (uint32_t) strtoul (argv[3], NULL, 10) : 0;
  if (argc == 4 && strcmp (argv[1], "scale") == 0 && arg3 > 0)
    measure_scale ((uint32_t) strtoul (argv[2], NULL, 10), arg3);
  else if (argc == 4 && arg3 <= MAX_TARGETS && (strcmp (argv[1], "throughput") == 0 || strcmp (argv[1], "latency") == 0))
    measure_data ((uint32_t) strtoul (argv[2], NULL, 10), (argv[1][0] == 'l') ? 1000 : 0, arg3);
  else
  {
    (void) fprintf (stderr, "usage: %s scale WRITERS TOPICS | {throughput|latency} BYTES TARGETS\n", argv[0]);
    return 1;
  }
  (void) dds_delete (DDS_CYCLONEDDS_HANDLE);
  return 0;
}
