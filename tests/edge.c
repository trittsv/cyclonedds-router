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
#include <string.h>

#include "dds/ddsi/ddsi_serdata.h"
#include "dds/ddsrt/heap.h"
#include "dds/ddsrt/string.h"

#include "TestTypes.h"
#include "dds__router_edge.h"
#include "dds__router_registry.h"
#include "events.h"
#include "test_common.h"

static bool accept_topic (void *arg, const char *topic_name)
{
  return arg == NULL || strcmp (arg, topic_name) == 0;
}

static struct dds__router_edge *create_edge_types (dds_entity_t source, dds_entity_t target, char *topic_name, bool request_keyhash, uint32_t max_samples, enum dds__router_overflow overflow, const struct dds_router_registry *registry, dds_duration_t type_timeout)
{
  const struct dds__router_edge_config config = {
    .name = "test",
    .source = source,
    .target = target,
    .accept_topic = accept_topic,
    .accept_topic_arg = topic_name,
    .registry = registry,
    .type_timeout = type_timeout,
    .no_keyhash = !request_keyhash,
    .max_samples = max_samples,
    .overflow = overflow
  };
  struct dds__router_edge *e;
  const dds_return_t rc = dds__router_edge_new (&e, &config);
  CU_ASSERT_EQ_FATAL (rc, DDS_RETCODE_OK);
  return e;
}

/* topic_name is the one to forward, NULL for all */
static struct dds__router_edge *create_edge (dds_entity_t source, dds_entity_t target, char *topic_name, bool request_keyhash, uint32_t max_samples, enum dds__router_overflow overflow)
{
  return create_edge_types (source, target, topic_name, request_keyhash, max_samples, overflow, NULL, DDS_SECS (2));
}

static void start (struct dds__router_edge *e)
{
  const dds_return_t rc = dds__router_edge_start (e);
  CU_ASSERT_EQ_FATAL (rc, DDS_RETCODE_OK);
}

static uint32_t count_bridges (struct dds__router_edge *e)
{
  struct dds__router_edge_stats stats;
  dds__router_edge_get_stats (e, &stats);
  return stats.bridges;
}

static struct dds__router_bridge_stats get_stats (struct dds__router_edge *e)
{
  struct dds__router_edge_stats stats;
  dds__router_edge_get_stats (e, &stats);
  return stats.total;
}

struct stats_arg {
  struct dds__router_edge *e;
  uint64_t received;
  uint32_t mirrors;
  uint32_t bridges;
};

static bool stats_received (void *varg)
{
  const struct stats_arg *arg = varg;
  return get_stats (arg->e).input.received >= arg->received;
}

static bool stats_mirrors (void *varg)
{
  const struct stats_arg *arg = varg;
  return get_stats (arg->e).mirrors == arg->mirrors;
}

static bool stats_bridges (void *varg)
{
  const struct stats_arg *arg = varg;
  return count_bridges (arg->e) == arg->bridges;
}

static void wait_bridges (struct dds__router_edge *e, uint32_t n)
{
  struct stats_arg arg = { .e = e, .bridges = n };
  const bool ok = test_wait_until (stats_bridges, &arg, TEST_TIMEOUT);
  CU_ASSERT_FATAL (ok);
}

static void wait_edge_received (struct dds__router_edge *e, uint64_t n)
{
  struct stats_arg arg = { .e = e, .received = n };
  const bool ok = test_wait_until (stats_received, &arg, TEST_TIMEOUT);
  CU_ASSERT_FATAL (ok);
}

static void wait_mirrors (struct dds__router_edge *e, uint32_t n)
{
  struct stats_arg arg = { .e = e, .mirrors = n };
  const bool ok = test_wait_until (stats_mirrors, &arg, TEST_TIMEOUT);
  CU_ASSERT_FATAL (ok);
}

static void apply (const struct test_type *type, dds_return_t (*operation) (dds_entity_t wr, const void *data), dds_entity_t wr, uint32_t key, int32_t value)
{
  const dds_return_t rc = type->apply (operation, wr, key, value);
  CU_ASSERT_EQ_FATAL (rc, 0);
}

static void delete (dds_entity_t e)
{
  const dds_return_t rc = dds_delete (e);
  CU_ASSERT_EQ_FATAL (rc, 0);
}

static dds_entity_t create_writer_qos (dds_entity_t pp, const struct test_type *type, const char *topic_name, const dds_qos_t *qos)
{
  const dds_entity_t wr = dds_create_writer (pp, dds_create_topic (pp, type->desc, topic_name, NULL, NULL), qos, NULL);
  CU_ASSERT_GT_FATAL (wr, 0);
  return wr;
}

struct discovered_arg {
  dds_entity_t rd;
  const char *topic_name;
  uint32_t n;
};

static bool readers_discovered (void *varg)
{
  const struct discovered_arg *arg = varg;
  void *samples[64] = { NULL };
  dds_sample_info_t si[64];
  const dds_return_t n = dds_read (arg->rd, samples, si, 64, 64);
  CU_ASSERT_GEQ_FATAL (n, 0);
  uint32_t count = 0;
  for (dds_return_t i = 0; i < n; i++)
    if (si[i].valid_data && si[i].instance_state == DDS_IST_ALIVE && strcmp (((dds_builtintopic_endpoint_t *) samples[i])->topic_name, arg->topic_name) == 0)
      count++;
  if (n > 0)
    (void) dds_return_loan (arg->rd, samples, n);
  return count >= arg->n;
}

/* Waits until the participant knows n readers for the topic. A writer it creates from then on
   retains reliable data until these have acknowledged it, even if they are yet to discover the
   writer. Without waiting they would be late joiners. */
