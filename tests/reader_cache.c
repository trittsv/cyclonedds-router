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

#include "dds/ddsi/ddsi_protocol.h"
#include "dds/ddsi/ddsi_serdata.h"
#include "dds/ddsrt/heap.h"
#include "dds/ddsrt/threads.h"

#include "dds__router_reader_cache.h"
#include "dds__router_sertype.h"
#include "test_common.h"

#define MAX_EVENTS 32

struct cache_reader {
  dds_entity_t rd;
  struct dds_rhc *rhc;
};

static struct cache_reader create_cache_reader (dds_entity_t pp, const char *topic_name, const struct test_type *type, bool use_desc, bool request_keyhash, uint32_t max_samples, enum dds__router_overflow overflow)
{
  struct ddsi_sertype *st = dds__router_sertype_new (type->desc->m_typename, type->has_key, use_desc ? type->desc : NULL);
  CU_ASSERT_NEQ_FATAL (st, NULL);
  if (!request_keyhash)
    st->request_keyhash = 0;
  const dds_entity_t tp = dds_create_topic_sertype (pp, topic_name, &st, NULL, NULL, NULL);
  CU_ASSERT_GT_FATAL (tp, 0);
  dds_qos_t *qos = test_create_qos ();
  struct cache_reader cr;
  cr.rhc = dds__router_reader_cache_new (max_samples, overflow);
  cr.rd = dds_create_reader_rhc (pp, tp, qos, NULL, cr.rhc);
  CU_ASSERT_GT_FATAL (cr.rd, 0);
  dds_delete_qos (qos);
  return cr;
}

/* The source timestamps are chosen by the tests, for checking that these are retained */
static dds_time_t next_timestamp;

static dds_return_t write_ts (dds_entity_t wr, const void *data) { return dds_write_ts (wr, data, next_timestamp++); }
static dds_return_t writedispose_ts (dds_entity_t wr, const void *data) { return dds_writedispose_ts (wr, data, next_timestamp++); }
static dds_return_t dispose_ts (dds_entity_t wr, const void *data) { return dds_dispose_ts (wr, data, next_timestamp++); }
static dds_return_t unregister_ts (dds_entity_t wr, const void *data) { return dds_unregister_instance_ts (wr, data, next_timestamp++); }

static void apply (const struct test_type *type, dds_return_t (*operation) (dds_entity_t wr, const void *data), dds_entity_t wr, uint32_t key, int32_t value)
{
  const dds_return_t rc = type->apply (operation, wr, key, value);
  CU_ASSERT_EQ_FATAL (rc, 0);
}

/* Any endpoint for the type can be used for getting a sertype that can interpret the data */
static void decode (dds_entity_t typed_endpoint, const struct test_type *type, const struct ddsi_serdata *sd, uint32_t *key, int32_t *value)
{
  const struct ddsi_sertype *st;
  const dds_return_t rc = dds_get_entity_sertype (typed_endpoint, &st);
  CU_ASSERT_EQ_FATAL (rc, 0);
  ddsrt_iovec_t iov;
  struct ddsi_serdata *ref = ddsi_serdata_to_ser_ref (sd, 0, ddsi_serdata_size (sd), &iov);
  struct ddsi_serdata *typed = ddsi_serdata_from_ser_iov (st, sd->kind, 1, &iov, ddsi_serdata_size (sd));
  ddsi_serdata_to_ser_unref (ref, &iov);
  CU_ASSERT_NEQ_FATAL (typed, NULL);
  void *sample = dds_alloc (type->desc->m_size);
  const bool ok = ddsi_serdata_to_sample (typed, sample, NULL, NULL);
  CU_ASSERT_FATAL (ok);
  type->get (sample, key, value);
  dds_sample_free (sample, type->desc, DDS_FREE_ALL);
  ddsi_serdata_unref (typed);
}

struct wait_arg {
  struct dds_rhc *rhc;
  struct dds__router_event *events;
  uint32_t n;
  uint32_t max;
};

static bool take_events (void *varg)
{
  struct wait_arg *arg = varg;
  arg->n += dds__router_reader_cache_take (arg->rhc, arg->events + arg->n, MAX_EVENTS - arg->n);
  return arg->n >= arg->max;
}

