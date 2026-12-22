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

#include "dds__router_bridge.h"
#include "events.h"
#include "test_common.h"

static struct dds__router_bridge *create_bridge (dds_entity_t source, dds_entity_t target, const char *topic_name, const struct test_type *type, bool request_keyhash, const dds_qos_t *reader_qos)
{
  dds_qos_t *qos = reader_qos ? NULL : test_create_qos ();
  const struct dds__router_bridge_config config = {
    .source = source,
    .target = target,
    .topic_name = topic_name,
    .type_name = type->desc->m_typename,
    .has_key = type->has_key,
    .desc = NULL,
    .no_keyhash = !request_keyhash,
    .reader_qos = reader_qos ? reader_qos : qos,
    .max_samples = 1000,
    .overflow = DDS__ROUTER_OVERFLOW_DROP_OLDEST
  };
  struct dds__router_bridge *b;
  const dds_return_t rc = dds__router_bridge_new (&b, &config);
  CU_ASSERT_EQ_FATAL (rc, DDS_RETCODE_OK);
  dds_delete_qos (qos);
  return b;
}

static void start (struct dds__router_bridge *b)
{
  const dds_return_t rc = dds__router_bridge_start (b);
  CU_ASSERT_EQ_FATAL (rc, DDS_RETCODE_OK);
}

static struct dds__router_bridge_stats get_stats (struct dds__router_bridge *b)
{
  struct dds__router_bridge_stats stats;
  dds__router_bridge_get_stats (b, &stats);
  return stats;
}

struct stats_arg {
  struct dds__router_bridge *b;
  uint64_t received;
  uint32_t mirrors;
};

static bool stats_received (void *varg)
{
  const struct stats_arg *arg = varg;
  return get_stats (arg->b).input.received >= arg->received;
}

static bool stats_mirrors (void *varg)
{
  const struct stats_arg *arg = varg;
  return get_stats (arg->b).mirrors == arg->mirrors;
}

static void wait_bridge_received (struct dds__router_bridge *b, uint64_t n)
{
  struct stats_arg arg = { .b = b, .received = n };
  const bool ok = test_wait_until (stats_received, &arg, TEST_TIMEOUT);
  CU_ASSERT_FATAL (ok);
}

static void wait_mirrors (struct dds__router_bridge *b, uint32_t n)
{
  struct stats_arg arg = { .b = b, .mirrors = n };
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
CU_Test (router_bridge, lifecycle, .fini = test_fini, .timeout = 60)
{
  const struct setup s = setup ();
  for (size_t i = 0; i < test_types_count; i++)
  {
    const struct test_type *type = &test_types[i];
    const dds_entity_t wr = test_create_writer (s.app1, type, type->name, NULL);
    const dds_entity_t rd = test_create_reader (s.app2, type, type->name, NULL);
    const struct cache_reader cr = create_cache_reader (s.app2, type->name, type, false, true, 100, DDS__ROUTER_OVERFLOW_DROP_OLDEST);
    struct dds__router_bridge *b = create_bridge (s.router1, s.router2, type->name, type, true, NULL);
    test_wait_matched (wr, 1);

    const dds_time_t t0 = next_timestamp = dds_time ();
    apply (type, write_ts, wr, 1, 10);
    apply (type, dispose_ts, wr, 1, 0);
    apply (type, write_ts, wr, 1, 11);
    apply (type, writedispose_ts, wr, 1, 12);
    apply (type, write_ts, wr, 1, 13);
    apply (type, unregister_ts, wr, 1, 0);
    wait_bridge_received (b, 6);
    CU_ASSERT_EQ_FATAL (get_stats (b).forwarded, 0);
    wait_discovered (s.router2, type->name, 2);
    start (b);

    struct dds__router_event events[MAX_EVENTS];
    const uint32_t n = take_n (cr.rhc, events, 6);
    CU_ASSERT_EQ_FATAL (n, 6);
    for (uint32_t j = 0; j < n; j++)
      CU_ASSERT_EQ_FATAL (events[j].serdata->timestamp.v, t0 + j);
    check_events (events, n, rd, type, type->has_key ? "1=10 1! 1=11 1=12! 1=13 1?" : "0=10 0! 0=11 0=12! 0=13 0?");
    /* 10, 11 and 12 are of earlier generations of the instance */
    test_expect (rd, type, type->has_key ? "1=10? 1=11? 1=12? 1=13?" : "0=10? 0=11? 0=12? 0=13?");
    const struct dds__router_bridge_stats stats = get_stats (b);
    CU_ASSERT_EQ_FATAL (stats.forwarded, 6);
    CU_ASSERT_EQ_FATAL (stats.no_mirror + stats.no_identity + stats.no_payload + stats.write_failed, 0);
    dds__router_bridge_free (b);
  }
}

/* The state of the instances is correct for current and future readers in the target domain, also
   if the source writer only keeps the latest sample */
CU_Test (router_bridge, instances, .fini = test_fini, .timeout = 60)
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
    struct dds__router_bridge *b = create_bridge (s.router1, s.router2, type->name, type, true, NULL);
    start (b);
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
    dds__router_bridge_free (b);
  }
}