static void wait_discovered (dds_entity_t pp, const char *topic_name, uint32_t n)
{
  struct discovered_arg arg = { .topic_name = topic_name, .n = n };
  arg.rd = dds_create_reader (pp, DDS_BUILTIN_TOPIC_DCPSSUBSCRIPTION, NULL, NULL);
  CU_ASSERT_GT_FATAL (arg.rd, 0);
  const bool ok = test_wait_until (readers_discovered, &arg, TEST_TIMEOUT);
  CU_ASSERT_FATAL (ok);
  delete (arg.rd);
}

struct setup {
  dds_entity_t app1, router1, app2, router2;
};

/* The applications in the source and target domain, and the router's participant in each of them */
static struct setup setup (void)
{
  struct setup s;
  s.app1 = test_create_participant (1);
  s.router1 = test_create_participant (1);
  s.app2 = test_create_participant (2);
  s.router2 = test_create_participant (2);
  return s;
}

static dds_time_t next_timestamp;

static dds_return_t write_ts (dds_entity_t wr, const void *data) { return dds_write_ts (wr, data, next_timestamp++); }
static dds_return_t writedispose_ts (dds_entity_t wr, const void *data) { return dds_writedispose_ts (wr, data, next_timestamp++); }
static dds_return_t dispose_ts (dds_entity_t wr, const void *data) { return dds_dispose_ts (wr, data, next_timestamp++); }
static dds_return_t unregister_ts (dds_entity_t wr, const void *data) { return dds_unregister_instance_ts (wr, data, next_timestamp++); }

/* All operations arrive in the target domain, also if there is a delay in the router */
CU_Test (router_edge, lifecycle, .fini = test_fini, .timeout = 60)
{
  const struct setup s = setup ();
  for (size_t i = 0; i < test_types_count; i++)
  {
    const struct test_type *type = &test_types[i];
    const dds_entity_t wr = test_create_writer (s.app1, type, type->name, NULL);
    const dds_entity_t rd = test_create_reader (s.app2, type, type->name, NULL);
    const struct cache_reader cr = create_cache_reader (s.app2, type->name, type, false, true, 100, DDS__ROUTER_OVERFLOW_DROP_OLDEST);
    char *topic_name = ddsrt_strdup (type->name);
    struct dds__router_edge *e = create_edge (s.router1, s.router2, topic_name, true, 1000, DDS__ROUTER_OVERFLOW_DROP_OLDEST);
    start (e);
    wait_mirrors (e, 1);
    test_wait_matched (wr, 1); /* else only the latest sample is certain to arrive */
    dds__router_edge_stop (e);

    const dds_time_t t0 = next_timestamp = dds_time ();
    apply (type, write_ts, wr, 1, 10);
    apply (type, dispose_ts, wr, 1, 0);
    apply (type, write_ts, wr, 1, 11);
    apply (type, writedispose_ts, wr, 1, 12);
    apply (type, write_ts, wr, 1, 13);
    apply (type, unregister_ts, wr, 1, 0);
    wait_edge_received (e, 6);
    CU_ASSERT_EQ_FATAL (get_stats (e).forwarded, 0);
    wait_discovered (s.router2, type->name, 2);
    start (e);

    struct dds__router_event events[MAX_EVENTS];
    const uint32_t n = take_n (cr.rhc, events, 6);
    CU_ASSERT_EQ_FATAL (n, 6);
    for (uint32_t j = 0; j < n; j++)
      CU_ASSERT_EQ_FATAL (events[j].serdata->timestamp.v, t0 + j);
    check_events (events, n, rd, type, type->has_key ? "1=10 1! 1=11 1=12! 1=13 1?" : "0=10 0! 0=11 0=12! 0=13 0?");
    /* 10, 11 and 12 are of earlier generations of the instance */
    test_expect (rd, type, type->has_key ? "1=10? 1=11? 1=12? 1=13?" : "0=10? 0=11? 0=12? 0=13?");
    const struct dds__router_bridge_stats stats = get_stats (e);
    CU_ASSERT_EQ_FATAL (stats.forwarded, 6);
    CU_ASSERT_EQ_FATAL (stats.no_mirror + stats.no_identity + stats.no_payload + stats.write_failed, 0);
    dds__router_edge_free (e);
    ddsrt_free (topic_name);
  }
}

/* The state of the instances is correct for current and future readers in the target domain, also
   if the source writer only keeps the latest sample */
CU_Test (router_edge, instances, .fini = test_fini, .timeout = 60)
{
  const struct setup s = setup ();
  const dds_entity_t late_app2 = test_create_participant (2);
  for (size_t i = 0; i < test_types_count; i++)
  {
    const struct test_type *type = &test_types[i];
    if (!type->has_key)
      continue;
    dds_qos_t *qos = test_create_qos ();
    dds_qset_history (qos, DDS_HISTORY_KEEP_LAST, 1);
    const dds_entity_t wr = create_writer_qos (s.app1, type, type->name, qos);
    dds_delete_qos (qos);
    const dds_entity_t rd = test_create_reader (s.app2, type, type->name, NULL);
    char *topic_name = ddsrt_strdup (type->name);
    struct dds__router_edge *e = create_edge (s.router1, s.router2, topic_name, true, 1000, DDS__ROUTER_OVERFLOW_DROP_OLDEST);
    start (e);
    test_wait_matched (wr, 1);
    test_wait_matched (rd, 1);
    apply (type, dds_write, wr, 1, 1);
    test_expect (rd, type, "1=1");
    apply (type, dds_write, wr, 2, 1);
    test_expect (rd, type, "2=1");
    apply (type, dds_write, wr, 1, 2);
    test_expect (rd, type, "1=2");
    apply (type, dds_dispose, wr, 2, 0);
    test_expect (rd, type, "2!");

    const struct cache_reader late = create_cache_reader (late_app2, type->name, type, false, true, 100, DDS__ROUTER_OVERFLOW_DROP_OLDEST);
    expect_events (&late, rd, type, 2, "1=2 2!");
    dds__router_edge_free (e);
    ddsrt_free (topic_name);
  }
}