static uint32_t take_n (struct dds_rhc *rhc, struct dds__router_event events[MAX_EVENTS], uint32_t n)
{
  struct wait_arg arg = { .rhc = rhc, .events = events, .n = 0, .max = n };
  (void) test_wait_until (take_events, &arg, TEST_TIMEOUT);
  dds_sleepfor (TEST_SETTLE_TIME);
  (void) take_events (&arg);
  return arg.n;
}

static bool has_received (void *varg)
{
  const struct wait_arg *arg = varg;
  struct dds__router_reader_cache_stats stats;
  dds__router_reader_cache_get_stats (arg->rhc, &stats);
  return stats.received >= arg->n;
}

/* Waits until this many samples have been received since the start, without taking any */
static void wait_received (struct dds_rhc *rhc, uint32_t n)
{
  struct wait_arg arg = { .rhc = rhc, .n = n };
  const bool ok = test_wait_until (has_received, &arg, TEST_TIMEOUT);
  CU_ASSERT_FATAL (ok);
}

/* Checks the events. The format is that of test_expect, except that it gives the operations instead
   of the state: "!" for a dispose, "?" for an unregister and also "-" for losing the writer or "-!"
   if that disposes the instances. */
static void check_events (struct dds__router_event *events, uint32_t n, dds_entity_t typed_endpoint, const struct test_type *type, const char *expected)
{
  char str[1024] = "";
  size_t len = 0;
  for (uint32_t i = 0; i < n; i++)
  {
    const char *sep = i ? " " : "";
    struct ddsi_serdata *sd = events[i].serdata;
    if (sd == NULL)
      len += (size_t) snprintf (str + len, sizeof (str) - len, "%s-%s", sep, events[i].autodispose ? "!" : "");
    else
    {
      uint32_t key;
      int32_t value;
      char valuestr[16] = "";
      decode (typed_endpoint, type, sd, &key, &value);
      if (sd->kind == SDK_DATA)
        (void) snprintf (valuestr, sizeof (valuestr), "=%d", value);
      len += (size_t) snprintf (str + len, sizeof (str) - len, "%s%u%s%s%s", sep, key, valuestr,
        (sd->statusinfo & DDSI_STATUSINFO_DISPOSE) ? "!" : "", (sd->statusinfo & DDSI_STATUSINFO_UNREGISTER) ? "?" : "");
      ddsi_serdata_unref (sd);
    }
    CU_ASSERT_FATAL (len < sizeof (str));
  }
  CU_ASSERT_STREQ_FATAL (str, expected);
}

static void expect_events (const struct cache_reader *cr, dds_entity_t typed_endpoint, const struct test_type *type, uint32_t n, const char *expected)
{
  struct dds__router_event events[MAX_EVENTS];
  n = take_n (cr->rhc, events, n);
  check_events (events, n, typed_endpoint, type, expected);
}