/* The mirror has the QoS of the source writer */
CU_Test (router_bridge, writer_qos, .fini = test_fini, .timeout = 30)
{
  const struct test_type *type = &test_types[0];
  const struct setup s = setup ();
  dds_qos_t *any = test_create_qos ();
  dds_qset_partition1 (any, "*");
  dds_qset_ownership (any, DDS_OWNERSHIP_EXCLUSIVE);
  struct dds__router_bridge *b = create_bridge (s.router1, s.router2, "topic", type, true, any);
  start (b);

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
  CU_ASSERT_EQ_FATAL (get_stats (b).input.received, 0);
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
  dds__router_bridge_free (b);
}

/* With a bridge between each pair of domains each sample arrives exactly once in each domain, and
   nothing continues to circulate */
CU_Test (router_bridge, no_feedback, .fini = test_fini, .timeout = 30)
{
#define N_DOMAINS 3
  const struct test_type *type = &test_types[0];
  dds_entity_t router[N_DOMAINS], wr[N_DOMAINS], rd[N_DOMAINS];
  struct dds__router_bridge *b[N_DOMAINS][N_DOMAINS];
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
        start (b[i][j] = create_bridge (router[i], router[j], "topic", type, true, NULL));
  for (uint32_t i = 0; i < N_DOMAINS; i++)
  {
    test_wait_matched (wr[i], N_DOMAINS); /* application and two bridges */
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
      const struct dds__router_bridge_stats stats = get_stats (b[i][j]);
      CU_ASSERT_EQ_FATAL (stats.input.received, 1);
      CU_ASSERT_EQ_FATAL (stats.forwarded, 1);
      CU_ASSERT_EQ_FATAL (stats.mirrors, 1);
      dds__router_bridge_free (b[i][j]);
    }
  }
#undef N_DOMAINS
}

/* Deleting a source writer has the effect it would have without a router, taking into account
   whether it disposes its instances and that others can have written the instance as well */
CU_Test (router_bridge, writer_deleted, .fini = test_fini, .timeout = 60)
{
  const struct test_type *type = &test_types[0];
  const struct setup s = setup ();
  for (int autodispose = 0; autodispose <= 1; autodispose++)
  {
    const char *topic_name = autodispose ? "autodispose" : "unregister";
    dds_qos_t *qos = test_create_qos ();
    dds_qset_writer_data_lifecycle (qos, autodispose);
    const dds_entity_t wr1 = create_writer_qos (s.app1, type, topic_name, qos);
    const dds_entity_t wr2 = create_writer_qos (s.app1, type, topic_name, qos);
    dds_delete_qos (qos);
    const dds_entity_t rd = test_create_reader (s.app2, type, topic_name, NULL);
    struct dds__router_bridge *b = create_bridge (s.router1, s.router2, topic_name, type, true, NULL);
    start (b);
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
    CU_ASSERT_EQ_FATAL (get_stats (b).mirrors, 1);
    delete (wr2);
    test_expect (rd, type, autodispose ? "1!" : "1?");
    CU_ASSERT_EQ_FATAL (get_stats (b).mirrors, 0);
    dds__router_bridge_free (b);
  }
}

/* A writer that is gone by the time its data is forwarded: the data arrives, followed by losing the
   writer. This includes the case where the router never knew the writer while it existed. */