/* The mirror has the QoS of the source writer */
CU_Test (router_edge, writer_qos, .fini = test_fini, .timeout = 30)
{
  const struct test_type *type = &test_types[0];
  const struct setup s = setup ();
  dds_qos_t *any = test_create_qos ();
  dds_qset_partition1 (any, "*");
  dds_qset_ownership (any, DDS_OWNERSHIP_EXCLUSIVE);
  struct dds__router_edge *e = create_edge (s.router1, s.router2, NULL, true, 1000, DDS__ROUTER_OVERFLOW_DROP_OLDEST);
  start (e);

  dds_qos_t *qos = test_create_qos ();
  dds_qset_partition (qos, 2, (const char *[]) { "a", "b" });
  dds_qset_userdata (qos, "xyz", 3);
  dds_qset_ownership (qos, DDS_OWNERSHIP_EXCLUSIVE);
  dds_qset_ownership_strength (qos, 7);
  dds_qset_lifespan (qos, DDS_SECS (100));
  const dds_entity_t wr = create_writer_qos (s.app1, type, "topic", qos);
  dds_delete_qos (qos);
  test_wait_matched (wr, 1);

  /* the mirror is there before there's any data */
  const dds_entity_t rd = dds_create_reader (s.app2, dds_create_topic (s.app2, type->desc, "topic", NULL, NULL), any, NULL);
  CU_ASSERT_GT_FATAL (rd, 0);
  dds_delete_qos (any);
  test_wait_matched (rd, 1);
  CU_ASSERT_EQ_FATAL (get_stats (e).input.received, 0);
  dds_instance_handle_t ih;
  const dds_return_t n = dds_get_matched_publications (rd, &ih, 1);
  CU_ASSERT_EQ_FATAL (n, 1);
  dds_builtintopic_endpoint_t *ep = dds_get_matched_publication_data (rd, ih);
  CU_ASSERT_NEQ_FATAL (ep, NULL);
  uint32_t npart;
  char **parts;
  void *userdata;
  size_t userdata_size;
  int32_t strength;
  dds_duration_t lifespan;
  CU_ASSERT_FATAL (dds_qget_partition (ep->qos, &npart, &parts));
  CU_ASSERT_EQ_FATAL (npart, 2);
  CU_ASSERT_STREQ (parts[0], "a");
  CU_ASSERT_STREQ (parts[1], "b");
  CU_ASSERT_FATAL (dds_qget_userdata (ep->qos, &userdata, &userdata_size));
  CU_ASSERT_FATAL (userdata_size == 3 && memcmp (userdata, "xyz", 3) == 0);
  CU_ASSERT_FATAL (dds_qget_ownership_strength (ep->qos, &strength));
  CU_ASSERT_EQ_FATAL (strength, 7);
  CU_ASSERT_FATAL (dds_qget_lifespan (ep->qos, &lifespan));
  CU_ASSERT_EQ_FATAL (lifespan, DDS_SECS (100));
  dds_free (parts[0]);
  dds_free (parts[1]);
  dds_free (parts);
  dds_free (userdata);
  dds_builtintopic_free_endpoint (ep);
  dds__router_edge_free (e);
}

/* With an edge between each pair of domains each sample arrives exactly once in each domain, and
   nothing continues to circulate */
CU_Test (router_edge, no_feedback, .fini = test_fini, .timeout = 30)
{
#define N_DOMAINS 3
  const struct test_type *type = &test_types[0];
  dds_entity_t router[N_DOMAINS], wr[N_DOMAINS], rd[N_DOMAINS];
  struct dds__router_edge *e[N_DOMAINS][N_DOMAINS];
  for (uint32_t i = 0; i < N_DOMAINS; i++)
  {
    const dds_entity_t app = test_create_participant (i + 1);
    router[i] = test_create_participant (i + 1);
    wr[i] = test_create_writer (app, type, "topic", NULL);
    rd[i] = test_create_reader (test_create_participant (i + 1), type, "topic", NULL);
  }
  for (uint32_t i = 0; i < N_DOMAINS; i++)
    for (uint32_t j = 0; j < N_DOMAINS; j++)
      if (i != j)
        start (e[i][j] = create_edge (router[i], router[j], NULL, true, 1000, DDS__ROUTER_OVERFLOW_DROP_OLDEST));
  for (uint32_t i = 0; i < N_DOMAINS; i++)
  {
    test_wait_matched (wr[i], N_DOMAINS); /* application and two edges */
    test_wait_matched (rd[i], N_DOMAINS); /* application and two mirrors */
  }

  for (uint32_t i = 0; i < N_DOMAINS; i++)
  {
    char expected[16];
    (void) snprintf (expected, sizeof (expected), "%d=10", (int) i);
    apply (type, dds_write, wr[i], i, 10);
    for (uint32_t j = 0; j < N_DOMAINS; j++)
      test_expect (rd[j], type, expected);
  }
  for (uint32_t i = 0; i < N_DOMAINS; i++)
  {
    for (uint32_t j = 0; j < N_DOMAINS; j++)
    {
      if (i == j)
        continue;
      CU_ASSERT_EQ_FATAL (count_bridges (e[i][j]), 1);
      const struct dds__router_bridge_stats stats = get_stats (e[i][j]);
      CU_ASSERT_EQ_FATAL (stats.input.received, 1);
      CU_ASSERT_EQ_FATAL (stats.forwarded, 1);
      CU_ASSERT_EQ_FATAL (stats.mirrors, 1);
      dds__router_edge_free (e[i][j]);
    }
  }
#undef N_DOMAINS
}