/* All operations on an instance are available afterwards, with their source timestamps */
CU_Test (router_reader_cache, lifecycle, .fini = test_fini, .timeout = 30)
{
  const dds_entity_t app = test_create_participant (1);
  const dds_entity_t router = test_create_participant (1);
  for (size_t i = 0; i < test_types_count; i++)
  {
    const struct test_type *type = &test_types[i];
    const dds_entity_t wr = test_create_writer (app, type, type->name, NULL);
    const struct cache_reader cr = create_cache_reader (router, type->name, type, false, true, 100, DDS__ROUTER_OVERFLOW_DROP_OLDEST);
    test_wait_matched (wr, 1);
    test_wait_matched (cr.rd, 1);

    const dds_time_t t0 = next_timestamp = dds_time ();
    apply (type, write_ts, wr, 1, 10);
    apply (type, dispose_ts, wr, 1, 0);
    apply (type, write_ts, wr, 1, 11);
    apply (type, writedispose_ts, wr, 1, 12);
    apply (type, unregister_ts, wr, 1, 0);
    wait_received (cr.rhc, 5);

    dds_guid_t guid;
    dds_return_t rc = dds_get_guid (wr, &guid);
    CU_ASSERT_EQ_FATAL (rc, 0);
    dds_instance_handle_t pubs[1];
    rc = dds_get_matched_publications (cr.rd, pubs, 1);
    CU_ASSERT_EQ_FATAL (rc, 1);

    struct dds__router_event events[MAX_EVENTS];
    const uint32_t n = take_n (cr.rhc, events, 5);
    CU_ASSERT_EQ_FATAL (n, 5);
    for (uint32_t j = 0; j < n; j++)
    {
      CU_ASSERT_EQ_FATAL (events[j].serdata->timestamp.v, t0 + j);
      CU_ASSERT_EQ_FATAL (events[j].writer_handle, pubs[0]);
      const ddsi_guid_t event_guid = ddsi_hton_guid (events[j].writer_guid);
      CU_ASSERT_EQ_FATAL (memcmp (&event_guid, &guid, sizeof (guid)), 0);
    }
    check_events (events, n, wr, type, type->has_key ? "1=10 1! 1=11 1=12! 1?" : "0=10 0! 0=11 0=12! 0?");
  }
}

/* The cache keeps everything it receives, even if the writer only keeps a single sample for each
   instance and whatever is known about the key. A late joiner gets what the writer still has. */
CU_Test (router_reader_cache, instances, .fini = test_fini, .timeout = 30)
{
  static const struct {
    bool use_desc, request_keyhash;
  } identity[] = { { false, false }, { false, true }, { true, false } };
  const dds_entity_t app = test_create_participant (1);
  const dds_entity_t router = test_create_participant (1);
  const dds_entity_t late_router = test_create_participant (1);
  for (size_t i = 0; i < test_types_count; i++)
  {
    const struct test_type *type = &test_types[i];
    if (!type->has_key)
      continue;
    for (size_t j = 0; j < sizeof (identity) / sizeof (identity[0]); j++)
    {
      char topic_name[64];
      (void) snprintf (topic_name, sizeof (topic_name), "instances_%d_%d", (int) i, (int) j);
      dds_qos_t *qos = test_create_qos ();
      dds_qset_history (qos, DDS_HISTORY_KEEP_LAST, 1);
      const dds_entity_t wr = dds_create_writer (app, dds_create_topic (app, type->desc, topic_name, NULL, NULL), qos, NULL);
      CU_ASSERT_GT_FATAL (wr, 0);
      dds_delete_qos (qos);
      const struct cache_reader cr = create_cache_reader (router, topic_name, type, identity[j].use_desc, identity[j].request_keyhash, 100, DDS__ROUTER_OVERFLOW_DROP_OLDEST);
      test_wait_matched (wr, 1);
      test_wait_matched (cr.rd, 1);
      /* the writer may replace a sample before it has been received, so wait each time */
      apply (type, dds_write, wr, 1, 1);
      wait_received (cr.rhc, 1);
      apply (type, dds_write, wr, 2, 1);
      wait_received (cr.rhc, 2);
      apply (type, dds_write, wr, 1, 2);
      wait_received (cr.rhc, 3);
      apply (type, dds_dispose, wr, 2, 0);
      expect_events (&cr, wr, type, 4, "1=1 2=1 1=2 2!");

      const struct cache_reader late_cr = create_cache_reader (late_router, topic_name, type, identity[j].use_desc, identity[j].request_keyhash, 100, DDS__ROUTER_OVERFLOW_DROP_OLDEST);
      expect_events (&late_cr, wr, type, 2, "1=2 2!");
    }
  }
}

