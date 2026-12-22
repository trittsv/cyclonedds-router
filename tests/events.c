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

#include "dds/ddsi/ddsi_protocol.h"
#include "dds/ddsi/ddsi_serdata.h"

#include "dds__router_sertype.h"
#include "events.h"

struct cache_reader create_cache_reader (dds_entity_t pp, const char *topic_name, const struct test_type *type, bool use_desc, bool request_keyhash, uint32_t max_samples, enum dds__router_overflow overflow)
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

void decode (dds_entity_t typed_endpoint, const struct test_type *type, const struct ddsi_serdata *sd, uint32_t *key, int32_t *value)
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

uint32_t take_n (struct dds_rhc *rhc, struct dds__router_event events[MAX_EVENTS], uint32_t n)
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

void wait_received (struct dds_rhc *rhc, uint32_t n)
{
  struct wait_arg arg = { .rhc = rhc, .n = n };
  const bool ok = test_wait_until (has_received, &arg, TEST_TIMEOUT);
  CU_ASSERT_FATAL (ok);
}

void check_events (struct dds__router_event *events, uint32_t n, dds_entity_t typed_endpoint, const struct test_type *type, const char *expected)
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

void expect_events (const struct cache_reader *cr, dds_entity_t typed_endpoint, const struct test_type *type, uint32_t n, const char *expected)
{
  struct dds__router_event events[MAX_EVENTS];
  n = take_n (cr->rhc, events, n);
  check_events (events, n, typed_endpoint, type, expected);
}

struct lost_arg {
  dds_entity_t rd;
  uint32_t total;
  uint32_t current;
};

static bool is_lost (void *varg)
{
  const struct lost_arg *arg = varg;
  dds_subscription_matched_status_t st;
  const dds_return_t rc = dds_get_subscription_matched_status (arg->rd, &st);
  CU_ASSERT_EQ_FATAL (rc, 0);
  return st.total_count == arg->total && st.current_count == arg->current;
}

void wait_writer_lost (dds_entity_t rd, uint32_t total, uint32_t current)
{
  struct lost_arg arg = { .rd = rd, .total = total, .current = current };
  const bool ok = test_wait_until (is_lost, &arg, TEST_TIMEOUT);
  CU_ASSERT_FATAL (ok);
}