/* Deleting a source writer has the effect it would have without a router, taking into account
   whether it disposes its instances and that others can have written the instance as well */
CU_Test (router_edge, writer_deleted, .fini = test_fini, .timeout = 60)
{
  const struct test_type *type = &test_types[0];
  const struct setup s = setup ();
  for (int autodispose = 0; autodispose <= 1; autodispose++)
  {
    char *topic_name = autodispose ? "autodispose" : "unregister";
    dds_qos_t *qos = test_create_qos ();
    dds_qset_writer_data_lifecycle (qos, autodispose);
    const dds_entity_t wr1 = create_writer_qos (s.app1, type, topic_name, qos);
    const dds_entity_t wr2 = create_writer_qos (s.app1, type, topic_name, qos);
    dds_delete_qos (qos);
    const dds_entity_t rd = test_create_reader (s.app2, type, topic_name, NULL);
    struct dds__router_edge *e = create_edge (s.router1, s.router2, topic_name, true, 1000, DDS__ROUTER_OVERFLOW_DROP_OLDEST);
    start (e);
    test_wait_matched (wr1, 1);
    test_wait_matched (wr2, 1);
    test_wait_matched (rd, 2);
    apply (type, dds_write, wr1, 1, 10);
    apply (type, dds_write, wr1, 2, 10);
    test_expect (rd, type, "1=10 2=10");
    apply (type, dds_write, wr2, 1, 20);
    test_expect (rd, type, "1=20");
    delete (wr1);
    test_wait_matched (rd, 1);
    test_expect (rd, type, autodispose ? "2!" : "2?");
    CU_ASSERT_EQ_FATAL (get_stats (e).mirrors, 1);
    delete (wr2);
    test_expect (rd, type, autodispose ? "1!" : "1?");
    CU_ASSERT_EQ_FATAL (get_stats (e).mirrors, 0);
    wait_bridges (e, 0);
    dds__router_edge_free (e);
  }
}

/* A writer that is gone by the time its data is forwarded: the data arrives, followed by losing the
   writer. This includes the case where the router never knew the writer while it existed. */
CU_Test (router_edge, writer_deleted_before_forwarding, .fini = test_fini, .timeout = 60)
{
  const struct test_type *type = &test_types[0];
  const struct setup s = setup ();
  struct dds__router_edge *e = create_edge (s.router1, s.router2, NULL, true, 1000, DDS__ROUTER_OVERFLOW_DROP_OLDEST);
  /* there has to be a bridge for receiving anything while stopped */
  (void) test_create_writer (s.app1, type, "topic", "other");
  start (e);
  wait_mirrors (e, 1);
  dds__router_edge_stop (e);
  const dds_entity_t rd = test_create_reader (s.app2, type, "topic", "p");
  const dds_entity_t rd_default = test_create_reader (s.app2, type, "topic", NULL);
  wait_discovered (s.router2, "topic", 2);
  for (int32_t i = 1; i <= 3; i++)
  {
    /* first two while stopped, last one while running */
    const dds_entity_t wr = test_create_writer (s.app1, type, "topic", "p");
    test_wait_matched (wr, 1);
    apply (type, dds_write, wr, (uint32_t) i, i);
    delete (wr);
    wait_edge_received (e, (uint64_t) i);
    if (i >= 2)
    {
      if (i == 2)
        start (e);
      test_wait_writer_lost (rd, (uint32_t) i, 0);
      test_expect (rd, type, (i == 2) ? "1=1? 2=2?" : "3=3?");
    }
  }
  /* correct partition even though the writer didn't exist anymore */
  test_expect (rd_default, type, "");
  const struct dds__router_bridge_stats stats = get_stats (e);
  CU_ASSERT_EQ_FATAL (stats.forwarded, 3);
  CU_ASSERT_EQ_FATAL (stats.no_mirror, 0);
  dds__router_edge_free (e);
}

/* The mirror is alive for as long as the source writer is, for which it isn't necessary to write
   data. If the source writer continues after having been considered dead so does the mirror. */
CU_Test (router_edge, liveliness, .fini = test_fini, .timeout = 60)
{
  const struct test_type *type = &test_types[0];
  const struct setup s = setup ();
  dds_qos_t *qos = test_create_qos ();
  dds_qset_liveliness (qos, DDS_LIVELINESS_MANUAL_BY_TOPIC, DDS_MSECS (600));
  const dds_entity_t wr = create_writer_qos (s.app1, type, "topic", qos);
  dds_delete_qos (qos);
  const dds_entity_t rd = test_create_reader (s.app2, type, "topic", NULL);
  struct dds__router_edge *e = create_edge (s.router1, s.router2, NULL, true, 1000, DDS__ROUTER_OVERFLOW_DROP_OLDEST);
  start (e);
  test_wait_matched (wr, 1);
  test_wait_matched (rd, 1);
  dds_return_t rc = dds_assert_liveliness (wr);
  CU_ASSERT_EQ_FATAL (rc, 0);
  apply (type, dds_write, wr, 1, 10);
  for (int i = 0; i < 15; i++)
  {
    dds_sleepfor (DDS_MSECS (100));
    rc = dds_assert_liveliness (wr);
    CU_ASSERT_EQ_FATAL (rc, 0);
  }
  test_expect (rd, type, "1=10");
  wait_mirrors (e, 0);
  test_expect (rd, type, "1?");
  dds_sleepfor (DDS_MSECS (500));
  CU_ASSERT_EQ_FATAL (get_stats (e).mirrors, 0);

  apply (type, dds_write, wr, 1, 11);
  test_wait_writer_lost (rd, 2, 0);
  test_expect (rd, type, "1=11?");
  CU_ASSERT_EQ_FATAL (get_stats (e).mirrors, 0);
  delete (wr);
  dds__router_edge_free (e);
}