/* Losing a writer comes after its data, and doesn't affect the other one */
CU_Test (router_reader_cache, writer_deleted, .fini = test_fini, .timeout = 30)
{
  const struct test_type *type = &test_types[0];
  const dds_entity_t app = test_create_participant (1);
  const dds_entity_t router = test_create_participant (1);
  const dds_entity_t wr1 = test_create_writer (app, type, "topic", NULL);
  dds_qos_t *qos = test_create_qos ();
  dds_qset_writer_data_lifecycle (qos, true);
  const dds_entity_t wr2 = dds_create_writer (app, dds_create_topic (app, type->desc, "topic", NULL, NULL), qos, NULL);
  CU_ASSERT_GT_FATAL (wr2, 0);
  dds_delete_qos (qos);
  const struct cache_reader cr = create_cache_reader (router, "topic", type, false, true, 100, DDS__ROUTER_OVERFLOW_DROP_OLDEST);
  test_wait_matched (wr1, 1);
  test_wait_matched (wr2, 1);
  test_wait_matched (cr.rd, 2);

  apply (type, dds_write, wr1, 1, 10);
  wait_received (cr.rhc, 1);
  apply (type, dds_write, wr2, 1, 20);
  wait_received (cr.rhc, 2);
  dds_return_t rc = dds_delete (wr1);
  CU_ASSERT_EQ_FATAL (rc, 0);
  test_wait_matched (cr.rd, 1);
  apply (type, dds_write, wr2, 1, 21);

  struct dds__router_event events[MAX_EVENTS];
  const uint32_t n = take_n (cr.rhc, events, 4);
  CU_ASSERT_EQ_FATAL (n, 4);
  CU_ASSERT_EQ_FATAL (events[2].writer_handle, events[0].writer_handle);
  CU_ASSERT_EQ_FATAL (events[3].writer_handle, events[1].writer_handle);
  CU_ASSERT_NEQ_FATAL (events[0].writer_handle, events[1].writer_handle);
  check_events (events, n, wr2, type, "1=10 1=20 - 1=21");

  const dds_entity_t typed = test_create_reader (app, type, "topic", NULL);
  rc = dds_delete (wr2);
  CU_ASSERT_EQ_FATAL (rc, 0);
  expect_events (&cr, typed, type, 1, "-!");
}

/* A writer that lost its liveliness can continue, without being a new one */
CU_Test (router_reader_cache, writer_not_alive, .fini = test_fini, .timeout = 30)
{
  const struct test_type *type = &test_types[0];
  const dds_entity_t app = test_create_participant (1);
  const dds_entity_t router = test_create_participant (1);
  dds_qos_t *qos = test_create_qos ();
  dds_qset_liveliness (qos, DDS_LIVELINESS_MANUAL_BY_TOPIC, DDS_MSECS (300));
  const dds_entity_t wr = dds_create_writer (app, dds_create_topic (app, type->desc, "topic", NULL, NULL), qos, NULL);
  CU_ASSERT_GT_FATAL (wr, 0);
  dds_delete_qos (qos);
  const struct cache_reader cr = create_cache_reader (router, "topic", type, false, true, 100, DDS__ROUTER_OVERFLOW_DROP_OLDEST);
  test_wait_matched (wr, 1);
  test_wait_matched (cr.rd, 1);
  /* it may already have lost it while waiting */
  struct dds__router_event events[MAX_EVENTS];
  apply (type, dds_write, wr, 1, 0);
  uint32_t n = take_n (cr.rhc, events, 2);
  CU_ASSERT_GEQ_FATAL (n, 1);
  for (uint32_t i = 0; i < n; i++)
    if (events[i].serdata)
      ddsi_serdata_unref (events[i].serdata);
  dds_sleepfor (DDS_MSECS (500));
  while (dds__router_reader_cache_take (cr.rhc, events, 1) > 0)
    CU_ASSERT_EQ_FATAL (events[0].serdata, NULL);

  apply (type, dds_write, wr, 1, 10);
  dds_sleepfor (DDS_MSECS (600));
  apply (type, dds_write, wr, 1, 11);
  dds_sleepfor (DDS_MSECS (600));
  n = take_n (cr.rhc, events, 4);
  CU_ASSERT_EQ_FATAL (n, 4);
  for (uint32_t i = 1; i < n; i++)
    CU_ASSERT_FATAL (memcmp (&events[i].writer_guid, &events[0].writer_guid, sizeof (events[0].writer_guid)) == 0);
  check_events (events, n, wr, type, "1=10 - 1=11 -");
}

/* A full cache drops samples and counts them, but never the loss of a writer. Because it accepts
   everything there are no retries, which would show up as additional samples. */