CU_Test (router_bridge, writer_deleted_before_forwarding, .fini = test_fini, .timeout = 60)
{
  const struct test_type *type = &test_types[0];
  const struct setup s = setup ();
  dds_qos_t *any = test_create_qos ();
  dds_qset_partition1 (any, "*");
  struct dds__router_bridge *b = create_bridge (s.router1, s.router2, "topic", type, true, any);
  dds_delete_qos (any);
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
    wait_bridge_received (b, (uint64_t) i);
    if (i >= 2)
    {
      if (i == 2)
        start (b);
      wait_writer_lost (rd, (uint32_t) i, 0);
      test_expect (rd, type, (i == 2) ? "1=1? 2=2?" : "3=3?");
    }
  }
  /* correct partition even though the writer didn't exist anymore */
  test_expect (rd_default, type, "");
  const struct dds__router_bridge_stats stats = get_stats (b);
  CU_ASSERT_EQ_FATAL (stats.forwarded, 3);
  CU_ASSERT_EQ_FATAL (stats.no_mirror, 0);
  dds__router_bridge_free (b);
}

/* The mirror is alive for as long as the source writer is, for which it isn't necessary to write
   data. If the source writer continues after having been considered dead so does the mirror. */
CU_Test (router_bridge, liveliness, .fini = test_fini, .timeout = 60)
{
  const struct test_type *type = &test_types[0];
  const struct setup s = setup ();
  dds_qos_t *qos = test_create_qos ();
  dds_qset_liveliness (qos, DDS_LIVELINESS_MANUAL_BY_TOPIC, DDS_MSECS (600));
  const dds_entity_t wr = create_writer_qos (s.app1, type, "topic", qos);
  dds_delete_qos (qos);
  const dds_entity_t rd = test_create_reader (s.app2, type, "topic", NULL);
  struct dds__router_bridge *b = create_bridge (s.router1, s.router2, "topic", type, true, NULL);
  start (b);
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
  wait_mirrors (b, 0);
  test_expect (rd, type, "1?");
  dds_sleepfor (DDS_MSECS (500));
  CU_ASSERT_EQ_FATAL (get_stats (b).mirrors, 0);

  apply (type, dds_write, wr, 1, 11);
  wait_mirrors (b, 1);
  wait_mirrors (b, 0);
  test_expect (rd, type, "1=11?");
  delete (wr);
  dds__router_bridge_free (b);
}

/* Without any way of telling instances apart only a volatile writer can be mirrored */
CU_Test (router_bridge, no_identity, .fini = test_fini, .timeout = 60)
{
  const struct setup s = setup ();
  const struct test_type *type = &test_types[0];
  for (int transient_local = 0; transient_local <= 1; transient_local++)
  {
    const char *topic_name = transient_local ? "transient_local" : "volatile";
    dds_qos_t *qos = dds_create_qos ();
    dds_qset_reliability (qos, DDS_RELIABILITY_RELIABLE, DDS_SECS (10));
    dds_qset_durability (qos, transient_local ? DDS_DURABILITY_TRANSIENT_LOCAL : DDS_DURABILITY_VOLATILE);
    dds_qset_history (qos, DDS_HISTORY_KEEP_ALL, 0);
    const dds_entity_t wr = create_writer_qos (s.app1, type, topic_name, qos);
    const dds_entity_t rd = dds_create_reader (s.app2, dds_create_topic (s.app2, type->desc, topic_name, NULL, NULL), qos, NULL);
    CU_ASSERT_GT_FATAL (rd, 0);
    struct dds__router_bridge *b = create_bridge (s.router1, s.router2, topic_name, type, false, qos);
    dds_delete_qos (qos);
    wait_discovered (s.router2, topic_name, 1);
    start (b);
    test_wait_matched (wr, 1);
    test_wait_matched (rd, 1);
    apply (type, dds_write, wr, 1, 1);
    apply (type, dds_write, wr, 2, 1);
    apply (type, dds_write, wr, 1, 2);
    apply (type, dds_dispose, wr, 2, 0);
    wait_bridge_received (b, 4);
    test_expect (rd, type, transient_local ? "" : "1=1 1=2 2=1!");
    const struct dds__router_bridge_stats stats = get_stats (b);
    CU_ASSERT_EQ_FATAL (stats.no_identity, transient_local ? 4 : 0);
    CU_ASSERT_EQ_FATAL (stats.forwarded, transient_local ? 0 : 4);
    dds__router_bridge_free (b);
  }
}