/* Without key hashes the instances can only be identified if the type is known. If it isn't, that
   only matters for transient-local writers, and that data isn't forwarded. */
CU_Test (router_edge, no_identity, .fini = test_fini, .timeout = 60)
{
  static const struct {
    size_t type;
    bool transient_local, register_type;
    dds_duration_t type_timeout;
    bool forwarded;
  } tests[] = {
    { 0, false, false, DDS_SECS (2), true },
    { 0, true, false, DDS_SECS (2), true }, /* gets the type from the source */
    { 2, true, false, DDS_SECS (2), true },
    { 0, true, false, 0, false },           /* doesn't wait for a response */
    { 3, false, false, DDS_SECS (2), true },
    { 3, true, false, DDS_SECS (2), false },
    { 3, true, true, DDS_SECS (2), true },  /* type provided by a plugin */
    { 5, true, true, DDS_SECS (2), true }
  };
  struct dds_router_registry *registry = dds__router_registry_new ();
  for (size_t i = 0; i < test_types_count; i++)
  {
    const dds_return_t rc = dds_router_register_type (registry, test_types[i].desc);
    CU_ASSERT_EQ_FATAL (rc, DDS_RETCODE_OK);
  }
  for (size_t i = 0; i < sizeof (tests) / sizeof (tests[0]); i++)
  {
    /* new ones each time, so that the type isn't already known */
    if (i > 0)
      test_fini ();
    const struct setup s = setup ();
    const struct test_type *type = &test_types[tests[i].type];
    char topic_name[16];
    (void) snprintf (topic_name, sizeof (topic_name), "topic_%d", (int) i);
    dds_qos_t *qos = dds_create_qos ();
    dds_qset_reliability (qos, DDS_RELIABILITY_RELIABLE, DDS_SECS (10));
    dds_qset_durability (qos, tests[i].transient_local ? DDS_DURABILITY_TRANSIENT_LOCAL : DDS_DURABILITY_VOLATILE);
    dds_qset_history (qos, DDS_HISTORY_KEEP_ALL, 0);
    const dds_entity_t wr = create_writer_qos (s.app1, type, topic_name, qos);
    const dds_entity_t rd = dds_create_reader (s.app2, dds_create_topic (s.app2, type->desc, topic_name, NULL, NULL), qos, NULL);
    CU_ASSERT_GT_FATAL (rd, 0);
    struct dds__router_edge *e = create_edge_types (s.router1, s.router2, topic_name, false, 1000, DDS__ROUTER_OVERFLOW_DROP_OLDEST, tests[i].register_type ? registry : NULL, tests[i].type_timeout);
    dds_delete_qos (qos);
    wait_discovered (s.router2, topic_name, 1);
    start (e);
    test_wait_matched (wr, 1);
    test_wait_matched (rd, 1);
    apply (type, dds_write, wr, 1, 1);
    apply (type, dds_write, wr, 2, 1);
    apply (type, dds_write, wr, 1, 2);
    apply (type, dds_dispose, wr, 2, 0);
    wait_edge_received (e, 4);
    test_expect (rd, type, tests[i].forwarded ? "1=1 1=2 2=1!" : "");
    const struct dds__router_bridge_stats stats = get_stats (e);
    CU_ASSERT_EQ_FATAL (stats.no_identity, tests[i].forwarded ? 0 : 4);
    CU_ASSERT_EQ_FATAL (stats.forwarded, tests[i].forwarded ? 4 : 0);
    dds__router_edge_free (e);
  }
  dds__router_registry_free (registry);
}

static bool stats_waiting (void *varg)
{
  const struct stats_arg *arg = varg;
  struct dds__router_edge_stats stats;
  dds__router_edge_get_stats (arg->e, &stats);
  return stats.waiting == arg->received && stats.bridges == arg->bridges;
}

static void wait_waiting (struct dds__router_edge *e, uint32_t waiting, uint32_t bridges)
{
  struct stats_arg arg = { .e = e, .received = waiting, .bridges = bridges };
  const bool ok = test_wait_until (stats_waiting, &arg, TEST_TIMEOUT);
  CU_ASSERT_FATAL (ok);
}

/* If a transform needs the type there is only a bridge if it is known. Else this is remembered for as
   long as there are source writers. */