static void overflow (enum dds__router_overflow strategy, const char *expected)
{
  const struct test_type *type = &test_types[0];
  const dds_entity_t app = test_create_participant (1);
  const dds_entity_t router = test_create_participant (1);
  const dds_entity_t wr1 = test_create_writer (app, type, "topic", NULL);
  const dds_entity_t wr2 = test_create_writer (app, type, "topic", NULL);
  const struct cache_reader cr = create_cache_reader (router, "topic", type, false, true, 3, strategy);
  test_wait_matched (wr1, 1);
  test_wait_matched (wr2, 1);
  test_wait_matched (cr.rd, 2);
  apply (type, dds_write, wr1, 1, 0);
  wait_received (cr.rhc, 1);
  const dds_return_t rc = dds_delete (wr1);
  CU_ASSERT_EQ_FATAL (rc, 0);
  test_wait_matched (cr.rd, 1);
  for (int32_t i = 1; i < 10; i++)
    apply (type, dds_write, wr2, 1, i);
  wait_received (cr.rhc, 10);
  dds_sleepfor (TEST_SETTLE_TIME);
  struct dds__router_reader_cache_stats stats;
  dds__router_reader_cache_get_stats (cr.rhc, &stats);
  CU_ASSERT_EQ_FATAL (stats.samples, 3);
  CU_ASSERT_EQ_FATAL (stats.received, 10);
  CU_ASSERT_EQ_FATAL (stats.dropped, 7);
  CU_ASSERT_EQ_FATAL (stats.expired, 0);
  expect_events (&cr, wr2, type, 4, expected);

  /* back to normal when there is room again */
  apply (type, dds_dispose, wr2, 1, 0);
  expect_events (&cr, wr2, type, 1, "1!");
  dds__router_reader_cache_get_stats (cr.rhc, &stats);
  CU_ASSERT_EQ_FATAL (stats.samples, 0);
  CU_ASSERT_EQ_FATAL (stats.dropped, 7);
}

CU_Test (router_reader_cache, drop_oldest, .fini = test_fini, .timeout = 30)
{
  overflow (DDS__ROUTER_OVERFLOW_DROP_OLDEST, "- 1=7 1=8 1=9");
}

CU_Test (router_reader_cache, drop_newest, .fini = test_fini, .timeout = 30)
{
  overflow (DDS__ROUTER_OVERFLOW_DROP_NEWEST, "1=0 - 1=1 1=2");
}

/* Only data expires */
CU_Test (router_reader_cache, lifespan, .fini = test_fini, .timeout = 30)
{
  const struct test_type *type = &test_types[0];
  const dds_entity_t app = test_create_participant (1);
  const dds_entity_t router = test_create_participant (1);
  dds_qos_t *qos = test_create_qos ();
  dds_qset_lifespan (qos, DDS_MSECS (500));
  const dds_entity_t wr = dds_create_writer (app, dds_create_topic (app, type->desc, "topic", NULL, NULL), qos, NULL);
  CU_ASSERT_GT_FATAL (wr, 0);
  dds_delete_qos (qos);
  const struct cache_reader cr = create_cache_reader (router, "topic", type, false, true, 100, DDS__ROUTER_OVERFLOW_DROP_OLDEST);
  test_wait_matched (wr, 1);
  test_wait_matched (cr.rd, 1);
  apply (type, dds_write, wr, 1, 10);
  apply (type, dds_dispose, wr, 1, 0);
  wait_received (cr.rhc, 2);
  dds_sleepfor (DDS_MSECS (600));
  apply (type, dds_write, wr, 1, 11);
  expect_events (&cr, wr, type, 2, "1! 1=11");
  struct dds__router_reader_cache_stats stats;
  dds__router_reader_cache_get_stats (cr.rhc, &stats);
  CU_ASSERT_EQ_FATAL (stats.expired, 1);
  CU_ASSERT_EQ_FATAL (stats.samples, 0);
}

#define N_CONCURRENT 5000