CU_Test (router_edge, waiting_for_type, .fini = test_fini, .timeout = 60)
{
  static const dds_router_transform_ops_t ops = { .flags = DDS_ROUTER_NEEDS_TYPE };
  const struct dds__router_domain_info domain = { .name = "test", .id = 0 };
  const struct setup s = setup ();
  struct dds_router_registry *registry = dds__router_registry_new ();
  struct dds_router_params *component = dds__router_params_new ("Test", "test", 1);
  struct dds__router_pipeline *pipeline;
  dds_return_t rc = dds_router_register_transform (registry, "Test", &ops, sizeof (ops));
  CU_ASSERT_EQ_FATAL (rc, DDS_RETCODE_OK);
  rc = dds__router_pipeline_new (&pipeline, registry, 1, &component, &domain, &domain);
  CU_ASSERT_EQ_FATAL (rc, DDS_RETCODE_OK);
  const struct dds__router_edge_config config = {
    .name = "test", .source = s.router1, .target = s.router2, .accept_topic = accept_topic,
    .pipeline = pipeline, .registry = registry, .type_timeout = 0, /* doesn't matter if it is needed */
    .max_samples = 1000, .overflow = DDS__ROUTER_OVERFLOW_DROP_OLDEST
  };
  struct dds__router_edge *e;
  rc = dds__router_edge_new (&e, &config);
  CU_ASSERT_EQ_FATAL (rc, DDS_RETCODE_OK);
  start (e);

  const dds_entity_t wr1 = test_create_writer (s.app1, &test_types[3], "topic", NULL);
  wait_waiting (e, 1, 0);
  const dds_entity_t wr2 = test_create_writer (s.app1, &test_types[3], "topic", NULL);
  const dds_entity_t wr3 = test_create_writer (s.app1, &test_types[4], "topic", NULL);
  wait_waiting (e, 2, 0);
  const dds_entity_t wr4 = test_create_writer (s.app1, &test_types[0], "topic", NULL);
  wait_waiting (e, 2, 1);
  delete (wr1);
  delete (wr3);
  wait_waiting (e, 1, 1);
  delete (wr2);
  wait_waiting (e, 0, 1);
  delete (wr4);
  wait_waiting (e, 0, 0);
  /* stopping while there still is one */
  (void) test_create_writer (s.app1, &test_types[3], "topic", NULL);
  wait_waiting (e, 1, 0);
  dds__router_edge_free (e);
  dds__router_pipeline_free (pipeline);
  dds__router_params_free (component);
  dds__router_registry_free (registry);
}

#define BLOB_SIZE 10000u

static void write_blobs (dds_entity_t wr, int32_t first, int32_t end)
{
  RouterTest_Blob blob = { .id = 1, .data = { ._length = BLOB_SIZE, ._maximum = BLOB_SIZE, ._buffer = ddsrt_calloc (1, BLOB_SIZE) } };
  for (int32_t i = first; i < end; i++)
  {
    memcpy (blob.data._buffer, &i, sizeof (i));
    const dds_return_t rc = dds_write (wr, &blob);
    CU_ASSERT_EQ_FATAL (rc, 0);
  }
  ddsrt_free (blob.data._buffer);
}

struct take_blobs_arg {
  dds_entity_t rd;
  int32_t last;
  int32_t until;
  uint32_t n;
};

/* Takes blobs, checking that they are in order without duplicates */
static bool take_blobs (void *varg)
{
  struct take_blobs_arg *arg = varg;
  void *sample = NULL;
  dds_sample_info_t si;
  dds_return_t n;
  while ((n = dds_take (arg->rd, &sample, &si, 1, 1)) > 0)
  {
    int32_t value;
    CU_ASSERT_FATAL (si.valid_data);
    memcpy (&value, ((const RouterTest_Blob *) sample)->data._buffer, sizeof (value));
    CU_ASSERT_GT_FATAL (value, arg->last);
    arg->last = value;
    arg->n++;
    (void) dds_return_loan (arg->rd, &sample, n);
  }
  CU_ASSERT_EQ_FATAL (n, 0);
  return arg->last == arg->until;
}

/* One target domain not accepting any data doesn't affect the other one. For the blocked one data is
   discarded according to its configuration, the remainder arrives once it accepts data again. */
static void blocked_target (enum dds__router_overflow overflow)
{
#define N_BLOBS 40
#define MAX_SAMPLES 5
  const dds_topic_descriptor_t *desc = &RouterTest_Blob_desc;
  const dds_entity_t app1 = test_create_participant (1), router1 = test_create_participant (1);
  dds_entity_t app[2], router[2], rd[2];
  struct dds__router_edge *e[2];
  dds_qos_t *qos = test_create_qos ();
  const dds_entity_t wr = dds_create_writer (app1, dds_create_topic (app1, desc, "blob", NULL, NULL), qos, NULL);
  CU_ASSERT_GT_FATAL (wr, 0);
  for (uint32_t i = 0; i < 2; i++)
  {
    app[i] = test_create_participant (2 + i);
    router[i] = test_create_participant (2 + i);
    rd[i] = dds_create_reader (app[i], dds_create_topic (app[i], desc, "blob", NULL, NULL), qos, NULL);
    CU_ASSERT_GT_FATAL (rd[i], 0);
    wait_discovered (router[i], "blob", 1);
    e[i] = create_edge (router1, router[i], NULL, true, i ? MAX_SAMPLES : 1000, overflow);
    start (e[i]);
  }
  dds_delete_qos (qos);
  test_wait_matched (wr, 2);
  struct take_blobs_arg arg[2];
  for (uint32_t i = 0; i < 2; i++)
  {
    test_wait_matched (rd[i], 1);
    arg[i] = (struct take_blobs_arg) { .rd = rd[i], .last = -1, .until = 0, .n = 0 };
  }
  write_blobs (wr, 0, 1);
  for (uint32_t i = 0; i < 2; i++)
    CU_ASSERT_FATAL (test_wait_until (take_blobs, &arg[i], TEST_TIMEOUT));

  dds_return_t rc = dds_domain_set_deafmute (app[1], true, true, DDS_INFINITY);
  CU_ASSERT_EQ_FATAL (rc, 0);
  write_blobs (wr, 1, N_BLOBS);
  arg[0].until = N_BLOBS - 1;
  CU_ASSERT_FATAL (test_wait_until (take_blobs, &arg[0], TEST_TIMEOUT));
  CU_ASSERT_EQ_FATAL (arg[0].n, N_BLOBS);

  /* all but the one that it is trying to write are accounted for */
  wait_edge_received (e[1], N_BLOBS);
  const struct dds__router_bridge_stats stats = get_stats (e[1]);
  CU_ASSERT_EQ_FATAL (stats.input.samples, MAX_SAMPLES);
  CU_ASSERT_GT_FATAL (stats.input.dropped, 0);
  CU_ASSERT_EQ_FATAL (stats.forwarded + 1 + stats.input.samples + stats.input.dropped, N_BLOBS);
  CU_ASSERT_EQ_FATAL (get_stats (e[0]).input.dropped, 0);

  rc = dds_domain_set_deafmute (app[1], false, false, DDS_INFINITY);
  CU_ASSERT_EQ_FATAL (rc, 0);
  const uint64_t remaining = stats.forwarded + 1 + MAX_SAMPLES;
  arg[1].until = (overflow == DDS__ROUTER_OVERFLOW_DROP_OLDEST) ? N_BLOBS - 1 : (int32_t) remaining - 1;
  CU_ASSERT_FATAL (test_wait_until (take_blobs, &arg[1], TEST_TIMEOUT));
  CU_ASSERT_EQ_FATAL (arg[1].n, remaining);
  for (uint32_t i = 0; i < 2; i++)
  {
    CU_ASSERT_EQ_FATAL (get_stats (e[i]).write_failed, 0);
    dds__router_edge_free (e[i]);
  }
#undef MAX_SAMPLES
#undef N_BLOBS
}

CU_Test (router_edge, blocked_target_drop_oldest, .fini = test_fini, .timeout = 60)
{
  blocked_target (DDS__ROUTER_OVERFLOW_DROP_OLDEST);
}

CU_Test (router_edge, blocked_target_drop_newest, .fini = test_fini, .timeout = 60)
{
  blocked_target (DDS__ROUTER_OVERFLOW_DROP_NEWEST);
}

/* Forwards 3 to 4 and 5, and these two to 9. What originates in 3 doesn't continue to 9: that would
   need an edge of its own. */
CU_Test (router_edge, many_to_many, .fini = test_fini, .timeout = 60)
{
  static const uint32_t domains[] = { 3, 4, 5, 9 };
  static const uint32_t edges[][2] = { { 0, 1 }, { 0, 2 }, { 1, 3 }, { 2, 3 } };
  const struct test_type *type = &test_types[0];
  dds_entity_t app[4], router[4], wr[4], rd[4];
  struct dds__router_edge *e[4];
  for (uint32_t i = 0; i < 4; i++)
  {
    app[i] = test_create_participant (domains[i]);
    router[i] = test_create_participant (domains[i]);
    wr[i] = test_create_writer (app[i], type, "topic", NULL);
    rd[i] = test_create_reader (test_create_participant (domains[i]), type, "topic", NULL);
  }
  for (uint32_t i = 0; i < 4; i++)
    wait_discovered (router[i], "topic", 1);
  for (uint32_t i = 0; i < 4; i++)
    start (e[i] = create_edge (router[edges[i][0]], router[edges[i][1]], NULL, true, 1000, DDS__ROUTER_OVERFLOW_DROP_OLDEST));
  /* application, and the mirrors for each writer in the source domains */
  test_wait_matched (rd[0], 1);
  test_wait_matched (rd[1], 2);
  test_wait_matched (rd[2], 2);
  test_wait_matched (rd[3], 3);

  apply (type, dds_write, wr[0], 1, 3);
  test_expect (rd[0], type, "1=3");
  test_expect (rd[1], type, "1=3");
  test_expect (rd[2], type, "1=3");
  test_expect (rd[3], type, "");

  /* the same instance from two sources */
  apply (type, dds_write, wr[1], 1, 4);
  test_expect (rd[3], type, "1=4");
  apply (type, dds_write, wr[2], 1, 5);
  test_expect (rd[3], type, "1=5");
  delete (wr[1]);
  test_wait_matched (rd[3], 2);
  test_expect (rd[3], type, "");
  delete (wr[2]);
  test_expect (rd[3], type, "1?");
  for (uint32_t i = 0; i < 4; i++)
    dds__router_edge_free (e[i]);
}

/* Topics come and go while running. Only the accepted ones are forwarded, and those of the router
   itself don't count. */
CU_Test (router_edge, discovery, .fini = test_fini, .timeout = 60)
{
  const struct test_type *type = &test_types[0];
  const struct setup s = setup ();
  struct dds__router_edge *all = create_edge (s.router1, s.router2, NULL, true, 1000, DDS__ROUTER_OVERFLOW_DROP_OLDEST);
  struct dds__router_edge *reverse = create_edge (s.router2, s.router1, NULL, true, 1000, DDS__ROUTER_OVERFLOW_DROP_OLDEST);
  const dds_entity_t router3 = test_create_participant (3);
  struct dds__router_edge *one = create_edge (s.router1, router3, "topic_1", true, 1000, DDS__ROUTER_OVERFLOW_DROP_OLDEST);
  start (all);
  start (reverse);
  start (one);
  for (int round = 1; round <= 2; round++)
  {
#define N_TOPICS 5
    dds_entity_t wr[N_TOPICS], rd[N_TOPICS];
    for (int32_t i = 0; i < N_TOPICS; i++)
    {
      char name[16];
      (void) snprintf (name, sizeof (name), "topic_%d", (int) i);
      wr[i] = test_create_writer (s.app1, type, name, NULL);
      rd[i] = test_create_reader (s.app2, type, name, NULL);
    }
    for (int32_t i = 0; i < N_TOPICS; i++)
    {
      char expected[16];
      (void) snprintf (expected, sizeof (expected), "1=%d", (int) i);
      test_wait_matched (rd[i], 1);
      apply (type, dds_write, wr[i], 1, i);
      test_expect (rd[i], type, expected);
    }
    wait_bridges (one, 1);
    CU_ASSERT_EQ_FATAL (count_bridges (all), N_TOPICS);
    CU_ASSERT_EQ_FATAL (count_bridges (reverse), 0);
    for (int32_t i = 0; i < N_TOPICS; i++)
    {
      delete (wr[i]);
      test_expect (rd[i], type, "1?");
      delete (rd[i]);
    }
    wait_bridges (all, 0);
    wait_bridges (one, 0);
    /* totals include the bridges that are gone */
    CU_ASSERT_EQ_FATAL (get_stats (all).forwarded, (uint64_t) round * N_TOPICS);
    CU_ASSERT_EQ_FATAL (get_stats (all).mirrors, 0);
#undef N_TOPICS
  }
  dds__router_edge_free (all);
  dds__router_edge_free (reverse);
  dds__router_edge_free (one);
}