static uint32_t write_many (void *varg)
{
  const dds_entity_t wr = *(dds_entity_t *) varg;
  for (int32_t i = 0; i < N_CONCURRENT; i++)
    if (test_types[0].apply (dds_write, wr, 1, i) != 0)
      return 1;
  return 0;
}

/* The documented way of waiting for events doesn't miss any while data keeps coming in */
CU_Test (router_reader_cache, waitset, .fini = test_fini, .timeout = 60)
{
  const struct test_type *type = &test_types[0];
  const dds_entity_t app = test_create_participant (1);
  const dds_entity_t router = test_create_participant (1);
  dds_entity_t wr = test_create_writer (app, type, "topic", NULL);
  const struct cache_reader cr = create_cache_reader (router, "topic", type, false, true, N_CONCURRENT, DDS__ROUTER_OVERFLOW_DROP_OLDEST);
  test_wait_matched (wr, 1);
  test_wait_matched (cr.rd, 1);
  dds_return_t rc = dds_set_status_mask (cr.rd, DDS_DATA_AVAILABLE_STATUS);
  CU_ASSERT_EQ_FATAL (rc, 0);
  const dds_entity_t ws = dds_create_waitset (DDS_CYCLONEDDS_HANDLE);
  CU_ASSERT_GT_FATAL (ws, 0);
  rc = dds_waitset_attach (ws, cr.rd, 0);
  CU_ASSERT_EQ_FATAL (rc, 0);

  ddsrt_thread_t tid;
  ddsrt_threadattr_t attr;
  ddsrt_threadattr_init (&attr);
  rc = ddsrt_thread_create (&tid, "write_many", &attr, write_many, &wr);
  CU_ASSERT_EQ_FATAL (rc, 0);
  int32_t next = 0;
  while (next < N_CONCURRENT)
  {
    rc = dds_waitset_wait (ws, NULL, 0, DDS_SECS (10));
    CU_ASSERT_GT_FATAL (rc, 0);
    uint32_t status;
    rc = dds_take_status (cr.rd, &status, DDS_DATA_AVAILABLE_STATUS);
    CU_ASSERT_EQ_FATAL (rc, 0);
    struct dds__router_event events[MAX_EVENTS];
    uint32_t n;
    while ((n = dds__router_reader_cache_take (cr.rhc, events, MAX_EVENTS)) > 0)
    {
      for (uint32_t i = 0; i < n; i++)
      {
        uint32_t key;
        int32_t value;
        CU_ASSERT_NEQ_FATAL (events[i].serdata, NULL);
        decode (wr, type, events[i].serdata, &key, &value);
        CU_ASSERT_EQ_FATAL (value, next);
        next++;
        ddsi_serdata_unref (events[i].serdata);
      }
    }
  }
  uint32_t result;
  rc = ddsrt_thread_join (tid, &result);
  CU_ASSERT_EQ_FATAL (rc, 0);
  CU_ASSERT_EQ_FATAL (result, 0);
}

/* Regular operations fail cleanly, and deleting the reader frees what is still there */
CU_Test (router_reader_cache, unsupported, .fini = test_fini, .timeout = 30)
{
  const struct test_type *type = &test_types[0];
  const dds_entity_t app = test_create_participant (1);
  const dds_entity_t router = test_create_participant (1);
  const dds_entity_t wr = test_create_writer (app, type, "topic", NULL);
  const struct cache_reader cr = create_cache_reader (router, "topic", type, false, true, 100, DDS__ROUTER_OVERFLOW_DROP_OLDEST);
  apply (type, dds_write, wr, 1, 10);
  wait_received (cr.rhc, 1);
  struct ddsi_serdata *sd;
  dds_sample_info_t si;
  dds_return_t rc = dds_takecdr (cr.rd, &sd, 1, &si, DDS_ANY_STATE);
  CU_ASSERT_EQ_FATAL (rc, DDS_RETCODE_UNSUPPORTED);
  rc = dds_create_readcondition (cr.rd, DDS_ANY_STATE);
  CU_ASSERT_LT_FATAL (rc, 0);
  rc = dds_delete (cr.rd);
  CU_ASSERT_EQ_FATAL (rc, 0);
}