/* A topic that appears while the edge is busy with setting up another one isn't missed. Any later
   one would cause it to be noticed after all, so there must be none. The delay varies because it is
   a matter of timing. */
CU_Test (router_edge, topic_while_busy, .fini = test_fini, .timeout = 60)
{
  const struct test_type *type = &test_types[0];
  const struct setup s = setup ();
  struct dds__router_edge *e = create_edge (s.router1, s.router2, NULL, true, 1000, DDS__ROUTER_OVERFLOW_DROP_OLDEST);
  start (e);
  for (uint32_t i = 0; i < 100; i++)
  {
    char name[2][16];
    dds_entity_t tp[2];
    for (uint32_t j = 0; j < 2; j++)
    {
      (void) snprintf (name[j], sizeof (name[j]), "topic_%u_%u", i, j);
      tp[j] = dds_create_topic (s.app1, type->desc, name[j], NULL, NULL);
      CU_ASSERT_GT_FATAL (tp[j], 0);
    }
    for (uint32_t j = 0; j < 2; j++)
    {
      const dds_entity_t wr = dds_create_writer (s.app1, tp[j], NULL, NULL);
      CU_ASSERT_GT_FATAL (wr, 0);
      if (j == 0)
        dds_sleepfor (DDS_USECS (10) * (i % 50));
    }
    wait_mirrors (e, 2 * (i + 1));
  }
  dds__router_edge_free (e);
}

/* Writers of the same topic that need different readers. These readers can match writers of another
   group, but no data may arrive twice. */
CU_Test (router_edge, writer_groups, .fini = test_fini, .timeout = 60)
{
  static const struct { bool reliable, transient_local, exclusive; } groups[] = {
    { true, true, false }, { true, false, false }, { false, false, false }, { true, true, true }
  };
#define N_GROUPS (sizeof (groups) / sizeof (groups[0]))
  const struct test_type *type = &test_types[0];
  const struct setup s = setup ();
  struct dds__router_edge *e = create_edge (s.router1, s.router2, NULL, true, 1000, DDS__ROUTER_OVERFLOW_DROP_OLDEST);
  start (e);
  dds_entity_t rd[2], wr[N_GROUPS];
  for (int exclusive = 0; exclusive <= 1; exclusive++)
  {
    dds_qos_t *qos = dds_create_qos ();
    dds_qset_history (qos, DDS_HISTORY_KEEP_ALL, 0);
    dds_qset_ownership (qos, exclusive ? DDS_OWNERSHIP_EXCLUSIVE : DDS_OWNERSHIP_SHARED);
    rd[exclusive] = dds_create_reader (s.app2, dds_create_topic (s.app2, type->desc, "topic", NULL, NULL), qos, NULL);
    CU_ASSERT_GT_FATAL (rd[exclusive], 0);
    dds_delete_qos (qos);
  }
  wait_discovered (s.router2, "topic", 2);
  for (size_t i = 0; i < N_GROUPS; i++)
  {
    dds_qos_t *qos = test_create_qos ();
    dds_qset_reliability (qos, groups[i].reliable ? DDS_RELIABILITY_RELIABLE : DDS_RELIABILITY_BEST_EFFORT, DDS_SECS (10));
    dds_qset_durability (qos, groups[i].transient_local ? DDS_DURABILITY_TRANSIENT_LOCAL : DDS_DURABILITY_VOLATILE);
    dds_qset_ownership (qos, groups[i].exclusive ? DDS_OWNERSHIP_EXCLUSIVE : DDS_OWNERSHIP_SHARED);
    wr[i] = create_writer_qos (s.app1, type, "topic", qos);
    dds_delete_qos (qos);
  }
  test_wait_matched (rd[0], 3);
  test_wait_matched (rd[1], 1);
  wait_mirrors (e, N_GROUPS);
  CU_ASSERT_EQ_FATAL (count_bridges (e), N_GROUPS);
  /* the number of readers that match, regardless of the bridge being the right one */
  test_wait_matched (wr[0], 3);
  test_wait_matched (wr[1], 2);
  test_wait_matched (wr[2], 1);
  test_wait_matched (wr[3], 1);

  for (size_t i = 0; i < N_GROUPS; i++)
  {
    char expected[16];
    (void) snprintf (expected, sizeof (expected), "%d=1", (int) i);
    apply (type, dds_write, wr[i], (uint32_t) i, 1);
    test_expect (rd[groups[i].exclusive], type, expected);
  }
  /* Whether readers of other groups receive the data as well isn't always certain, but some do */
  const struct dds__router_bridge_stats stats = get_stats (e);
  CU_ASSERT_EQ_FATAL (stats.forwarded, N_GROUPS);
  CU_ASSERT_GT_FATAL (stats.ignored, 0);
  CU_ASSERT_EQ_FATAL (stats.forwarded + stats.ignored, stats.input.received);
  dds__router_edge_free (e);
#undef N_GROUPS
}
